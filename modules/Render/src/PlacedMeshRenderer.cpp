/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/PlacedMeshRenderer.hpp>

#include <Assisi/Chiara/Profile.hpp>
#include <Assisi/Core/Logger.hpp>
#include <Assisi/Render/Impostor.hpp>
#include <Assisi/Render/MeshBuffer.hpp>

#include <algorithm>
#include <utility>

namespace Assisi::Render
{
namespace
{

constexpr const char *kCullShader = "shaders/placed_cull.comp.spv";

/// placed_cull.comp's buffers.
enum class ReadSlot : uint8_t
{
    Placements = 0,
    Kinds = 1,
    Levels = 2,
    Batches = 3,
    Views = 4,
    Runs = 5,
    Count_,
};

enum class WriteSlot : uint8_t
{
    Instances = 0,
    Commands = 1,
};

struct CullPushConstants
{
    uint32_t firstRun = 0u;
};

/// The most workgroups every device lets one dispatch start.
constexpr uint32_t kMaxGroupsPerDispatch = 65535u;

/// The record placed_cull.comp writes for each copy drawn, which is the mesh
/// pass's and the shadow pass's own.
constexpr uint32_t kInstanceBytes = 80u;

/// The least each buffer is made to hold, so a view of a few trees does not
/// make it again as the camera turns to more.
constexpr uint32_t kLeastViews = 8u;
constexpr uint32_t kLeastRuns = 1024u;
constexpr uint32_t kLeastInstances = 16384u;
constexpr uint32_t kLeastCommands = 256u;

/// Twice @p held, or enough for @p needed or @p least where that is more.
uint32_t GrownCapacity(uint32_t held, uint32_t needed, uint32_t least)
{
    return std::max({held * 2u, needed, least});
}

/// Makes @p buffer hold @p needed elements if it does not.
/// @return whether it is a new buffer.
bool Grow(nvrhi::IDevice *device, Buffer &buffer, uint32_t needed, uint32_t least, const nvrhi::BufferDesc &like)
{
    if (buffer.IsValid() && needed <= buffer.CapacityElements())
    {
        return false;
    }
    buffer.Create(device, like.structStride, GrownCapacity(buffer.CapacityElements(), needed, least), like.canHaveUAVs,
                  like.debugName.c_str());
    return true;
}

/// Replaces @p buffer with one holding exactly @p rows.
template <typename Row>
void Send(nvrhi::IDevice *device, nvrhi::ICommandList *commandList, std::span<const Row> rows, const char *name,
          Buffer &buffer)
{
    const uint32_t count = static_cast<uint32_t>(rows.size());
    buffer.Create(device, sizeof(Row), std::max(count, 1u), /*allowUnorderedAccess=*/ false, name);
    if (count > 0u)
    {
        buffer.Upload(commandList, rows.data(), count);
    }
}

/// Metres across a sun shadow view, or zero for a view that is not one. The
/// projection's first row says how much of the map one metre spans.
float ShadowExtent(const ShadowView &view)
{
    if (!view.orthographic)
    {
        return 0.f;
    }
    constexpr float kClipWidth = 2.f;
    const glm::mat4 &matrix = view.viewProjection;
    const float clipPerMetre = glm::length(glm::vec3(matrix[0][0], matrix[1][0], matrix[2][0]));
    return clipPerMetre > 0.f ? kClipWidth / clipPerMetre : 0.f;
}

} // namespace

bool PlacedMeshRenderer::Initialize(nvrhi::IDevice *device)
{
    _device = device;
    nvrhi::BindingLayoutDesc layout;
    layout.visibility = nvrhi::ShaderType::Compute;
    for (uint32_t slot = 0u; slot < static_cast<uint32_t>(ReadSlot::Count_); ++slot)
    {
        layout.addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(slot));
    }
    layout.addItem(nvrhi::BindingLayoutItem::StructuredBuffer_UAV(std::to_underlying(WriteSlot::Instances)));
    layout.addItem(nvrhi::BindingLayoutItem::StructuredBuffer_UAV(std::to_underlying(WriteSlot::Commands)));
    layout.addItem(nvrhi::BindingLayoutItem::PushConstants(0, sizeof(CullPushConstants)));
    return _shader.Initialize(device, kCullShader, layout);
}

