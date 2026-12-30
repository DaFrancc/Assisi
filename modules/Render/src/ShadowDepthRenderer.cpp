/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/ShadowDepthRenderer.hpp>

#include <Assisi/Core/Logger.hpp>
#include <Assisi/Geometry/MeshData.hpp>
#include <Assisi/Render/Frustum.hpp>
#include <Assisi/Render/GpuLayout.hpp>
#include <Assisi/Render/GpuMarker.hpp>
#include <Assisi/Render/ShaderModule.hpp>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <iterator>
#include <utility>

namespace Assisi::Render
{
namespace
{
/// Starting capacity of the instance and indirect-args buffers, in records.
/// Grown geometrically past this; a first level typically fits without one.
constexpr std::uint32_t kInitialCasterCapacity = 1024u;

/// The buffers the depth shaders read, at the layout(binding = …)
/// shadow_depth.vert and shadow_depth.frag declare them at. The opaque layout
/// binds only the instances; the masked one binds both.
enum class ShadowBuffer : std::uint8_t
{
    Instances = 0,
    Materials = 1,
};

/// @brief What one view hands the depth vertex stage. Mirrors
/// shadow_depth.vert's push_constant block.
struct ShadowDepthPushConstants
{
    glm::mat4 lightViewProjection{1.f};
};
ASSISI_GPU_LAYOUT(ShadowDepthPushConstants);
ASSISI_GPU_FIRST_FIELD(ShadowDepthPushConstants, lightViewProjection);
ASSISI_GPU_NO_TAIL_PADDING(ShadowDepthPushConstants, lightViewProjection);

/// @brief Apply the caster-side depth bias to @p state.
///
/// The slope-scaled term is the one that matters: it is the polygon's own depth
/// slope per pixel, which is format-independent and is what a surface tilted
/// away from the light needs to stop shadowing itself.
///
/// The constant term has to be non-zero anyway, and that is not a tuning
/// decision. Vulkan applies no bias at all unless depthBiasEnable is set, and
/// nvrhi derives that flag from this field alone — a pipeline that sets only
/// the slope factor gets neither. One unit is the smallest value that turns the
/// state on: the spec scales it by an implementation-defined minimum resolvable
/// difference, so a larger number would mean different things on different
/// devices and formats, and anything that has to be portable belongs in the
/// biases the sample side computes in units it knows.
constexpr int kEnablingConstantBias = 1;

void ApplyDepthBias(nvrhi::RasterState &state, float slopeBias, float slopeBiasClamp)
{
    state.depthBias = kEnablingConstantBias;
    state.slopeScaledDepthBias = slopeBias;
    // Vulkan takes this as a depth, not as a multiple of anything, and it is the
    // largest gap the caster side can open under a silhouette. The caller sizes
    // it against the map's texel so it shrinks when the texels do.
    state.depthBiasClamp = slopeBiasClamp;
}
} // namespace

nvrhi::RenderState ShadowRenderState(float slopeBias, float slopeBiasClamp, ShadowProjection projection)
{
    nvrhi::RenderState state;
    // Same winding convention as the mesh pass: the Vulkan backend flips the
    // viewport, which flips the winding the rasterizer perceives.
    state.rasterState.frontCounterClockwise = true;
    state.rasterState.depthClipEnable = true;
    // Vulkan stops clipping against the near and far planes while clamping, so
    // this one flag is the whole of pancaking. See CreatePipeline's declaration.
    state.rasterState.depthClampEnable = projection == ShadowProjection::Orthographic;
    ApplyDepthBias(state.rasterState, slopeBias, slopeBiasClamp);
    state.depthStencilState.depthTestEnable = true;
    state.depthStencilState.depthWriteEnable = true;
    return state;
}

void ShadowDrawList::Clear()
{
    instances.clear();
    commands.clear();
    commandVertexBuffers.clear();
    commandIndexBuffers.clear();
    viewCommandStart.clear();
    viewPipelineStart.clear();
    culled = 0;
    viewMembers.clear();
    viewMemberStart.clear();
    viewMemberCursor.clear();
}

namespace
{
/// @brief The views @p caster is a member of, as a mask over the first
/// kShadowViewMaskBits of @p viewCount.
///
/// The views past the mask's width are not in the answer at all — they take
/// every caster, and the walk adds them separately.
[[nodiscard]] std::uint32_t MemberBits(const ShadowCaster &caster, std::uint32_t viewCount)
{
    return caster.viewMask & ShadowViewBits(viewCount);
}

/// @brief Cull one view's members of a single pipeline class and append their
/// commands, coalescing consecutive runs of the same geometry.
///
/// One class per sweep is what puts a view's commands in pipeline order without
/// the caller having had to sort the span: a sweep that wants another class
/// rejects on the class before the frustum test, so a caster is only ever culled
/// — and only ever counted as culled — by the sweep that would have drawn it.
void AppendViewCommands(const Frustum &frustum, std::span<const ShadowCaster> casters,
                        std::span<const std::uint32_t> members, MeshPipeline pipeline, ShadowDrawList &out)
{
    const ShadowCaster *run = nullptr;
    for (const std::uint32_t member : members)
    {
        const ShadowCaster &caster = casters[member];
        if (MeshPipelineFor(caster.alphaMasked, caster.doubleSided) != pipeline || caster.indexCount == 0)
        {
            continue;
        }
        if (!frustum.IntersectsSphere(caster.worldSphere))
        {
            ++out.culled;
            run = nullptr; // a gap in the run: the next survivor opens a new batch
            continue;
        }

        const auto instanceIndex = static_cast<std::uint32_t>(out.instances.size());
        out.instances.push_back(ShadowInstanceData{.model = caster.model, .materialIndex = caster.materialIndex});

        if (run != nullptr && SameShadowGeometry(*run, caster))
        {
            ++out.commands.back().instanceCount;
        }
        else
        {
            nvrhi::DrawIndexedIndirectArguments command;
            command.indexCount = caster.indexCount;
            command.instanceCount = 1;
            command.startIndexLocation = caster.startIndexLocation;
            command.baseVertexLocation = caster.baseVertexLocation;
            command.startInstanceLocation = instanceIndex;
            out.commands.push_back(command);
            out.commandVertexBuffers.push_back(caster.vertexBuffer);
            out.commandIndexBuffers.push_back(caster.indexBuffer);
            run = &caster;
        }
    }
}

/// @brief Fill @p out's per-view member lists from the casters' masks.
///
/// Two passes over the span, neither of them per view: the first counts what
/// each view takes, the second places it. A caster costs one pass step per view
/// it is a member of, which in a fitted cascade set is one or two — the whole
/// point of classifying at all.
///
/// Every pair a mask kept out is counted as culled here, so the tally still
/// names every caster-view pair no view drew whichever cull rejected it.
void BuildViewMembers(std::span<const ShadowCaster> casters, std::uint32_t viewCount, ShadowDrawList &out)
{
    // The views past the mask's width take every caster with anything to draw,
    // which is what the counting below has to know before it can size them.
    const std::uint32_t maskedViews = std::min(viewCount, kShadowViewMaskBits);

    out.viewMemberStart.assign(static_cast<std::size_t>(viewCount) + 1u, 0u);
    for (const ShadowCaster &caster : casters)
    {
        if (caster.indexCount == 0)
        {
            continue; // nothing to draw, so no view wants it and none rejected it
        }
        std::uint32_t bits = MemberBits(caster, viewCount);
        out.culled += maskedViews - static_cast<std::uint32_t>(std::popcount(bits));
        while (bits != 0u)
        {
            ++out.viewMemberStart[static_cast<std::uint32_t>(std::countr_zero(bits)) + 1u];
            bits &= bits - 1u;
        }
        for (std::uint32_t view = maskedViews; view < viewCount; ++view)
        {
            ++out.viewMemberStart[view + 1u];
        }
    }

    for (std::uint32_t view = 0; view < viewCount; ++view)
    {
        out.viewMemberStart[view + 1u] += out.viewMemberStart[view];
    }
    out.viewMembers.resize(out.viewMemberStart.back());
    out.viewMemberCursor.assign(out.viewMemberStart.begin(), out.viewMemberStart.end() - 1);

    for (std::uint32_t index = 0; index < casters.size(); ++index)
    {
        if (casters[index].indexCount == 0)
        {
            continue;
        }
        std::uint32_t bits = MemberBits(casters[index], viewCount);
        while (bits != 0u)
        {
            out.viewMembers[out.viewMemberCursor[static_cast<std::uint32_t>(std::countr_zero(bits))]++] = index;
            bits &= bits - 1u;
        }
        for (std::uint32_t view = maskedViews; view < viewCount; ++view)
        {
            out.viewMembers[out.viewMemberCursor[view]++] = index;
        }
    }
}
} // namespace

void BuildShadowDrawList(std::span<const ShadowDepthTarget> targets, std::span<const ShadowCaster> casters,
                         ShadowDrawList &out)
{
    out.Clear();
    out.viewCommandStart.reserve(targets.size() + 1u);
    out.viewPipelineStart.reserve(targets.size() * kMeshPipelineCount);

    // One pass over the whole span, not one per view: a class no caster is in
    // costs a pair of equal bounds and no sweep, so a scene of ordinary solid
    // geometry does exactly the work it did when there was only one class.
    std::array<bool, kMeshPipelineCount> classPresent{};
    for (const ShadowCaster &caster : casters)
    {
        classPresent[static_cast<std::uint32_t>(MeshPipelineFor(caster.alphaMasked, caster.doubleSided))] = true;
    }

    const auto viewCount = static_cast<std::uint32_t>(targets.size());
    BuildViewMembers(casters, viewCount, out);

    for (std::uint32_t view = 0; view < viewCount; ++view)
    {
        const ShadowDepthTarget &target = targets[view];
        const std::span<const std::uint32_t> members(out.viewMembers.data() + out.viewMemberStart[view],
                                                     out.viewMemberStart[view + 1u] - out.viewMemberStart[view]);

        out.viewCommandStart.push_back(static_cast<std::uint32_t>(out.commands.size()));

        // An orthographic view is open at the near end. A caster between the
        // light and this slice is upstream of the slice's near plane and still
        // shadows every surface in it; the cascade pipeline's depth clamp
        // flattens such a caster onto that plane, and rejecting it here
        // would undo that before the rasterizer ever saw it. The symptom is a
        // shadow that vanishes as the camera approaches, because the nearest
        // cascade's slice — and with it its near plane — closes in around the
        // viewer until the caster overhead falls outside.
        //
        // A perspective view keeps its near plane, and must. Its four side
        // planes extended form a double cone, so dropping the near plane admits
        // the mirrored half *behind* the light — geometry that reaches the
        // rasterizer with a negative w and has no business in this map. There is
        // nothing to pancake there either: a local light's near plane is a
        // hundredth of its reach, and what little sits inside that is closer to
        // the bulb than anything it lights.
        const Frustum bounded = Frustum::FromViewProjection(target.view.viewProjection);
        const Frustum frustum = target.view.orthographic ? bounded.WithoutNearPlane() : bounded;

        for (std::uint32_t index = 0; index < kMeshPipelineCount; ++index)
        {
            out.viewPipelineStart.push_back(static_cast<std::uint32_t>(out.commands.size()));
            if (classPresent[index])
            {
                AppendViewCommands(frustum, casters, members, static_cast<MeshPipeline>(index), out);
            }
        }
    }

    out.viewCommandStart.push_back(static_cast<std::uint32_t>(out.commands.size()));
}

std::uint32_t ShadowViewCasterCount(const ShadowDrawList &list, std::uint32_t view)
{
    if (view + 1u >= list.viewCommandStart.size())
    {
        return 0;
    }
    // Summed over the view's commands rather than taken from its member range:
    // the members are what the caster masks admitted, and the frustum test that
    // runs after them is exactly what a per-view figure is being read for.
    std::uint32_t casters = 0;
    for (std::uint32_t index = list.viewCommandStart[view]; index < list.viewCommandStart[view + 1u]; ++index)
    {
        casters += list.commands[index].instanceCount;
    }
    return casters;
}

bool ShadowDepthRenderer::Initialize(const InitParams &params)
{
    _device = params.device;
    if (_device == nullptr)
    {
        return false;
    }

    _vertexShader = LoadSpirvShader(_device, params.vertexShaderSpvPath, nvrhi::ShaderType::Vertex);
    if (!_vertexShader)
    {
        return false;
    }

    // Position only. A depth pass has no use for normals, tangents or texture
    // coordinates, and reading fewer attributes is most of why it is cheap.
    using Assisi::Geometry::Vertex;
    const nvrhi::VertexAttributeDesc attributes[] = {
        nvrhi::VertexAttributeDesc()
        .setName("POSITION")
        .setFormat(nvrhi::Format::RGB32_FLOAT)
        .setOffset(offsetof(Vertex, Position))
        .setElementStride(sizeof(Vertex)),
    };
    _inputLayout = _device->createInputLayout(attributes, static_cast<std::uint32_t>(std::size(attributes)),
                                              _vertexShader);

    // The per-instance world matrices, plus the view matrix as a push constant.
    // Nothing else: no material, no lights, no frame constants.
    nvrhi::BindingLayoutDesc bindingLayoutDesc;
    bindingLayoutDesc.visibility = nvrhi::ShaderType::Vertex;
    bindingLayoutDesc.addItem(nvrhi::BindingLayoutItem::PushConstants(0, sizeof(ShadowDepthPushConstants)));
    bindingLayoutDesc.addItem(
            nvrhi::BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(ShadowBuffer::Instances)));
    _bindingLayout = _device->createBindingLayout(bindingLayoutDesc);
    if (_bindingLayout == nullptr)
    {
        Core::Log::Error("ShadowDepthRenderer: failed to create the binding layout.");
        return false;
    }

