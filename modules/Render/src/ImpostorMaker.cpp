/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/ImpostorMaker.hpp>

#include <Assisi/Core/Logger.hpp>
#include <Assisi/Render/AssetCache.hpp>
#include <Assisi/Render/RenderSystem.hpp>
#include <Assisi/Render/ShaderModule.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <utility>

namespace Assisi::Render
{
namespace
{

/// Texels across a photo as it is taken. It is kept several times smaller, each
/// texel standing for many.
constexpr uint32_t kTakenSize = 1024u;

/// impostor_shrink.comp's workgroup, across and down.
constexpr uint32_t kShrinkGroup = 8u;

constexpr nvrhi::Format kColorFormat = nvrhi::Format::SRGBA8_UNORM;
constexpr nvrhi::Format kShapeFormat = nvrhi::Format::RGBA8_UNORM;
constexpr nvrhi::Format kKeptFormat = nvrhi::Format::RGBA8_UNORM;
constexpr nvrhi::Format kDepthFormat = nvrhi::Format::D32;
constexpr size_t kTexelBytes = 4u;

/// Must match impostor_photo.vert's PushConstants.
struct PhotoConstants
{
    glm::vec4 right{0.f};
    glm::vec4 up{0.f};
    glm::vec4 toward{0.f};
    glm::vec3 centre{0.f};
    uint32_t material = 0u;
};
static_assert(sizeof(PhotoConstants) == 64u, "Must match impostor_photo.vert's PushConstants.");

/// Must match impostor_shrink.comp's PushConstants.
struct ShrinkConstants
{
    glm::ivec2 corner{0};
    int32_t oversize = 1;
};

enum class ShrinkSlot : uint32_t
{
    Color,
    Shape,
};

nvrhi::TextureHandle MakeTarget(nvrhi::IDevice *device, nvrhi::Format format, const char *name)
{
    nvrhi::TextureDesc desc;
    desc.width = kTakenSize;
    desc.height = kTakenSize;
    desc.format = format;
    desc.isRenderTarget = true;
    desc.isShaderResource = format != kDepthFormat;
    desc.initialState =
        format == kDepthFormat ? nvrhi::ResourceStates::DepthWrite : nvrhi::ResourceStates::ShaderResource;
    desc.keepInitialState = true;
    desc.debugName = name;
    return device->createTexture(desc);
}

nvrhi::TextureDesc KeptDesc(uint32_t photoSize, const char *name)
{
    nvrhi::TextureDesc desc;
    desc.width = kImpostorViewsAcross * photoSize;
    desc.height = desc.width;
    desc.format = kKeptFormat;
    desc.isUAV = true;
    desc.initialState = nvrhi::ResourceStates::UnorderedAccess;
    desc.keepInitialState = true;
    desc.debugName = name;
    return desc;
}

nvrhi::StagingTextureHandle MakeStaging(nvrhi::IDevice *device, uint32_t photoSize)
{
    nvrhi::TextureDesc desc = KeptDesc(photoSize, "ImpostorMaker::Staging");
    desc.isUAV = false;
    desc.initialState = nvrhi::ResourceStates::CopyDest;
    return device->createStagingTexture(desc, nvrhi::CpuAccessMode::Read);
}

/// @p staging's texels with nothing between its rows, or nothing when it could
/// not be read.
std::vector<unsigned char> ReadBack(nvrhi::IDevice *device, nvrhi::IStagingTexture *staging)
{
    const size_t rows = staging->getDesc().height;
    const size_t rowBytes = staging->getDesc().width * kTexelBytes;
    size_t rowPitch = 0u;
    const void *const mapped =
        device->mapStagingTexture(staging, nvrhi::TextureSlice(), nvrhi::CpuAccessMode::Read, &rowPitch);
    if (mapped == nullptr)
    {
        return {};
    }
    std::vector<unsigned char> texels(rowBytes * rows);
    for (size_t row = 0u; row < rows; ++row)
    {
        std::memcpy(texels.data() + row * rowBytes, static_cast<const std::byte *>(mapped) + row * rowPitch, rowBytes);
    }
    device->unmapStagingTexture(staging);
    return texels;
}

/// The submeshes of the level of @p mesh its photos are of.
std::span<const Geometry::SubMesh> PhotographedLevel(const MeshBuffer &mesh)
{
    const std::span<const Geometry::SubMesh> all(mesh.SubMeshes());
    if (mesh.Lods().empty())
    {
        return all;
    }
    const Geometry::LodRange &level = mesh.Lods()[LevelBeforeImpostor(mesh.Lods())];
    const size_t first = std::min<size_t>(level.FirstSubMesh, all.size());
    return all.subspan(first, std::min<size_t>(level.SubMeshCount, all.size() - first));
}

/// The triangles in @p mesh's coarsest level.
uint32_t CoarsestTriangles(const MeshBuffer &mesh)
{
    std::span<const Geometry::SubMesh> submeshes(mesh.SubMeshes());
    if (!mesh.Lods().empty())
    {
        submeshes = submeshes.subspan(std::min<size_t>(mesh.Lods().back().FirstSubMesh, submeshes.size()));
    }
    uint32_t indices = 0u;
    for (const Geometry::SubMesh &submesh : submeshes)
    {
        indices += submesh.IndexCount;
    }
    return indices / 3u;
}

/// The material @p submesh is drawn with, or null for none.
const Material *MaterialOf(const Geometry::SubMesh &submesh, std::span<const Material *const> materials)
{
    const Material *const material =
        submesh.MaterialSlot < materials.size() ? materials[submesh.MaterialSlot] : nullptr;
    return material != nullptr && !material->IsBlended() ? material : nullptr;
}

/// What the card's own material says of how light reflects: as the material
/// most of the model's triangles have does, with the rest read from the photos.
Geometry::MaterialData LookOf(const MeshBuffer &mesh, std::span<const Material *const> materials)
{
    Geometry::MaterialData look;
    uint32_t most = 0u;
    for (const Geometry::SubMesh &submesh : PhotographedLevel(mesh))
    {
        const Material *const material = MaterialOf(submesh, materials);
        if (material != nullptr && submesh.IndexCount > most)
        {
            most = submesh.IndexCount;
            look.SpecularWeight = material->Source().SpecularWeight;
            look.SpecularColor = material->Source().SpecularColor;
            look.SpecularIor = material->Source().SpecularIor;
        }
    }
    look.Alpha = Geometry::AlphaMode::Mask;
    look.AlphaCutoff = kImpostorCutoff;
    look.SpecularAntiAliasing = false;
    look.ShadowsFollowSmoothing = false;
    look.Name = "Impostor";
    return look;
}

std::vector<MaterialConstants> ConstantsOf(std::span<const Material *const> materials)
{
    std::vector<MaterialConstants> constants;
    for (const Material *const material : materials)
    {
        constants.push_back(material != nullptr ? material->Constants() : MaterialConstants{});
    }
    return constants;
}

bool SameConstants(const std::vector<MaterialConstants> &held, std::span<const Material *const> materials)
{
    const std::vector<MaterialConstants> now = ConstantsOf(materials);
    return held.size() == now.size() &&
           std::memcmp(held.data(), now.data(), held.size() * sizeof(MaterialConstants)) == 0;
}

} // namespace

bool ImpostorMaker::Initialize(const InitParams &params)
{
    _device = params.device;
    _jobs = params.jobs;
    _bindlessTable = params.bindlessTable;
    if (_device == nullptr || _jobs == nullptr || params.bindlessLayout == nullptr || _bindlessTable == nullptr ||
        params.materialTable == nullptr)
    {
        return false;
    }
    if (!CreatePipelines(params))
    {
        _shrinkPipeline = nullptr;
        return false;
    }
    return true;
}

bool ImpostorMaker::CreatePipelines(const InitParams &params)
{
    using nvrhi::BindingLayoutItem;
    using nvrhi::BindingSetItem;
    const nvrhi::ShaderHandle vertexShader =
        LoadSpirvShader(_device, params.photoVertexSpvPath, nvrhi::ShaderType::Vertex);
    const nvrhi::ShaderHandle pixelShader =
        LoadSpirvShader(_device, params.photoPixelSpvPath, nvrhi::ShaderType::Pixel);
    const nvrhi::ShaderHandle shrinkShader = LoadSpirvShader(_device, params.shrinkSpvPath, nvrhi::ShaderType::Compute);
    if (vertexShader == nullptr || pixelShader == nullptr || shrinkShader == nullptr)
    {
        return false;
    }

    nvrhi::BindingLayoutDesc photoLayoutDesc;
    photoLayoutDesc.visibility = nvrhi::ShaderType::Vertex | nvrhi::ShaderType::Pixel;
    photoLayoutDesc.addItem(BindingLayoutItem::PushConstants(0, sizeof(PhotoConstants)));
    photoLayoutDesc.addItem(BindingLayoutItem::StructuredBuffer_SRV(0));
    photoLayoutDesc.addItem(BindingLayoutItem::Sampler(0));
    const nvrhi::BindingLayoutHandle photoLayout = _device->createBindingLayout(photoLayoutDesc);

    // As the mesh pass samples materials, so a photo shows what a mesh does.
    nvrhi::SamplerDesc samplerDesc;
    samplerDesc.setAllFilters(true);
    samplerDesc.setAllAddressModes(nvrhi::SamplerAddressMode::Repeat);
    if (const Vulkan::VulkanContext *context = RenderSystem::GetVulkanContext())
    {
        samplerDesc.maxAnisotropy = context->GetMaxAnisotropy();
    }
    const nvrhi::SamplerHandle sampler = _device->createSampler(samplerDesc);
    if (photoLayout == nullptr || sampler == nullptr)
    {
        return false;
    }
    nvrhi::BindingSetDesc photoSet;
    photoSet.addItem(BindingSetItem::PushConstants(0, sizeof(PhotoConstants)));
    photoSet.addItem(BindingSetItem::StructuredBuffer_SRV(0, params.materialTable));
    photoSet.addItem(BindingSetItem::Sampler(0, sampler));
    _photoBindings = _device->createBindingSet(photoSet, photoLayout);

    using Geometry::Vertex;
    const auto attribute = [](const char *name, nvrhi::Format format, size_t offset)
    {
        return nvrhi::VertexAttributeDesc()
            .setName(name)
            .setFormat(format)
            .setOffset(static_cast<uint32_t>(offset))
            .setElementStride(sizeof(Vertex));
    };
    const nvrhi::VertexAttributeDesc attributes[] = {
        attribute("POSITION", nvrhi::Format::RGB32_FLOAT, offsetof(Vertex, Position)),
        attribute("NORMAL", nvrhi::Format::RGB32_FLOAT, offsetof(Vertex, Normal)),
        attribute("TEXCOORD", nvrhi::Format::RG32_FLOAT, offsetof(Vertex, TextureCoordinates)),
        attribute("TANGENT", nvrhi::Format::RGBA32_FLOAT, offsetof(Vertex, Tangent)),
    };

    nvrhi::GraphicsPipelineDesc photo;
    photo.primType = nvrhi::PrimitiveType::TriangleList;
    photo.inputLayout =
        _device->createInputLayout(attributes, static_cast<uint32_t>(std::size(attributes)), vertexShader);
    photo.VS = vertexShader;
    photo.PS = pixelShader;
    photo.addBindingLayout(photoLayout);
    photo.addBindingLayout(params.bindlessLayout);
    photo.renderState.rasterState.frontCounterClockwise = true;
    photo.renderState.depthStencilState.depthTestEnable = true;
    photo.renderState.depthStencilState.depthWriteEnable = true;
    photo.renderState.depthStencilState.depthFunc = nvrhi::ComparisonFunc::Less;
    _studioInfo = nvrhi::FramebufferInfo();
    _studioInfo.addColorFormat(kColorFormat);
    _studioInfo.addColorFormat(kShapeFormat);
    _studioInfo.setDepthFormat(kDepthFormat);
    for (uint32_t bothSides = 0u; bothSides < _photoPipelines.size(); ++bothSides)
    {
        photo.renderState.rasterState.cullMode =
            bothSides != 0u ? nvrhi::RasterCullMode::None : nvrhi::RasterCullMode::Back;
        _photoPipelines[bothSides] = _device->createGraphicsPipeline(photo, _studioInfo);
        if (_photoPipelines[bothSides] == nullptr)
        {
            return false;
        }
    }

    nvrhi::BindingLayoutDesc shrinkLayoutDesc;
    shrinkLayoutDesc.visibility = nvrhi::ShaderType::Compute;
    shrinkLayoutDesc.addItem(BindingLayoutItem::PushConstants(0, sizeof(ShrinkConstants)));
    shrinkLayoutDesc.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(ShrinkSlot::Color)));
    shrinkLayoutDesc.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(ShrinkSlot::Shape)));
    shrinkLayoutDesc.addItem(BindingLayoutItem::Texture_UAV(std::to_underlying(ShrinkSlot::Color)));
    shrinkLayoutDesc.addItem(BindingLayoutItem::Texture_UAV(std::to_underlying(ShrinkSlot::Shape)));
    _shrinkLayout = _device->createBindingLayout(shrinkLayoutDesc);
    nvrhi::ComputePipelineDesc shrink;
    shrink.CS = shrinkShader;
    shrink.addBindingLayout(_shrinkLayout);
    _shrinkPipeline = _shrinkLayout != nullptr ? _device->createComputePipeline(shrink) : nullptr;
    return _photoBindings != nullptr && _shrinkPipeline != nullptr;
}

