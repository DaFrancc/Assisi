/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/PlacedMeshes.hpp>

#include <Assisi/Geometry/MeshData.hpp>
#include <Assisi/Render/Impostor.hpp>
#include <Assisi/Render/MeshBuffer.hpp>

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cstddef>
#include <utility>

namespace Assisi::Render
{
namespace
{

GpuPlacement PackPlacement(const Geometry::Placement &placement, glm::vec2 corner, uint32_t firstKind)
{
    const glm::quat &rotation = placement.rotation;
    return GpuPlacement{.position = placement.position - glm::vec3(corner.x, 0.f, corner.y),
                        .size = placement.size,
                        .rotation = glm::uvec2(glm::packSnorm2x16(glm::vec2(rotation.x, rotation.y)),
                                               glm::packSnorm2x16(glm::vec2(rotation.z, rotation.w))),
                        .kind = firstKind + placement.kind,
                        .hidden = 0u};
}

/// Around @p placement drawn as @p kind, from the list's origin.
Geometry::BoundingSphere BoundsAt(const Geometry::Placement &placement, const GpuPlacedKind &kind)
{
    const glm::vec3 centre = placement.rotation * (glm::vec3(kind.sphere) * placement.size);
    return Geometry::BoundingSphere{placement.position + centre, kind.sphere.w * placement.size};
}

/// GpuPlacement::hidden for a copy that was hidden and may no longer be, while
/// UpdateHidden works out which changed. Never left in the tables.
constexpr uint32_t kMaybeShown = 2u;

/// How much wider than measured a square's range of sizes is taken to be. The
/// shader measures each copy in single precision by another route, and one that
/// landed on a level with no room for it would write over another's.
constexpr float kSizeMargin = 1.01f;

/// The levels copies of one kind in one square may draw at: from first up to
/// but not including end, of the kind's own or the impostor after them.
struct LevelRange
{
    uint32_t first = 0u;
    uint32_t end = 0u;
};

/// Its own levels, and then the impostor's.
struct ReachableRanges
{
    LevelRange own;
    LevelRange impostor;
};

/// placed_cull.comp's levelFor.
uint32_t LevelFor(std::span<const GpuPlacedLevel> levels, float biasedSize)
{
    for (uint32_t level = 0u; level < levels.size(); ++level)
    {
        if (biasedSize >= levels[level].screenSizeThreshold)
        {
            return level;
        }
    }
    return static_cast<uint32_t>(levels.size()) - 1u;
}

/// A sphere's diameter as a fraction of the screen's height, at most 1.
float ScreenSize(float radius, float distance, float tanHalfFovY)
{
    return distance <= radius ? 1.f : std::min(radius / (distance * tanHalfFovY), 1.f);
}

/// How far off a copy @p distance from the eye is taken to be for its level.
float MeasuredDistance(const PlacedView &view, float distance)
{
    return std::max(distance - view.cameraMoves, view.readFrom);
}

/// The levels placed_cull.comp could pick in @p view for copies @p held of
/// @p kind, whose own levels are @p levels, standing in @p box.
ReachableRanges ReachableLevels(const PlacedView &view, const GpuPlacedKind &kind,
                                std::span<const GpuPlacedLevel> levels, const PlacedTables::KindCount &held,
                                const Geometry::Aabb &box)
{
    const uint32_t last = static_cast<uint32_t>(levels.size()) - 1u;
    if (view.namedLevel != kMeasurePlacedLevel)
    {
        const uint32_t named = std::min(view.namedLevel, last);
        return ReachableRanges{.own = {named, named + 1u}, .impostor = {}};
    }
    uint32_t finest = 0u;
    uint32_t coarsest = 0u;
    ReachableRanges ranges;
    if (view.tanHalfFovY > 0.f)
    {
        const float nearest = MeasuredDistance(view, glm::distance(view.eye, glm::clamp(view.eye, box.min, box.max)));
        const float farthest =
            MeasuredDistance(view, glm::length(glm::max(glm::abs(box.min - view.eye), glm::abs(box.max - view.eye))));
        const float largest = view.lodBias * ScreenSize(held.largest, nearest, view.tanHalfFovY) * kSizeMargin;
        // A copy near a change is drawn as what it would be a little smaller, too.
        float smallest = view.lodBias * ScreenSize(held.smallest, farthest, view.tanHalfFovY) /
                         (kSizeMargin * (1.f + view.fadeStretch));
        if (kind.traits.Has(PlacedKindTrait::Impostor) && smallest < view.impostorsUnder)
        {
            const uint32_t card = static_cast<uint32_t>(levels.size());
            ranges.impostor = LevelRange{card, card + 1u};
            if (largest < view.impostorsUnder)
            {
                return ranges;
            }
            smallest = view.impostorsUnder / kSizeMargin;
        }
        finest = LevelFor(levels, largest);
        coarsest = LevelFor(levels, smallest);
    }
    if (view.shadowExtent > 0.f)
    {
        coarsest = std::min(coarsest + 1u, last);
        finest = kind.traits.Has(PlacedKindTrait::Cutout) ? std::min(finest + 1u, last) : finest;
    }
    ranges.own = LevelRange{finest, coarsest + 1u};
    return ranges;
}

GpuPlacedView PackView(const PlacedView &view, uint32_t firstCommand)
{
    return GpuPlacedView{.planes = view.frustum.Planes(),
                         .eye = glm::vec4(view.eye, view.tanHalfFovY),
                         .lod = glm::vec4(view.lodBias, view.shadowExtent, view.impostorsUnder, view.fadeStretch),
                         .firstCommand = firstCommand,
                         .namedLevel = view.namedLevel,
                         .castersOnly = view.castersOnly ? 1u : 0u,
                         .kept = glm::vec4(view.cameraMoves, view.readFrom, 0.f, 0.f),
                         .gusts = view.sway != nullptr ? view.sway->gusts : GustConstants{},
                         .sway = glm::vec4(view.sway != nullptr ? view.sway->radius : 0.f, 0.f, 0.f, 0.f)};
}

/// Adds the runs of @p square, whose corner is at @p corner from the view.
void AddRuns(const PlacedTables::Square &square, glm::vec3 corner, uint32_t view, std::vector<GpuPlacedRun> &runs)
{
    for (uint32_t done = 0u; done < square.placementCount; done += kPlacedRunLength)
    {
        runs.push_back(GpuPlacedRun{.corner = corner,
                                    .firstPlacement = square.firstPlacement + done,
                                    .placementCount = std::min(kPlacedRunLength, square.placementCount - done),
                                    .view = view});
    }
}

} // namespace

PlacedTables::ModelKey PlacedTables::KeyOf(const PlacedModel &model)
{
    ModelKey key{.materials = model.materials, .drawn = model.mesh != nullptr, .castsShadows = model.castsShadows};
    if (model.mesh != nullptr)
    {
        key.mesh = model.mesh->Id();
        key.vertexBase = model.mesh->VertexBase();
        key.indexBase = model.mesh->IndexBase();
        key.impostor = model.impostor != nullptr ? model.impostor->card.Id() : 0u;
        key.windBase = model.mesh->WindBase();
        key.sway = model.sway;
    }
    return key;
}

bool PlacedTables::Describe(const PlacedFrame &frame) const
{
    return std::ranges::equal(_bodies, frame.bodies,
                              [](const Body &held, const PlacedBody &body)
                              {
                                  return held.list == body.list &&
                                         std::ranges::equal(held.models, body.models, {}, {}, &PlacedTables::KeyOf);
                              });
}

void PlacedTables::Build(const PlacedFrame &frame)
{
    _bodies.clear();
    _placements.clear();
    _kinds.clear();
    _levels.clear();
    _batches.clear();
    _squares.clear();
    _kindCounts.clear();
    _draws.clear();
    for (const PlacedBody &source : frame.bodies)
    {
        Body body{.list = source.list,
                  .models = {},
                  .hidden = std::vector<uint32_t>(source.hidden.begin(), source.hidden.end()),
                  .firstPlacement = static_cast<uint32_t>(_placements.size()),
                  .firstKind = static_cast<uint32_t>(_kinds.size())};
        for (const PlacedModel &model : source.models)
        {
            body.models.push_back(KeyOf(model));
            AddKind(model);
        }
        // A list may name kinds nobody gave a model; they draw nothing.
        _kinds.resize(body.firstKind + body.list->kinds.size());
        AddPlacements(body, static_cast<uint32_t>(_bodies.size()));
        _bodies.push_back(std::move(body));
        for (const uint32_t number : _bodies.back().hidden)
        {
            if (GpuPlacement *const placement = Find(static_cast<uint32_t>(_bodies.size()) - 1u, number))
            {
                placement->hidden = 1u;
            }
        }
    }
    OrderDraws();
}

void PlacedTables::AddKind(const PlacedModel &model)
{
    GpuPlacedKind kind;
    if (model.mesh != nullptr && !model.mesh->SubMeshes().empty())
    {
        const MeshBuffer &mesh = *model.mesh;
        const std::vector<Geometry::SubMesh> &submeshes = mesh.SubMeshes();
        kind.sphere = glm::vec4(mesh.LocalBounds().center, mesh.LocalBounds().radius);
        kind.aabbMin = glm::vec4(mesh.LocalAabb().min, 0.f);
        kind.aabbMax = glm::vec4(mesh.LocalAabb().max, mesh.HasWind() ? model.sway : 0.f);
        kind.windOffset = mesh.WindBase() - mesh.VertexBase();
        kind.firstLevel = static_cast<uint32_t>(_levels.size());
        kind.traits.Set(PlacedKindTrait::CastsShadows, model.castsShadows);

        const uint32_t submeshCount = static_cast<uint32_t>(submeshes.size());
        const Geometry::LodRange whole{0, submeshCount};
        const std::span<const Geometry::LodRange> chain =
            mesh.Lods().empty() ? std::span<const Geometry::LodRange>(&whole, 1u) : mesh.Lods();
        kind.levelCount = static_cast<uint32_t>(chain.size());
        for (uint32_t level = 0u; level < chain.size(); ++level)
        {
            const uint32_t first = std::min<uint32_t>(chain[level].FirstSubMesh, submeshCount);
            const uint32_t end = first + std::min<uint32_t>(chain[level].SubMeshCount, submeshCount - first);
            const uint32_t firstBatch = static_cast<uint32_t>(_batches.size());
            for (uint32_t index = first; index < end; ++index)
            {
                const Geometry::SubMesh &submesh = submeshes[index];
                const uint32_t packed = submesh.MaterialSlot < model.materials.size()
                                            ? model.materials[submesh.MaterialSlot]
                                            : kNoMaterial;
                if (packed == kNoMaterial)
                {
                    continue;
                }
                if ((static_cast<uint32_t>(CullMaterialPipeline(packed)) & kMeshPipelineMaskedBit) != 0u)
                {
                    kind.traits.Set(PlacedKindTrait::Cutout);
                }
                const uint32_t pipeline = static_cast<uint32_t>(CullMaterialPipeline(packed));
                const bool cutout = (pipeline & kMeshPipelineMaskedBit) != 0u;
                Draw draw{.args = GpuDrawArgs{.indexCount = submesh.IndexCount,
                                              .instanceCount = 0u,
                                              .firstIndex = mesh.IndexBase() + submesh.IndexOffset,
                                              .vertexOffset = static_cast<int32_t>(mesh.VertexBase()),
                                              .firstInstance = 0u},
                          .level = static_cast<uint32_t>(_levels.size()),
                          .batch = static_cast<uint32_t>(_batches.size()),
                          .block = pipeline,
                          .copies = cutout ? DrawnCopies::Both : DrawnCopies::Whole};
                _draws.push_back(draw);
                if (!cutout)
                {
                    draw.block = pipeline | kMeshPipelineMaskedBit;
                    draw.copies = DrawnCopies::Fading;
                    _draws.push_back(draw);
                }
                _batches.push_back(GpuPlacedBatch{.material = packed & kCullMaterialIdMask});
            }
            _levels.push_back(
                GpuPlacedLevel{.firstBatch = firstBatch,
                               .batchCount = static_cast<uint32_t>(_batches.size()) - firstBatch,
                               .screenSizeThreshold = PlacedLevelSize(chain[level], level, model.impostor != nullptr)});
        }
        if (model.impostor != nullptr)
        {
            kind.traits.Set(PlacedKindTrait::Impostor);
            AddImpostor(*model.impostor);
        }
    }
    _kinds.push_back(kind);
}

void PlacedTables::AddImpostor(const Impostor &impostor)
{
    const MeshBuffer &card = impostor.card;
    const uint32_t batch = static_cast<uint32_t>(_batches.size());
    _draws.push_back(Draw{.args = GpuDrawArgs{.indexCount = card.IndexCount(),
                                              .instanceCount = 0u,
                                              .firstIndex = card.IndexBase(),
                                              .vertexOffset = static_cast<int32_t>(card.VertexBase()),
                                              .firstInstance = 0u},
                          .level = static_cast<uint32_t>(_levels.size()),
                          .batch = batch,
                          .block = kImpostorBlock,
                          .copies = DrawnCopies::Both});
    _batches.push_back(GpuPlacedBatch{.material = impostor.material.Id()});
    _levels.push_back(GpuPlacedLevel{.firstBatch = batch, .batchCount = 1u});
}

void PlacedTables::AddPlacements(const Body &body, uint32_t bodyIndex)
{
    for (const Geometry::PlacementSquare &square : body.list->squares)
    {
        AddSquare(body, bodyIndex, square);
    }
}

void PlacedTables::AddSquare(const Body &body, uint32_t bodyIndex, const Geometry::PlacementSquare &square)
{
    Square added{.box = {},
                 .corner = square.corner,
                 .body = bodyIndex,
                 .firstPlacement = static_cast<uint32_t>(_placements.size()),
                 .placementCount = square.placementCount,
                 .firstKindCount = static_cast<uint32_t>(_kindCounts.size()),
                 .kindCounts = 0u};
    const glm::vec3 corner(square.corner.x, 0.f, square.corner.y);
    bool draws = false;
    for (uint32_t place = square.firstPlacement; place < square.firstPlacement + square.placementCount; ++place)
    {
        const Geometry::Placement &placement = body.list->placements[place];
        _placements.push_back(PackPlacement(placement, square.corner, body.firstKind));

        const uint32_t kind = body.firstKind + placement.kind;
        if (_kinds[kind].levelCount == 0u)
        {
            continue;
        }
        const Geometry::BoundingSphere sphere = BoundsAt(placement, _kinds[kind]);
        const float around =
            sphere.radius + MaxSwayReach(_kinds[kind].aabbMax.y * placement.size, _kinds[kind].aabbMax.w);
        const glm::vec3 low = sphere.center - corner - around;
        const glm::vec3 high = sphere.center - corner + around;
        added.box.min = draws ? glm::min(added.box.min, low) : low;
        added.box.max = draws ? glm::max(added.box.max, high) : high;
        draws = true;
        // A square's placements are sorted by kind, so each kind is one run.
        if (added.kindCounts == 0u || _kindCounts.back().kind != kind)
        {
            _kindCounts.push_back(
                KindCount{.kind = kind, .count = 0u, .smallest = sphere.radius, .largest = sphere.radius});
            ++added.kindCounts;
        }
        KindCount &held = _kindCounts.back();
        ++held.count;
        held.smallest = std::min(held.smallest, sphere.radius);
        held.largest = std::max(held.largest, sphere.radius);
    }
    if (draws)
    {
        _squares.push_back(added);
    }
}

void PlacedTables::OrderDraws()
{
    std::ranges::stable_sort(_draws, {}, &Draw::block);
    _drawCounts.fill(0u);
    _impostorDraws = 0u;
    for (uint32_t command = 0u; command < _draws.size(); ++command)
    {
        const Draw &draw = _draws[command];
        GpuPlacedBatch &batch = _batches[draw.batch];
        batch.command = draw.copies == DrawnCopies::Fading ? batch.command : command;
        batch.fadingCommand = draw.copies == DrawnCopies::Whole ? batch.fadingCommand : command;
        const uint32_t block = draw.block;
        ++(block == kImpostorBlock ? _impostorDraws : _drawCounts[block]);
    }
}

GpuPlacement *PlacedTables::Find(uint32_t bodyIndex, uint32_t number)
{
    const Body &body = _bodies[bodyIndex];
    return number < body.list->places.size() ? &_placements[body.firstPlacement + body.list->places[number]] : nullptr;
}

void PlacedTables::Toggle(uint32_t bodyIndex, GpuPlacement &placement, bool hidden)
{
    placement.hidden = hidden ? 1u : 0u;
    _toggled.push_back(
        PlacedToggle{.body = bodyIndex, .placement = static_cast<uint32_t>(&placement - _placements.data())});
}

std::span<const PlacedToggle> PlacedTables::UpdateHidden(const PlacedFrame &frame)
{
    _toggled.clear();
    for (uint32_t index = 0u; index < _bodies.size(); ++index)
    {
        const std::span<const uint32_t> now = frame.bodies[index].hidden;
        std::vector<uint32_t> &held = _bodies[index].hidden;
        if (std::ranges::equal(held, now))
        {
            continue;
        }
        for (const uint32_t number : held)
        {
            if (GpuPlacement *const placement = Find(index, number))
            {
                placement->hidden = kMaybeShown;
            }
        }
        for (const uint32_t number : now)
        {
            GpuPlacement *const placement = Find(index, number);
            if (placement != nullptr && placement->hidden == 0u)
            {
                Toggle(index, *placement, true);
            }
            else if (placement != nullptr)
            {
                placement->hidden = 1u;
            }
        }
        for (const uint32_t number : held)
        {
            GpuPlacement *const placement = Find(index, number);
            if (placement != nullptr && placement->hidden == kMaybeShown)
            {
                Toggle(index, *placement, false);
            }
        }
        held.assign(now.begin(), now.end());
    }
    return _toggled;
}

Geometry::BoundingSphere PlacedTables::BoundsOf(const PlacedToggle &toggle) const
{
    const Body &body = _bodies[toggle.body];
    return BoundsAt(body.list->placements[toggle.placement - body.firstPlacement],
                    _kinds[_placements[toggle.placement].kind]);
}

void PlanPlacedViews(const PlacedTables &tables, const PlacedFrame &frame, std::span<const PlacedView> views,
                     PlacedPlan &plan)
{
    plan.runs.clear();
    plan.views.clear();
    plan.commands.clear();
    plan.instances = 0u;
    for (const PlacedView &view : views)
    {
        const uint32_t viewIndex = static_cast<uint32_t>(plan.views.size());
        plan.views.push_back(PackView(view, static_cast<uint32_t>(plan.commands.size())));
        plan.levelTotals.assign(tables.Levels().size(), 0u);
        plan.fadingTotals.assign(tables.Levels().size(), 0u);
        for (const PlacedTables::Square &square : tables.Squares())
        {
            // The subtraction is done in double: far from the world's origin
            // both ends are large and their difference is not.
            const glm::dvec3 squareCorner =
                frame.bodies[square.body].origin + glm::dvec3(square.corner.x, 0.0, square.corner.y);
            const glm::vec3 corner(squareCorner - view.origin);
            const Geometry::Aabb box{square.box.min + corner, square.box.max + corner};
            if (!view.frustum.IntersectsAabb(box))
            {
                continue;
            }
            AddRuns(square, corner, viewIndex, plan.runs);
            for (const PlacedTables::KindCount &held :
                 tables.KindCounts().subspan(square.firstKindCount, square.kindCounts))
            {
                const GpuPlacedKind &kind = tables.Kinds()[held.kind];
                if (view.castersOnly && !kind.traits.Has(PlacedKindTrait::CastsShadows))
                {
                    continue;
                }
                const ReachableRanges reachable =
                    ReachableLevels(view, kind, tables.Levels().subspan(kind.firstLevel, kind.levelCount), held, box);
                // A copy fading is between two levels its square reaches.
                const uint32_t levels =
                    reachable.own.end - reachable.own.first + reachable.impostor.end - reachable.impostor.first;
                const uint32_t fading = view.fadeStretch > 0.f && levels > 1u ? held.count : 0u;
                for (const LevelRange &range : {reachable.own, reachable.impostor})
                {
                    for (uint32_t level = range.first; level < range.end; ++level)
                    {
                        plan.levelTotals[kind.firstLevel + level] += held.count;
                        plan.fadingTotals[kind.firstLevel + level] += fading;
                    }
                }
            }
        }
        for (const PlacedTables::Draw &draw : tables.Draws())
        {
            GpuDrawArgs command = draw.args;
            command.firstInstance = plan.instances;
            const bool fadingOnly = draw.copies == PlacedTables::DrawnCopies::Fading;
            plan.instances += (fadingOnly ? plan.fadingTotals : plan.levelTotals)[draw.level];
            plan.commands.push_back(command);
        }
    }
}

} // namespace Assisi::Render