    InitializeAlphaTest(params);
    InitializeImpostors(params);
    return true;
}

void ShadowDepthRenderer::InitializeAlphaTest(const InitParams &params)
{
    // Every failure below leaves the renderer usable with alpha-tested casters
    // drawing solid, which is why none of them returns false: losing the hole in
    // a shadow is a worse picture, but no shadows at all is a worse one still.
    if (params.maskedVertexShaderSpvPath.empty() || params.maskedPixelShaderSpvPath.empty() ||
        params.materialTable == nullptr || params.bindlessLayout == nullptr || params.bindlessTable == nullptr)
    {
        return;
    }

    _maskedVertexShader = LoadSpirvShader(_device, params.maskedVertexShaderSpvPath, nvrhi::ShaderType::Vertex);
    _maskedPixelShader = LoadSpirvShader(_device, params.maskedPixelShaderSpvPath, nvrhi::ShaderType::Pixel);
    if (!_maskedVertexShader || !_maskedPixelShader)
    {
        Core::Log::Warn("ShadowDepthRenderer: alpha-tested casters will cast solid (the variant failed to load).");
        _maskedVertexShader = nullptr;
        _maskedPixelShader = nullptr;
        return;
    }

    // Position and the texture coordinate the alpha is sampled at. Still no
    // normal or tangent: nothing here shades.
    using Assisi::Geometry::Vertex;
    const nvrhi::VertexAttributeDesc attributes[] = {
        nvrhi::VertexAttributeDesc()
        .setName("POSITION")
        .setFormat(nvrhi::Format::RGB32_FLOAT)
        .setOffset(offsetof(Vertex, Position))
        .setElementStride(sizeof(Vertex)),
        nvrhi::VertexAttributeDesc()
        .setName("TEXCOORD")
        .setFormat(nvrhi::Format::RG32_FLOAT)
        .setOffset(offsetof(Vertex, TextureCoordinates))
        .setElementStride(sizeof(Vertex)),
    };
    _maskedInputLayout = _device->createInputLayout(attributes, static_cast<std::uint32_t>(std::size(attributes)),
                                                    _maskedVertexShader);

    // The instances (vertex), the material table and the sampler its
    // base-colour slot is read through (fragment), plus the same view push
    // constant. The bindless textures join as register space 1.
    nvrhi::BindingLayoutDesc maskedLayoutDesc;
    maskedLayoutDesc.visibility = nvrhi::ShaderType::Vertex | nvrhi::ShaderType::Pixel;
    maskedLayoutDesc.addItem(nvrhi::BindingLayoutItem::PushConstants(0, sizeof(ShadowDepthPushConstants)));
    maskedLayoutDesc.addItem(
            nvrhi::BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(ShadowBuffer::Instances)));
    maskedLayoutDesc.addItem(
            nvrhi::BindingLayoutItem::StructuredBuffer_SRV(std::to_underlying(ShadowBuffer::Materials)));
    maskedLayoutDesc.addItem(nvrhi::BindingLayoutItem::Sampler(0));
    _maskedBindingLayout = _device->createBindingLayout(maskedLayoutDesc);

    // Repeat and trilinear, matching the mesh pass: the alpha the shadow tests
    // has to be the alpha the surface shows, or the hole moves between them.
    nvrhi::SamplerDesc samplerDesc;
    samplerDesc.setAllFilters(true);
    samplerDesc.setAllAddressModes(nvrhi::SamplerAddressMode::Repeat);
    _maskedSampler = _device->createSampler(samplerDesc);

    if (_maskedInputLayout == nullptr || _maskedBindingLayout == nullptr || _maskedSampler == nullptr)
    {
        Core::Log::Warn("ShadowDepthRenderer: alpha-tested casters will cast solid (a layout failed to build).");
        _maskedVertexShader = nullptr;
        _maskedPixelShader = nullptr;
        return;
    }

    _materialTable = params.materialTable;
    _bindlessLayout = params.bindlessLayout;
    _bindlessTable = params.bindlessTable;
}