bool ImpostorMaker::OpenStudio()
{
    if (_studio.shrinkBindings != nullptr && _studio.photoSize == _settings.photoSize)
    {
        return true;
    }
    Studio studio;
    studio.photoSize = _settings.photoSize;
    studio.color = MakeTarget(_device, kColorFormat, "ImpostorMaker::Color");
    studio.shape = MakeTarget(_device, kShapeFormat, "ImpostorMaker::Shape");
    studio.depth = MakeTarget(_device, kDepthFormat, "ImpostorMaker::Depth");
    studio.keptColor = _device->createTexture(KeptDesc(studio.photoSize, "ImpostorMaker::KeptColor"));
    studio.keptShape = _device->createTexture(KeptDesc(studio.photoSize, "ImpostorMaker::KeptShape"));
    if (studio.color == nullptr || studio.shape == nullptr || studio.depth == nullptr || studio.keptColor == nullptr ||
        studio.keptShape == nullptr)
    {
        return false;
    }
    studio.framebuffer = _device->createFramebuffer(nvrhi::FramebufferDesc()
                                                        .addColorAttachment(studio.color)
                                                        .addColorAttachment(studio.shape)
                                                        .setDepthAttachment(studio.depth));
    using nvrhi::BindingSetItem;
    nvrhi::BindingSetDesc set;
    set.addItem(BindingSetItem::PushConstants(0, sizeof(ShrinkConstants)));
    set.addItem(BindingSetItem::Texture_SRV(std::to_underlying(ShrinkSlot::Color), studio.color));
    set.addItem(BindingSetItem::Texture_SRV(std::to_underlying(ShrinkSlot::Shape), studio.shape));
    set.addItem(BindingSetItem::Texture_UAV(std::to_underlying(ShrinkSlot::Color), studio.keptColor));
    set.addItem(BindingSetItem::Texture_UAV(std::to_underlying(ShrinkSlot::Shape), studio.keptShape));
    studio.shrinkBindings = _device->createBindingSet(set, _shrinkLayout);
    if (studio.framebuffer == nullptr || studio.shrinkBindings == nullptr)
    {
        return false;
    }
    _studio = std::move(studio);
    return true;
}

