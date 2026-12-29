/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file GroundMaps.hpp
/// @brief Which materials cover each Terrain where, worked out in the
///        background whenever a Terrain or what it reads changes.

#include <Assisi/Core/AssetId.hpp>
#include <Assisi/ECS/Entity.hpp>
#include <Assisi/ECS/SceneFwd.hpp>
#include <Assisi/ECS/Terrain.hpp>
#include <Assisi/Geometry/GroundRules.hpp>
#include <Assisi/Geometry/Heightmap.hpp>
#include <Assisi/Runtime/TerrainRules.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace Assisi::Core
{
class AssetStore;
class JobSystem;
}

namespace Assisi::Runtime
{

/// @brief What covers one Terrain, as last worked out.
struct GroundCover
{
    /// Null where the first of `materials` covers all of it.
    std::shared_ptr<const Geometry::GroundMap> map;
    /// What the map's materials number. Never empty once asked for.
    std::vector<Core::AssetId> materials;
    /// False while newer work, or a file it reads, is still to come.
    bool settled = false;
};

/// @brief The map of every Terrain in use, kept until it goes unused.
///
/// Main thread only. A Terrain that changes keeps its old map until the new one
/// is ready. One that changes again while its map is being made has the map
/// after that made from its latest state, not one for every state between.
class GroundMaps
{
  public:
    /// @brief One Terrain, and the heightmap it names.
    struct Ground
    {
        const ECS::Scene &scene;
        ECS::Entity entity;
        const ECS::Terrain &terrain;
        std::shared_ptr<const Geometry::Heightmap> heightmap{};
    };

    /// @brief Makes maps on @p jobs from now on, which must outlive every map
    /// started; null makes each where it is asked for.
    void Initialize(Core::JobSystem *jobs) { _jobs = jobs; }

    /// @brief What covers @p ground, starting on a new map when it is out of
    /// date. Its masks come from @p store. Good until the next call.
    /// @pre The heightmap is not null.
    const GroundCover &CoverOf(const Ground &ground, Core::AssetStore &store);

    /// @brief Call once a frame: forgets every Terrain not asked for lately.
    void DropUnused();

    /// @brief How many Terrains are remembered.
    [[nodiscard]] size_t Count() const { return _slots.size(); }

  private:
    struct Build;

    struct Slot
    {
        const ECS::Scene *scene = nullptr;
        ECS::Terrain terrain;
        TerrainSetup setup;
        /// What the map should be made from.
        Geometry::GroundInputs wanted;
        /// What the shown one was.
        std::shared_ptr<const Build> shown;
        std::shared_ptr<Build> building;
        GroundCover cover;
        ECS::Entity entity;
        uint32_t framesUnused = 0u;
    };

    [[nodiscard]] Slot &SlotOf(const Ground &ground);
    /// @brief Brings `wanted` up to date. False while a mask is still loading.
    [[nodiscard]] static bool Update(Slot &slot, const Ground &ground, Core::AssetStore &store);
    static void Make(Build &build, Core::JobSystem *jobs);
    static void ShowFinished(Slot &slot);
    void Start(Slot &slot);

    std::vector<Slot> _slots;
    Core::JobSystem *_jobs = nullptr;
};

} // namespace Assisi::Runtime