void ShadowDepthRenderer::InitializeImpostors(const InitParams &params)
{
    if (!CanAlphaTest() || params.impostorVertexShaderSpvPath.empty() || params.impostorPixelShaderSpvPath.empty())
    {
        return;
    }
    _impostorVertexShader = LoadSpirvShader(_device, params.impostorVertexShaderSpvPath, nvrhi::ShaderType::Vertex);
    _impostorPixelShader = LoadSpirvShader(_device, params.impostorPixelShaderSpvPath, nvrhi::ShaderType::Pixel);

    // The card's vertices carry the model's measurements in every attribute.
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
    if (_impostorVertexShader != nullptr)
    {
        _impostorInputLayout = _device->createInputLayout(attributes, static_cast<std::uint32_t>(std::size(attributes)),
                                                          _impostorVertexShader);
    }
    if (_impostorInputLayout == nullptr || _impostorPixelShader == nullptr)
    {
        Core::Log::Warn("ShadowDepthRenderer: impostors will cast no shadow (their shaders failed to load).");
        _impostorInputLayout = nullptr;
    }
}

nvrhi::GraphicsPipelineHandle ShadowDepthRenderer::CreateImpostorPipeline(nvrhi::IFramebuffer *prototype,
                                                                          float slopeBias, float slopeBiasClamp) const
{
    if (prototype == nullptr || _impostorInputLayout == nullptr)
    {
        return nullptr;
    }
    nvrhi::GraphicsPipelineDesc pipelineDesc;
    pipelineDesc.primType = nvrhi::PrimitiveType::TriangleList;
    pipelineDesc.inputLayout = _impostorInputLayout;
    pipelineDesc.VS = _impostorVertexShader;
    pipelineDesc.PS = _impostorPixelShader;
    pipelineDesc.addBindingLayout(_maskedBindingLayout);
    pipelineDesc.addBindingLayout(_bindlessLayout);
    pipelineDesc.renderState = ShadowRenderState(slopeBias, slopeBiasClamp, ShadowProjection::Orthographic);
    pipelineDesc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::Back;
    return _device->createGraphicsPipeline(pipelineDesc, prototype->getFramebufferInfo());
}

