/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Runtime/ShadowCasterGather.hpp>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <span>
#include <vector>

#include <Assisi/Chiara/Profile.hpp>
#include <Assisi/Core/Assert.hpp>
#include <Assisi/ECS/WorldMatrix.hpp>
#include <Assisi/Render/MeshCuller.hpp>
#include <Assisi/Runtime/Renderer.hpp>
#include <Assisi/Runtime/SkinnedMeshPose.hpp>

namespace Assisi::Runtime
{
namespace
{
/// Whether a caster's sphere @p caster reaches into a local light's volume
/// @p light. A local light is a point with a range, so what can occlude for it
/// is what stands inside its reach.
bool SpheresTouch(const Assisi::Geometry::BoundingSphere &caster, const Assisi::Geometry::BoundingSphere &light)
{
    const glm::vec3 separation = caster.center - light.center;
    const float reach = caster.radius + light.radius;
    return glm::dot(separation, separation) <= reach * reach;
}

/// @brief Whether @p lhs draws through a pipeline class that sorts before
/// @p rhs's, or the same class and an earlier geometry.
///
/// The whole pipeline class, not the alpha test alone: the cull mode is pipeline
/// state too, so a run crossing from single- to double-sided could not coalesce
/// however identical its geometry. The key is built from the mesh id rather than
/// its address, so the ordering is the same every frame whatever the allocator
/// did.
bool ShadowCasterOrderBefore(const Assisi::Render::ShadowCaster &lhs, const Assisi::Render::ShadowCaster &rhs)
{
    const Assisi::Render::MeshPipeline lhsClass = Assisi::Render::MeshPipelineFor(lhs.alphaMasked, lhs.doubleSided);
    const Assisi::Render::MeshPipeline rhsClass = Assisi::Render::MeshPipelineFor(rhs.alphaMasked, rhs.doubleSided);
    if (lhsClass != rhsClass)
    {
        return lhsClass < rhsClass;
    }
    return lhs.geometryKey < rhs.geometryKey;
}

/// @brief Order @p casters pipeline-class first, geometry-major within a class.
///
/// A run of identical (mesh, submesh) entries then coalesces into one instanced
/// draw in every view that keeps them.
void SortShadowCasters(std::vector<Assisi::Render::ShadowCaster> &casters)
{
    ASSISI_PROFILE_SCOPE("shadow-sort");
    std::sort(casters.begin(), casters.end(), ShadowCasterOrderBefore);
}

/// @brief The same order, produced as a permutation of @p order rather than by
/// moving @p casters.
///
/// For a caller that has a second array keyed by a caster's original position —
/// the local gather's light membership — and so needs to know where each one
/// went rather than only that they are sorted.
void SortShadowCasterOrder(const std::vector<Assisi::Render::ShadowCaster> &casters, std::vector<std::uint32_t> &order)
{
    ASSISI_PROFILE_SCOPE("shadow-sort");
    std::sort(order.begin(), order.end(), [&casters](std::uint32_t lhs, std::uint32_t rhs)
              { return ShadowCasterOrderBefore(casters[lhs], casters[rhs]); });
}

/// @brief One entity's contribution to a shadow map, as it comes off one query
///        row: the geometry, its material slots, its pose, and its world bounds.
struct ShadowCasterSource
{
    const Assisi::Render::MeshBuffer &mesh;
    const MeshRenderer &meshRenderer;
    const glm::mat4 &world;
    Assisi::Geometry::BoundingSphere worldSphere;
};

/// @brief Append one caster per submesh of @p source's level @p level to @p out.
///
/// Shared by the sun's gather and the local lights' — only what decides a
/// caster's @p viewMask and @p level differs between them.
void EmitShadowCasters(const ShadowCasterSource &source, std::uint32_t viewMask, uint32_t level,
                       Assisi::Render::ShadowCasterMotion motion,
                       std::vector<Assisi::Render::ShadowCaster> &out)
{
    const Assisi::Render::MeshBuffer &mesh = source.mesh;
    const std::vector<Assisi::Geometry::SubMesh> &subMeshes = mesh.SubMeshes();
    const Assisi::Geometry::LodRange lod = LodRangeFor(mesh, level);

    for (uint32_t i = 0; i < lod.SubMeshCount; ++i)
    {
        const uint32_t submeshIndex = lod.FirstSubMesh + i;
        const Assisi::Geometry::SubMesh &subMesh = subMeshes[submeshIndex];
        // An unresolved slot casts opaquely rather than not at all: row 0 is
        // never read, because the alpha test that would read it is off.
        const Assisi::Render::Material *material = subMesh.MaterialSlot < source.meshRenderer.materials.size()
                                                       ? source.meshRenderer.materials[subMesh.MaterialSlot]
                                                       : nullptr;
        // A see-through surface casts nothing: a shadow map holds only whether
        // something blocks the light, and clear glass would shade like a wall.
        if (material != nullptr && material->IsBlended())
        {
            continue;
        }
        const bool alphaMasked = material != nullptr && material->IsAlphaMasked();
        // The same flag the mesh pass reads. A double-sided caster is a surface
        // with no interior, so the depth pass must record both of its faces; a
        // single-sided one is a closed shell whose back faces are its inside,
        // and culling them is free and correct.
        const bool doubleSided = material != nullptr && material->IsDoubleSided();
        out.push_back(
            Assisi::Render::ShadowCaster{.geometryKey = Assisi::Render::ShadowGeometryKey(mesh.Id(), submeshIndex),
                                         .vertexBuffer = mesh.VertexBuffer(),
                                         .indexBuffer = mesh.IndexBuffer(),
                                         .indexCount = subMesh.IndexCount,
                                         .startIndexLocation = mesh.IndexBase() + subMesh.IndexOffset,
                                         .baseVertexLocation = static_cast<int32_t>(mesh.VertexBase()),
                                         .model = source.world,
                                         .worldSphere = source.worldSphere,
                                         .viewMask = viewMask,
                                         .alphaMasked = alphaMasked,
                                         .doubleSided = doubleSided,
                                         .motion = motion,
                                         .materialIndex = alphaMasked ? material->Id() : 0u});
    }
}

/// @brief Calls @p visit for every live, drawable caster @p mobility lists as
/// moving — what a gather walks instead of the scene when only movers are
/// drawn anywhere.
template <typename Visit> void ForEachMovingCaster(Assisi::ECS::Scene &scene,
                                                   const Assisi::Render::ShadowCasterMobility &mobility, Visit &&visit)
{
    for (const Assisi::Render::ShadowMover &mover : mobility.Dynamic())
    {
        const Assisi::ECS::Entity entity = ShadowCasterEntity(mover.casterId);
        if (!scene.IsAlive(entity))
        {
            continue;
        }
        const Assisi::ECS::WorldMatrix *world = scene.Get<Assisi::ECS::WorldMatrix>(entity);
        const MeshRenderer *meshRenderer = scene.Get<MeshRenderer>(entity);
        if (world == nullptr || meshRenderer == nullptr)
        {
            continue;
        }
        const Assisi::Render::MeshBuffer *mesh = DrawnMesh(*meshRenderer, scene.Get<SkinnedPose>(entity));
        if (mesh != nullptr)
        {
            visit(entity, *world, *meshRenderer, *mesh);
        }
    }
}

/// @brief Calls @p visit for every entity in @p scene with a mesh to draw, with
///        the mesh it draws as.
template <typename Visit> void ForEachCaster(Assisi::ECS::Scene &scene, Visit &&visit)
{
    for (auto [entity, world, meshRenderer] : scene.Query<Assisi::ECS::WorldMatrix, MeshRenderer>())
    {
        const Assisi::Render::MeshBuffer *mesh = DrawnMesh(meshRenderer, scene.Get<SkinnedPose>(entity));
        if (mesh != nullptr)
        {
            visit(entity, world, meshRenderer, *mesh);
        }
    }
}
} // namespace

void SunShadowCasterGather::SetViews(std::span<const Assisi::Geometry::BoundingSphere> volumes,
                                     std::uint32_t stillViews, const glm::vec3 &lightDirection)
{
    _viewCount = static_cast<std::uint32_t>(std::min(volumes.size(), _volumes.size()));
    std::copy_n(volumes.begin(), _viewCount, _volumes.begin());
    _stillViews = std::min(stillViews, _viewCount);
    _lightDirection = lightDirection;
}

void SunShadowCasterGather::Clear()
{
    _result.casters.clear();
    _result.culledEntities = 0;
    _result.coarserViews = 0;
}

void SunShadowCasterGather::Gather(Assisi::ECS::Scene &scene, Assisi::Render::ShadowCasterMobility &mobility,
                                   LodSelector *lodSelector)
{
    ASSISI_PROFILE_SCOPE("shadow-gather");
    Clear();

    // The selector's views are named by the same bits these volumes are; a
    // count that disagrees would measure casters against another view's texels.
    ASSISI_ASSERT(lodSelector == nullptr || lodSelector->ShadowViewCount() == _viewCount,
                  "LodSelector::SetShadowViews must describe the views being gathered for");

    _mobility = &mobility;
    _lodSelector = lodSelector;
    const auto add = [&](Assisi::ECS::Entity entity, const Assisi::ECS::WorldMatrix &world,
                         const MeshRenderer &meshRenderer, const Assisi::Render::MeshBuffer &mesh)
                     { AddCaster(entity, Assisi::ECS::MatrixFrom(world, _frame.origin), meshRenderer, mesh); };
    if (_stillViews > 0u)
    {
        ForEachCaster(scene, add);
    }
    else
    {
        // No still layer is being rebaked, so only movers are drawn anywhere,
        // and they are the casters the mobility table already lists.
        ForEachMovingCaster(scene, mobility, add);
    }

    if (!_result.casters.empty())
    {
        SortShadowCasters(_result.casters);
    }
}

void SunShadowCasterGather::AddCaster(Assisi::ECS::Entity entity, const glm::mat4 &world,
                                      const MeshRenderer &meshRenderer, const Assisi::Render::MeshBuffer &mesh)
{
    if (!meshRenderer.castsShadows)
    {
        return;
    }
    Assisi::Render::ShadowCasterMobility &mobility = *_mobility;
    LodSelector *lodSelector = _lodSelector;

    const Assisi::Geometry::BoundingSphere worldSphere =
        Assisi::Geometry::TransformedBoundingSphere(mesh.LocalBounds(), world);

    // Swept down-light against each view's volume, once, here. The same
    // rejection made per view is one the frustum test would have reached only
    // after walking this caster again for every view and every pipeline class;
    // the mask is what turns that product into a classification, and the sweep
    // is what makes it without cutting off the casters up-light that the views
    // deliberately keep. A still caster is drawn into still layers only, and a
    // moving one over the read slices only.
    const std::uint64_t casterId = ShadowCasterId(entity);
    const bool still = !mobility.IsDynamic(casterId);
    const std::uint32_t stillBits = Assisi::Render::ShadowViewBits(_stillViews);
    const std::uint32_t allBits = Assisi::Render::ShadowViewBits(_viewCount);
    const std::uint32_t viewMask =
        Assisi::Render::ShadowCasterViewMask(worldSphere, std::span(_volumes.data(), _viewCount), _lightDirection) &
        (still ? stillBits : allBits & ~stillBits);
    if (viewMask == 0u)
    {
        ++_result.culledEntities;
        return;
    }
    if (still)
    {
        // The pose the still layers being rebaked now hold it at, which is what
        // a later start of motion has to erase it from.
        mobility.NoteBaked(Assisi::Render::ShadowMover{casterId, worldSphere});
    }

    const Assisi::Render::ShadowCasterMotion motion =
        still ? Assisi::Render::ShadowCasterMotion::Still : Assisi::Render::ShadowCasterMotion::Moving;
    const ShadowCasterSource source{mesh, meshRenderer, world, worldSphere};
    const Assisi::Geometry::BoundingSphere fromCamera{worldSphere.center - _frame.camera, worldSphere.radius};
    const uint32_t level = lodSelector != nullptr ? lodSelector->Select(entity, mesh.Lods(), fromCamera) : 0u;
    if (lodSelector == nullptr || mesh.Lods().size() <= 1u)
    {
        EmitShadowCasters(source, viewMask, level, motion, _result.casters);
        return;
    }

    // One copy a level, each masked to the views that draw it, so every view's
    // list still holds the entity exactly once.
    _levelViews.assign(mesh.Lods().size(), 0u);
    for (std::uint32_t left = viewMask; left != 0u; left &= left - 1u)
    {
        const std::uint32_t view = static_cast<std::uint32_t>(std::countr_zero(left));
        const std::uint32_t drawn = lodSelector->ShadowLevel(entity, mesh.Lods(), fromCamera, level, view);
        _levelViews[drawn] |= 1u << view;
        _result.coarserViews += drawn > level ? 1u : 0u;
    }
    for (std::uint32_t drawn = 0; drawn < _levelViews.size(); ++drawn)
    {
        if (_levelViews[drawn] != 0u)
        {
            EmitShadowCasters(source, _levelViews[drawn], drawn, motion, _result.casters);
        }
    }
}

void GatherShadowMovers(Assisi::ECS::Scene &scene, std::span<const Assisi::ECS::Entity> changed,
                        const glm::dvec3 &origin, std::vector<Assisi::Render::ShadowMover> &out)
{
    ASSISI_PROFILE_SCOPE("shadow-movers");

    out.clear();
    for (const Assisi::ECS::Entity entity : changed)
    {
        const MeshRenderer *meshRenderer = scene.Get<MeshRenderer>(entity);
        const Assisi::ECS::WorldMatrix *world = scene.Get<Assisi::ECS::WorldMatrix>(entity);
        if (meshRenderer == nullptr || world == nullptr || !meshRenderer->castsShadows)
        {
            continue; // it moved, but nothing it does reaches a shadow map
        }
        const SkinnedPose *skinned = scene.Get<SkinnedPose>(entity);
        const Assisi::Render::MeshBuffer *mesh = DrawnMesh(*meshRenderer, skinned);
        if (mesh == nullptr)
        {
            continue;
        }
        const glm::mat4 matrix = Assisi::ECS::MatrixFrom(*world, origin);
        const std::uint64_t poseHash = skinned != nullptr
                                           ? Assisi::Render::ShadowPoseHash(matrix, skinned->paletteHash)
                                           : Assisi::Render::ShadowPoseHash(matrix);
        out.push_back(Assisi::Render::ShadowMover{
                ShadowCasterId(entity), Assisi::Geometry::TransformedBoundingSphere(mesh->LocalBounds(), matrix),
                poseHash});
    }
}

void LocalShadowCasterGather::Reset(std::uint32_t lightCount)
{
    _casters.clear();
    _reachedLights.clear();
    _casterStart.assign(1, 0u);
    _lightCount = lightCount;
    _culledEntities = 0;

    _index.Clear();
    _index.start.assign(lightCount + 1u, 0u);
}

void LocalShadowCasterGather::Gather(Assisi::ECS::Scene &scene,
                                     std::span<const Assisi::Geometry::BoundingSphere> lightVolumes,
                                     std::span<const std::uint8_t> stillRequests,
                                     Assisi::Render::ShadowCasterMobility &mobility, LodSelector *lodSelector)
{
    ASSISI_PROFILE_SCOPE("local-shadow-gather");

    Reset(static_cast<std::uint32_t>(lightVolumes.size()));
    if (lightVolumes.empty())
    {
        return;
    }
    _lightVolumes = lightVolumes;
    // A list that does not line up with the lights cannot say which of them
    // rest, so every one of them is taken to want its still casters.
    const bool requestsFit = stillRequests.size() == lightVolumes.size();
    _rebakingLights.clear();
    for (std::uint32_t light = 0; light < lightVolumes.size(); ++light)
    {
        if (!requestsFit || stillRequests[light] != 0u)
        {
            _rebakingLights.push_back(light);
        }
    }

    _mobility = &mobility;
    _lodSelector = lodSelector;
    const auto add = [&](Assisi::ECS::Entity entity, const Assisi::ECS::WorldMatrix &world,
                         const MeshRenderer &meshRenderer, const Assisi::Render::MeshBuffer &mesh)
                     { AddCaster(entity, Assisi::ECS::MatrixFrom(world, _frame.origin), meshRenderer, mesh); };
    if (!_rebakingLights.empty())
    {
        ForEachCaster(scene, add);
        return;
    }

    // Every light rests, so only the movers are drawn anywhere, and they are
    // the casters the mobility table already lists. Walking the scene to find
    // them again is the cost of every resting caster, paid to discard it.
    ForEachMovingCaster(scene, mobility, add);
}

void LocalShadowCasterGather::AddCaster(Assisi::ECS::Entity entity, const glm::mat4 &world,
                                        const MeshRenderer &meshRenderer, const Assisi::Render::MeshBuffer &mesh)
{
    if (!meshRenderer.castsShadows)
    {
        return;
    }
    Assisi::Render::ShadowCasterMobility &mobility = *_mobility;
    LodSelector *lodSelector = _lodSelector;

    const std::uint64_t casterId = ShadowCasterId(entity);
    const Assisi::Render::ShadowCasterMotion motion = mobility.IsDynamic(casterId)
                                                          ? Assisi::Render::ShadowCasterMotion::Moving
                                                          : Assisi::Render::ShadowCasterMotion::Still;
    const bool still = motion == Assisi::Render::ShadowCasterMotion::Still;

    const Assisi::Geometry::BoundingSphere worldSphere =
        Assisi::Geometry::TransformedBoundingSphere(mesh.LocalBounds(), world);

    // Recorded per caster rather than per light because the atlas's rows index
    // the *sorted* caster span, and the sort has not happened yet.
    std::vector<std::uint32_t> &reached = _reachedLights;

    // A plain sphere-sphere test, and no sweep: a local light is a point with a
    // range, so what can occlude for it is what stands inside its reach. The
    // sun's gather sweeps down-light because the sun has no position to be
    // inside of. A still caster is tested only against the lights rebaking
    // this frame, since those are the only rows that draw still casters.
    const std::size_t firstReach = reached.size();
    if (still)
    {
        for (const std::uint32_t light : _rebakingLights)
        {
            if (SpheresTouch(worldSphere, _lightVolumes[light]))
            {
                reached.push_back(light);
            }
        }
    }
    else
    {
        for (std::uint32_t light = 0; light < _lightVolumes.size(); ++light)
        {
            if (SpheresTouch(worldSphere, _lightVolumes[light]))
            {
                reached.push_back(light);
            }
        }
    }
    if (reached.size() == firstReach)
    {
        ++_culledEntities;
        return;
    }

    if (still)
    {
        // A still caster stands where a still layer holds it, by definition: it
        // has not been written since it was baked, or it would be moving.
        // Recorded here rather than at the bake because this is where the
        // sphere is already in hand. Only a caster reaching a light that
        // rebakes is recorded, and that is every caster a bake can draw; one
        // left unrecorded this frame has not moved since whatever recorded it.
        mobility.NoteBaked(Assisi::Render::ShadowMover{casterId, worldSphere});
    }

    // One row per emitted caster, not per entity: a mesh's submeshes are
    // separate casters and each needs its own row, and they all reach exactly
    // the lights the entity's sphere did.
    const std::size_t before = _casters.size();
    const ShadowCasterSource source{mesh, meshRenderer, world, worldSphere};
    const Assisi::Geometry::BoundingSphere fromCamera{worldSphere.center - _frame.camera, worldSphere.radius};
    const uint32_t level = lodSelector != nullptr ? lodSelector->Select(entity, mesh.Lods(), fromCamera) : 0u;
    EmitShadowCasters(source, ~0u, level, motion, _casters);
    const std::size_t reachCount = reached.size() - firstReach;
    for (std::size_t emitted = before; emitted < _casters.size(); ++emitted)
    {
        if (emitted != before)
        {
            // Grown first and copied by position: inserting a range of the
            // vector into itself is undefined.
            const std::size_t at = reached.size();
            reached.resize(at + reachCount);
            std::copy_n(reached.begin() + static_cast<std::ptrdiff_t>(firstReach), reachCount,
                        reached.begin() + static_cast<std::ptrdiff_t>(at));
        }
        _casterStart.push_back(static_cast<std::uint32_t>(reached.size()));
    }
}

void LocalShadowCasterGather::BuildIndex()
{
    ASSISI_PROFILE_SCOPE("local-shadow-index");

    _index.start.assign(_lightCount + 1u, 0u);
    if (_casters.empty())
    {
        _index.caster.clear();
        return;
    }

    // The sort moves casters, and the rows name them by position — so the
    // membership is carried through it rather than read after it. Sorting an
    // index and permuting alongside would be the same work with a second array
    // to keep in step.
    _order.resize(_casters.size());
    for (std::uint32_t i = 0; i < _order.size(); ++i)
    {
        _order[i] = i;
    }
    SortShadowCasterOrder(_casters, _order);

    // Count first, then fill: a row's length is known before anything is placed,
    // so the whole index is two linear passes and no growth.
    for (const std::uint32_t caster : _order)
    {
        for (std::uint32_t entry = _casterStart[caster]; entry < _casterStart[caster + 1u]; ++entry)
        {
            ++_index.start[_reachedLights[entry] + 1u];
        }
    }
    for (std::size_t light = 1; light < _index.start.size(); ++light)
    {
        _index.start[light] += _index.start[light - 1u];
    }

    _cursor.assign(_index.start.begin(), _index.start.end() - 1);
    _index.caster.resize(_index.start.back());
    _sorted.clear();
    _sorted.reserve(_casters.size());
    for (std::uint32_t sortedIndex = 0; sortedIndex < _order.size(); ++sortedIndex)
    {
        const std::uint32_t original = _order[sortedIndex];
        _sorted.push_back(_casters[original]);
        for (std::uint32_t entry = _casterStart[original]; entry < _casterStart[original + 1u]; ++entry)
        {
            _index.caster[_cursor[_reachedLights[entry]]++] = sortedIndex;
        }
    }
    _casters.swap(_sorted);
}

} // namespace Assisi::Runtime
