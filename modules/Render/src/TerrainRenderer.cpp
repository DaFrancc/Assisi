/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/TerrainRenderer.hpp>

#include <Assisi/Core/Logger.hpp>
#include <Assisi/Core/TaskGroup.hpp>
#include <Assisi/Render/GpuMarker.hpp>
#include <Assisi/Render/GroundNoise.hpp>
#include <Assisi/Render/RenderSystem.hpp>
#include <Assisi/Render/SceneDepth.hpp>
#include <Assisi/Render/ShaderModule.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <utility>

namespace Assisi::Render
{
namespace
{

constexpr uint32_t kPatchVertexSide = kPatchQuads + 1u;
constexpr uint32_t kIndicesPerQuad = 6u;
constexpr uint32_t kPatchIndexCount = kPatchQuads * kPatchQuads * kIndicesPerQuad;

/// A buffer grows by this factor, so a growing view reallocates rarely.
constexpr size_t kBufferGrowth = 2u;
constexpr size_t kMinBufferElements = 256u;

/// How many of three neighbouring heights one of the next mip averages.
constexpr size_t kHalvingTaps = 3u;

/// The steepest ground that is drawn as it looks from above alone, in metres up
/// for each one along: 45 degrees, terrain/blend.glsl's kSideStarts.
constexpr float kSideSlope = 1.0f;
/// How much closer than usual a lens may bring the ground before kept ground is
/// not fine enough for it.
constexpr float kMostKeptZoom = 1.5f;

/// The slots terrain/ground.glsl and terrain/surface.glsl read from.
enum class TerrainSlot : uint32_t
{
    Terrains,
    Heights,
    Nodes,
    GroundPoints,
    MaterialRows,
    Picture,
    Noise,
    CacheColor,
    CacheBumps,
    CacheLevels,
};
constexpr uint32_t kSamplerSlot = 0u;

static_assert(sizeof(TerrainConstants) == 112u, "Must match terrain/ground.glsl's Terrain.");
static_assert(sizeof(TerrainNode) == 16u, "Must match terrain/ground.glsl's TerrainNode.");

/// The weights of the three heights the next mip's height @p index covers,
/// halving @p size of them.
std::array<float, kHalvingTaps> HalvingWeights(uint32_t index, uint32_t size)
{
    if ((size & 1u) == 0u)
    {
        return {0.5f, 0.5f, 0.0f};
    }
    const float half = static_cast<float>(size / 2u);
    const float whole = static_cast<float>(size);
    const float place = static_cast<float>(index);
    return {(half - place) / whole, half / whole, (place + 1.0f) / whole};
}

nvrhi::IndexBufferBinding PatchIndexBinding(nvrhi::IBuffer *indices)
{
    return nvrhi::IndexBufferBinding{.buffer = indices, .format = nvrhi::Format::R16_UINT, .offset = 0u};
}

/// Whether @p camera is over or under the ground at @p place.
bool IsOver(const TerrainPlace &place, glm::dvec3 camera)
{
    const double width = place.spacing * static_cast<double>(place.heightmap->size - 1u);
    const glm::dvec3 from = camera - place.corner;
    return from.x >= 0.0 && from.z >= 0.0 && from.x <= width && from.z <= width;
}

void DrawPatches(nvrhi::ICommandList *commandList, uint32_t firstNode, uint32_t nodeCount)
{
    nvrhi::DrawArguments draw;
    draw.vertexCount = kPatchIndexCount;
    draw.instanceCount = nodeCount;
    draw.startInstanceLocation = firstNode;
    commandList->drawIndexed(draw);
}

} // namespace

TerrainConstants MakeTerrainConstants(const TerrainBody &body, const TerrainFrame &frame, glm::dvec3 shadowOrigin)
{
    const TerrainPlace &place = body.place;
    const glm::dvec3 camera = frame.camera - place.corner;
    const glm::dvec2 over(camera.x, camera.z);
    const glm::dvec2 eye = glm::floor(over / place.spacing);
    const double repeats = 1.0 / static_cast<double>(body.textureSize);

    TerrainConstants constants;
    constants.eye = glm::ivec4(glm::ivec2(eye), static_cast<int32_t>(place.heightmap->size) - 1,
                               static_cast<int32_t>(body.firstMaterial));
    constants.grid = glm::vec4(glm::vec2(eye * place.spacing - over), static_cast<float>(place.spacing),
                               frame.rangeScale * kTerrainMorphEnd);
    constants.heights = glm::vec4(static_cast<float>(-camera.y), place.heightRange,
                                  static_cast<float>(HeightAboveTerrain(place, frame.camera)), 0.0f);
    // Only where in a repeat the camera is: the whole ones before it would
    // cost the precision its textures are read with.
    constants.texturing = glm::vec4(glm::vec2(glm::fract(over * repeats)), static_cast<float>(repeats),
                                    static_cast<float>(glm::fract(camera.y * repeats)));
    constants.shadow = glm::vec4(glm::vec3(frame.camera - shadowOrigin), kPatchRangeScale * kTerrainMorphEnd);
    const double width = place.spacing * static_cast<double>(place.heightmap->size - 1u);
    const double pointsPerMetre =
        body.groundMap != nullptr ? static_cast<double>(body.groundMap->size - 1u) / width : 0.0;
    constants.cover = glm::vec4(glm::vec2(over), static_cast<float>(pointsPerMetre), 0.0f);
    return constants;
}

std::vector<uint16_t> HalveHeights(std::span<const uint16_t> heights, uint32_t size)
{
    const uint32_t half = size / 2u;
    // The last height of an even count has no third to read, and takes none of it.
    const uint32_t last = size - 1u;
    std::vector<std::array<float, kHalvingTaps>> weights(half);
    for (uint32_t index = 0; index < half; ++index)
    {
        weights[index] = HalvingWeights(index, size);
    }
    std::vector<uint16_t> halved(static_cast<size_t>(half) * half);
    for (uint32_t z = 0; z < half; ++z)
    {
        for (uint32_t x = 0; x < half; ++x)
        {
            float sum = 0.0f;
            for (uint32_t tapZ = 0; tapZ < kHalvingTaps; ++tapZ)
            {
                const size_t row = static_cast<size_t>(std::min(z * 2u + tapZ, last)) * size;
                float across = 0.0f;
                for (uint32_t tapX = 0; tapX < kHalvingTaps; ++tapX)
                {
                    across += weights[x][tapX] * static_cast<float>(heights[row + std::min(x * 2u + tapX, last)]);
                }
                sum += weights[z][tapZ] * across;
            }
            halved[static_cast<size_t>(z) * half + x] = static_cast<uint16_t>(std::lround(sum));
        }
    }
    return halved;
}

bool TerrainRenderer::Initialize(const InitParams &params)
{
    using nvrhi::BindingLayoutItem;
    _device = params.device;
    _frameLayout = params.frameLayout;
    _bindlessLayout = params.bindlessLayout;
    _bindlessTable = params.bindlessTable;
    if (_device == nullptr || _frameLayout == nullptr || _bindlessLayout == nullptr || _bindlessTable == nullptr)
    {
        return false;
    }

    _vertexShader = LoadSpirvShader(_device, params.vertexSpvPath, nvrhi::ShaderType::Vertex);
    _depthVertexShader = LoadSpirvShader(_device, params.depthVertexSpvPath, nvrhi::ShaderType::Vertex);
    _shadowVertexShader = LoadSpirvShader(_device, params.shadowVertexSpvPath, nvrhi::ShaderType::Vertex);
    _pixelShader = LoadSpirvShader(_device, params.pixelSpvPath, nvrhi::ShaderType::Pixel);
    _keptPixelShader = LoadSpirvShader(_device, params.keptPixelSpvPath, nvrhi::ShaderType::Pixel);
    if (_vertexShader == nullptr || _depthVertexShader == nullptr || _shadowVertexShader == nullptr ||
        _pixelShader == nullptr || _keptPixelShader == nullptr)
    {
        Core::Log::Error("TerrainRenderer: the ground's shaders failed to load.");
        return false;
    }

    nvrhi::BindingLayoutDesc viewLayout;
    viewLayout.visibility = nvrhi::ShaderType::Vertex | nvrhi::ShaderType::Pixel;
    viewLayout.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(TerrainSlot::Terrains)));
    viewLayout.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(TerrainSlot::Heights)));
    viewLayout.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(TerrainSlot::Nodes)));
    viewLayout.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(TerrainSlot::GroundPoints)));
    viewLayout.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(TerrainSlot::MaterialRows)));
    viewLayout.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(TerrainSlot::Picture)));
    viewLayout.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(TerrainSlot::Noise)));
    viewLayout.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(TerrainSlot::CacheColor)));
    viewLayout.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(TerrainSlot::CacheBumps)));
    viewLayout.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(TerrainSlot::CacheLevels)));
    viewLayout.addItem(BindingLayoutItem::Sampler(kSamplerSlot));
    _viewLayout = _device->createBindingLayout(viewLayout);

    nvrhi::BindingLayoutDesc shadowLayout;
    shadowLayout.visibility = nvrhi::ShaderType::Vertex;
    shadowLayout.addItem(BindingLayoutItem::PushConstants(0, sizeof(glm::mat4)));
    shadowLayout.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(TerrainSlot::Terrains)));
    shadowLayout.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(TerrainSlot::Heights)));
    shadowLayout.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(TerrainSlot::Nodes)));
    _shadowLayout = _device->createBindingLayout(shadowLayout);

    // Clamped, so the ground's edge does not take the far side's heights.
    nvrhi::SamplerDesc samplerDesc;
    samplerDesc.setAllFilters(true);
    samplerDesc.setAllAddressModes(nvrhi::SamplerAddressMode::ClampToEdge);
    if (const Vulkan::VulkanContext *context = RenderSystem::GetVulkanContext())
    {
        samplerDesc.maxAnisotropy = std::min(context->GetMaxAnisotropy(), kTerrainAnisotropy);
    }
    _sampler = _device->createSampler(samplerDesc);
    _noise = CreateGroundNoise(_device);

    if (_viewLayout == nullptr || _shadowLayout == nullptr || _sampler == nullptr || _noise == nullptr ||
        !CreatePatch() || !CreatePlainCover())
    {
        Core::Log::Error("TerrainRenderer: the ground's layouts, sampler, noise or index buffer failed to create.");
        return false;
    }
    if (!_painter.Initialize(TerrainPainter::InitParams{.device = _device,
                                                        .bindlessLayout = _bindlessLayout,
                                                        .bindlessTable = _bindlessTable,
                                                        .materialTable = params.materialTable,
                                                        .noise = _noise,
                                                        .pictureSpvPath = params.pictureSpvPath,
                                                        .mipSpvPath = params.pictureMipSpvPath}))
    {
        Core::Log::Warn("TerrainRenderer: the picture of far ground is unavailable; it is drawn as it is up close.");
    }
    if (!_cache.Initialize(GroundCache::InitParams{.device = _device,
                                                   .bindlessLayout = _bindlessLayout,
                                                   .bindlessTable = _bindlessTable,
                                                   .materialTable = params.materialTable,
                                                   .noise = _noise,
                                                   .spvPath = params.cacheSpvPath}))
    {
        Core::Log::Warn("TerrainRenderer: ground cannot be kept; its materials are blended every frame.");
    }
    return true;
}