bool ShadowDepthRenderer::CanAlphaTest() const
{
    return IsReady() && _maskedPixelShader != nullptr && _materialTable != nullptr;
}

nvrhi::GraphicsPipelineHandle ShadowDepthRenderer::CreatePipeline(nvrhi::IFramebuffer *prototype,
                                                                  MeshPipeline pipeline, float slopeBias,
                                                                  float slopeBiasClamp,
                                                                  ShadowProjection projection) const
{
    const bool masked = MeshPipelineIsMasked(pipeline);
    if (prototype == nullptr || !IsReady() || (masked && !CanAlphaTest()))
    {
        return nullptr;
    }

    nvrhi::GraphicsPipelineDesc pipelineDesc;
    pipelineDesc.primType = nvrhi::PrimitiveType::TriangleList;
    pipelineDesc.inputLayout = masked ? _maskedInputLayout : _inputLayout;
    pipelineDesc.VS = masked ? _maskedVertexShader : _vertexShader;
    if (masked)
    {
        // The alpha test, and the two layouts that feed it the cutoff and the
        // texture. An opaque class has no fragment stage at all, which is what
        // makes four cascades affordable.
        pipelineDesc.PS = _maskedPixelShader;
        pipelineDesc.addBindingLayout(_maskedBindingLayout);
        pipelineDesc.addBindingLayout(_bindlessLayout);
    }
    else
    {
        pipelineDesc.addBindingLayout(_bindingLayout);
    }

    pipelineDesc.renderState = ShadowRenderState(slopeBias, slopeBiasClamp, projection);
    // The material's own answer to whether the geometry has an inside, which is
    // the same question the mesh pass asks of the same flag.
    //
    // A single-sided caster is a closed shell: its back faces are its interior,
    // never reached by the light, and culling them is free and correct.
    // Recording them instead would move every shadow back by the caster's own
    // thickness. A double-sided caster is a surface with no interior — a leaf, a
    // fence, a cutout card — where front and back are one coincident surface,
    // and culling either drops the caster whenever its winding happens to face
    // away from the light.
    //
    // Deciding this by the alpha test instead, as this once did, gets both wrong
    // in the common case: a solid cutout crate loses back-face culling it should
    // have, and a double-sided plane with no alpha keeps a cull that erases it.
    pipelineDesc.renderState.rasterState.cullMode =
        MeshPipelineIsDoubleSided(pipeline) ? nvrhi::RasterCullMode::None : nvrhi::RasterCullMode::Back;

    nvrhi::GraphicsPipelineHandle handle = _device->createGraphicsPipeline(pipelineDesc,
                                                                           prototype->getFramebufferInfo());
    if (handle == nullptr)
    {
        Core::Log::Error("ShadowDepthRenderer: failed to create the depth pipeline for class {}.",
                         static_cast<std::uint32_t>(pipeline));
    }
    return handle;
}

