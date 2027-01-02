/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/MeshPass.hpp>

#include "MeshPassFrameConstants.hpp"

#include <Assisi/Core/Assert.hpp>
#include <Assisi/Core/Logger.hpp>
#include <Assisi/Core/TaskGroup.hpp>
#include <Assisi/Render/AssetCache.hpp>
#include <Assisi/Render/RenderSystem.hpp>
#include <Assisi/Render/SceneDepth.hpp>
#include <Assisi/Render/ShaderModule.hpp>
#include <Assisi/Render/ShadowView.hpp>
#include <Assisi/Render/SpecularIbl.hpp>

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <utility>
#include <vector>

namespace Assisi::Render
{

namespace
{
// Per-instance data: one record per drawn submesh, uploaded to the instance
// buffer each frame and indexed in the vertex shader by gl_InstanceIndex (each
// draw sets startInstanceLocation to its record). Mirrors mesh.vert's
// `InstanceData` std430 struct — mat4 (0..63) + uint (64), padded to the 16-byte
// array stride std430 gives the struct.
// (Declared as MeshPass::InstanceData in the header so the pass can hold a
// reusable scratch vector of them across frames.)
using InstanceData = MeshPass::InstanceData;

// Where each of the pass's resources sits in its register space. Each must match
// the layout(binding = …) mesh.frag and mesh.vert declare it at; the backend
// offsets samplers and constant buffers into their own ranges, so the same
// number in two of these is two different bindings.
enum class ResourceSlot : std::uint8_t
{
    Materials = 0,
    PointLights = 1,
    SpotLights = 2,
    DirLights = 3,
    LightIndices = 4,
    LightGrids = 5,
    Instances = 6,
    ShadowCascades = 7,
    ShadowViews = 8,
    ShadowAtlas = 9,
    Environment = 10,
    BrdfTable = 11,
    ScreenOcclusion = 12,
    CloudShadow = 16,
    Wind = 17,
    FogVolumes = std::to_underlying(FogVolumeBuffers::Slot::Volumes),
    FogEdges = std::to_underlying(FogVolumeBuffers::Slot::Edges),
    FogTiles = std::to_underlying(FogVolumeBuffers::Slot::Tiles),
};

enum class SamplerSlot : std::uint8_t
{
    Material = 0,
    Shadow = 1,
    Clamp = 2,
};

enum class ConstantBufferSlot : std::uint8_t
{
    Frame = 0,
};

// The specialization constants the cutout test reads; each must match its
// constant_id in mesh/cutout.glsl.
enum class SpecializationConstant : std::uint32_t
{
    SceneSamples = 0,
};

// Starting instance-buffer capacity (records). Grows geometrically past this when
// a frame draws more items; the first level typically fits without a growth. Also
// the starting capacity for the indirect-args buffer (batches <= instances).
constexpr uint32_t kInitialInstanceCapacity = 1024u;

// The indirect command matches Vulkan's VkDrawIndexedIndirectCommand byte-for-byte
// (five tightly-packed 32-bit fields), so the batch vector uploads straight into
// the indirect-args buffer with no repack.
static_assert(sizeof(nvrhi::DrawIndexedIndirectArguments) == 20,
              "DrawIndexedIndirectArguments must match VkDrawIndexedIndirectCommand's packed layout.");

/// A one-texel depth array, bound in a shadow map's place while there is none.
nvrhi::TextureHandle CreateEmptyShadowMap(nvrhi::IDevice *device, const char *debugName)
{
    nvrhi::TextureDesc desc;
    desc.width = 1;
    desc.height = 1;
    desc.arraySize = 1;
    desc.dimension = nvrhi::TextureDimension::Texture2DArray;
    desc.format = nvrhi::Format::D32;
    desc.isShaderResource = true;
    // Never drawn into, but a depth-format image is sampled from the depth
    // read-only layout, and Vulkan admits an image to that layout only if it
    // was created usable as a depth attachment.
    desc.isRenderTarget = true;
    desc.initialState = nvrhi::ResourceStates::ShaderResource;
    desc.keepInitialState = true;
    desc.debugName = debugName;
    return device->createTexture(desc);
}

nvrhi::RasterCullMode CullModeOf(MeshPipeline pipeline)
{
    return MeshPipelineIsDoubleSided(pipeline) ? nvrhi::RasterCullMode::None : nvrhi::RasterCullMode::Back;
}

void ReportIfMissing(const nvrhi::GraphicsPipelineHandle &handle, const char *stage, MeshPipeline pipeline)
{
    if (handle == nullptr)
    {
        Core::Log::Error("MeshPass: failed to create the {} pipeline ({}, {}).", stage,
                         MeshPipelineIsMasked(pipeline) ? "masked" : "opaque",
                         MeshPipelineIsDoubleSided(pipeline) ? "double-sided" : "back-face culled");
    }
}
} // namespace

bool MeshPass::Initialize(const InitParams &params)
{
    nvrhi::IDevice *const device = params.device;
    const std::string &vertexShaderSpvPath = params.vertexShaderSpvPath;

    _device = device;
    _clusterGrid = params.clusterGrid;
    _fogVolumes = params.fogVolumes;
    _bindlessLayout = params.bindlessLayout;
    _bindlessTable = params.bindlessTable;
    _materialTable = params.materialTable;

    // None is optional: without the masked depth build a cutout material would
    // draw solid, and without the blended one a see-through material would not
    // draw — wrong images rather than missing features.
    _vertexShader = LoadSpirvShader(device, vertexShaderSpvPath, nvrhi::ShaderType::Vertex);
    _pixelShaders[kPixelShaderOpaque] = LoadSpirvShader(device, params.pixelShaderSpvPath, nvrhi::ShaderType::Pixel);
    _pixelShaders[kPixelShaderBlended] =
        LoadSpirvShader(device, params.blendedPixelShaderSpvPath, nvrhi::ShaderType::Pixel);
    _depthVertexShader = LoadSpirvShader(device, params.depthVertexShaderSpvPath, nvrhi::ShaderType::Vertex);
    _maskedDepthVertexShader =
        LoadSpirvShader(device, params.maskedDepthVertexShaderSpvPath, nvrhi::ShaderType::Vertex);
    _maskedDepthPixelShader = LoadSpirvShader(device, params.maskedDepthPixelShaderSpvPath, nvrhi::ShaderType::Pixel);
    _invariantVertexShader = LoadSpirvShader(device, params.invariantVertexShaderSpvPath, nvrhi::ShaderType::Vertex);
    _impostorDepthVertexShader =
        LoadSpirvShader(device, params.impostorDepthVertexShaderSpvPath, nvrhi::ShaderType::Vertex);
    _impostorDepthPixelShader =
        LoadSpirvShader(device, params.impostorDepthPixelShaderSpvPath, nvrhi::ShaderType::Pixel);
    _impostorVertexShader = LoadSpirvShader(device, params.impostorVertexShaderSpvPath, nvrhi::ShaderType::Vertex);
    _impostorPixelShader = LoadSpirvShader(device, params.impostorPixelShaderSpvPath, nvrhi::ShaderType::Pixel);
    if (!_vertexShader || !_pixelShaders[kPixelShaderOpaque] || !_pixelShaders[kPixelShaderBlended] ||
        !_depthVertexShader || !_maskedDepthVertexShader || !_maskedDepthPixelShader || !_invariantVertexShader ||
        !_impostorDepthVertexShader || !_impostorDepthPixelShader || !_impostorVertexShader || !_impostorPixelShader)
    {
        return false;
    }

    using Assisi::Geometry::Vertex;
    const nvrhi::VertexAttributeDesc attributes[] = {
        nvrhi::VertexAttributeDesc()
        .setName("POSITION")
        .setFormat(nvrhi::Format::RGB32_FLOAT)
        .setOffset(offsetof(Vertex, Position))
        .setElementStride(sizeof(Vertex)),
        nvrhi::VertexAttributeDesc()
        .setName("NORMAL")
        .setFormat(nvrhi::Format::RGB32_FLOAT)
        .setOffset(offsetof(Vertex, Normal))
        .setElementStride(sizeof(Vertex)),
        nvrhi::VertexAttributeDesc()
        .setName("TEXCOORD")
        .setFormat(nvrhi::Format::RG32_FLOAT)
        .setOffset(offsetof(Vertex, TextureCoordinates))
        .setElementStride(sizeof(Vertex)),
        nvrhi::VertexAttributeDesc()
        .setName("TANGENT")
        .setFormat(nvrhi::Format::RGBA32_FLOAT)
        .setOffset(offsetof(Vertex, Tangent))
        .setElementStride(sizeof(Vertex)),
    };
    _inputLayout = device->createInputLayout(attributes, static_cast<uint32_t>(std::size(attributes)), _vertexShader);

    // Set 0 — the one binding set every draw shares (stage D). Texture_SRV/Sampler
    // are separate descriptors in NVRHI's Vulkan backend (HLSL t/s split, not
    // GLSL's combined sampler2D); StructuredBuffer_SRV shares the t-register space
    // with Texture_SRV. The slots are ResourceSlot, SamplerSlot and
    // ConstantBufferSlot. No push constants: per-object data (world matrix +
    // material id) is read from the instance buffer by gl_InstanceIndex, and the
    // material's textures from the bindless table (register space 1).
    nvrhi::BindingLayoutDesc bindingLayoutDesc;
    bindingLayoutDesc.visibility = nvrhi::ShaderType::Vertex | nvrhi::ShaderType::Pixel;
    using nvrhi::BindingLayoutItem;
    bindingLayoutDesc.addItem(BindingLayoutItem::ConstantBuffer(std::to_underlying(ConstantBufferSlot::Frame)));
    bindingLayoutDesc.addItem(BindingLayoutItem::Sampler(std::to_underlying(SamplerSlot::Material)));
    bindingLayoutDesc.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::Materials)));
    bindingLayoutDesc.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::PointLights)));
    bindingLayoutDesc.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::SpotLights)));
    bindingLayoutDesc.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::DirLights)));
    bindingLayoutDesc.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::LightIndices)));
    bindingLayoutDesc.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::LightGrids)));
    bindingLayoutDesc.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::Instances)));
    bindingLayoutDesc.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(ResourceSlot::ShadowCascades)));
    bindingLayoutDesc.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::ShadowViews)));
    bindingLayoutDesc.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(ResourceSlot::ShadowAtlas)));
    // One sampler for both maps: the cascades and the atlas are filtered
    // identically, and only the rectangle they are read from differs.
    bindingLayoutDesc.addItem(BindingLayoutItem::Sampler(std::to_underlying(SamplerSlot::Shadow)));
    bindingLayoutDesc.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(ResourceSlot::Environment)));
    bindingLayoutDesc.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(ResourceSlot::BrdfTable)));
    bindingLayoutDesc.addItem(BindingLayoutItem::Sampler(std::to_underlying(SamplerSlot::Clamp)));
    bindingLayoutDesc.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(ResourceSlot::ScreenOcclusion)));
    bindingLayoutDesc.addItem(BindingLayoutItem::Texture_SRV(std::to_underlying(ResourceSlot::CloudShadow)));
    bindingLayoutDesc.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::Wind)));
    bindingLayoutDesc.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::FogVolumes)));
    bindingLayoutDesc.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::FogEdges)));
    bindingLayoutDesc.addItem(BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::FogTiles)));
    _bindingLayout = device->createBindingLayout(bindingLayoutDesc);

    nvrhi::SamplerDesc samplerDesc;
    samplerDesc.setAllFilters(true); // trilinear: linear min/mag + linear mip blending
    samplerDesc.setAllAddressModes(nvrhi::SamplerAddressMode::Repeat);
    // Anisotropic filtering keeps textures sharp at grazing angles, where plain
    // trilinear picks an over-coarse mip and washes the surface out. The context
    // reports 1.0 (isotropic) when the device didn't enable the feature, so this
    // is a no-op there rather than an invalid request.
    if (const Vulkan::VulkanContext *context = RenderSystem::GetVulkanContext())
    {
        samplerDesc.maxAnisotropy = context->GetMaxAnisotropy();
    }
    _sampler = device->createSampler(samplerDesc);

    // The shadow maps are gathered, not compared by the hardware: a tap reads
    // its four texels raw and the shader compares each against the receiver's
    // plane at that texel, which a comparison sampler would hold to one depth.
    // The border is depth 1, the far plane, because a lookup outside a cascade
    // must not wrap to the far side of the map: the shader rejects those before
    // they get here, and the border is what keeps a rounding error at the edge
    // from shadowing anything.
    nvrhi::SamplerDesc shadowSamplerDesc;
    shadowSamplerDesc.setAllFilters(false);
    shadowSamplerDesc.setAllAddressModes(nvrhi::SamplerAddressMode::ClampToBorder);
    shadowSamplerDesc.setBorderColor(nvrhi::Color(1.f));
    _shadowSampler = device->createSampler(shadowSamplerDesc);
    if (_shadowSampler == nullptr)
    {
        Core::Log::Error("MeshPass: failed to create the shadow sampler.");
        return false;
    }

    // Trilinear, because the environment's mips are its roughness and reading
    // between two of them is how a roughness between two is answered. Clamped
    // for the BRDF table, whose edges are n.v = 0 and roughness 1 and must not
    // wrap to the opposite ones; a cube ignores the address mode.
    nvrhi::SamplerDesc clampSamplerDesc;
    clampSamplerDesc.setAllFilters(true);
    clampSamplerDesc.setAllAddressModes(nvrhi::SamplerAddressMode::Clamp);
    _clampSampler = device->createSampler(clampSamplerDesc);
    if (_clampSampler == nullptr)
    {
        Core::Log::Error("MeshPass: failed to create the clamped sampler.");
        return false;
    }

    if (!CreateBrdfTable())
    {
        return false;
    }

    // Bound in the environment's place while no provider has one, which is
    // every frame of a scene with no sky. Never sampled — the shader branches
    // on the frame constant first — and never written; it exists because a
    // binding set may not have a hole in it.
    nvrhi::TextureDesc noCubeDesc;
    noCubeDesc.width = 1;
    noCubeDesc.height = 1;
    noCubeDesc.arraySize = kCubeFaceCount;
    noCubeDesc.dimension = nvrhi::TextureDimension::TextureCube;
    noCubeDesc.format = nvrhi::Format::RGBA16_FLOAT;
    noCubeDesc.initialState = nvrhi::ResourceStates::ShaderResource;
    noCubeDesc.keepInitialState = true;
    noCubeDesc.debugName = "MeshPass::NoEnvironment";
    _noEnvironmentCube = device->createTexture(noCubeDesc);
    if (_noEnvironmentCube == nullptr)
    {
        Core::Log::Error("MeshPass: failed to create the empty environment cube.");
        return false;
    }

    // Bound in screen-space occlusion's place on every frame it does not run,
    // for the same reason and on the same terms: never sampled, never written.
    nvrhi::TextureDesc noOcclusionDesc;
    noOcclusionDesc.width = 1;
    noOcclusionDesc.height = 1;
    noOcclusionDesc.format = nvrhi::Format::R8_UNORM;
    noOcclusionDesc.initialState = nvrhi::ResourceStates::ShaderResource;
    noOcclusionDesc.keepInitialState = true;
    noOcclusionDesc.debugName = "MeshPass::NoAmbientOcclusion";
    _noAmbientOcclusion = device->createTexture(noOcclusionDesc);
    if (_noAmbientOcclusion == nullptr)
    {
        Core::Log::Error("MeshPass: failed to create the empty occlusion texture.");
        return false;
    }

    nvrhi::BufferDesc frameConstantsDesc;
    frameConstantsDesc.byteSize = sizeof(MeshPassFrameConstants);
    frameConstantsDesc.isConstantBuffer = true;
    frameConstantsDesc.debugName = "MeshPass::FrameConstants";
    frameConstantsDesc.initialState = nvrhi::ResourceStates::ConstantBuffer;
    frameConstantsDesc.keepInitialState = true;
    _frameConstantsBuffer = device->createBuffer(frameConstantsDesc);
    if (_frameConstantsBuffer == nullptr)
    {
        Core::Log::Error("MeshPass: failed to create the frame-constants buffer.");
        return false;
    }

    _noShadowCascades = CreateEmptyShadowMap(device, "MeshPass::NoShadowCascades");
    _noShadowAtlas = CreateEmptyShadowMap(device, "MeshPass::NoShadowAtlas");
    if (_noShadowCascades == nullptr || _noShadowAtlas == nullptr)
    {
        Core::Log::Error("MeshPass: failed to create the empty shadow maps.");
        return false;
    }

    // One row, never read. It is bound in the view table's place while there is
    // no table, which for a scene that shadows nothing is every frame: a binding
    // set may not have a hole in it, and a scene with no shadows must still draw.
    _noShadowViews.Create(device, sizeof(ShadowViewGpu), 1u, /*allowUnorderedAccess=*/ false,
                          "MeshPass::NoShadowViews");
    if (_noShadowViews.NativeBuffer() == nullptr)
    {
        Core::Log::Error("MeshPass: failed to create the empty shadow view table.");
        return false;
    }

    return true;
}

