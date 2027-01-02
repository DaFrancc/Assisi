/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/ECS/Scene.hpp>
#include <Assisi/Runtime/Renderer.hpp>

#include <algorithm>
#include <cstddef>
#include <span>
#include <vector>

#include <Assisi/ECS/BlueprintMember.hpp>
#include <Assisi/ECS/WorldMatrix.hpp>
#include <Assisi/Geometry/Bounds.hpp>
#include <Assisi/Render/DrawItem.hpp>
#include <Assisi/Render/Frustum.hpp>
#include <Assisi/Render/GpuMarker.hpp>
#include <Assisi/Render/MeshCuller.hpp>
#include <Assisi/Render/Sway.hpp>
#include <Assisi/Runtime/Components.hpp>
#include <Assisi/Runtime/SkinnedMeshPose.hpp>

namespace Assisi::Runtime
{
Assisi::Geometry::LodRange LodRangeFor(const Assisi::Render::MeshBuffer &mesh, uint32_t level)
{
    const std::vector<Assisi::Geometry::LodRange> &lods = mesh.Lods();
    if (lods.empty())
    {
        return Assisi::Geometry::LodRange{0, static_cast<uint32_t>(mesh.SubMeshes().size())};
    }
    return lods[std::min<std::size_t>(level, lods.size() - 1u)];
}

namespace
{
/// The GPU timers DrawScene opens, which the prepass's APASS declares: the GPU
/// path's cull, then the draws, which are the depth prepass.
constexpr const char *kCullTimer = "cull-dispatch";
constexpr const char *kPrepassTimer = "depth-prepass";

/// Whether @p entity's mesh is left out for its own camera, of @p viewerInstance.
bool HiddenFromViewer(const Assisi::ECS::Scene &scene, Assisi::ECS::Entity entity, const MeshRenderer &meshRenderer,
                      Assisi::ECS::InstanceId viewerInstance)
{
    if (!meshRenderer.hiddenFromOwnCamera || !viewerInstance.IsValid())
    {
        return false;
    }
    const Assisi::ECS::BlueprintMember *member = scene.Get<Assisi::ECS::BlueprintMember>(entity);
    return member != nullptr && member->instanceId == viewerInstance;
}

/// How the wind moves one mesh of the scene, and the farthest it does.
struct MeshSway
{
    Assisi::Render::InstanceSway instance;
    float reach = 0.f;
};

/// @p mesh's, placed by @p world. @p amount is its MeshRenderer's.
MeshSway SwayOf(const Assisi::Render::SwayView *view, const Assisi::Render::MeshBuffer &mesh, const glm::mat4 &world,
                float amount)
{
    if (view == nullptr || !mesh.HasWind())
    {
        return MeshSway{};
    }
    const glm::vec3 foot(world[3]);
    const float height = Assisi::Geometry::TransformedAabb(mesh.LocalAabb(), world).max.y - foot.y;
    const Assisi::Render::Swing swing = Assisi::Render::SwingAt(*view, foot, height, amount);
    return MeshSway{
        .instance = {.swing = Assisi::Render::PackSwing(swing), .windOffset = mesh.WindBase() - mesh.VertexBase()},
        .reach = Assisi::Render::SwayReach(swing)};
}

/// Whether any of @p mesh, placed by @p world within @p worldSphere, may be in
/// view while the wind moves it up to @p reach.
bool InView(const Assisi::Render::Frustum &frustum, const Assisi::Render::MeshBuffer &mesh, const glm::mat4 &world,
            Assisi::Geometry::BoundingSphere worldSphere, float reach)
{
    // The cheap sphere reject (one point transform + a scalar) throws out most
    // off-screen meshes, then the tighter AABB refine catches ones the sphere's
    // isotropic radius kept but the box excludes. Both are conservative — nothing
    // visible is ever culled; the AABB just wastes fewer draws on flat/elongated
    // meshes.
    worldSphere.radius += reach;
    if (!frustum.IntersectsSphere(worldSphere))
    {
        return false;
    }
    Assisi::Geometry::Aabb box = Assisi::Geometry::TransformedAabb(mesh.LocalAabb(), world);
    box.min -= reach;
    box.max += reach;
    return frustum.IntersectsAabb(box);
}

/// Whether any of @p meshRenderer's slots holds a see-through material.
bool HasBlendedMaterial(const MeshRenderer &meshRenderer)
{
    return std::ranges::any_of(meshRenderer.materials, [](const Assisi::Render::Material *material)
                               { return material != nullptr && material->IsBlended(); });
}

/// How far @p worldSphere's centre is from the camera @p view looks from.
float CentreDistance(const glm::mat4 &view, const Assisi::Geometry::BoundingSphere &worldSphere)
{
    return glm::length(glm::vec3(view * glm::vec4(worldSphere.center, 1.f)));
}

/// One mesh of the scene that is in view.
struct DrawnInstance
{
    const Assisi::Render::MeshBuffer *mesh = nullptr;
    const MeshRenderer *renderer = nullptr;
    glm::mat4 model{1.f};
    Assisi::Render::InstanceSway sway;
    uint16_t depth = 0; ///< Its centre's, quantized for the sort key.
};

/// The material of @p instance's @p subMesh, or null where none is resolved,
/// which is skipped rather than guessed at.
const Assisi::Render::Material *MaterialOf(const DrawnInstance &instance, const Assisi::Geometry::SubMesh &subMesh)
{
    const uint32_t slot = subMesh.MaterialSlot;
    return slot < instance.renderer->materials.size() ? instance.renderer->materials[slot] : nullptr;
}

/// Appends what of @p instance's @p level is not see-through. @p fade is
/// DrawItem::fade's.
void AppendSolidItems(const DrawnInstance &instance, uint32_t level, float fade,
                      std::vector<Assisi::Render::DrawItem> &items)
{
    const Assisi::Geometry::LodRange lod = LodRangeFor(*instance.mesh, level);
    for (uint32_t i = 0; i < lod.SubMeshCount; ++i)
    {
        const uint32_t submeshIndex = lod.FirstSubMesh + i;
        const Assisi::Render::Material *material = MaterialOf(instance, instance.mesh->SubMeshes()[submeshIndex]);
        if (material == nullptr || material->IsBlended())
        {
            continue;
        }
        const Assisi::Render::MeshPipeline pipeline =
            fade != 0.f ? Assisi::Render::MaskedPipeline(material->Pipeline()) : material->Pipeline();
        items.push_back(Assisi::Render::DrawItem{
            .sortKey = Assisi::Render::MakeOpaqueSortKey(pipeline, material->Id(), instance.mesh->Id(), instance.depth),
            .mesh = instance.mesh,
            .submeshIndex = submeshIndex,
            .castsShadows = instance.renderer->castsShadows,
            .material = material,
            .model = instance.model,
            .fade = fade,
            .sway = instance.sway});
    }
}

/// Appends what of @p instance's @p level is see-through, which changes level in
/// one step: it is drawn over what is behind it, and has no pixels to share.
void AppendBlendedLevel(const DrawnInstance &instance, uint32_t level, float centreDistance,
                        std::vector<Assisi::Render::DrawItem> &items)
{
    const Assisi::Geometry::LodRange lod = LodRangeFor(*instance.mesh, level);
    for (uint32_t i = 0; i < lod.SubMeshCount; ++i)
    {
        const uint32_t submeshIndex = lod.FirstSubMesh + i;
        const Assisi::Render::Material *material = MaterialOf(instance, instance.mesh->SubMeshes()[submeshIndex]);
        if (material != nullptr && material->IsBlended())
        {
            items.push_back(Assisi::Render::DrawItem{.sortKey = Assisi::Render::MakeBlendedSortKey(centreDistance),
                                                     .mesh = instance.mesh,
                                                     .submeshIndex = submeshIndex,
                                                     .castsShadows = false,
                                                     .material = material,
                                                     .model = instance.model,
                                                     .sway = instance.sway});
        }
    }
}

/// What the GPU path leaves to the CPU: the see-through submeshes of one
/// entity, which the cull pass skips because they must be sorted. Culled and
/// given a level here, as the CPU path does.
void AppendBlendedItems(const DrawSceneParams &params, const Assisi::Render::Frustum &frustum,
                        Assisi::ECS::Entity entity, const Assisi::Render::MeshBuffer *mesh, const glm::mat4 &world,
                        const MeshRenderer &meshRenderer)
{
    const Assisi::Geometry::BoundingSphere worldSphere =
        Assisi::Geometry::TransformedBoundingSphere(mesh->LocalBounds(), world);
    const MeshSway sway = SwayOf(params.sway, *mesh, world, meshRenderer.sway);
    if (params.frustumCulling && !InView(frustum, *mesh, world, worldSphere, sway.reach))
    {
        return;
    }
    const uint32_t level =
        params.lodSelector != nullptr ? params.lodSelector->Select(entity, mesh->Lods(), worldSphere) : 0u;
    AppendBlendedLevel(DrawnInstance{.mesh = mesh, .renderer = &meshRenderer, .model = world, .sway = sway.instance},
                       level, CentreDistance(params.view, worldSphere), *params.blendedItems);
}

// GPU-driven cull path. Instead of culling + emitting + sorting draws on the CPU,
// gather every mesh entity into the culler's host tables (deduping meshes into a
// descriptor table), let the compute pass frustum-cull, select each survivor's
// LOD level and build the indirect commands + per-instance records on the GPU,
// then issue one drawIndexedIndirect. The CPU still iterates the ECS to build the
// tables (the cull and selection *math* is what moved to the GPU). @p frustum's
// planes drive the GPU test.
//
// The CPU names a level wherever one is named — a viewport force, the pin on one
// instance, selection off — and a frame with no view to measure in is LOD0, as it
// is on the CPU path. Everything else the pass measures.
DrawStats DrawSceneGpu(const DrawSceneParams &params, const Assisi::Render::Frustum &frustum)
{
    Assisi::ECS::Scene &scene = params.scene;
    Assisi::Render::CullTableBuilder &builder = *params.cullBuilder;
    const LodSelector *lodSelector = params.lodSelector;

    DrawStats stats;

    // No selector at all is LOD0, what the path drew before selection existed.
    const bool canMeasure = lodSelector != nullptr && lodSelector->View().tanHalfFovY > 0.f;

    // The ECS walk the dirty-tracked object mirror exists to delete; its own
    // profile slice is the before/after measurement for it.
    const Assisi::Render::MeshBuffer *anyMesh = nullptr;
    {
        ASSISI_PROFILE_SCOPE("cull-gather");
        builder.Reset(canMeasure ? lodSelector->Settings().fade : 0.f);
        for (auto [entity, worldMatrix, meshRenderer] : scene.Query<Assisi::ECS::WorldMatrix, MeshRenderer>())
        {
            const glm::mat4 world = Assisi::ECS::MatrixFrom(worldMatrix, params.origin);
            const Assisi::Render::MeshBuffer *mesh = DrawnMesh(meshRenderer, scene.Get<SkinnedPose>(entity));
            if (mesh == nullptr || HiddenFromViewer(scene, entity, meshRenderer, params.viewerInstance))
            {
                continue;
            }
            anyMesh = mesh; // any mesh identifies the shared arena's vertex/index buffers (single arena)
            const int32_t named = lodSelector != nullptr ? lodSelector->NamedLevelFor(entity) : 0;
            const uint32_t level = named >= 0     ? static_cast<uint32_t>(named)
                                   : canMeasure ? Assisi::Render::kMeasureLod
                                                : 0u;
            builder.AddInstance(mesh, world,
                                std::span<const Assisi::Render::Material *const>(meshRenderer.materials.data(),
                                                                                 meshRenderer.materials.size()),
                                level, SwayOf(params.sway, *mesh, world, meshRenderer.sway).instance);
            if (params.blendedItems != nullptr && HasBlendedMaterial(meshRenderer))
            {
                AppendBlendedItems(params, frustum, entity, mesh, world, meshRenderer);
            }
        }
    }

    {
        ASSISI_PROFILE_SCOPE("cull-finalize");
        builder.Finalize(); // build the per-batch draw templates from the gathered tables
    }

    const Assisi::Render::CullTables &tables = builder.Tables();
    if (tables.Empty() || anyMesh == nullptr)
    {
        return stats; // nothing to draw
    }

    {
        // Recording the compute dispatch, not running it — the cull's real cost is
        // GPU-side. A CPU spike here means buffer uploads, not culling.
        params.recorder.Begin(kCullTimer);
        Assisi::Render::CullView view{.frustumPlanes = frustum.Planes()};
        if (lodSelector != nullptr)
        {
            view.cameraPosition = lodSelector->View().cameraPosition;
            view.tanHalfFovY = lodSelector->View().tanHalfFovY;
            view.lodBias = lodSelector->Settings().bias;
        }
        params.culler->Cull(params.recorder.CommandList(), view, tables, params.frustumCulling);
    }

    Assisi::Render::IndirectDrawInputs inputs;
    inputs.instanceBuffer = params.culler->InstanceBuffer();
    inputs.indirectBuffer = params.culler->IndirectBuffer();
    inputs.vertexBuffer = anyMesh->VertexBuffer();
    inputs.indexBuffer = anyMesh->IndexBuffer();
    std::ranges::copy(params.culler->CommandCounts(), std::begin(inputs.commandCounts));

    Assisi::Render::MeshPass::SubmitStats submitStats;
    {
        params.recorder.Begin(kPrepassTimer);
        const Assisi::Render::RenderFrame frame = params.recorder.Frame(params.target);
        ASSISI_PROFILE_GPU_SCOPE(frame.commandList, "submit-indirect");
        submitStats = params.meshPass.SubmitIndirect(frame, inputs, Assisi::Render::MeshPassStage::DepthPrepass);
    }

    // Survivor tallies read back from the GPU (a few frames stale). Identical
    // (mesh,submesh) instances coalesce into one instanced draw, so `batches` is
    // the live batch count (falls well below drawnItems).
    stats.drawnItems = params.culler->SurvivorInstanceCount();
    stats.culledMeshes = params.culler->CulledObjectCount();
    stats.batches = params.culler->SurvivorBatchCount();
    stats.drawCalls = submitStats.drawCalls;
    static_assert(Assisi::Render::kCullLodBuckets == kMaxReportedLods, "the GPU tally fills DrawStats::lodInstances");
    std::ranges::copy(params.culler->SurvivorLodCounts(), stats.lodInstances.begin());
    return stats;
}

/// DrawScene but for sorting what it gathered for the blended pass.
DrawStats DrawAndGather(const DrawSceneParams &params)
{
    Assisi::ECS::Scene &scene = params.scene;
    const Assisi::Render::MeshPass &meshPass = params.meshPass;
    const glm::mat4 &view = params.view;

    const glm::mat4 viewProjection = params.projection * view;

    // Cull each mesh's world-space bounding sphere against the view frustum before
    // emitting its submeshes, so off-screen geometry costs a matrix-times-point and
    // six dot products instead of any draw work.
    const Assisi::Render::Frustum frustum = Assisi::Render::Frustum::FromViewProjection(viewProjection);

    // GPU-driven path (stage F1): the compute cull replaces this CPU extract/sort.
    // Falls back to the CPU path if the culler/builder aren't wired or ready.
    if (params.gpuCulling && params.culler != nullptr && params.cullBuilder != nullptr && params.culler->IsValid())
    {
        return DrawSceneGpu(params, frustum);
    }

    DrawStats stats;
    std::vector<Assisi::Render::DrawItem> items;

    // The CPU cull + emit. Read against render/culled-meshes: this walks every
    // mesh entity, and only the survivors reach `draw-sort`.
    {
        ASSISI_PROFILE_SCOPE("draw-extract");
        for (auto [entity, worldMatrix, meshRenderer] : scene.Query<Assisi::ECS::WorldMatrix, MeshRenderer>())
        {
            const glm::mat4 world = Assisi::ECS::MatrixFrom(worldMatrix, params.origin);
            const Assisi::Render::MeshBuffer *mesh = DrawnMesh(meshRenderer, scene.Get<SkinnedPose>(entity));
            if (mesh == nullptr || HiddenFromViewer(scene, entity, meshRenderer, params.viewerInstance))
            {
                continue;
            }

            const Assisi::Geometry::BoundingSphere worldSphere =
                Assisi::Geometry::TransformedBoundingSphere(mesh->LocalBounds(), world);

            const MeshSway sway = SwayOf(params.sway, *mesh, world, meshRenderer.sway);
            if (params.frustumCulling && !InView(frustum, *mesh, world, worldSphere, sway.reach))
            {
                ++stats.culledMeshes;
                continue;
            }

            // One depth for the whole mesh (its center's view-space distance). All its
            // submeshes share it — they sort together by mesh anyway; the depth field
            // only orders distinct meshes front-to-back within a material run.
            const glm::vec3 centerWorld = glm::vec3(world * glm::vec4(mesh->LocalBounds().center, 1.f));
            const float viewDistance = -(view * glm::vec4(centerWorld, 1.f)).z; // camera looks down -Z
            const uint16_t depth = Assisi::Render::QuantizeDepthFrontToBack(viewDistance, params.nearZ, params.farZ);
            // See-through surfaces sort by the distance itself rather than its
            // depth along the view, so turning the camera never reorders them.
            const float centreDistance = CentreDistance(view, worldSphere);

            // The same call the shadow gathers make for this instance, so the
            // shadow is cast by the silhouette on screen.
            const uint32_t level =
                params.lodSelector != nullptr
                    ? params.lodSelector->Select(entity, mesh->Lods(), worldSphere)
                    : 0u;

            const float share = params.lodSelector != nullptr
                                    ? params.lodSelector->FadeShare(entity, mesh->Lods(), worldSphere, level)
                                    : 1.f;
            const bool fading = share < 1.f;
            const std::size_t itemsBefore = items.size();
            const std::size_t blendedBefore = params.blendedItems != nullptr ? params.blendedItems->size() : 0u;

            const DrawnInstance instance{
                .mesh = mesh, .renderer = &meshRenderer, .model = world, .sway = sway.instance, .depth = depth};
            AppendSolidItems(instance, level, fading ? share : 0.f, items);
            if (fading)
            {
                AppendSolidItems(instance, level + 1u, -share, items);
            }
            if (params.blendedItems != nullptr)
            {
                AppendBlendedLevel(instance, level, centreDistance, *params.blendedItems);
            }

            // An instance whose every slot went unresolved drew nothing, at no level.
            const std::size_t blendedAfter = params.blendedItems != nullptr ? params.blendedItems->size() : 0u;
            if (items.size() > itemsBefore || blendedAfter > blendedBefore)
            {
                ++stats.lodInstances[std::min<std::size_t>(level, kMaxReportedLods - 1u)];
            }
        }
    }

    // Material/mesh-major, front-to-back within a run. Off = query order (A/B: the
    // image is identical, the bind counts differ). std::sort is not stable, but the
    // sort key is a total order over what matters, so stability is irrelevant.
    if (params.sortDraws)
    {
        // Its own slice, not folded into draw-extract: `sortDraws` turns exactly
        // this half off, so the A/B reads as a slice appearing or not.
        ASSISI_PROFILE_SCOPE("draw-sort");
        std::sort(items.begin(), items.end(),
                  [](const Assisi::Render::DrawItem &lhs, const Assisi::Render::DrawItem &rhs)
                  { return lhs.sortKey < rhs.sortKey; });
    }

    Assisi::Render::MeshPass::SubmitStats submitStats;
    {
        params.recorder.Begin(kPrepassTimer);
        const Assisi::Render::RenderFrame frame = params.recorder.Frame(params.target);
        ASSISI_PROFILE_GPU_SCOPE(frame.commandList, "draw-submit");
        submitStats = meshPass.Submit(frame, items, Assisi::Render::MeshPassStage::DepthPrepass);
    }

    stats.drawnItems = submitStats.instances;
    stats.batches = submitStats.batches;
    stats.drawCalls = submitStats.drawCalls;
    return stats;
}
} // namespace

DrawStats DrawScene(const DrawSceneParams &params)
{
    if (params.blendedItems != nullptr)
    {
        params.blendedItems->clear();
    }
    const DrawStats stats = DrawAndGather(params);
    if (params.blendedItems != nullptr)
    {
        std::ranges::stable_sort(*params.blendedItems, {}, &Assisi::Render::DrawItem::sortKey);
    }
    return stats;
}

} // namespace Assisi::Runtime