void ShadowDepthRenderer::BindInstances(InstanceSets &sets, nvrhi::IBuffer *instanceBuffer) const
{
    if (sets.plain != nullptr && sets.instanceBuffer == instanceBuffer)
    {
        return;
    }
    sets.instanceBuffer = instanceBuffer;
    nvrhi::BindingSetDesc desc;
    desc.addItem(nvrhi::BindingSetItem::PushConstants(0, sizeof(ShadowDepthPushConstants)));
    desc.addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(std::to_underlying(ShadowBuffer::Instances), instanceBuffer));
    sets.plain = _device->createBindingSet(desc, _bindingLayout);
    sets.masked = nullptr;
    if (CanAlphaTest())
    {
        desc.addItem(
            nvrhi::BindingSetItem::StructuredBuffer_SRV(std::to_underlying(ShadowBuffer::Materials), _materialTable));
        desc.addItem(nvrhi::BindingSetItem::Sampler(0, _maskedSampler));
        sets.masked = _device->createBindingSet(desc, _maskedBindingLayout);
    }
}

ShadowDepthRenderer::ClassDraw ShadowDepthRenderer::DrawFor(const ShadowPipelines &pipelines,
                                                            MeshPipeline pipelineClass, const InstanceSets &sets)
{
    const bool masked =
        MeshPipelineIsMasked(pipelineClass) && sets.masked != nullptr && pipelines.For(pipelineClass) != nullptr;
    const MeshPipeline drawn =
        masked ? pipelineClass : MeshPipelineFor(false, MeshPipelineIsDoubleSided(pipelineClass));
    return ClassDraw{.pipeline = pipelines.For(drawn), .masked = masked};
}