void MeshPass::RebuildPipelines(const nvrhi::FramebufferInfo &framebufferInfo, Core::TaskGroup &tasks)
{
    // Split by pixel shader, not by pipeline. Built one after another, pipelines
    // that share a shader reuse what the driver compiled for an earlier one where
    // it can; built at the same moment, each would compile it.
    tasks.Add("mesh-depth", [this, framebufferInfo] { BuildDepthPipelines(framebufferInfo); });
    tasks.Add("mesh-lit", [this, framebufferInfo] { BuildLitPipelines(framebufferInfo); });
    tasks.Add("mesh-impostor", [this, framebufferInfo] { BuildImpostorLitPipeline(framebufferInfo); });
    tasks.Add("mesh-blended", [this, framebufferInfo] { BuildBlendedPipelines(framebufferInfo); });
}

nvrhi::GraphicsPipelineDesc MeshPass::SurfacePipelineDesc() const
{
    nvrhi::GraphicsPipelineDesc desc;
    desc.primType = nvrhi::PrimitiveType::TriangleList;
    desc.inputLayout = _inputLayout;
    desc.addBindingLayout(_bindingLayout);  // set 0: CBs, sampler, light buffers
    desc.addBindingLayout(_bindlessLayout);  // set 1: bindless material textures
    // Meshes are authored CCW-front (standard convention). NVRHI's Vulkan backend
    // flips the viewport (VKViewportWithDXCoords) to undo Vulkan's native Y-down
    // clip space, which also flips the winding order the rasterizer perceives —
    // without this, back-face culling culls the actual front faces instead.
    desc.renderState.rasterState.frontCounterClockwise = true;
    desc.renderState.depthStencilState.depthTestEnable = true;
    return desc;
}