bool ImpostorMaker::IsRefused(const ImpostorSubject &subject) const
{
    return std::ranges::find(_refused, subject) != _refused.end();
}

const Impostor *ImpostorMaker::Resolve(const AssetCache &cache, const MeshBuffer &mesh,
                                       std::span<const Material *const> materials)
{
    if (!IsValid() || !CanBeImpostor(CoarsestTriangles(mesh), materials))
    {
        return nullptr;
    }
    ImpostorSubject subject{.materials = {}, .mesh = mesh.Id()};
    for (const Material *const material : materials)
    {
        subject.materials.push_back(material != nullptr ? material->Id() : 0u);
    }
    const Impostor *const held = cache.FindImpostor(subject);
    // While anything loads, a material may still be the stand-in for its own.
    if (!cache.HasPendingLoads() &&
        (held == nullptr || held->photoSize != _settings.photoSize || !SameConstants(held->taken, materials)) &&
        !IsRefused(subject) && std::ranges::find(_requests, subject, &Request::subject) == _requests.end())
    {
        _requests.push_back(
            Request{.subject = std::move(subject), .mesh = &mesh, .materials = {materials.begin(), materials.end()}});
    }
    return held;
}

void ImpostorMaker::Update(AssetCache &cache)
{
    if (_work)
    {
        Develop(cache.PhotoFormat());
        Keep(cache);
    }
    if (!_work)
    {
        if (_requests.empty())
        {
            _studio = Studio{};
        }
        else if (OpenStudio())
        {
            Photograph(_requests.front());
        }
        else
        {
            Core::Log::Warn("ImpostorMaker: no memory to photograph a model; its copies stay meshes far off.");
            _refused.push_back(_requests.front().subject);
        }
    }
    _requests.clear();
}