nvrhi::GraphicsState ShadowDepthRenderer::StateFor(const ShadowDepthTarget &target, const ClassDraw &draw,
                                                   const InstanceSets &sets) const
{
    nvrhi::GraphicsState state;
    state.pipeline = draw.pipeline;
    state.framebuffer = target.framebuffer;
    state.addBindingSet(draw.masked ? sets.masked : sets.plain);
    if (draw.masked)
    {
        state.addBindingSet(_bindlessTable);
    }
    state.viewport.addViewportAndScissorRect(ShadowViewViewport(target.view));
    return state;
}

bool ShadowDepthRenderer::EnsureIndirectCapacity(std::uint32_t commandCount) const
{
    if (_indirectBuffer != nullptr && commandCount <= _indirectCapacity)
    {
        return false;
    }
    const std::uint32_t grown = std::max(_indirectCapacity * 2u, kInitialCasterCapacity);
    const std::uint32_t capacity = std::max(grown, commandCount);

    nvrhi::BufferDesc desc;
    desc.byteSize = static_cast<std::uint64_t>(sizeof(nvrhi::DrawIndexedIndirectArguments)) * capacity;
    desc.isDrawIndirectArgs = true;
    desc.initialState = nvrhi::ResourceStates::IndirectArgument;
    desc.keepInitialState = true;
    desc.debugName = "ShadowDepthRenderer::IndirectArgs";
    _indirectBuffer = _device->createBuffer(desc);
    _indirectCapacity = capacity;
    return true;
}

void ShadowDepthRenderer::BeginFrame(const glm::vec3 &sampledFrom)
{
    _views.clear();
    _frameInstances = 0;
    _frameCommands = 0;
    _sampledFrom = sampledFrom;
}