void MeshPass::BuildDepthPipelines(const nvrhi::FramebufferInfo &framebufferInfo)
{
    nvrhi::GraphicsPipelineDesc desc = SurfacePipelineDesc();
    // Depth and nothing else. The scene framebuffer has a colour target, and a
    // pipeline with no fragment stage leaves what it would write there
    // undefined, so the mask is what keeps the clear intact for the sky.
    desc.renderState.depthStencilState.depthWriteEnable = true;
    desc.renderState.depthStencilState.depthFunc = kSceneDepthNearer;
    desc.renderState.blendState.targets[0].colorWriteMask = static_cast<nvrhi::ColorMask>(0);

    const nvrhi::ShaderHandle maskedPixelShader =
        SpecializeForSamples(_maskedDepthPixelShader, framebufferInfo.sampleCount);
    StagePipelines &pipelines = _pipelines[std::to_underlying(MeshPassStage::DepthPrepass)];
    for (uint32_t i = 0; i < kMeshPipelineCount; ++i)
    {
        const MeshPipeline pipeline = static_cast<MeshPipeline>(i);
        const bool masked = MeshPipelineIsMasked(pipeline);
        // An opaque surface gets no fragment stage at all, which is what keeps
        // early depth rejection whole. Multisampled, a cutout writes its depth
        // only to the samples its coverage keeps.
        desc.renderState.rasterState.cullMode = CullModeOf(pipeline);
        desc.VS = masked ? _maskedDepthVertexShader : _depthVertexShader;
        desc.PS = masked ? maskedPixelShader : nullptr;
        desc.renderState.blendState.alphaToCoverageEnable = masked && framebufferInfo.sampleCount > 1;
        pipelines[i] = _device->createGraphicsPipeline(desc, framebufferInfo);
        ReportIfMissing(pipelines[i], "depth", pipeline);
    }

    // The impostors' cards, drawn as a cutout with one side is but through
    // shaders of their own.
    desc.renderState.rasterState.cullMode = CullModeOf(MeshPipeline::Mask);
    desc.VS = _impostorDepthVertexShader;
    desc.PS = SpecializeForSamples(_impostorDepthPixelShader, framebufferInfo.sampleCount);
    desc.renderState.blendState.alphaToCoverageEnable = framebufferInfo.sampleCount > 1;
    nvrhi::GraphicsPipelineHandle &impostor = _impostorPipelines[std::to_underlying(MeshPassStage::DepthPrepass)];
    impostor = _device->createGraphicsPipeline(desc, framebufferInfo);
    ReportIfMissing(impostor, "impostor depth", MeshPipeline::Mask);
}

