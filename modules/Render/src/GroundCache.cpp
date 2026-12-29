/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/GroundCache.hpp>

#include <Assisi/Core/Logger.hpp>
#include <Assisi/Render/GpuMarker.hpp>
#include <Assisi/Render/ShaderModule.hpp>

#include <algorithm>
#include <utility>

namespace Assisi::Render
{
namespace
{

constexpr int32_t kBlocksAcross = kGroundCacheSize / kGroundCacheBlock;

/// Texels at the edge of what is painted that are not drawn from: a read as
/// slanted as the sampler allows takes in this many.
constexpr int32_t kUndrawnEdge = 16;

/// The slots terrain_cache.comp reads from and writes to.
enum class CacheSlot : uint32_t
{
    Materials,
    Points,
    Rows,
    Noise,
};
enum class CacheTarget : uint32_t
{
    ColorBlocks,
    BumpBlocks,
};
constexpr uint32_t kSamplerSlot = 0u;

static_assert(sizeof(GroundCacheConstants) == 40u, "Must match terrain_cache.comp's CacheConstants.");
static_assert(sizeof(GroundCacheLevel) == 32u, "Must match terrain/surface.glsl's CacheLevel.");

/// A run of a level's blocks along one axis.
struct BlockRun
{
    int32_t first = 0;
    int32_t count = 0;
};

/// The blocks @p low to @p high along an axis, where they lie in the level: in
/// two runs when they wrap around its end.
std::array<BlockRun, 2> Wrapped(int32_t low, int32_t high)
{
    const int32_t first = low & (kBlocksAcross - 1);
    const int32_t before = std::min(high - low, kBlocksAcross - first);
    return {BlockRun{.first = first, .count = before}, BlockRun{.first = 0, .count = high - low - before}};
}

/// Copies the blocks of @p across by @p down from @p blocks into @p level of
/// @p texture.
void CopyBlocks(nvrhi::ICommandList *commandList, nvrhi::ITexture *blocks, nvrhi::ITexture *texture, uint32_t level,
                std::array<BlockRun, 2> runs)
{
    const BlockRun &across = runs[0];
    const BlockRun &down = runs[1];
    nvrhi::TextureSlice from;
    from.setOrigin(static_cast<uint32_t>(across.first), static_cast<uint32_t>(down.first));
    from.setSize(static_cast<uint32_t>(across.count), static_cast<uint32_t>(down.count), 1u);
    nvrhi::TextureSlice to;
    to.setOrigin(static_cast<uint32_t>(across.first * kGroundCacheBlock),
                 static_cast<uint32_t>(down.first * kGroundCacheBlock));
    to.setSize(static_cast<uint32_t>(across.count * kGroundCacheBlock),
               static_cast<uint32_t>(down.count * kGroundCacheBlock), 1u);
    to.setArraySlice(level);
    commandList->copyTexture(texture, to, blocks, from);
}

} // namespace

float SpecularAntiAliasingOf(const MaterialConstants &material)
{
    const bool widens = (material.flags.x & kMaterialFlagSpecularAntiAliasing) != 0u;
    return widens ? material.metalRoughOcclusion.w : 0.0f;
}

bool IsKeepable(const MaterialConstants &material)
{
    constexpr uint32_t kNotStored = kMaterialFlagEnergyPreservingDiffuse | kMaterialFlagHasEmissive;
    const MaterialConstants usual;
    return (material.flags.x & kNotStored) == 0u && material.specularColorIor == usual.specularColorIor &&
           material.openPbrParams.y == usual.openPbrParams.y;
}

bool GroundCache::Initialize(const InitParams &params)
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
    layout.addItem(BindingLayoutItem::PushConstants(0, sizeof(GroundCacheConstants)));
    layout.addItem(BindingLayoutItem::Texture_UAV(std::to_underlying(CacheTarget::ColorBlocks)));
    layout.addItem(BindingLayoutItem::Texture_UAV(std::to_underlying(CacheTarget::BumpBlocks)));
    layout.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(CacheSlot::Materials)));
    layout.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(CacheSlot::Points)));
    layout.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(CacheSlot::Rows)));
    layout.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(CacheSlot::Noise)));
    layout.addItem(BindingLayoutItem::Sampler(kSamplerSlot));
    _layout = _device->createBindingLayout(layout);

    nvrhi::SamplerDesc samplerDesc;
    samplerDesc.setAllFilters(true);
    samplerDesc.setAllAddressModes(nvrhi::SamplerAddressMode::Wrap);
    _sampler = _device->createSampler(samplerDesc);

    const nvrhi::ShaderHandle shader = LoadSpirvShader(_device, params.spvPath, nvrhi::ShaderType::Compute);
    if (_layout == nullptr || _sampler == nullptr || shader == nullptr)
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

