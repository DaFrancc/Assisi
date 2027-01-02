/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file PhysicsTerrain.cpp
/// @brief Ground built from a heightmap: height fields holding every height,
///        however coarsely the ground is drawn.

#include "PhysicsInternal.hpp"

#include <Assisi/Core/JobSystem.hpp>
#include <Assisi/Core/Logger.hpp>
#include <Assisi/ECS/Scene.hpp>
#include <Assisi/ECS/Terrain.hpp>
#include <Assisi/Geometry/Heightmap.hpp>

#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/TransformedShape.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace Assisi::Physics
{

namespace
{

/// Heights along each side of the blocks Jolt finds ground by. Larger ones take
/// less memory and more time to collide with.
constexpr uint32_t kBlockHeights = 4u;

/// Bits each height is kept in, measured within its block's own range: the most
/// Jolt has.
constexpr uint32_t kHeightBits = 8u;

/// The most squares along each side of one height field; larger ground is
/// several, side by side. While Jolt builds one it needs 32 bytes a square,
/// which for a whole map of 4096 is half a gigabyte. This and a map's squares
/// are both powers of two, so the fields fit the map exactly.
constexpr uint32_t kTileQuads = 1024u;

/// How far each way from the point asked about ground is outlined, in squares.
constexpr float kOutlineReach = 32.f;

/// The part of the ground whose first height is @p corner, @p quads squares
/// along each side, or the reason it is not one. A heightmap's rows and Jolt's
/// both run along x, one after another along z, and both split each square from
/// its lowest x and z to its highest.
JPH::ShapeSettings::ShapeResult BuildTile(const Geometry::Heightmap &heightmap, const ECS::TerrainExtent &extent,
                                          glm::uvec2 corner, uint32_t quads)
{
    const float spacing = extent.width / static_cast<float>(heightmap.size - 1u);
    const float rise = extent.height / Geometry::kHeightmapMaxHeight;
    const glm::vec2 from = glm::vec2(corner) * spacing - 0.5f * extent.width;
    const uint32_t heights = quads + 1u;

    JPH::HeightFieldShapeSettings settings;
    settings.mOffset = JPH::Vec3(from.x, extent.lowest, from.y);
    settings.mScale = JPH::Vec3(spacing, 1.f, spacing);
    settings.mSampleCount = heights;
    settings.mBlockSize = kBlockHeights;
    settings.mBitsPerSample = kHeightBits;
    settings.mHeightSamples.reserve(static_cast<std::size_t>(heights) * heights);
    for (uint32_t z = 0; z < heights; ++z)
    {
        for (uint32_t x = 0; x < heights; ++x)
        {
            settings.mHeightSamples.push_back(static_cast<float>(heightmap.At(corner.x + x, corner.y + z)) * rise);
        }
    }
    return settings.Create();
}

/// The ground of @p extent with @p heightmap's heights, or the reason it is not
/// any.
JPH::ShapeSettings::ShapeResult BuildGround(const Geometry::Heightmap &heightmap, const ECS::TerrainExtent &extent)
{
    const uint32_t quads = heightmap.size - 1u;
    if (quads <= kTileQuads)
    {
        return BuildTile(heightmap, extent, glm::uvec2(0u), quads);
    }
    JPH::StaticCompoundShapeSettings tiles;
    for (uint32_t z = 0; z < quads; z += kTileQuads)
    {
        for (uint32_t x = 0; x < quads; x += kTileQuads)
        {
            const JPH::ShapeSettings::ShapeResult tile = BuildTile(heightmap, extent, glm::uvec2(x, z), kTileQuads);
            if (tile.HasError())
            {
                return tile;
            }
            tiles.AddShape(JPH::Vec3::sZero(), JPH::Quat::sIdentity(), tile.Get());
        }
    }
    return tiles.Create();
}

/// The ground of @p key, with the heights @p collision reads for it.
BuiltGround GroundOf(const CollisionSource &collision, const TerrainShapeKey &key)
{
    const std::optional<Geometry::Heightmap> heightmap = collision.LoadHeightmap(key.heightmap);
    if (!heightmap.has_value())
    {
        return BuiltGround{};
    }
    const JPH::ShapeSettings::ShapeResult built = BuildGround(*heightmap, key.extent);
    if (built.HasError())
    {
        Core::Log::Warn("PhysicsWorld: heightmap {} cannot be built ({}); ground made of it is left out.",
                        key.heightmap.ToString(), built.GetError().c_str());
        return BuiltGround{};
    }
    return BuiltGround{.shape = built.Get(), .spacing = key.extent.width / static_cast<float>(heightmap->size - 1u)};
}

/// The same, on a worker of @p jobs. @p collision must outlive the build.
std::future<BuiltGround> BuildInBackground(Core::JobSystem &jobs, const CollisionSource &collision,
                                           const TerrainShapeKey &key)
{
    const std::shared_ptr<std::promise<BuiltGround>> promise = std::make_shared<std::promise<BuiltGround>>();
    jobs.Run(Core::Pool::Worker, [promise, &collision, key]() { promise->set_value(GroundOf(collision, key)); });
    return promise->get_future();
}

/// Whether the edge from @p from to @p to is one to draw. The two triangles that
/// share an edge run along it opposite ways, so one way is every edge once.
bool RunsForward(const JPH::Float3 &from, const JPH::Float3 &to)
{
    return from.x < to.x || (from.x == to.x && from.z < to.z);
}

/// Appends the edges of every triangle of @p tile that lies wholly in @p near.
void AppendEdges(const JPH::TransformedShape &tile, const JPH::AABox &near, std::vector<glm::vec3> &out)
{
    constexpr int32_t kCorners = 3;
    constexpr int32_t kBatch = JPH::Shape::cGetTrianglesMinTrianglesRequested;
    std::array<JPH::Float3, static_cast<std::size_t>(kCorners * kBatch)> corners;
    JPH::Shape::GetTrianglesContext context;
    tile.GetTrianglesStart(context, near, JPH::RVec3::sZero());
    for (int32_t count = tile.GetTrianglesNext(context, kBatch, corners.data()); count > 0;
         count = tile.GetTrianglesNext(context, kBatch, corners.data()))
    {
        for (int32_t triangle = 0; triangle < count; ++triangle)
        {
            const std::span<const JPH::Float3> own =
                std::span<const JPH::Float3>(corners).subspan(static_cast<std::size_t>(triangle * kCorners), kCorners);
            // Jolt gives whole blocks, some of which reach past the box.
            if (!std::ranges::all_of(own, [&near](const JPH::Float3 &corner)
                                     { return near.Contains(JPH::Vec3(corner.x, near.GetCenter().GetY(), corner.z)); }))
            {
                continue;
            }
            for (std::size_t from = 0; from < own.size(); ++from)
            {
                const JPH::Float3 &start = own[from];
                const JPH::Float3 &end = own[(from + 1u) % own.size()];
                if (RunsForward(start, end))
                {
                    out.insert(out.end(), {glm::vec3(start.x, start.y, start.z), glm::vec3(end.x, end.y, end.z)});
                }
            }
        }
    }
}

} // namespace

JPH::ShapeRefC PhysicsWorld::Impl::TerrainShapeFor(ECS::Entity entity) const
{
    const ECS::Terrain *terrain = scene.IsAlive(entity) ? scene.Get<ECS::Terrain>(entity) : nullptr;
    if (terrain == nullptr || terrain->heightmap.IsNil())
    {
        Core::Log::Warn("PhysicsWorld: entity {} (gen {}) has a Terrain collider and no {}; it is left out.",
                        entity.index, entity.generation, terrain == nullptr ? "Terrain" : "heightmap");
        return nullptr;
    }

    const TerrainShapeKey key{.heightmap = terrain->heightmap, .extent = ECS::ExtentOf(*terrain)};
    const BodySlot *held = SlotFor(entity);
    const JPH::ShapeRefC standing = held != nullptr && held->collider.shape == ColliderShape::Terrain
                                        ? physicsSystem.GetBodyInterface().GetShape(held->body)
                                        : JPH::ShapeRefC{};
    for (const TerrainShape &known : terrains)
    {
        if (known.isOutdated)
        {
            continue;
        }
        if (known.building.valid())
        {
            if (known.key == key)
            {
                return standing;
            }
            continue;
        }
        // A heightmap that gave no ground gives none at any size.
        if (known.key == key || (known.ground.shape == nullptr && known.key.heightmap == key.heightmap))
        {
            return known.ground.shape;
        }
    }

    // A large map's shape takes tens of megabytes, and dragging a Terrain's
    // width makes one after another, so those nothing stands on are let go.
    std::erase_if(terrains,
                  [](const TerrainShape &known)
                  {
                      const JPH::ShapeRefC &shape = known.ground.shape;
                      const bool unused = shape == nullptr ? known.isOutdated : shape->GetRefCount() == 1u;
                      return unused && !known.building.valid();
                  });

    TerrainShape &added = terrains.emplace_back();
    added.key = key;
    if (groundJobs != nullptr)
    {
        added.building = BuildInBackground(*groundJobs, collision, key);
        return standing;
    }
    added.ground = GroundOf(collision, key);
    return added.ground.shape;
}

void PhysicsWorld::Impl::CollectBuiltGround()
{
    for (TerrainShape &terrain : terrains)
    {
        if (!terrain.building.valid() ||
            (groundJobs != nullptr && terrain.building.wait_for(std::chrono::seconds(0)) != std::future_status::ready))
        {
            continue;
        }
        terrain.ground = terrain.building.get();
        groundChanged = true;
    }
}

void PhysicsWorld::Impl::AppendOutdated(std::vector<ECS::Entity> &out)
{
    out.insert(out.end(), outdatedForests.begin(), outdatedForests.end());
    outdatedForests.clear();
    if (!groundChanged)
    {
        return;
    }
    groundChanged = false;
    for (const auto &[entity, terrain, collider] : std::as_const(scene).Query<ECS::Terrain, Collider>())
    {
        if (collider.shape == ColliderShape::Terrain)
        {
            out.push_back(entity);
        }
    }
}

void PhysicsWorld::TerrainEdges(ECS::Entity entity, const glm::dvec3 &centre, std::vector<glm::vec3> &out) const
{
    out.clear();
    const Impl::BodySlot *slot = _impl->SlotFor(entity);
    if (slot == nullptr || slot->collider.shape != ColliderShape::Terrain || !IsFinite(centre))
    {
        return;
    }
    // The ground the body has, which is not the Terrain's while an edit to it waits
    // for a reconcile.
    const JPH::BodyInterface &bodies = _impl->physicsSystem.GetBodyInterface();
    const JPH::ShapeRefC shape = bodies.GetShape(slot->body);
    const std::vector<TerrainShape>::const_iterator ground = std::ranges::find_if(
        _impl->terrains, [&shape](const TerrainShape &built) { return built.ground.shape == shape; });
    if (shape == nullptr || ground == _impl->terrains.end())
    {
        return;
    }

    // The shape's origin is the entity's place, so everything is measured from
    // there.
    const float reach = kOutlineReach * ground->ground.spacing;
    const glm::vec3 place{centre - ToGlm(bodies.GetPosition(slot->body))};
    const JPH::AABox bounds = shape->GetLocalBounds();
    const JPH::AABox near(JPH::Vec3(place.x - reach, bounds.mMin.GetY(), place.z - reach),
                          JPH::Vec3(place.x + reach, bounds.mMax.GetY(), place.z + reach));

    JPH::AllHitCollisionCollector<JPH::TransformedShapeCollector> tiles;
    shape->CollectTransformedShapes(near, JPH::Vec3::sZero(), JPH::Quat::sIdentity(), JPH::Vec3::sReplicate(1.f), {},
                                    tiles, {});
    for (const JPH::TransformedShape &tile : tiles.mHits)
    {
        AppendEdges(tile, near, out);
    }
}

} // namespace Assisi::Physics