nvrhi::GraphicsPipelineDesc MeshPass::LitPipelineDesc(MeshPipeline pipeline) const
{
    // Built from the same desc as the prepass's: a surface that rasterized
    // differently there would hold depth this pass cannot match.
    //
    // Shades each pixel once, for the surface the prepass kept there: equal
    // passes it and everything behind fails. The depth is already written, and
    // writing it again would only cost bandwidth.
    nvrhi::GraphicsPipelineDesc desc = SurfacePipelineDesc();
    desc.renderState.rasterState.cullMode = CullModeOf(pipeline);
    desc.renderState.depthStencilState.depthWriteEnable = false;
    desc.renderState.depthStencilState.depthFunc = AfterPrepassDepthTest(pipeline);
    return desc;
}

void MeshPass::BuildLitPipelines(const nvrhi::FramebufferInfo &framebufferInfo)
{
    StagePipelines &pipelines = _pipelines[std::to_underlying(MeshPassStage::Lit)];
    for (uint32_t i = 0; i < kMeshPipelineCount; ++i)
    {
        const MeshPipeline pipeline = static_cast<MeshPipeline>(i);
        nvrhi::GraphicsPipelineDesc desc = LitPipelineDesc(pipeline);
        // A cutout needs no alpha test here, so it gets the shader that keeps
        // early depth rejection; multisampled, the per-sample depth test already
        // confines it to the samples the prepass covered.
        desc.VS = _invariantVertexShader;
        desc.PS = _pixelShaders[kPixelShaderOpaque];
        pipelines[i] = _device->createGraphicsPipeline(desc, framebufferInfo);
        ReportIfMissing(pipelines[i], "lit", pipeline);
    }
}

void MeshPass::BuildImpostorLitPipeline(const nvrhi::FramebufferInfo &framebufferInfo)
{
    nvrhi::GraphicsPipelineDesc desc = LitPipelineDesc(MeshPipeline::Mask);
    desc.VS = _impostorVertexShader;
    desc.PS = _impostorPixelShader;
    nvrhi::GraphicsPipelineHandle &pipeline = _impostorPipelines[std::to_underlying(MeshPassStage::Lit)];
    pipeline = _device->createGraphicsPipeline(desc, framebufferInfo);
    ReportIfMissing(pipeline, "impostor lit", MeshPipeline::Mask);
}

void MeshPass::BuildBlendedPipelines(const nvrhi::FramebufferInfo &framebufferInfo)
{
    // See-through surfaces are tested against the solid depth but write none:
    // each blends over everything behind it, which may be another of them.
    // Premultiplied, because the shader adds reflections alpha does not fade.
    nvrhi::GraphicsPipelineDesc desc = SurfacePipelineDesc();
    desc.VS = _vertexShader;
    desc.PS = _pixelShaders[kPixelShaderBlended];
    desc.renderState.depthStencilState.depthWriteEnable = false;
    desc.renderState.depthStencilState.depthFunc = kSceneDepthNearerOrSame;
    nvrhi::BlendState::RenderTarget &blend = desc.renderState.blendState.targets[0];
    blend.blendEnable = true;
    blend.srcBlend = nvrhi::BlendFactor::One;
    blend.destBlend = nvrhi::BlendFactor::InvSrcAlpha;
    blend.srcBlendAlpha = nvrhi::BlendFactor::One;
    blend.destBlendAlpha = nvrhi::BlendFactor::InvSrcAlpha;
    for (uint32_t i = 0; i < std::to_underlying(BlendedFaces::Count_); ++i)
    {
        const BlendedFaces faces = static_cast<BlendedFaces>(i);
        desc.renderState.rasterState.cullMode =
            faces == BlendedFaces::Back ? nvrhi::RasterCullMode::Front : nvrhi::RasterCullMode::Back;
        _blendedPipelines[i] = _device->createGraphicsPipeline(desc, framebufferInfo);
        if (_blendedPipelines[i] == nullptr)
        {
            Core::Log::Error("MeshPass: failed to create the blended pipeline ({} faces).",
                             faces == BlendedFaces::Back ? "back" : "front");
        }
    }
}

nvrhi::ShaderHandle MeshPass::SpecializeForSamples(nvrhi::IShader *shader, uint32_t samples) const
{
    const nvrhi::ShaderSpecialization constant =
        nvrhi::ShaderSpecialization::UInt32(std::to_underlying(SpecializationConstant::SceneSamples), samples);
    return _device->createShaderSpecialization(shader, &constant, 1);
}

const nvrhi::GraphicsPipelineHandle *MeshPass::PipelinesFor(MeshPassStage stage) const
{
    return _pipelines[std::to_underlying(stage)];
}

void MeshPass::SetShadowMap(nvrhi::ITexture *cascades)
{
    _shadowMap = cascades;
}

void MeshPass::SetShadowAtlas(nvrhi::ITexture *atlas)
{
    _shadowAtlas = atlas;
}

void MeshPass::SetShadowViewTable(nvrhi::IBuffer *views)
{
    _shadowViewTable = views;
}

void MeshPass::SetEnvironment(nvrhi::ITexture *specularCube)
{
    _environmentCube = specularCube;
}

void MeshPass::SetAmbientOcclusion(nvrhi::ITexture *occlusion)
{
    _ambientOcclusion = occlusion;
}

void MeshPass::SetCloudShadow(nvrhi::ITexture *shadow)
{
    _cloudShadow = shadow;
}