bool GroundCache::CreateTextures()
{
    nvrhi::TextureDesc desc;
    desc.dimension = nvrhi::TextureDimension::Texture2DArray;
    desc.width = static_cast<uint32_t>(kGroundCacheSize);
    desc.height = desc.width;
    desc.arraySize = kGroundCacheLevels;
    desc.format = nvrhi::Format::BC7_UNORM;
    desc.initialState = nvrhi::ResourceStates::ShaderResource;
    desc.keepInitialState = true;
    desc.debugName = "GroundCache::Color";
    _color = _device->createTexture(desc);
    desc.format = nvrhi::Format::BC3_UNORM;
    desc.debugName = "GroundCache::Bumps";
    _bumps = _device->createTexture(desc);

    nvrhi::TextureDesc blocks;
    blocks.width = static_cast<uint32_t>(kBlocksAcross);
    blocks.height = blocks.width;
    blocks.format = nvrhi::Format::RGBA32_UINT;
    blocks.isUAV = true;
    blocks.initialState = nvrhi::ResourceStates::UnorderedAccess;
    blocks.keepInitialState = true;
    blocks.debugName = "GroundCache::ColorBlocks";
    _colorBlocks = _device->createTexture(blocks);
    blocks.debugName = "GroundCache::BumpBlocks";
    _bumpBlocks = _device->createTexture(blocks);
    _grid.Forget();
    if (_color == nullptr || _bumps == nullptr || _colorBlocks == nullptr || _bumpBlocks == nullptr)
    {
        // Not tried again every frame; the ground is blended for each pixel.
        Core::Log::Warn("GroundCache: {} levels {} texels wide failed to allocate; ground is blended every frame.",
                        kGroundCacheLevels, kGroundCacheSize);
        Release();
        _failed = true;
        return false;
    }
    return true;
}

void GroundCache::Release()
{
    _color = nullptr;
    _bumps = nullptr;
    _colorBlocks = nullptr;
    _bumpBlocks = nullptr;
    _grid.Forget();
}