void TerrainRenderer::RebuildPipelines(const nvrhi::FramebufferInfo &framebufferInfo, Core::TaskGroup &tasks)
{
    // Two of the largest shaders the engine has, so each is a task of its own.
    tasks.Add("terrain-depth", [this, framebufferInfo] { BuildDepthPipeline(framebufferInfo); });
    tasks.Add("terrain-lit", [this, framebufferInfo]
              { BuildLitPipeline(_litPipeline, _pixelShader, framebufferInfo); });
    tasks.Add("terrain-kept", [this, framebufferInfo]
              { BuildLitPipeline(_keptPipeline, _keptPixelShader, framebufferInfo); });
}

nvrhi::GraphicsPipelineDesc TerrainRenderer::GroundPipelineDesc() const
{
    nvrhi::GraphicsPipelineDesc desc;
    desc.primType = nvrhi::PrimitiveType::TriangleList;
    desc.addBindingLayout(_frameLayout);    // set 0: the mesh pass's frame
    desc.addBindingLayout(_bindlessLayout); // set 1: the material textures
    desc.addBindingLayout(_viewLayout);     // set 2: the ground's own
    // Wound counter-clockwise seen from above, the engine's front.
    desc.renderState.rasterState.frontCounterClockwise = true;
    desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::Back;
    desc.renderState.depthStencilState.depthTestEnable = true;
    return desc;
}

