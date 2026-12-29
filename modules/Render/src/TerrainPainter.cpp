/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/TerrainPainter.hpp>

#include <Assisi/Core/Logger.hpp>
#include <Assisi/Render/GpuMarker.hpp>
#include <Assisi/Render/ShaderModule.hpp>

#include <algorithm>
#include <bit>
#include <utility>

namespace Assisi::Render
{
namespace
{

/// terrain_picture.comp's workgroups are this many texels along a side.
constexpr uint32_t kGroupSide = 8u;

/// The slots terrain_picture.comp reads from and writes to.
enum class PictureSlot : uint32_t
{
    Points,
    Rows,
    Materials,
    Noise,
};
constexpr uint32_t kSamplerSlot = 0u;
constexpr uint32_t kPictureSlot = 0u;
/// Where the mip step reads the mip above.
constexpr uint32_t kAboveSlot = 0u;

static_assert(sizeof(TerrainPictureConstants) == 16u, "Must match terrain_picture.comp's PictureConstants.");

nvrhi::TextureSubresourceSet Mip(uint32_t mip)
{
    return nvrhi::TextureSubresourceSet(mip, 1u, 0u, 1u);
}

uint32_t GroupsFor(uint32_t texels)
{
    return (texels + kGroupSide - 1u) / kGroupSide;
}

} // namespace

uint32_t TerrainPictureSize(uint32_t points)
{
    return std::clamp(points - 1u, 1u, kMaxTerrainPictureSize);
}

bool TerrainPainter::Initialize(const InitParams &params)
{
    using nvrhi::BindingLayoutItem;
    _device = params.device;
    _bindlessTable = params.bindlessTable;
    _materialTable = params.materialTable;
    _noise = params.noise;
    if (_device == nullptr || params.bindlessLayout == nullptr || _bindlessTable == nullptr ||
        _materialTable == nullptr || _noise == nullptr)
    {
        return false;
    }

    nvrhi::BindingLayoutDesc layout;
    layout.visibility = nvrhi::ShaderType::Compute;
    layout.addItem(BindingLayoutItem::PushConstants(0, sizeof(TerrainPictureConstants)));
    layout.addItem(BindingLayoutItem::Texture_UAV(kPictureSlot));
    nvrhi::BindingLayoutDesc mipLayout = layout;
    mipLayout.addItem(BindingLayoutItem::Texture_SRV(kAboveSlot));
    layout.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(PictureSlot::Points)));
    layout.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(PictureSlot::Rows)));
    layout.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(PictureSlot::Materials)));
    layout.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(PictureSlot::Noise)));
    layout.addItem(BindingLayoutItem::Sampler(kSamplerSlot));
    _layout = _device->createBindingLayout(layout);

    nvrhi::SamplerDesc samplerDesc;
    samplerDesc.setAllFilters(true);
    samplerDesc.setAllAddressModes(nvrhi::SamplerAddressMode::Wrap);
    _sampler = _device->createSampler(samplerDesc);

    const nvrhi::ShaderHandle shader =
        LoadSpirvShader(_device, params.pictureSpvPath, nvrhi::ShaderType::Compute);
    if (_layout == nullptr || _sampler == nullptr || shader == nullptr ||
        !_mipShader.Initialize(_device, params.mipSpvPath, mipLayout))
    {
        return false;
    }
    nvrhi::ComputePipelineDesc pipeline;
    pipeline.CS = shader;
    pipeline.addBindingLayout(_layout);
    pipeline.addBindingLayout(params.bindlessLayout);
    _pipeline = _device->createComputePipeline(pipeline);
    return _pipeline != nullptr;
}

nvrhi::TextureHandle TerrainPainter::CreatePicture(uint32_t points) const
{
    if (_pipeline == nullptr)
    {
        return nullptr;
    }
    nvrhi::TextureDesc desc;
    desc.width = TerrainPictureSize(points);
    desc.height = desc.width;
    desc.mipLevels = static_cast<uint32_t>(std::bit_width(desc.width));
    desc.format = nvrhi::Format::RGBA8_UNORM;
    desc.isUAV = true;
    desc.initialState = nvrhi::ResourceStates::ShaderResource;
    desc.keepInitialState = true;
    desc.debugName = "TerrainPainter::Picture";
    nvrhi::TextureHandle picture = _device->createTexture(desc);
    if (picture == nullptr)
    {
        Core::Log::Warn("TerrainPainter: a {0} by {0} picture failed to allocate; far ground is drawn up close.",
                        desc.width);
    }
    return picture;
}

bool TerrainPainter::Paint(nvrhi::ICommandList *commandList, nvrhi::ITexture *picture, const Source &source) const
{
    using nvrhi::BindingSetItem;
    if (_pipeline == nullptr || picture == nullptr || source.points == nullptr || source.rows == nullptr)
    {
        return false;
    }
    const nvrhi::TextureDesc &desc = picture->getDesc();
    nvrhi::BindingSetDesc set;
    set.addItem(BindingSetItem::PushConstants(0, sizeof(TerrainPictureConstants)));
    set.addItem(BindingSetItem::Texture_UAV(kPictureSlot, picture, nvrhi::Format::UNKNOWN, Mip(0u)));
    set.addItem(BindingSetItem::Texture_SRV(std::to_underlying(PictureSlot::Points), source.points));
    set.addItem(BindingSetItem::StructuredBuffer_SRV(std::to_underlying(PictureSlot::Rows), source.rows));
    set.addItem(BindingSetItem::StructuredBuffer_SRV(std::to_underlying(PictureSlot::Materials), _materialTable));
    set.addItem(BindingSetItem::Texture_SRV(std::to_underlying(PictureSlot::Noise), _noise));
    set.addItem(BindingSetItem::Sampler(kSamplerSlot, _sampler));
    const nvrhi::BindingSetHandle bindings = _device->createBindingSet(set, _layout);
    if (bindings == nullptr)
    {
        return false;
    }

    ASSISI_GPU_MARKER(commandList, "Terrain picture");
    TerrainPictureConstants constants{
        .size = desc.width, .firstRow = source.firstRow, .metres = source.metres, .unused = 0u};
    nvrhi::ComputeState state;
    state.pipeline = _pipeline;
    state.addBindingSet(bindings);
    state.addBindingSet(_bindlessTable);
    commandList->setComputeState(state);
    commandList->setPushConstants(&constants, sizeof(constants));
    commandList->dispatch(GroupsFor(desc.width), GroupsFor(desc.width), 1u);

    for (uint32_t mip = 1; mip < desc.mipLevels; ++mip)
    {
        nvrhi::BindingSetDesc mipSet;
        mipSet.addItem(BindingSetItem::PushConstants(0, sizeof(TerrainPictureConstants)));
        mipSet.addItem(BindingSetItem::Texture_UAV(kPictureSlot, picture, nvrhi::Format::UNKNOWN, Mip(mip)));
        mipSet.addItem(BindingSetItem::Texture_SRV(kAboveSlot, picture, nvrhi::Format::UNKNOWN, Mip(mip - 1u)));
        const nvrhi::BindingSetHandle mipBindings = _device->createBindingSet(mipSet, _mipShader.BindingLayout());
        if (mipBindings == nullptr)
        {
            return false;
        }
        constants.size = desc.width >> mip;
        _mipShader.Dispatch(commandList, mipBindings, GroupsFor(constants.size), GroupsFor(constants.size), 1u,
                            &constants, sizeof(constants));
    }
    return true;
}

} // namespace Assisi::Render