ShadowDepthRenderer::Stats ShadowDepthRenderer::Render(nvrhi::ICommandList *commandList,
                                                       const ShadowPipelines &pipelines,
                                                       std::span<const ShadowDepthTarget> targets,
                                                       std::span<const ShadowCaster> casters) const
{
    Stats stats;
    stats.firstView = static_cast<std::uint32_t>(_views.size());
    if (!IsReady() || commandList == nullptr || pipelines.For(MeshPipeline::Opaque) == nullptr || targets.empty())
    {
        return stats;
    }

    stats.views = static_cast<std::uint32_t>(targets.size());

    {
        // The table describes the frame, not this call: appended to, so it is
        // complete after whichever kind of shadow map draws last.
        ASSISI_PROFILE_SCOPE("view-table");
        const glm::mat4 fromSampler = glm::translate(glm::mat4(1.f), _sampledFrom);
        for (const ShadowDepthTarget &target : targets)
        {
            ShadowViewGpu row = PackShadowView(target.view);
            row.viewProjection = row.viewProjection * fromSampler;
            _views.push_back(row);
        }
        const bool grown = !_viewTable.IsValid() || _views.size() > _viewTable.CapacityElements();
        if (grown)
        {
            _viewTable.Create(_device, sizeof(ShadowViewGpu), static_cast<std::uint32_t>(_views.size()),
                              /*allowUnorderedAccess=*/ false, "ShadowDepthRenderer::ViewTable");
        }
        // A new table takes every row; otherwise only this call's, so no two of
        // the frame's writes touch the same row.
        const std::uint32_t firstRow = grown ? 0u : stats.firstView;
        _viewTable.Upload(commandList, _views.data() + firstRow, static_cast<std::uint32_t>(_views.size()) - firstRow,
                          firstRow);
    }

    ShadowDrawList &drawList = _drawList;
    {
        // Scales with the casters and with what each view keeps, not with their
        // product: the gather classified every caster once, and a view walks
        // only the members that named it.
        ASSISI_PROFILE_SCOPE("build-draw-list");
        BuildShadowDrawList(targets, casters, drawList);
    }

    stats.instances = static_cast<std::uint32_t>(drawList.instances.size());
    stats.batches = static_cast<std::uint32_t>(drawList.commands.size());
    stats.culled = drawList.culled;

    if (drawList.instances.empty())
    {
        return stats;
    }

    std::uint32_t instanceBase = 0;
    std::uint32_t commandBase = 0;
    {
        // A grow reallocates the buffer and invalidates the binding sets built
        // against it, so a spike here comes with a second one in the sets.
        ASSISI_PROFILE_SCOPE("instance-upload");
        const auto instanceCount = static_cast<std::uint32_t>(drawList.instances.size());
        if (!_instanceBuffer.IsValid() || _frameInstances + instanceCount > _instanceBuffer.CapacityElements())
        {
            // Sized for the whole frame so far, so the next frame fits without
            // another grow. The draws already recorded keep the old buffer alive.
            const std::uint32_t grown = std::max(_instanceBuffer.CapacityElements() * 2u, kInitialCasterCapacity);
            _instanceBuffer.Create(_device, sizeof(ShadowInstanceData), std::max(grown, _frameInstances + instanceCount),
                                   /*allowUnorderedAccess=*/ false, "ShadowDepthRenderer::Instances");
            _frameInstances = 0;
        }
        const auto commandCount = static_cast<std::uint32_t>(drawList.commands.size());
        if (EnsureIndirectCapacity(_frameCommands + commandCount))
        {
            _frameCommands = 0;
        }
        instanceBase = _frameInstances;
        commandBase = _frameCommands;
        _frameInstances += instanceCount;
        _frameCommands += commandCount;

        // The draw list numbers its instances from 0; they sit after the frame's
        // earlier calls' in the buffer.
        for (nvrhi::DrawIndexedIndirectArguments &command : drawList.commands)
        {
            command.startInstanceLocation += instanceBase;
        }
        _instanceBuffer.Upload(commandList, drawList.instances.data(), instanceCount, instanceBase);
        commandList->writeBuffer(_indirectBuffer, drawList.commands.data(),
                                 commandCount * sizeof(nvrhi::DrawIndexedIndirectArguments),
                                 static_cast<std::uint64_t>(commandBase) * sizeof(nvrhi::DrawIndexedIndirectArguments));

        BindInstances(_instanceSets, _instanceBuffer.NativeBuffer());
    }

    ASSISI_PROFILE_SCOPE("record-draws");
    for (std::uint32_t index = 0; index < targets.size(); ++index)
    {
        if (targets[index].framebuffer == nullptr)
        {
            continue; // this view has nowhere to draw
        }

        const std::uint32_t viewEnd = drawList.viewCommandStart[index + 1u];

        // One multi-draw per run of commands sharing an arena's buffers, inside
        // one pipeline class — the classes carry different pipelines, so a run
        // cannot span two. Every mesh lives in one arena today, so a view of
        // ordinary solid geometry is a single call.
        for (std::uint32_t klass = 0; klass < kMeshPipelineCount; ++klass)
        {
            const std::uint32_t classStart = drawList.viewPipelineStart[index * kMeshPipelineCount + klass];
            const std::uint32_t classEnd = klass + 1u < kMeshPipelineCount
                                           ? drawList.viewPipelineStart[index * kMeshPipelineCount + klass + 1u]
                                           : viewEnd;
            if (classStart == classEnd)
            {
                continue;
            }

            const ClassDraw draw = DrawFor(pipelines, static_cast<MeshPipeline>(klass), _instanceSets);
            if (draw.pipeline == nullptr)
            {
                continue; // nothing built for this class; drawing it wrongly is worse
            }
            stats.maskedBatches += draw.masked ? classEnd - classStart : 0u;

            std::uint32_t runStart = classStart;
            while (runStart < classEnd)
            {
                nvrhi::IBuffer *const vertexBuffer = drawList.commandVertexBuffers[runStart];
                nvrhi::IBuffer *const indexBuffer = drawList.commandIndexBuffers[runStart];
                std::uint32_t runEnd = runStart + 1u;
                while (runEnd < classEnd && drawList.commandVertexBuffers[runEnd] == vertexBuffer &&
                       drawList.commandIndexBuffers[runEnd] == indexBuffer)
                {
                    ++runEnd;
                }

                nvrhi::GraphicsState state = StateFor(targets[index], draw, _instanceSets);
                state.addVertexBuffer(nvrhi::VertexBufferBinding{vertexBuffer, 0, 0});
                state.indexBuffer = nvrhi::IndexBufferBinding{indexBuffer, nvrhi::Format::R32_UINT, 0};
                state.indirectParams = _indirectBuffer;
                commandList->setGraphicsState(state);

                const ShadowDepthPushConstants pushConstants{.lightViewProjection = targets[index].view.viewProjection};
                commandList->setPushConstants(&pushConstants, sizeof(pushConstants));

                commandList->drawIndexedIndirect((commandBase + runStart) * sizeof(nvrhi::DrawIndexedIndirectArguments),
                                                 runEnd - runStart);
                ++stats.drawCalls;

                runStart = runEnd;
            }
        }
    }

    return stats;
}