void TerrainRenderer::BuildDepthPipeline(const nvrhi::FramebufferInfo &framebufferInfo)
{
    // Depth alone, then each pixel shaded once for the ground the depth kept
    // there: the two passes MeshPass draws solid meshes in, on its terms.
    nvrhi::GraphicsPipelineDesc desc = GroundPipelineDesc();
    desc.VS = _depthVertexShader;
    desc.renderState.depthStencilState.depthWriteEnable = true;
    desc.renderState.depthStencilState.depthFunc = kSceneDepthNearer;
    desc.renderState.blendState.targets[0].colorWriteMask = static_cast<nvrhi::ColorMask>(0);
    _depthPipeline = _device->createGraphicsPipeline(desc, framebufferInfo);
    if (_depthPipeline == nullptr)
    {
        Core::Log::Error("TerrainRenderer: the ground's depth pipeline failed to build.");
    }
}

void TerrainRenderer::BuildLitPipeline(nvrhi::GraphicsPipelineHandle &pipeline, nvrhi::IShader *pixelShader,
                                       const nvrhi::FramebufferInfo &framebufferInfo)
{
    nvrhi::GraphicsPipelineDesc desc = GroundPipelineDesc();
    desc.VS = _vertexShader;
    desc.PS = pixelShader;
    desc.renderState.depthStencilState.depthWriteEnable = false;
    desc.renderState.depthStencilState.depthFunc = kSceneDepthNearerOrSame;
    pipeline = _device->createGraphicsPipeline(desc, framebufferInfo);
    if (pipeline == nullptr)
    {
        Core::Log::Error("TerrainRenderer: the pipeline of '{}' failed to build.", pixelShader->getDesc().debugName);
    }
}