PlacedMeshRenderer::Change PlacedMeshRenderer::Prepare(nvrhi::ICommandList *commandList, const PlacedFrame &frame)
{
    if (!IsValid())
    {
        return Change{};
    }
    if (!_tables.Describe(frame))
    {
        ASSISI_PROFILE_SCOPE("placed-build");
        _tables.Build(frame);
        Upload(commandList);
        return Change{.toggled = {}, .rebuilt = true};
    }
    const std::span<const PlacedToggle> toggled = _tables.UpdateHidden(frame);
    for (const PlacedToggle &toggle : toggled)
    {
        _placements.Upload(commandList, &_tables.Placements()[toggle.placement], 1u, toggle.placement);
    }
    return Change{.toggled = toggled, .rebuilt = false};
}

void PlacedMeshRenderer::Upload(nvrhi::ICommandList *commandList)
{
    // A level with no lists keeps none of this.
    if (_tables.Placements().empty())
    {
        _placements = Buffer{};
        _kinds = Buffer{};
        _levels = Buffer{};
        _batches = Buffer{};
        _camera = Work{};
        _shadows = Work{};
        return;
    }
    Send(_device, commandList, _tables.Placements(), "PlacedMeshRenderer::Placements", _placements);
    Send(_device, commandList, _tables.Kinds(), "PlacedMeshRenderer::Kinds", _kinds);
    Send(_device, commandList, _tables.Levels(), "PlacedMeshRenderer::Levels", _levels);
    Send(_device, commandList, _tables.Batches(), "PlacedMeshRenderer::Batches", _batches);
    _camera.bindings = nullptr;
    _shadows.bindings = nullptr;
}

void PlacedMeshRenderer::Reserve(Work &work)
{
    const uint32_t views = static_cast<uint32_t>(work.plan.views.size());
    const uint32_t runs = static_cast<uint32_t>(work.plan.runs.size());
    const uint32_t commands = static_cast<uint32_t>(work.plan.commands.size());
    nvrhi::BufferDesc desc;
    desc.debugName = "PlacedMeshRenderer::Views";
    desc.structStride = sizeof(GpuPlacedView);
    bool replaced = Grow(_device, work.views, views, kLeastViews, desc);
    desc.debugName = "PlacedMeshRenderer::Runs";
    desc.structStride = sizeof(GpuPlacedRun);
    replaced = Grow(_device, work.runs, runs, kLeastRuns, desc) || replaced;
    desc.debugName = "PlacedMeshRenderer::Instances";
    desc.structStride = kInstanceBytes;
    desc.canHaveUAVs = true;
    replaced = Grow(_device, work.instances, work.plan.instances, kLeastInstances, desc) || replaced;
    if (work.commands == nullptr || commands > work.commandCapacity)
    {
        work.commandCapacity = GrownCapacity(work.commandCapacity, commands, kLeastCommands);
        desc.debugName = "PlacedMeshRenderer::Commands";
        desc.structStride = sizeof(GpuDrawArgs);
        desc.byteSize = static_cast<uint64_t>(sizeof(GpuDrawArgs)) * work.commandCapacity;
        desc.isDrawIndirectArgs = true;
        desc.initialState = nvrhi::ResourceStates::UnorderedAccess;
        desc.keepInitialState = true;
        work.commands = _device->createBuffer(desc);
        replaced = true;
    }
    if (replaced)
    {
        work.bindings = nullptr;
    }
}

void PlacedMeshRenderer::Bind(Work &work)
{
    using nvrhi::BindingSetItem;
    const auto read = [](ReadSlot slot, const Buffer &buffer)
    { return BindingSetItem::StructuredBuffer_SRV(std::to_underlying(slot), buffer.NativeBuffer()); };
    nvrhi::BindingSetDesc desc;
    desc.addItem(read(ReadSlot::Placements, _placements));
    desc.addItem(read(ReadSlot::Kinds, _kinds));
    desc.addItem(read(ReadSlot::Levels, _levels));
    desc.addItem(read(ReadSlot::Batches, _batches));
    desc.addItem(read(ReadSlot::Views, work.views));
    desc.addItem(read(ReadSlot::Runs, work.runs));
    desc.addItem(BindingSetItem::StructuredBuffer_UAV(std::to_underlying(WriteSlot::Instances),
                                                      work.instances.NativeBuffer()));
    desc.addItem(BindingSetItem::StructuredBuffer_UAV(std::to_underlying(WriteSlot::Commands), work.commands));
    desc.addItem(BindingSetItem::PushConstants(0, sizeof(CullPushConstants)));
    work.bindings = _device->createBindingSet(desc, _shader.BindingLayout());
}