std::uint32_t ShadowDepthRenderer::RenderIndirect(nvrhi::ICommandList *commandList, const ShadowPipelines &pipelines,
                                                  std::span<const ShadowDepthTarget> targets,
                                                  const IndirectDrawInputs &in) const
{
    if (!IsReady() || commandList == nullptr || in.instanceBuffer == nullptr || in.indirectBuffer == nullptr ||
        in.vertexBuffer == nullptr || in.indexBuffer == nullptr)
    {
        return 0u;
    }
    BindInstances(_indirectSets, in.instanceBuffer);

    std::uint32_t drawCalls = 0u;
    std::uint32_t firstCommand = 0u;
    for (const ShadowDepthTarget &target : targets)
    {
        for (std::uint32_t klass = 0u; klass <= kMeshPipelineCount; ++klass)
        {
            const bool impostors = klass == kMeshPipelineCount;
            const std::uint32_t count = impostors ? in.impostorCommands : in.commandCounts[klass];
            const ClassDraw draw = impostors ? ClassDraw{.pipeline = pipelines.impostor, .masked = true}
                                             : DrawFor(pipelines, static_cast<MeshPipeline>(klass), _indirectSets);
            if (count > 0u && draw.pipeline != nullptr && target.framebuffer != nullptr)
            {
                nvrhi::GraphicsState state = StateFor(target, draw, _indirectSets);
                state.addVertexBuffer(nvrhi::VertexBufferBinding{in.vertexBuffer, 0, 0});
                state.indexBuffer = nvrhi::IndexBufferBinding{in.indexBuffer, nvrhi::Format::R32_UINT, 0};
                state.indirectParams = in.indirectBuffer;
                commandList->setGraphicsState(state);
                const ShadowDepthPushConstants pushConstants{.lightViewProjection = target.view.viewProjection};
                commandList->setPushConstants(&pushConstants, sizeof(pushConstants));
                commandList->drawIndexedIndirect(firstCommand * sizeof(nvrhi::DrawIndexedIndirectArguments), count);
                ++drawCalls;
            }
            firstCommand += count;
        }
    }
    return drawCalls;
}

} // namespace Assisi::Render