void MeshPass::SetWindData(nvrhi::IBuffer *wind)
{
    _windData = wind;
}

bool MeshPass::CreateBrdfTable()
{
    nvrhi::TextureDesc tableDesc;
    tableDesc.width = kBrdfLutSize;
    tableDesc.height = kBrdfLutSize;
    // Half floats: every channel is a fraction in [0, 1], which half precision
    // holds to a part in two thousand, and a half-float format is one every
    // Vulkan device can filter — a 32-bit float one is not.
    tableDesc.format = nvrhi::Format::RGBA16_FLOAT;
    tableDesc.initialState = nvrhi::ResourceStates::ShaderResource;
    tableDesc.keepInitialState = true;
    tableDesc.debugName = "MeshPass::BrdfTable";
    _brdfTable = _device->createTexture(tableDesc);
    if (_brdfTable == nullptr)
    {
        Core::Log::Error("MeshPass: failed to create the BRDF table.");
        return false;
    }

    // Built here rather than on demand because every lit surface reads it: the
    // per-light lobe's energy compensation comes from its third channel.
    const std::vector<BrdfTableTexel> table = BuildBrdfLut(kBrdfLutSize, kBrdfLutSampleCount);
    std::vector<uint64_t> packed;
    packed.reserve(table.size());
    for (const BrdfTableTexel &texel : table)
    {
        packed.push_back(glm::packHalf4x16(glm::vec4(texel.environment, texel.directAlbedo, 0.f)));
    }

    nvrhi::CommandListHandle upload = _device->createCommandList();
    upload->open();
    upload->writeTexture(_brdfTable, 0, 0, packed.data(), kBrdfLutSize * sizeof(uint64_t));
    upload->close();
    _device->executeCommandList(upload);
    return true;
}

nvrhi::IBindingSet *MeshPass::GetOrCreateGlobalBindingSet(CachedBindingSet &cache,
                                                          nvrhi::IBuffer *instanceBuffer) const
{
    if (cache.set != nullptr && cache.instanceBuffer == instanceBuffer && cache.shadowMap == _shadowMap &&
        cache.shadowAtlas == _shadowAtlas && cache.shadowViewTable == _shadowViewTable &&
        cache.environmentCube == _environmentCube && cache.ambientOcclusion == _ambientOcclusion &&
        cache.cloudShadow == _cloudShadow && cache.windData == _windData)
    {
        return cache.set;
    }

    // Every referenced handle but the instance buffer and the cascade array is
    // stable for the pass's lifetime (frame CB / samplers owned here; the light
    // buffers, though rebuilt on a viewport change, keep their handles; the
    // material table is fixed capacity). So this rebuilds only on an
    // instance-buffer growth, a cascade reallocation, or an explicit
    // InvalidateBindingSets() — not per frame.
    nvrhi::BindingSetDesc bindingSetDesc;
    using nvrhi::BindingSetItem;
    nvrhi::IBuffer *const shadowViews =
        _shadowViewTable != nullptr ? _shadowViewTable : _noShadowViews.NativeBuffer();
    nvrhi::ITexture *const environment = _environmentCube != nullptr ? _environmentCube : _noEnvironmentCube.Get();
    nvrhi::ITexture *const occlusion =
        _ambientOcclusion != nullptr ? _ambientOcclusion : _noAmbientOcclusion.Get();
    // The empty occlusion texture stands in for the clouds' shadow too: on a
    // frame with no clouds the shader reads neither.
    nvrhi::ITexture *const cloudShadow = _cloudShadow != nullptr ? _cloudShadow : _noAmbientOcclusion.Get();
    // And the empty view table for the wind: no instance moves without any.
    nvrhi::IBuffer *const wind = _windData != nullptr ? _windData : _noShadowViews.NativeBuffer();
    nvrhi::ITexture *const cascades = _shadowMap != nullptr ? _shadowMap : _noShadowCascades.Get();
    nvrhi::ITexture *const atlas = _shadowAtlas != nullptr ? _shadowAtlas : _noShadowAtlas.Get();
    bindingSetDesc.addItem(
        BindingSetItem::ConstantBuffer(std::to_underlying(ConstantBufferSlot::Frame), _frameConstantsBuffer));
    bindingSetDesc.addItem(BindingSetItem::Sampler(std::to_underlying(SamplerSlot::Material), _sampler));
    bindingSetDesc.addItem(
        BindingSetItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::Materials), _materialTable));
    bindingSetDesc.addItem(BindingSetItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::PointLights),
                                                                _clusterGrid->PointLightBuffer().NativeBuffer()));
    bindingSetDesc.addItem(BindingSetItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::SpotLights),
                                                                _clusterGrid->SpotLightBuffer().NativeBuffer()));
    bindingSetDesc.addItem(BindingSetItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::DirLights),
                                                                _clusterGrid->DirLightBuffer().NativeBuffer()));
    bindingSetDesc.addItem(BindingSetItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::LightIndices),
                                                                _clusterGrid->LightIndexBuffer().NativeBuffer()));
    bindingSetDesc.addItem(BindingSetItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::LightGrids),
                                                                _clusterGrid->LightGridBuffer().NativeBuffer()));
    bindingSetDesc.addItem(
        BindingSetItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::Instances), instanceBuffer));
    bindingSetDesc.addItem(BindingSetItem::Texture_SRV(std::to_underlying(ResourceSlot::ShadowCascades), cascades));
    bindingSetDesc.addItem(
        BindingSetItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::ShadowViews), shadowViews));
    bindingSetDesc.addItem(BindingSetItem::Texture_SRV(std::to_underlying(ResourceSlot::ShadowAtlas), atlas));
    bindingSetDesc.addItem(BindingSetItem::Sampler(std::to_underlying(SamplerSlot::Shadow), _shadowSampler));
    bindingSetDesc.addItem(BindingSetItem::Texture_SRV(std::to_underlying(ResourceSlot::Environment), environment));
    bindingSetDesc.addItem(BindingSetItem::Texture_SRV(std::to_underlying(ResourceSlot::BrdfTable), _brdfTable));
    bindingSetDesc.addItem(BindingSetItem::Sampler(std::to_underlying(SamplerSlot::Clamp), _clampSampler));
    bindingSetDesc.addItem(BindingSetItem::Texture_SRV(std::to_underlying(ResourceSlot::ScreenOcclusion), occlusion));
    bindingSetDesc.addItem(BindingSetItem::Texture_SRV(std::to_underlying(ResourceSlot::CloudShadow), cloudShadow));
    bindingSetDesc.addItem(BindingSetItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::Wind), wind));
    bindingSetDesc.addItem(BindingSetItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::FogVolumes),
                                                                _fogVolumes->Volumes().NativeBuffer()));
    bindingSetDesc.addItem(BindingSetItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::FogEdges),
                                                                _fogVolumes->Edges().NativeBuffer()));
    bindingSetDesc.addItem(BindingSetItem::StructuredBuffer_SRV(std::to_underlying(ResourceSlot::FogTiles),
                                                                _fogVolumes->Tiles().NativeBuffer()));
    cache = CachedBindingSet{.set = _device->createBindingSet(bindingSetDesc, _bindingLayout),
                             .instanceBuffer = instanceBuffer,
                             .shadowMap = _shadowMap,
                             .shadowAtlas = _shadowAtlas,
                             .shadowViewTable = _shadowViewTable,
                             .environmentCube = _environmentCube,
                             .ambientOcclusion = _ambientOcclusion,
                             .cloudShadow = _cloudShadow,
                             .windData = _windData};
    return cache.set;
}