void PlacedMeshRenderer::FindGeometry(const PlacedFrame &frame, IndirectDrawInputs &draws)
{
    for (const PlacedBody &body : frame.bodies)
    {
        for (const PlacedModel &model : body.models)
        {
            if (model.mesh != nullptr)
            {
                draws.vertexBuffer = model.mesh->VertexBuffer();
                draws.indexBuffer = model.mesh->IndexBuffer();
                return;
            }
        }
    }
}

void PlacedMeshRenderer::Cull(nvrhi::ICommandList *commandList, const PlacedFrame &frame,
                              std::span<const PlacedView> views, Work &work)
{
    work.draws = IndirectDrawInputs{};
    if (!IsValid() || _tables.Draws().empty())
    {
        return;
    }
    {
        ASSISI_PROFILE_SCOPE("placed-plan");
        PlanPlacedViews(_tables, frame, views, work.plan);
    }
    const PlacedPlan &plan = work.plan;
    if (plan.runs.empty() || plan.instances == 0u)
    {
        return; // no view reaches a copy
    }
    Reserve(work);
    if (work.bindings == nullptr)
    {
        Bind(work);
    }
    const uint32_t runs = static_cast<uint32_t>(plan.runs.size());
    work.views.Upload(commandList, plan.views.data(), static_cast<uint32_t>(plan.views.size()));
    work.runs.Upload(commandList, plan.runs.data(), runs);
    commandList->writeBuffer(work.commands, plan.commands.data(), plan.commands.size() * sizeof(GpuDrawArgs));
    for (CullPushConstants constants; constants.firstRun < runs; constants.firstRun += kMaxGroupsPerDispatch)
    {
        _shader.Dispatch(commandList, work.bindings, std::min(runs - constants.firstRun, kMaxGroupsPerDispatch), 1u, 1u,
                         &constants, sizeof(constants));
    }

    work.draws.instanceBuffer = work.instances.NativeBuffer();
    work.draws.indirectBuffer = work.commands;
    work.draws.commandCounts = _tables.DrawCounts();
    work.draws.impostorCommands = _tables.ImpostorDraws();
    FindGeometry(frame, work.draws);
}

void PlacedMeshRenderer::CullForCamera(nvrhi::ICommandList *commandList, const PlacedFrame &frame,
                                       const Frustum &frustum)
{
    const PlacedView view{.origin = frame.detail.eye,
                          .frustum = frustum,
                          .eye = glm::vec3(0.f),
                          .tanHalfFovY = frame.detail.tanHalfFovY,
                          .lodBias = frame.detail.lodBias,
                          .shadowExtent = 0.f,
                          .impostorsUnder = kImpostorScreenSize,
                          .fadeStretch = frame.detail.fadeStretch,
                          .namedLevel = frame.detail.namedLevel,
                          .castersOnly = false,
                          .sway = &frame.sway};
    Cull(commandList, frame, std::span<const PlacedView>(&view, 1u), _camera);
}

void PlacedMeshRenderer::DrawShadows(nvrhi::ICommandList *commandList, const ShadowDepthRenderer &depthRenderer,
                                     const ShadowPipelines &pipelines, std::span<const ShadowDepthTarget> targets,
                                     const PlacedShadowCaster &caster)
{
    if (targets.empty())
    {
        return;
    }
    const PlacedDetail &detail = caster.frame.detail;
    _shadowViews.clear();
    for (const ShadowDepthTarget &target : targets)
    {
        _shadowViews.push_back(PlacedView{.origin = caster.origin,
                                          .frustum = ShadowViewCullFrustum(target.view),
                                          .eye = glm::vec3(detail.eye - caster.origin),
                                          .tanHalfFovY = detail.tanHalfFovY,
                                          .cameraMoves = ShadowExtent(target.view),
                                          .readFrom = target.view.readFrom,
                                          .lodBias = detail.lodBias,
                                          .shadowExtent = detail.coarserInShadow ? ShadowExtent(target.view) : 0.f,
                                          // A lamp sees each copy from another side, and a card turns
                                          // to one side for the whole map.
                                          .impostorsUnder = target.view.orthographic ? kImpostorScreenSize : 0.f,
                                          .namedLevel = detail.namedLevel,
                                          .castersOnly = true});
    }
    Cull(commandList, caster.frame, _shadowViews, _shadows);
    if (_shadows.draws.indirectBuffer != nullptr)
    {
        depthRenderer.RenderIndirect(commandList, pipelines, targets, _shadows.draws);
    }
}

} // namespace Assisi::Render