bool GroundCache::Update(nvrhi::ICommandList *commandList, const Source &source)
{
    using nvrhi::BindingSetItem;
    if (_pipeline == nullptr || _failed || source.points == nullptr || source.rows == nullptr ||
        (_color == nullptr && !CreateTextures()))
    {
        return false;
    }
    if (source.version != _source.version || source.points != _source.points ||
        source.textureSize != _source.textureSize || source.pointsPerMetre != _source.pointsPerMetre)
    {
        _grid.Forget();
    }
    _source = source;

    _paintings.clear();
    _grid.Follow(source.camera, _paintings);
    if (_paintings.empty())
    {
        return true;
    }
    nvrhi::BindingSetDesc set;
    set.addItem(BindingSetItem::PushConstants(0, sizeof(GroundCacheConstants)));
    set.addItem(BindingSetItem::Texture_UAV(std::to_underlying(CacheTarget::ColorBlocks), _colorBlocks));
    set.addItem(BindingSetItem::Texture_UAV(std::to_underlying(CacheTarget::BumpBlocks), _bumpBlocks));
    set.addItem(BindingSetItem::StructuredBuffer_SRV(std::to_underlying(CacheSlot::Materials), _materialTable));
    set.addItem(BindingSetItem::Texture_SRV(std::to_underlying(CacheSlot::Points), source.points));
    set.addItem(BindingSetItem::StructuredBuffer_SRV(std::to_underlying(CacheSlot::Rows), source.rows));
    set.addItem(BindingSetItem::Texture_SRV(std::to_underlying(CacheSlot::Noise), _noise));
    set.addItem(BindingSetItem::Sampler(kSamplerSlot, _sampler));
    const nvrhi::BindingSetHandle bindings = _device->createBindingSet(set, _layout);
    if (bindings == nullptr)
    {
        _grid.Forget();
        return false;
    }
    ASSISI_PROFILE_GPU_PASS(commandList, "ground-cache");
    for (const GroundPainting &painting : _paintings)
    {
        Paint(commandList, bindings, painting);
    }
    return true;
}

void GroundCache::Paint(nvrhi::ICommandList *commandList, nvrhi::IBindingSet *bindings,
                        const GroundPainting &painting) const
{
    const double texel = GroundCacheTexel(painting.level);
    const double repeats = 1.0 / _source.textureSize;
    const glm::dvec2 low = glm::dvec2(painting.texels.low) * texel;
    const GroundCacheConstants constants{
        .low = painting.texels.low,
        // Only where in a repeat it is, for the precision the textures are read
        // with.
        .textureLow = glm::vec2(glm::fract(low * repeats)),
        .placeLow = glm::vec2(low),
        .metresPerTexel = static_cast<float>(texel),
        .repeats = static_cast<float>(repeats),
        .pointsPerMetre = _source.pointsPerMetre,
        .firstRow = _source.firstRow,
    };
    nvrhi::ComputeState state;
    state.pipeline = _pipeline;
    state.addBindingSet(bindings);
    state.addBindingSet(_bindlessTable);
    commandList->setComputeState(state);
    commandList->setPushConstants(&constants, sizeof(constants));
    const glm::ivec2 first = painting.texels.low / kGroundCacheBlock;
    const glm::ivec2 last = painting.texels.high / kGroundCacheBlock;
    commandList->dispatch(static_cast<uint32_t>(last.x - first.x), static_cast<uint32_t>(last.y - first.y), 1u);

    for (const BlockRun &across : Wrapped(first.x, last.x))
    {
        for (const BlockRun &down : Wrapped(first.y, last.y))
        {
            if (across.count > 0 && down.count > 0)
            {
                CopyBlocks(commandList, _colorBlocks, _color, painting.level, {across, down});
                CopyBlocks(commandList, _bumpBlocks, _bumps, painting.level, {across, down});
            }
        }
    }
}

std::array<GroundCacheLevel, kGroundCacheLevels> GroundCache::Levels() const
{
    std::array<GroundCacheLevel, kGroundCacheLevels> levels;
    for (uint32_t level = 0; level < kGroundCacheLevels; ++level)
    {
        const double texel = GroundCacheTexel(level);
        const double width = texel * static_cast<double>(kGroundCacheSize);
        const GroundTexels &painted = _grid.Painted(level);
        const glm::vec2 low = glm::vec2(glm::dvec2(painted.low + kUndrawnEdge) * texel - _source.camera);
        const glm::vec2 high = glm::vec2(glm::dvec2(painted.high - kUndrawnEdge) * texel - _source.camera);
        levels[level] = GroundCacheLevel{
            .texturing = glm::vec4(glm::vec2(glm::fract(_source.camera / width)), static_cast<float>(1.0 / width),
                                   static_cast<float>(texel)),
            .painted = glm::vec4(low, high),
        };
    }
    return levels;
}

} // namespace Assisi::Render