bool TerrainRenderer::CreatePatch()
{
    std::vector<uint16_t> indices;
    indices.reserve(kPatchIndexCount);
    for (uint32_t z = 0; z < kPatchQuads; ++z)
    {
        for (uint32_t x = 0; x < kPatchQuads; ++x)
        {
            const uint16_t corner = static_cast<uint16_t>(z * kPatchVertexSide + x);
            const uint16_t alongX = static_cast<uint16_t>(corner + 1u);
            const uint16_t alongZ = static_cast<uint16_t>(corner + kPatchVertexSide);
            const uint16_t across = static_cast<uint16_t>(alongZ + 1u);
            // Counter-clockwise seen from above, split from the north-west
            // corner to the south-east.
            indices.insert(indices.end(), {corner, alongZ, across, corner, across, alongX});
        }
    }

    nvrhi::BufferDesc desc;
    desc.byteSize = indices.size() * sizeof(uint16_t);
    desc.isIndexBuffer = true;
    desc.debugName = "TerrainRenderer::PatchIndices";
    desc.initialState = nvrhi::ResourceStates::IndexBuffer;
    desc.keepInitialState = true;
    _patchIndices = _device->createBuffer(desc);
    if (_patchIndices == nullptr)
    {
        return false;
    }
    nvrhi::CommandListHandle upload = _device->createCommandList();
    upload->open();
    upload->writeBuffer(_patchIndices, indices.data(), desc.byteSize);
    upload->close();
    _device->executeCommandList(upload);
    return true;
}

bool TerrainRenderer::CreatePlainCover()
{
    nvrhi::TextureDesc desc;
    desc.initialState = nvrhi::ResourceStates::ShaderResource;
    desc.keepInitialState = true;
    desc.format = nvrhi::Format::RGBA8_UINT;
    desc.debugName = "TerrainRenderer::PlainPoints";
    _plainPoints = _device->createTexture(desc);
    desc.format = nvrhi::Format::RGBA8_UNORM;
    desc.debugName = "TerrainRenderer::PlainPicture";
    _plainPicture = _device->createTexture(desc);
    desc.dimension = nvrhi::TextureDimension::Texture2DArray;
    desc.debugName = "TerrainRenderer::PlainCache";
    _plainCache = _device->createTexture(desc);
    if (_plainPoints == nullptr || _plainPicture == nullptr || _plainCache == nullptr)
    {
        return false;
    }
    const Geometry::GroundPoint nothing;
    nvrhi::CommandListHandle upload = _device->createCommandList();
    upload->open();
    upload->writeTexture(_plainPoints, 0, 0, &nothing, sizeof(nothing));
    upload->writeTexture(_plainPicture, 0, 0, &nothing, sizeof(nothing));
    upload->writeTexture(_plainCache, 0, 0, &nothing, sizeof(nothing));
    upload->close();
    _device->executeCommandList(upload);
    return true;
}

bool TerrainRenderer::Upload(nvrhi::ICommandList *commandList, GrowingBuffer &target, std::span<const std::byte> bytes,
                             size_t stride)
{
    if (bytes.empty())
    {
        return target.buffer != nullptr;
    }
    const size_t count = bytes.size() / stride;
    if (target.buffer == nullptr || count > target.capacity)
    {
        const size_t capacity = std::max({count, target.capacity * kBufferGrowth, kMinBufferElements});
        nvrhi::BufferDesc desc;
        desc.byteSize = capacity * stride;
        desc.structStride = static_cast<uint32_t>(stride);
        desc.debugName = "TerrainRenderer::Structured";
        desc.initialState = nvrhi::ResourceStates::ShaderResource;
        desc.keepInitialState = true;
        target.buffer = _device->createBuffer(desc);
        target.capacity = target.buffer != nullptr ? capacity : 0u;
        // Every set names the buffer it replaced.
        _views.clear();
        for (Ground &ground : _grounds)
        {
            ground.shadowSet = nullptr;
        }
        if (target.buffer == nullptr)
        {
            Core::Log::Warn("TerrainRenderer: a buffer for {} patches failed to allocate.", count);
            return false;
        }
    }
    commandList->writeBuffer(target.buffer, bytes.data(), bytes.size());
    return true;
}