void ImpostorMaker::Photograph(const Request &request)
{
    const std::span<const Material *const> materials(request.materials);
    Work work{.subject = request.subject,
              .taken = ConstantsOf(materials),
              .look = LookOf(*request.mesh, materials),
              .bounds = request.mesh->LocalBounds(),
              .box = request.mesh->LocalAabb(),
              .color = MakeStaging(_device, _studio.photoSize),
              .shape = MakeStaging(_device, _studio.photoSize),
              .photographed = _device->createEventQuery(),
              .photoSize = _studio.photoSize,
              .finishing = {}};
    if (work.color == nullptr || work.shape == nullptr || work.photographed == nullptr)
    {
        _refused.push_back(request.subject);
        return;
    }

    // Its own list, sent now: the photos are of what the last frame drew with,
    // and the wait for them must not begin with a frame still being recorded.
    const nvrhi::CommandListHandle commandList = _device->createCommandList();
    commandList->open();
    for (uint32_t row = 0u; row < kImpostorViewsAcross; ++row)
    {
        for (uint32_t column = 0u; column < kImpostorViewsAcross; ++column)
        {
            TakePhoto(commandList, request, glm::uvec2(column, row));
        }
    }
    commandList->copyTexture(work.color, nvrhi::TextureSlice(), _studio.keptColor, nvrhi::TextureSlice());
    commandList->copyTexture(work.shape, nvrhi::TextureSlice(), _studio.keptShape, nvrhi::TextureSlice());
    commandList->close();
    _device->executeCommandList(commandList);
    _device->setEventQuery(work.photographed, nvrhi::CommandQueue::Graphics);
    _work = std::move(work);
}

