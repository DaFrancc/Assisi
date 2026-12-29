/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Runtime/GroundMaps.hpp>

#include <Assisi/Chiara/Profile.hpp>
#include <Assisi/Core/AssetStore.hpp>
#include <Assisi/Core/JobSystem.hpp>
#include <Assisi/Geometry/GroundMask.hpp>

#include <algorithm>
#include <atomic>
#include <utility>

namespace Assisi::Runtime
{
namespace
{

/// Frames a Terrain may go unasked for before its map is let go: long enough
/// that a level drawn every other frame, or loading behind another, keeps it.
constexpr uint32_t kFramesKept = 300u;

} // namespace

struct GroundMaps::Build
{
    Geometry::GroundInputs inputs;
    std::vector<Core::AssetId> materials;
    std::shared_ptr<const Geometry::GroundMap> map;
    /// Set last, by the thread that made the map.
    std::atomic<bool> done{false};
};

GroundMaps::Slot &GroundMaps::SlotOf(const Ground &ground)
{
    const std::vector<Slot>::iterator found = std::ranges::find_if(
        _slots, [&ground](const Slot &slot) { return slot.scene == &ground.scene && slot.entity == ground.entity; });
    if (found != _slots.end())
    {
        return *found;
    }
    Slot &slot = _slots.emplace_back();
    slot.scene = &ground.scene;
    slot.entity = ground.entity;
    slot.terrain = ground.terrain;
    slot.setup = TerrainSetupOf(ground.terrain);
    slot.wanted.rules = slot.setup.rules;
    return slot;
}

bool GroundMaps::Update(Slot &slot, const Ground &ground, Core::AssetStore &store)
{
    if (slot.terrain != ground.terrain)
    {
        slot.terrain = ground.terrain;
        slot.setup = TerrainSetupOf(ground.terrain);
        slot.wanted.rules = slot.setup.rules;
    }
    const ECS::TerrainExtent extent = ECS::ExtentOf(ground.terrain);
    slot.wanted.width = extent.width;
    slot.wanted.lowest = extent.lowest;
    slot.wanted.heightRange = extent.height;
    slot.wanted.size =
        Geometry::GroundMapSizeFor(extent.width, ECS::SafeTerrainLength(ground.terrain.materialSpacing));
    slot.wanted.heightmap = ground.heightmap;

    bool missing = false;
    slot.wanted.areas = store.Resolve<Geometry::GroundMask>(ground.terrain.areaMap);
    missing = !ground.terrain.areaMap.IsNil() && slot.wanted.areas == nullptr;
    slot.wanted.masks.clear();
    for (const Core::AssetId &mask : slot.setup.masks)
    {
        slot.wanted.masks.push_back(store.Resolve<Geometry::GroundMask>(mask));
        missing = slot.wanted.masks.back() == nullptr || missing;
    }
    // One that failed stays missing for good, with nothing left in flight.
    return !missing || !store.HasPendingLoads();
}

void GroundMaps::Make(Build &build, Core::JobSystem *jobs)
{
    ASSISI_PROFILE_SCOPE("ground-map");
    build.map = std::make_shared<const Geometry::GroundMap>(Geometry::BuildGroundMap(build.inputs, jobs));
    build.done.store(true, std::memory_order_release);
}

void GroundMaps::ShowFinished(Slot &slot)
{
    if (slot.building != nullptr && slot.building->done.load(std::memory_order_acquire))
    {
        slot.cover.map = slot.building->map;
        slot.cover.materials = slot.building->materials;
        slot.shown = std::exchange(slot.building, nullptr);
    }
}

void GroundMaps::Start(Slot &slot)
{
    std::shared_ptr<Build> build = std::make_shared<Build>();
    build->inputs = slot.wanted;
    build->materials = slot.setup.materials;
    slot.building = build;
    if (_jobs == nullptr)
    {
        Make(*build, nullptr);
        ShowFinished(slot);
        return;
    }
    (void)_jobs->Run(Core::Pool::Worker, [build, jobs = _jobs] { Make(*build, jobs); });
}

const GroundCover &GroundMaps::CoverOf(const Ground &ground, Core::AssetStore &store)
{
    Slot &slot = SlotOf(ground);
    slot.framesUnused = 0u;
    const bool loaded = Update(slot, ground, store);
    ShowFinished(slot);
    if (slot.setup.IsPlain())
    {
        slot.cover = GroundCover{.map = nullptr, .materials = slot.setup.materials, .settled = true};
        slot.shown = nullptr;
        slot.building = nullptr;
        return slot.cover;
    }
    if (slot.cover.materials.empty())
    {
        slot.cover.materials = {slot.setup.materials.front()};
    }
    bool upToDate = slot.shown != nullptr && slot.shown->inputs == slot.wanted;
    if (!upToDate && loaded && slot.building == nullptr)
    {
        Start(slot);
        upToDate = slot.building == nullptr;
    }
    if (upToDate)
    {
        // The same map of other materials needs no new one, and one still being
        // made is of what the Terrain no longer is.
        slot.building = nullptr;
        slot.cover.materials = slot.setup.materials;
    }
    slot.cover.settled = upToDate;
    return slot.cover;
}

void GroundMaps::DropUnused()
{
    for (Slot &slot : _slots)
    {
        ++slot.framesUnused;
    }
    std::erase_if(_slots, [](const Slot &slot) { return slot.framesUnused > kFramesKept; });
}

} // namespace Assisi::Runtime