nvrhi::TextureHandle TerrainRenderer::CreateTexture(nvrhi::ICommandList *commandList,
                                                    const Geometry::Heightmap &heightmap) const
{
    nvrhi::TextureDesc desc;
    desc.width = heightmap.size;
    desc.height = heightmap.size;
    desc.mipLevels = static_cast<uint32_t>(std::bit_width(heightmap.size));
    desc.format = nvrhi::Format::R16_UNORM;
    desc.initialState = nvrhi::ResourceStates::ShaderResource;
    desc.keepInitialState = true;
    desc.debugName = "TerrainRenderer::Heights";
    nvrhi::TextureHandle texture = _device->createTexture(desc);
    if (texture == nullptr)
    {
        Core::Log::Error("TerrainRenderer: a {0} by {0} heightmap failed to allocate.", heightmap.size);
        return nullptr;
    }
    commandList->writeTexture(texture, 0, 0, heightmap.heights.data(), heightmap.size * sizeof(uint16_t));
    std::vector<uint16_t> coarser;
    std::span<const uint16_t> finer = heightmap.heights;
    uint32_t size = heightmap.size;
    for (uint32_t mip = 1; mip < desc.mipLevels; ++mip)
    {
        std::vector<uint16_t> halved = HalveHeights(finer, size);
        coarser = std::move(halved);
        finer = coarser;
        size /= 2u;
        commandList->writeTexture(texture, 0, mip, coarser.data(), size * sizeof(uint16_t));
    }
    return texture;
}

TerrainRenderer::Ground *TerrainRenderer::FindGround(const Geometry::Heightmap *heightmap)
{
    const std::vector<Ground>::iterator found = std::ranges::find_if(
        _grounds, [heightmap](const Ground &ground) { return ground.heightmap.get() == heightmap; });
    return found != _grounds.end() ? &*found : nullptr;
}

TerrainRenderer::Cover *TerrainRenderer::FindCover(const Geometry::GroundMap *map)
{
    const std::vector<Cover>::iterator found =
        std::ranges::find_if(_covers, [map](const Cover &cover) { return cover.map.get() == map; });
    return found != _covers.end() ? &*found : nullptr;
}

void TerrainRenderer::DropUnused(const TerrainFrame &frame)
{
    std::erase_if(_grounds,
                  [&frame](const Ground &ground)
                  {
                      return std::ranges::none_of(frame.bodies, [&ground](const TerrainBody &body)
                                                  { return body.place.heightmap == ground.heightmap; });
                  });
    std::erase_if(_covers,
                  [&frame](const Cover &cover)
                  {
                      return std::ranges::none_of(frame.bodies, [&cover](const TerrainBody &body)
                                                  { return body.groundMap == cover.map; });
                  });
    std::erase_if(_views,
                  [&frame](const View &view)
                  {
                      return std::ranges::none_of(frame.bodies, [&view](const TerrainBody &body)
                                                  { return body.place.heightmap.get() == view.heightmap &&
                                                           body.groundMap.get() == view.map; });
                  });
}

void TerrainRenderer::PrepareCover(nvrhi::ICommandList *commandList, const TerrainBody &body)
{
    if (body.groundMap == nullptr)
    {
        return;
    }
    Cover *cover = FindCover(body.groundMap.get());
    if (cover == nullptr)
    {
        const uint32_t size = body.groundMap->size;
        nvrhi::TextureDesc desc;
        desc.width = size;
        desc.height = size;
        desc.format = nvrhi::Format::RGBA8_UINT;
        desc.initialState = nvrhi::ResourceStates::ShaderResource;
        desc.keepInitialState = true;
        desc.debugName = "TerrainRenderer::GroundPoints";
        cover = &_covers.emplace_back(Cover{.map = body.groundMap,
                                            .points = _device->createTexture(desc),
                                            .picture = nullptr});
        if (cover->points == nullptr)
        {
            // Kept, so it is not tried again every frame; the ground is drawn
            // without it, in its first material.
            Core::Log::Error("TerrainRenderer: a {0} by {0} ground map failed to allocate.", size);
            return;
        }
        commandList->writeTexture(cover->points, 0, 0, body.groundMap->points.data(),
                                  size * sizeof(Geometry::GroundPoint));
        cover->picture = _painter.CreatePicture(size);
    }
    if (cover->picture == nullptr || (cover->painted && cover->paintedVersion == body.materialsVersion))
    {
        return;
    }
    const double metres = body.place.spacing * static_cast<double>(body.place.heightmap->size - 1u);
    (void)_painter.Paint(commandList, cover->picture,
                         TerrainPainter::Source{.points = cover->points,
                                                .rows = _materialRows.buffer,
                                                .firstRow = body.firstMaterial,
                                                .metres = static_cast<float>(metres)});
    cover->painted = true;
    cover->paintedVersion = body.materialsVersion;
}