void ImpostorMaker::TakePhoto(nvrhi::ICommandList *commandList, const Request &request, glm::uvec2 view) const
{
    commandList->clearTextureFloat(_studio.color, nvrhi::AllSubresources, nvrhi::Color(0.f));
    commandList->clearTextureFloat(_studio.shape, nvrhi::AllSubresources, nvrhi::Color(0.f));
    commandList->clearDepthStencilTexture(_studio.depth, nvrhi::AllSubresources, true, 1.f, false, 0u);

    const MeshBuffer &mesh = *request.mesh;
    const ImpostorViewFrame frame = FrameImpostorView(ImpostorViewDirection(view));
    // Textures are read at the detail a photo of its kept size would get.
    const uint32_t oversize = kTakenSize / _studio.photoSize;
    const float coarser = std::log2(static_cast<float>(oversize));
    PhotoConstants constants{.right = glm::vec4(frame.right, 1.f / ImpostorPhotoRadius(mesh.LocalBounds())),
                             .up = glm::vec4(frame.up, coarser),
                             .toward = glm::vec4(frame.toward, 0.f),
                             .centre = mesh.LocalBounds().center,
                             .material = 0u};
    nvrhi::GraphicsState state;
    state.framebuffer = _studio.framebuffer;
    state.addBindingSet(_photoBindings);
    state.addBindingSet(_bindlessTable);
    state.viewport.addViewportAndScissorRect(
        nvrhi::Viewport(static_cast<float>(kTakenSize), static_cast<float>(kTakenSize)));
    state.addVertexBuffer(nvrhi::VertexBufferBinding{mesh.VertexBuffer(), 0, 0});
    state.indexBuffer = nvrhi::IndexBufferBinding{mesh.IndexBuffer(), nvrhi::Format::R32_UINT, 0};
    for (const Geometry::SubMesh &submesh : PhotographedLevel(mesh))
    {
        const Material *const material = MaterialOf(submesh, request.materials);
        if (material == nullptr)
        {
            continue;
        }
        state.pipeline = _photoPipelines[material->IsDoubleSided() ? 1u : 0u];
        commandList->setGraphicsState(state);
        constants.material = material->Id();
        commandList->setPushConstants(&constants, sizeof(constants));
        commandList->drawIndexed(nvrhi::DrawArguments()
                                     .setVertexCount(submesh.IndexCount)
                                     .setStartIndexLocation(mesh.IndexBase() + submesh.IndexOffset)
                                     .setStartVertexLocation(mesh.VertexBase()));
    }

    nvrhi::ComputeState shrink;
    shrink.pipeline = _shrinkPipeline;
    shrink.addBindingSet(_studio.shrinkBindings);
    commandList->setComputeState(shrink);
    const ShrinkConstants shrinkConstants{.corner = glm::ivec2(view * _studio.photoSize),
                                          .oversize = static_cast<int32_t>(oversize)};
    commandList->setPushConstants(&shrinkConstants, sizeof(shrinkConstants));
    const uint32_t groups = _studio.photoSize / kShrinkGroup;
    commandList->dispatch(groups, groups, 1u);
}