void MeshPass::EnsureIndirectCapacity(nvrhi::BufferHandle &buffer, uint32_t &capacity, uint32_t commandCount,
                                      const char *debugName) const
{
    if (buffer != nullptr && commandCount <= capacity)
    {
        return;
    }
    const uint32_t grown = std::max(capacity * 2u, kInitialInstanceCapacity);
    const uint32_t newCapacity = std::max(grown, commandCount);

    nvrhi::BufferDesc desc;
    desc.byteSize = static_cast<uint64_t>(sizeof(nvrhi::DrawIndexedIndirectArguments)) * newCapacity;
    desc.isDrawIndirectArgs = true;
    desc.initialState = nvrhi::ResourceStates::IndirectArgument;
    desc.keepInitialState = true;
    desc.debugName = debugName;
    buffer = _device->createBuffer(desc);
    capacity = newCapacity;
}

void MeshPass::EnsureInstanceCapacity(Buffer &buffer, uint32_t count, const char *debugName) const
{
    if (buffer.IsValid() && count <= buffer.CapacityElements())
    {
        return;
    }
    const uint32_t grown = std::max(buffer.CapacityElements() * 2u, kInitialInstanceCapacity);
    buffer.Create(_device, sizeof(InstanceData), std::max(grown, count), /*allowUnorderedAccess=*/ false, debugName);
}

MeshPass::SubmitStats MeshPass::Submit(const RenderFrame &frame, std::span<const DrawItem> items,
                                       MeshPassStage stage) const
{
    nvrhi::ICommandList *const commandList = frame.commandList;
    SubmitStats stats;

    // Build the frame's per-instance records and indirect commands in one pass over
    // the (already sorted) items. Each valid item appends one instance record — the
    // vertex shader reads it via gl_InstanceIndex — and either extends the current
    // batch or opens a new one. A batch is a maximal run of consecutive items with
    // the same geometry (mesh + submesh) *and* the same pipeline; its records are
    // contiguous (instanceIndex increments per item), so one instanced draw covers
    // them. Material differs per instance (read from the record), so it never splits
    // a batch — but the pipeline is one draw's worth of state, so it must.
    //
    // Reused members, not locals: clear() keeps the capacity, so a steady-state
    // scene allocates nothing here.
    std::vector<InstanceData> &instances   = _scratchInstances;
    std::vector<nvrhi::DrawIndexedIndirectArguments> &commands    = _scratchCommands;
    // Parallel to `commands`: the mesh each batch draws, for the arena vertex/index
    // buffers at record time (they bind via GraphicsState, not the indirect args),
    // and the pipeline it draws through.
    std::vector<const MeshBuffer *> &batchMeshes = _scratchBatchMeshes;
    std::vector<MeshPipeline> &batchPipelines = _scratchBatchPipelines;
    instances.clear();
    commands.clear();
    batchMeshes.clear();
    batchPipelines.clear();
    instances.reserve(items.size());

    const MeshBuffer *prevMesh    = nullptr;
    uint32_t prevSubmesh = UINT32_MAX;
    MeshPipeline prevPipeline = MeshPipeline::Opaque;
    uint32_t instanceIndex = 0;
    for (const DrawItem &item : items)
    {
        if (item.material == nullptr || item.mesh == nullptr)
        {
            continue; // producer should have filtered these; belt and suspenders
        }
        // The shader indexes `materials[]` (an unbounded SSBO runtime array) with
        // this id, so the GPU cannot bounds-check it — an id past the table reads
        // whatever memory follows. AssetCache::MintMaterialId saturates to keep
        // that from happening; catch a violation here, in debug, before it ships
        // to the GPU where it would be silent.
        ASSISI_ASSERT(item.material->Id() < AssetCache::kMaxMaterials,
                      "material id indexes past the material table - the shader read would be out of bounds");
        instances.push_back(InstanceData{item.model, item.material->Id(), item.fade, item.sway});

        const MeshPipeline pipeline = SortKeyPipeline(item.sortKey);
        // The key's pipeline field is 8 bits wide but names only kMeshPipelineCount
        // of them, so a key built by hand rather than by MakeOpaqueSortKey could
        // index past the pipeline array. Catch that here rather than at the bind.
        ASSISI_ASSERT(static_cast<uint32_t>(pipeline) < kMeshPipelineCount,
                      "draw item's sort key names a pipeline the pass does not have");
        if (!commands.empty() && item.mesh == prevMesh && item.submeshIndex == prevSubmesh &&
            pipeline == prevPipeline)
        {
            ++commands.back().instanceCount; // same geometry and pipeline as the run — coalesce
        }
        else
        {
            // Arena addressing: index values stay mesh-local, so baseVertexLocation
            // shifts them into this mesh's vertex range and startIndexLocation picks
            // its slice of the shared index buffer. startInstanceLocation makes the
            // batch's first gl_InstanceIndex select its first record.
            const Geometry::SubMesh &subMesh = item.mesh->SubMeshes()[item.submeshIndex];
            nvrhi::DrawIndexedIndirectArguments cmd;
            cmd.indexCount            = subMesh.IndexCount;
            cmd.instanceCount         = 1;
            cmd.startIndexLocation    = item.mesh->IndexBase() + subMesh.IndexOffset;
            cmd.baseVertexLocation    = static_cast<int32_t>(item.mesh->VertexBase());
            cmd.startInstanceLocation = instanceIndex;
            commands.push_back(cmd);
            batchMeshes.push_back(item.mesh);
            batchPipelines.push_back(pipeline);
            prevMesh     = item.mesh;
            prevSubmesh  = item.submeshIndex;
            prevPipeline = pipeline;
        }
        ++instanceIndex;
    }
    if (commands.empty())
    {
        return stats; // nothing to draw — leave the instance/indirect buffers untouched
    }
    stats.instances = static_cast<uint32_t>(instances.size());
    stats.batches   = static_cast<uint32_t>(commands.size());

    // Grow the instance buffer to hold this frame's records if needed. A growth
    // swaps the buffer handle, so the cached global set (which references it) must
    // be rebuilt — GetOrCreateGlobalBindingSet notices the handle changed.
    EnsureInstanceCapacity(_instanceBuffer, static_cast<uint32_t>(instances.size()), "MeshPass::Instances");
    EnsureIndirectCapacity(_indirectBuffer, _indirectCapacity, static_cast<uint32_t>(commands.size()),
                           "MeshPass::IndirectArgs");

    // Upload both buffers before recording draws: the copies land in this command
    // list ahead of the draws that read them, so the ordering is correct in-frame.
    _instanceBuffer.Upload(commandList, instances.data(), static_cast<uint32_t>(instances.size()));
    commandList->writeBuffer(_indirectBuffer, commands.data(),
                             commands.size() * sizeof(nvrhi::DrawIndexedIndirectArguments));

    _lastSubmission = Submission::Cpu;
    stats.drawCalls = RecordCpuDraws(frame, stage).drawCalls;
    return stats;
}