void TerrainRenderer::PrepareCache(nvrhi::ICommandList *commandList, const TerrainFrame &frame)
{
    const std::vector<TerrainBody>::const_iterator under = std::ranges::find_if(
        frame.bodies, [&frame](const TerrainBody &body) { return IsOver(body.place, frame.camera); });
    if (under == frame.bodies.end() || !under->plainMaterials)
    {
        return;
    }
    const size_t index = static_cast<size_t>(under - frame.bodies.begin());
    const Cover *cover = FindCover(under->groundMap.get());
    const bool mapped = cover != nullptr && cover->points != nullptr;
    const glm::dvec3 camera = frame.camera - under->place.corner;
    const nvrhi::ITexture *const before = _cache.Color();
    const bool kept = _cache.Update(
        commandList, GroundCache::Source{.points = mapped ? cover->points : _plainPoints,
                                         .rows = _materialRows.buffer,
                                         .camera = glm::dvec2(camera.x, camera.z),
                                         .version = under->materialsVersion,
                                         .textureSize = static_cast<double>(under->textureSize),
                                         .pointsPerMetre = mapped ? _constantsScratch[index].cover.z : 0.0f,
                                         .firstRow = under->firstMaterial});
    if (_cache.Color() != before)
    {
        // Every set names the textures it replaced.
        _views.clear();
    }
    _constantsScratch[index].kept = glm::vec4(kept ? 1.0f : 0.0f, under->specularAntiAliasing, 0.0f, 0.0f);
}

bool TerrainRenderer::IsKept(const TerrainBody &body, const TerrainFrame &frame, const TerrainNode &node)
{
    const Ground *ground = FindGround(body.place.heightmap.get());
    if (ground == nullptr || SteepestIn(body.place, ground->steepness, node) > kSideSlope)
    {
        return false;
    }
    const Cover *cover = FindCover(body.groundMap.get());
    if (cover != nullptr && cover->picture != nullptr)
    {
        return true;
    }
    // With no picture to take over, only what the coarsest level reaches.
    const double side = static_cast<double>(kPatchQuads << node.level) * body.place.spacing;
    const glm::dvec3 camera = frame.camera - body.place.corner;
    const glm::dvec2 low = glm::dvec2(node.corner) * body.place.spacing - glm::dvec2(camera.x, camera.z);
    const glm::dvec2 far = glm::max(glm::abs(low), glm::abs(low + side));
    return std::max(far.x, far.y) < kGroundCacheReach * GroundCacheTexel(kGroundCacheLevels - 1u);
}

void TerrainRenderer::PrepareNodes(nvrhi::ICommandList *commandList, const TerrainFrame &frame)
{
    _nodesScratch.assign(frame.nodes.begin(), frame.nodes.end());
    _blendedCounts.clear();
    const bool usable = _cache.Whole() && frame.rangeScale <= kPatchRangeScale * kMostKeptZoom;
    for (size_t index = 0; index < frame.bodies.size(); ++index)
    {
        const TerrainBody &body = frame.bodies[index];
        if (!usable || _constantsScratch[index].kept.x == 0.0f)
        {
            _blendedCounts.push_back(body.nodeCount);
            continue;
        }
        const std::span<TerrainNode> nodes = std::span(_nodesScratch).subspan(body.firstNode, body.nodeCount);
        const std::span<TerrainNode>::iterator split = std::ranges::partition(
            nodes, [&](const TerrainNode &node) { return !IsKept(body, frame, node); }).begin();
        _blendedCounts.push_back(static_cast<uint32_t>(split - nodes.begin()));
    }
    (void)Upload(commandList, _nodes, std::as_bytes(std::span(_nodesScratch)), sizeof(TerrainNode));
}

void TerrainRenderer::Prepare(nvrhi::ICommandList *commandList, const TerrainFrame &frame, glm::dvec3 shadowOrigin)
{
    DropUnused(frame);
    if (frame.bodies.empty())
    {
        _cache.Release();
        _views.clear();
    }
    if (frame.bodies.empty() || !IsValid())
    {
        return;
    }
    _shadowOrigin = shadowOrigin;
    _constantsScratch.clear();
    for (const TerrainBody &body : frame.bodies)
    {
        _constantsScratch.push_back(MakeTerrainConstants(body, frame, shadowOrigin));
        if (FindGround(body.place.heightmap.get()) == nullptr)
        {
            // Kept without a texture if it fails, which then draws nothing,
            // so it is not tried again every frame.
            _grounds.push_back(Ground{.heightmap = body.place.heightmap,
                                      .texture = CreateTexture(commandList, *body.place.heightmap),
                                      .shadowSet = nullptr,
                                      .steepness = SteepnessOf(*body.place.heightmap)});
        }
    }
    if (Upload(commandList, _materialRows, std::as_bytes(std::span(frame.materialRows)), sizeof(uint32_t)))
    {
        for (const TerrainBody &body : frame.bodies)
        {
            PrepareCover(commandList, body);
        }
        PrepareCache(commandList, frame);
    }
    PrepareNodes(commandList, frame);
    const std::array<GroundCacheLevel, kGroundCacheLevels> levels = _cache.Levels();
    (void)Upload(commandList, _cacheLevels, std::as_bytes(std::span(levels)), sizeof(GroundCacheLevel));
    (void)Upload(commandList, _constants, std::as_bytes(std::span(_constantsScratch)), sizeof(TerrainConstants));
}