void ImpostorMaker::Develop(Image::PixelFormat format)
{
    if (_work->finishing.IsValid() || !_device->pollEventQuery(_work->photographed))
    {
        return;
    }
    std::vector<unsigned char> color = ReadBack(_device, _work->color);
    std::vector<unsigned char> shape = ReadBack(_device, _work->shape);
    _work->color = nullptr;
    _work->shape = nullptr;
    _work->finishing = _jobs->Run(Core::Pool::Worker, [color = std::move(color), shape = std::move(shape),
                                                       size = _work->photoSize, format]() mutable
                                  { return FinishImpostorPhotos(std::move(color), std::move(shape), size, format); });
}

void ImpostorMaker::Keep(AssetCache &cache)
{
    if (!_work->finishing.IsValid() || !_work->finishing.IsComplete())
    {
        return;
    }
    const std::optional<ImpostorPhotos> photos = _work->finishing.Get();
    if (!photos)
    {
        Core::Log::Warn("ImpostorMaker: a model could not be photographed; its copies stay meshes far off.");
        _refused.push_back(_work->subject);
    }
    else if (std::ranges::find(_requests, _work->subject, &Request::subject) != _requests.end())
    {
        cache.KeepImpostor(AssetCache::ImpostorParts{
            .subject = _work->subject,
            .card = MakeImpostorCard(_work->bounds, _work->box, photos->reach),
            .look = _work->look,
            .photos = *photos,
            .taken = std::move(_work->taken),
            .photoSize = _work->photoSize,
        });
        // Answered: asked again, it would be found.
        std::erase_if(_requests, [this](const Request &request) { return request.subject == _work->subject; });
    }
    _work.reset();
}

} // namespace Assisi::Render