MeshPass::SubmitStats MeshPass::RecordCpuDraws(const RenderFrame &frame, MeshPassStage stage) const
{
    nvrhi::ICommandList *const commandList = frame.commandList;
    SubmitStats stats;
    const std::vector<nvrhi::DrawIndexedIndirectArguments> &commands = _scratchCommands;
    const std::vector<const MeshBuffer *> &batchMeshes = _scratchBatchMeshes;
    const std::vector<MeshPipeline> &batchPipelines = _scratchBatchPipelines;
    const nvrhi::GraphicsPipelineHandle *const pipelines = PipelinesFor(stage);

    nvrhi::IBindingSet *const globalBindingSet =
        GetOrCreateGlobalBindingSet(_globalBindingSet, _instanceBuffer.NativeBuffer());

    // Multi-draw each maximal run of batches that share the same arena vertex/index
    // buffers *and* pipeline with one drawIndexedIndirect. Stage C keeps every mesh
    // in one arena, so an all-opaque frame is a single call spanning all batches;
    // the grouping stays correct if a second arena (divergent vertex format) is ever
    // added, and a frame with cutouts costs one extra call for the masked run.
    const uint32_t commandCount = static_cast<uint32_t>(commands.size());
    uint32_t runStart     = 0;
    while (runStart < commandCount)
    {
        nvrhi::IBuffer *const vertexBuffer = batchMeshes[runStart]->VertexBuffer();
        nvrhi::IBuffer *const indexBuffer  = batchMeshes[runStart]->IndexBuffer();
        const MeshPipeline pipeline = batchPipelines[runStart];
        uint32_t runEnd       = runStart + 1;
        while (runEnd < commandCount && batchMeshes[runEnd]->VertexBuffer() == vertexBuffer &&
               batchMeshes[runEnd]->IndexBuffer() == indexBuffer && batchPipelines[runEnd] == pipeline)
        {
            ++runEnd;
        }

        nvrhi::GraphicsState state;
        state.pipeline = pipelines[static_cast<uint32_t>(pipeline)];
        state.framebuffer = frame.framebuffer;
        state.addBindingSet(globalBindingSet); // set 0: frame/sampler/lights/material table/instances
        state.addBindingSet(_bindlessTable);   // set 1: bindless textures
        state.viewport.addViewportAndScissorRect(
            nvrhi::Viewport(static_cast<float>(frame.width), static_cast<float>(frame.height)));
        state.addVertexBuffer(nvrhi::VertexBufferBinding{vertexBuffer, 0, 0});
        state.indexBuffer = nvrhi::IndexBufferBinding{indexBuffer, nvrhi::Format::R32_UINT, 0};
        state.indirectParams = _indirectBuffer;
        commandList->setGraphicsState(state);

        commandList->drawIndexedIndirect(runStart * sizeof(nvrhi::DrawIndexedIndirectArguments), runEnd - runStart);
        ++stats.drawCalls;

        runStart = runEnd;
    }

    return stats;
}

MeshPass::SubmitStats MeshPass::SubmitIndirect(const RenderFrame &frame, const IndirectDrawInputs &in,
                                               MeshPassStage stage) const
{
    _lastSubmission = Submission::Indirect;
    _lastIndirect = in;
    return RecordIndirectDraws(frame, in, stage, _globalBindingSet);
}

MeshPass::SubmitStats MeshPass::SubmitPlaced(const RenderFrame &frame, const IndirectDrawInputs &in,
                                             MeshPassStage stage) const
{
    return RecordIndirectDraws(frame, in, stage, _placedBindingSet);
}

MeshPass::SubmitStats MeshPass::Redraw(const RenderFrame &frame, MeshPassStage stage) const
{
    switch (_lastSubmission)
    {
    case Submission::Cpu:      return RecordCpuDraws(frame, stage);
    case Submission::Indirect: return RecordIndirectDraws(frame, _lastIndirect, stage, _globalBindingSet);
    case Submission::None:     break;
    }
    return SubmitStats{};
}

MeshPass::SubmitStats MeshPass::RecordIndirectDraws(const RenderFrame &frame, const IndirectDrawInputs &in,
                                                    MeshPassStage stage, CachedBindingSet &cache) const
{
    SubmitStats stats;
    uint32_t totalCommands = in.impostorCommands;
    for (const uint32_t count : in.commandCounts)
    {
        totalCommands += count;
    }
    if (in.indirectBuffer == nullptr || in.instanceBuffer == nullptr || in.vertexBuffer == nullptr ||
        in.indexBuffer == nullptr || totalCommands == 0)
    {
        return stats; // nothing culled this frame (or the culler is unavailable)
    }

    nvrhi::ICommandList *const commandList = frame.commandList;

    // Bind the global set against the cull pass's instance buffer (t6) — the
    // records it wrote are read by gl_InstanceIndex just like the CPU path's.
    nvrhi::IBindingSet *const globalBindingSet = GetOrCreateGlobalBindingSet(cache, in.instanceBuffer);

    // One multi-draw per live pipeline block. Single arena → all batches share the
    // arena's vertex/index buffers (stage C/E), so each block is one
    // drawIndexedIndirect over a contiguous command range; empty batches carry
    // instanceCount 0 and draw nothing. A frame that places only ordinary opaque
    // materials has one block and issues exactly the one call it always did.
    nvrhi::GraphicsState state;
    state.framebuffer  = frame.framebuffer;
    state.addBindingSet(globalBindingSet); // set 0
    state.addBindingSet(_bindlessTable);   // set 1: bindless textures
    state.viewport.addViewportAndScissorRect(
        nvrhi::Viewport(static_cast<float>(frame.width), static_cast<float>(frame.height)));
    state.addVertexBuffer(nvrhi::VertexBufferBinding{in.vertexBuffer, 0, 0});
    state.indexBuffer    = nvrhi::IndexBufferBinding{in.indexBuffer, nvrhi::Format::R32_UINT, 0};
    state.indirectParams = in.indirectBuffer;

    uint32_t firstCommand = 0;
    for (uint32_t p = 0; p <= kMeshPipelineCount; ++p)
    {
        const bool impostors = p == kMeshPipelineCount;
        const uint32_t count = impostors ? in.impostorCommands : in.commandCounts[p];
        if (count == 0)
        {
            continue; // a pipeline nothing was placed for has no block to draw
        }
        state.pipeline = impostors ? _impostorPipelines[std::to_underlying(stage)] : PipelinesFor(stage)[p];
        commandList->setGraphicsState(state);
        commandList->drawIndexedIndirect(firstCommand * sizeof(nvrhi::DrawIndexedIndirectArguments), count);
        ++stats.drawCalls;
        firstCommand += count;
    }

    // Survivor/batch tallies come from the culler's readback; report the calls.
    return stats;
}