nvrhi::IBindingSet *TerrainRenderer::ViewSetFor(const TerrainBody &body)
{
    using nvrhi::BindingSetItem;
    const Ground *ground = FindGround(body.place.heightmap.get());
    if (ground == nullptr || ground->texture == nullptr)
    {
        return nullptr;
    }
    const std::vector<View>::iterator found =
        std::ranges::find_if(_views, [&body](const View &view)
                             { return view.heightmap == body.place.heightmap.get() && view.map == body.groundMap.get(); });
    if (found != _views.end())
    {
        return found->set;
    }
    const Cover *cover = FindCover(body.groundMap.get());
    const bool mapped = cover != nullptr && cover->points != nullptr;
    const bool pictured = cover != nullptr && cover->picture != nullptr;
    nvrhi::BindingSetDesc set;
    set.addItem(BindingSetItem::StructuredBuffer_SRV(std::to_underlying(TerrainSlot::Terrains), _constants.buffer));
    set.addItem(BindingSetItem::Texture_SRV(std::to_underlying(TerrainSlot::Heights), ground->texture));
    set.addItem(BindingSetItem::StructuredBuffer_SRV(std::to_underlying(TerrainSlot::Nodes), _nodes.buffer));
    set.addItem(BindingSetItem::Texture_SRV(std::to_underlying(TerrainSlot::GroundPoints),
                                            mapped ? cover->points : _plainPoints));
    set.addItem(
        BindingSetItem::StructuredBuffer_SRV(std::to_underlying(TerrainSlot::MaterialRows), _materialRows.buffer));
    set.addItem(BindingSetItem::Texture_SRV(std::to_underlying(TerrainSlot::Picture),
                                            pictured ? cover->picture : _plainPicture));
    set.addItem(BindingSetItem::Texture_SRV(std::to_underlying(TerrainSlot::Noise), _noise));
    const bool kept = _cache.Color() != nullptr;
    set.addItem(BindingSetItem::Texture_SRV(std::to_underlying(TerrainSlot::CacheColor),
                                            kept ? _cache.Color() : _plainCache.Get()));
    set.addItem(BindingSetItem::Texture_SRV(std::to_underlying(TerrainSlot::CacheBumps),
                                            kept ? _cache.Bumps() : _plainCache.Get()));
    set.addItem(
        BindingSetItem::StructuredBuffer_SRV(std::to_underlying(TerrainSlot::CacheLevels), _cacheLevels.buffer));
    set.addItem(BindingSetItem::Sampler(kSamplerSlot, _sampler));
    return _views
        .emplace_back(View{.heightmap = body.place.heightmap.get(),
                           .map = body.groundMap.get(),
                           .set = _device->createBindingSet(set, _viewLayout)})
        .set;
}

void TerrainRenderer::DrawDepth(const RenderFrame &target, const TerrainFrame &frame, nvrhi::IBindingSet *frameBindings)
{
    DrawView(target, frame, frameBindings, _depthPipeline, _depthPipeline);
}

void TerrainRenderer::DrawLit(const RenderFrame &target, const TerrainFrame &frame, nvrhi::IBindingSet *frameBindings)
{
    DrawView(target, frame, frameBindings, _litPipeline, _keptPipeline);
}

void TerrainRenderer::DrawView(const RenderFrame &target, const TerrainFrame &frame, nvrhi::IBindingSet *frameBindings,
                               nvrhi::IGraphicsPipeline *blending, nvrhi::IGraphicsPipeline *kept)
{
    if (blending == nullptr || kept == nullptr || frameBindings == nullptr || _constants.buffer == nullptr ||
        _nodes.buffer == nullptr || _materialRows.buffer == nullptr || _cacheLevels.buffer == nullptr)
    {
        return;
    }
    for (size_t index = 0; index < frame.bodies.size(); ++index)
    {
        const TerrainBody &body = frame.bodies[index];
        nvrhi::IBindingSet *const viewSet = body.nodeCount > 0u ? ViewSetFor(body) : nullptr;
        if (viewSet == nullptr)
        {
            continue;
        }
        nvrhi::GraphicsState state;
        state.framebuffer = target.framebuffer;
        state.addBindingSet(frameBindings);
        state.addBindingSet(_bindlessTable);
        state.addBindingSet(viewSet);
        state.indexBuffer = PatchIndexBinding(_patchIndices);
        state.viewport.addViewportAndScissorRect(
            nvrhi::Viewport(static_cast<float>(target.width), static_cast<float>(target.height)));
        const uint32_t blended = _blendedCounts[index];
        if (blended > 0u)
        {
            state.pipeline = blending;
            target.commandList->setGraphicsState(state);
            DrawPatches(target.commandList, body.firstNode, blended);
        }
        if (blended < body.nodeCount)
        {
            state.pipeline = kept;
            target.commandList->setGraphicsState(state);
            DrawPatches(target.commandList, body.firstNode + blended, body.nodeCount - blended);
        }
    }
}

bool TerrainRenderer::EnsureShadowPipeline(const nvrhi::FramebufferInfo &info, ShadowBias bias)
{
    if (_shadowPipeline != nullptr && _shadowInfo == info && _shadowBias == bias)
    {
        return true;
    }
    nvrhi::GraphicsPipelineDesc desc;
    desc.primType = nvrhi::PrimitiveType::TriangleList;
    desc.VS = _shadowVertexShader;
    desc.addBindingLayout(_shadowLayout);
    desc.renderState = ShadowRenderState(bias.slope, bias.slopeClamp, ShadowProjection::Orthographic);
    desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::Back;
    _shadowPipeline = _device->createGraphicsPipeline(desc, info);
    if (_shadowPipeline == nullptr)
    {
        Core::Log::Error("TerrainRenderer: the shadow pipeline failed to build.");
        return false;
    }
    _shadowInfo = info;
    _shadowBias = bias;
    return true;
}

void TerrainRenderer::GatherShadowNodes(const TerrainFrame &frame, std::span<const ShadowDepthTarget> targets)
{
    _shadowScratch.clear();
    _shadowRuns.clear();
    for (const ShadowDepthTarget &target : targets)
    {
        const Frustum frustum = ShadowViewCullFrustum(target.view);
        for (uint32_t index = 0; index < frame.bodies.size(); ++index)
        {
            // At the detail an unzoomed view draws, whatever the camera's lens,
            // so a kept cascade stays right when the player raises a scope.
            const uint32_t first = static_cast<uint32_t>(_shadowScratch.size());
            SelectTerrainNodes(frame.bodies[index].place,
                               TerrainGridView{.camera = frame.camera,
                                               .frustumOrigin = _shadowOrigin,
                                               .frustum = &frustum,
                                               .drawDistance = std::numeric_limits<float>::max()},
                               index, _shadowScratch);
            _shadowRuns.push_back(PatchRun{
                    .firstNode = first, .nodeCount = static_cast<uint32_t>(_shadowScratch.size()) - first});
        }
    }
}

void TerrainRenderer::DrawShadows(nvrhi::ICommandList *commandList, const TerrainFrame &frame,
                                  std::span<const ShadowDepthTarget> targets, ShadowBias bias)
{
    using nvrhi::BindingSetItem;
    if (targets.empty() || frame.bodies.empty() || _constants.buffer == nullptr ||
        !EnsureShadowPipeline(targets.front().framebuffer->getFramebufferInfo(), bias))
    {
        return;
    }
    GatherShadowNodes(frame, targets);
    if (_shadowScratch.empty() ||
        !Upload(commandList, _shadowNodes, std::as_bytes(std::span(_shadowScratch)), sizeof(TerrainNode)))
    {
        return;
    }
    for (size_t run = 0; run < _shadowRuns.size(); ++run)
    {
        const ShadowDepthTarget &target = targets[run / frame.bodies.size()];
        Ground *ground = FindGround(frame.bodies[run % frame.bodies.size()].place.heightmap.get());
        if (_shadowRuns[run].nodeCount == 0u || ground == nullptr || ground->texture == nullptr)
        {
            continue;
        }
        if (ground->shadowSet == nullptr)
        {
            nvrhi::BindingSetDesc set;
            set.addItem(BindingSetItem::PushConstants(0, sizeof(glm::mat4)));
            set.addItem(BindingSetItem::StructuredBuffer_SRV(std::to_underlying(TerrainSlot::Terrains), _constants.buffer));
            set.addItem(BindingSetItem::Texture_SRV(std::to_underlying(TerrainSlot::Heights), ground->texture));
            set.addItem(BindingSetItem::StructuredBuffer_SRV(std::to_underlying(TerrainSlot::Nodes), _shadowNodes.buffer));
            ground->shadowSet = _device->createBindingSet(set, _shadowLayout);
            if (ground->shadowSet == nullptr)
            {
                continue;
            }
        }
        nvrhi::GraphicsState state;
        state.pipeline = _shadowPipeline;
        state.framebuffer = target.framebuffer;
        state.addBindingSet(ground->shadowSet);
        state.indexBuffer = PatchIndexBinding(_patchIndices);
        state.viewport = ShadowViewViewportState(target.view);
        commandList->setGraphicsState(state);
        commandList->setPushConstants(&target.view.viewProjection, sizeof(glm::mat4));
        DrawPatches(commandList, _shadowRuns[run].firstNode, _shadowRuns[run].nodeCount);
    }
}

} // namespace Assisi::Render