void PlanBlendedDraws(std::span<const DrawItem> items, std::vector<BlendedDraw> &out)
{
    out.clear();
    for (uint32_t record = 0; record < static_cast<uint32_t>(items.size()); ++record)
    {
        const DrawItem &item = items[record];
        if (item.material->IsDoubleSided())
        {
            out.push_back(BlendedDraw{.mesh = item.mesh,
                                      .submeshIndex = item.submeshIndex,
                                      .firstInstance = record,
                                      .instanceCount = 1,
                                      .faces = BlendedFaces::Back});
            out.push_back(BlendedDraw{.mesh = item.mesh,
                                      .submeshIndex = item.submeshIndex,
                                      .firstInstance = record,
                                      .instanceCount = 1,
                                      .faces = BlendedFaces::Front});
            continue;
        }
        // Only onto a single-sided draw of the same submesh that ends at this
        // record: the previous item's.
        if (!out.empty())
        {
            BlendedDraw &previous = out.back();
            if (previous.faces == BlendedFaces::Front && previous.mesh == item.mesh &&
                previous.submeshIndex == item.submeshIndex && !items[record - 1].material->IsDoubleSided())
            {
                ++previous.instanceCount;
                continue;
            }
        }
        out.push_back(BlendedDraw{.mesh = item.mesh,
                                  .submeshIndex = item.submeshIndex,
                                  .firstInstance = record,
                                  .instanceCount = 1,
                                  .faces = BlendedFaces::Front});
    }
}

MeshPass::SubmitStats MeshPass::SubmitBlended(const RenderFrame &frame, std::span<const DrawItem> items) const
{
    SubmitStats stats;
    if (items.empty())
    {
        return stats;
    }

    _blendedInstances.clear();
    for (const DrawItem &item : items)
    {
        ASSISI_ASSERT(item.mesh != nullptr && item.material != nullptr && item.material->IsBlended(),
                      "a blended draw needs a mesh and a see-through material");
        ASSISI_ASSERT(item.material->Id() < AssetCache::kMaxMaterials,
                      "material id indexes past the material table - the shader read would be out of bounds");
        _blendedInstances.push_back(InstanceData{item.model, item.material->Id(), 0.f, item.sway});
    }
    PlanBlendedDraws(items, _blendedDraws);

    _blendedCommands.clear();
    for (const BlendedDraw &draw : _blendedDraws)
    {
        const Geometry::SubMesh &subMesh = draw.mesh->SubMeshes()[draw.submeshIndex];
        nvrhi::DrawIndexedIndirectArguments cmd;
        cmd.indexCount = subMesh.IndexCount;
        cmd.instanceCount = draw.instanceCount;
        cmd.startIndexLocation = draw.mesh->IndexBase() + subMesh.IndexOffset;
        cmd.baseVertexLocation = static_cast<int32_t>(draw.mesh->VertexBase());
        cmd.startInstanceLocation = draw.firstInstance;
        _blendedCommands.push_back(cmd);
    }

    const uint32_t instanceCount = static_cast<uint32_t>(_blendedInstances.size());
    const uint32_t commandCount = static_cast<uint32_t>(_blendedCommands.size());
    EnsureInstanceCapacity(_blendedInstanceBuffer, instanceCount, "MeshPass::BlendedInstances");
    EnsureIndirectCapacity(_blendedIndirectBuffer, _blendedIndirectCapacity, commandCount,
                           "MeshPass::BlendedIndirectArgs");
    nvrhi::ICommandList *const commandList = frame.commandList;
    _blendedInstanceBuffer.Upload(commandList, _blendedInstances.data(), instanceCount);
    commandList->writeBuffer(_blendedIndirectBuffer, _blendedCommands.data(),
                             _blendedCommands.size() * sizeof(nvrhi::DrawIndexedIndirectArguments));

    nvrhi::IBindingSet *const bindingSet =
        GetOrCreateGlobalBindingSet(_blendedBindingSet, _blendedInstanceBuffer.NativeBuffer());

    // One call per run of draws sharing a pipeline and the arena buffers, in
    // plan order, which is the order they composite in.
    uint32_t runStart = 0;
    while (runStart < commandCount)
    {
        const BlendedDraw &first = _blendedDraws[runStart];
        uint32_t runEnd = runStart + 1;
        while (runEnd < commandCount && _blendedDraws[runEnd].faces == first.faces &&
               _blendedDraws[runEnd].mesh->VertexBuffer() == first.mesh->VertexBuffer() &&
               _blendedDraws[runEnd].mesh->IndexBuffer() == first.mesh->IndexBuffer())
        {
            ++runEnd;
        }
        nvrhi::GraphicsState state;
        state.pipeline = _blendedPipelines[std::to_underlying(first.faces)];
        state.framebuffer = frame.framebuffer;
        state.addBindingSet(bindingSet);
        state.addBindingSet(_bindlessTable);
        state.viewport.addViewportAndScissorRect(
            nvrhi::Viewport(static_cast<float>(frame.width), static_cast<float>(frame.height)));
        state.addVertexBuffer(nvrhi::VertexBufferBinding{first.mesh->VertexBuffer(), 0, 0});
        state.indexBuffer = nvrhi::IndexBufferBinding{first.mesh->IndexBuffer(), nvrhi::Format::R32_UINT, 0};
        state.indirectParams = _blendedIndirectBuffer;
        commandList->setGraphicsState(state);
        commandList->drawIndexedIndirect(runStart * sizeof(nvrhi::DrawIndexedIndirectArguments), runEnd - runStart);
        ++stats.drawCalls;
        runStart = runEnd;
    }

    stats.instances = instanceCount;
    stats.batches = commandCount;
    return stats;
}

} // namespace Assisi::Render
