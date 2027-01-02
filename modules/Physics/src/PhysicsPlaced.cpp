/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file PhysicsPlaced.cpp
/// @brief Solid forests: a static body for each copy a PlacedMeshes lists.

#include "PhysicsInternal.hpp"

#include <Assisi/Core/Logger.hpp>
#include <Assisi/ECS/PlacedMeshes.hpp>
#include <Assisi/ECS/Scene.hpp>
#include <Assisi/Geometry/PlacementList.hpp>

#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/CollisionGroup.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Assisi::Physics
{

namespace
{

/// How far each way from the point asked about copies are outlined (m).
constexpr float kPlacedOutlineReach = 50.f;

/// @p numbers in order, each once, as a set difference needs them.
std::vector<uint32_t> InOrder(std::vector<uint32_t> numbers)
{
    std::ranges::sort(numbers);
    const std::ranges::subrange<std::vector<uint32_t>::iterator> repeated = std::ranges::unique(numbers);
    numbers.erase(repeated.begin(), repeated.end());
    return numbers;
}

/// Whether both make the same kinds solid in the same way. How a kind is drawn
/// does not matter here.
bool SameSolidModels(std::span<const ECS::PlacedModel> a, std::span<const ECS::PlacedModel> b)
{
    return std::ranges::equal(a, b, [](const ECS::PlacedModel &left, const ECS::PlacedModel &right)
                              { return left.kind == right.kind && left.collisionAsset == right.collisionAsset; });
}

/// Whether bodies built from @p a are what @p b asks for. The shapes come from
/// the models, so a Collider's own sizes say nothing here.
bool SameSurface(const Collider &a, const Collider &b)
{
    return a.channel == b.channel && a.collidesWith == b.collidesWith && Math::Identical(a.friction, b.friction) &&
           Math::Identical(a.restitution, b.restitution);
}

/// @p shape at @p size times its own.
JPH::ShapeRefC Sized(const JPH::ShapeRefC &shape, float size)
{
    return Math::Identical(size, 1.f) ? shape
                                      : JPH::ShapeRefC(new JPH::ScaledShape(shape, JPH::Vec3::sReplicate(size)));
}

/// The size Sized gave @p shape.
float SizeOf(const JPH::Shape &shape)
{
    return shape.GetSubType() == JPH::EShapeSubType::Scaled
               ? static_cast<const JPH::ScaledShape &>(shape).GetScale().GetX()
               : 1.f;
}

/// Puts @p bodies in the simulation together. One at a time, each would hang off
/// the last in the tree that finds them, and the next ray would walk them all.
void AddTogether(JPH::BodyInterface &bodyInterface, std::vector<JPH::BodyID> bodies)
{
    if (bodies.empty())
    {
        return;
    }
    const int32_t count = static_cast<int32_t>(bodies.size());
    const JPH::BodyInterface::AddState added = bodyInterface.AddBodiesPrepare(bodies.data(), count);
    bodyInterface.AddBodiesFinalize(bodies.data(), count, added, JPH::EActivation::DontActivate);
}

/// The bodies of the copies in @p numbers and not in @p except, both in order.
std::vector<JPH::BodyID> BodiesOnlyIn(std::span<const uint32_t> numbers, std::span<const uint32_t> except,
                                      std::span<const JPH::BodyID> bodies)
{
    std::vector<uint32_t> only;
    std::ranges::set_difference(numbers, except, std::back_inserter(only));
    std::vector<JPH::BodyID> named;
    for (const uint32_t number : only)
    {
        if (number < bodies.size() && !bodies[number].IsInvalid())
        {
            named.push_back(bodies[number]);
        }
    }
    return named;
}

} // namespace

bool PhysicsWorld::Impl::HasPlacedList(ECS::Entity entity) const
{
    const ECS::PlacedMeshes *meshes = scene.Get<ECS::PlacedMeshes>(entity);
    if (meshes != nullptr && !meshes->list.IsNil())
    {
        return true;
    }
    Core::Log::Warn("PhysicsWorld: entity {} (gen {}) has a Placed collider and no {}; it is left out.", entity.index,
                    entity.generation, meshes == nullptr ? "PlacedMeshes" : "placement list");
    return false;
}

std::optional<uint32_t> PhysicsWorld::Impl::PlacedNumberOf(const JPH::Body &body)
{
    const JPH::CollisionGroup::SubGroupID number = body.GetCollisionGroup().GetSubGroupID();
    return number != JPH::CollisionGroup::cInvalidSubGroup ? std::optional<uint32_t>(number) : std::nullopt;
}

std::optional<uint32_t> PhysicsWorld::Impl::PlacedNumberOf(const JPH::BodyID &id) const
{
    const JPH::BodyLockRead lock(physicsSystem.GetBodyLockInterface(), id);
    return lock.Succeeded() ? PlacedNumberOf(lock.GetBody()) : std::nullopt;
}

void PhysicsWorld::Impl::SyncPlaced(ECS::Entity entity, const Collider &collider, const glm::dvec3 &origin)
{
    if (!IsFinite(origin))
    {
        Core::Log::Error("PhysicsWorld: entity {} (gen {}) gets no bodies - its Transform is not a number.",
                         entity.index, entity.generation);
        return;
    }
    const ECS::PlacedMeshes &meshes = *scene.Get<ECS::PlacedMeshes>(entity);
    std::vector<uint32_t> hidden = InOrder(meshes.hidden);

    const BodySlot *held = SlotFor(entity);
    PlacedBodies &forest = forests[entity.index];
    if (held != nullptr && forest.list == meshes.list && Math::Identical(forest.origin, origin) &&
        SameSolidModels(forest.models, meshes.models) && SameSurface(held->collider, collider))
    {
        SetPlacedHidden(forest, std::move(hidden));
        StampTransform(entity);
        return;
    }

    BodySlot &slot = SlotAt(entity);
    if (held != nullptr)
    {
        DestroyPlaced(entity.index);
    }
    else
    {
        slot = BodySlot{};
        slot.generation = entity.generation;
        slot.kind = SlotKind::Placed;
    }
    slot.collider = collider;
    slot.filter = CollisionFilter{collider.collidesWith, collider.channel};

    PlacedBodies &built = forests[entity.index];
    built = PlacedBodies{.models = meshes.models,
                         .hidden = std::move(hidden),
                         .bodies = {},
                         .kindNames = {},
                         .kinds = {},
                         .origin = origin,
                         .list = meshes.list};
    BuildPlaced(entity, collider, built);
    StampTransform(entity);
}

std::vector<JPH::ShapeRefC> PhysicsWorld::Impl::PlacedShapes(std::span<const std::string> kinds,
                                                             std::span<const ECS::PlacedModel> solid) const
{
    std::vector<JPH::ShapeRefC> shapes;
    shapes.reserve(kinds.size());
    for (const std::string &kind : kinds)
    {
        const std::span<const ECS::PlacedModel>::iterator model = std::ranges::find_if(
            solid, [&kind](const ECS::PlacedModel &candidate) { return candidate.kind.View() == kind; });
        if (model == solid.end() || model->collisionAsset.IsNil())
        {
            shapes.emplace_back();
            continue;
        }
        Collider convex;
        convex.shape = ColliderShape::Convex;
        convex.collisionAsset = model->collisionAsset;
        shapes.push_back(CookedShapeFor(convex));
    }
    return shapes;
}

void PhysicsWorld::Impl::BuildPlaced(ECS::Entity entity, const Collider &collider, PlacedBodies &forest)
{
    const std::optional<Geometry::PlacementList> list = collision.LoadPlacementList(forest.list);
    if (!list.has_value())
    {
        return;
    }
    const std::vector<JPH::ShapeRefC> shapes = PlacedShapes(list->kinds, forest.models);
    if (std::ranges::all_of(shapes, [](const JPH::ShapeRefC &shape) { return shape == nullptr; }))
    {
        Core::Log::Warn("PhysicsWorld: entity {} (gen {}) has a Placed collider, and no model in its PlacedMeshes has "
                        "a collisionAsset for a kind in its list; nothing in it is solid.",
                        entity.index, entity.generation);
        return;
    }

    JPH::BodyInterface &bodies = physicsSystem.GetBodyInterface();
    const JPH::ObjectLayer layer =
        LayerFor(CollisionFilter{collider.collidesWith, collider.channel}, BodyMotion::Static);
    std::vector<JPH::BodyID> standing;
    JPH::AABox bounds;
    forest.bodies.resize(list->places.size());
    forest.kinds.resize(list->places.size());
    for (const std::string &kind : list->kinds)
    {
        forest.kindNames.emplace_back(kind);
    }
    // By number, so every machine makes the same bodies in the same order.
    for (uint32_t number = 0u; number < list->places.size(); ++number)
    {
        const Geometry::Placement &placement = list->placements[list->places[number]];
        static_assert(Geometry::kMaxPlacementKinds <= std::numeric_limits<uint16_t>::max());
        forest.kinds[number] = static_cast<uint16_t>(placement.kind);
        const JPH::ShapeRefC &shape = shapes[placement.kind];
        if (shape == nullptr)
        {
            continue;
        }
        JPH::BodyCreationSettings settings(Sized(shape, placement.size),
                                           ToJolt(forest.origin + glm::dvec3(placement.position)),
                                           ToJolt(placement.rotation), JPH::EMotionType::Static, layer);
        settings.mIsSensor = collider.channel == CollisionChannel::Trigger;
        settings.mUserData = UserDataOf(entity);
        settings.mFriction = collider.friction;
        settings.mRestitution = collider.restitution;
        settings.mCollisionGroup.SetSubGroupID(number);
        const JPH::Body *body = bodies.CreateBody(settings);
        if (body == nullptr)
        {
            Core::Log::Error("PhysicsWorld: entity {} (gen {}) has copies that are not solid, from number {} on - the "
                             "world holds at most {} bodies.",
                             entity.index, entity.generation, number, maxBodies);
            break;
        }
        forest.bodies[number] = body->GetID();
        if (!std::ranges::binary_search(forest.hidden, number))
        {
            standing.push_back(body->GetID());
            bounds.Encapsulate(body->GetWorldSpaceBounds());
        }
    }
    if (!standing.empty())
    {
        AddTogether(bodies, std::move(standing));
        WakeInside(bounds, CollisionFilter{collider.collidesWith, collider.channel});
    }
}

void PhysicsWorld::Impl::SetPlacedHidden(PlacedBodies &forest, std::vector<uint32_t> hidden)
{
    if (forest.hidden == hidden)
    {
        return;
    }
    const std::vector<JPH::BodyID> shown = BodiesOnlyIn(forest.hidden, hidden, forest.bodies);
    std::vector<JPH::BodyID> gone = BodiesOnlyIn(hidden, forest.hidden, forest.bodies);
    forest.hidden = std::move(hidden);

    // What rested on a copy is asleep, and would float where it was. Woken while
    // the copy still says where that is.
    for (const JPH::BodyID &id : gone)
    {
        EmitExitsFor(id, pendingExits);
        WakeInside(id);
    }
    JPH::BodyInterface &bodies = physicsSystem.GetBodyInterface();
    if (!gone.empty())
    {
        bodies.RemoveBodies(gone.data(), static_cast<int32_t>(gone.size()));
    }
    AddTogether(bodies, shown);
    for (const JPH::BodyID &id : shown)
    {
        WakeInside(id);
    }
}

void PhysicsWorld::Impl::DestroyPlaced(std::uint32_t index)
{
    const std::unordered_map<std::uint32_t, PlacedBodies>::iterator found = forests.find(index);
    if (found == forests.end())
    {
        return;
    }
    BodySlot &slot = slots[index];
    EmitExitsOf(slot, pendingExits);

    JPH::AABox bounds;
    const JPH::BodyInterface &bodyInterface = physicsSystem.GetBodyInterface();
    for (const JPH::BodyID &id : found->second.bodies)
    {
        if (!id.IsInvalid() && bodyInterface.IsAdded(id))
        {
            bounds.Encapsulate(BoundsOf(id));
        }
    }
    DestroyBodies(found->second.bodies);
    if (bounds.IsValid())
    {
        WakeInside(bounds, slot.filter);
    }
    forests.erase(found);
}

void PhysicsWorld::Impl::DestroyBodies(std::span<const JPH::BodyID> bodies)
{
    JPH::BodyInterface &bodyInterface = physicsSystem.GetBodyInterface();
    std::vector<JPH::BodyID> made;
    std::vector<JPH::BodyID> added;
    for (const JPH::BodyID &id : bodies)
    {
        if (id.IsInvalid())
        {
            continue;
        }
        made.push_back(id);
        if (bodyInterface.IsAdded(id))
        {
            added.push_back(id);
        }
    }
    if (!added.empty())
    {
        bodyInterface.RemoveBodies(added.data(), static_cast<int32_t>(added.size()));
    }
    if (!made.empty())
    {
        bodyInterface.DestroyBodies(made.data(), static_cast<int32_t>(made.size()));
    }
}

std::optional<PlacedCopy> PhysicsWorld::PlacedCopyOf(ECS::Entity entity, uint32_t number) const
{
    const std::unordered_map<std::uint32_t, Impl::PlacedBodies>::const_iterator found =
        _impl->forests.find(entity.index);
    if (_impl->SlotFor(entity) == nullptr || found == _impl->forests.end())
    {
        return std::nullopt;
    }
    const Impl::PlacedBodies &forest = found->second;
    if (number >= forest.bodies.size() || forest.bodies[number].IsInvalid())
    {
        return std::nullopt;
    }
    const JPH::BodyLockRead lock(_impl->physicsSystem.GetBodyLockInterface(), forest.bodies[number]);
    if (!lock.Succeeded())
    {
        return std::nullopt;
    }
    const JPH::Body &body = lock.GetBody();
    return PlacedCopy{.position = ToGlm(body.GetPosition()),
                      .rotation = ToGlm(body.GetRotation()),
                      .kind = forest.kindNames[forest.kinds[number]],
                      .size = SizeOf(*body.GetShape())};
}

void PhysicsWorld::PlacedEdges(ECS::Entity entity, const glm::dvec3 &centre, std::vector<glm::vec3> &out) const
{
    out.clear();
    const std::unordered_map<std::uint32_t, Impl::PlacedBodies>::const_iterator forest =
        _impl->forests.find(entity.index);
    if (_impl->SlotFor(entity) == nullptr || forest == _impl->forests.end() || !IsFinite(centre))
    {
        return;
    }

    const JPH::Vec3 reach = JPH::Vec3::sReplicate(kPlacedOutlineReach);
    const JPH::Vec3 middle(ToJolt(centre));
    JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> nearby;
    _impl->physicsSystem.GetBroadPhaseQuery().CollideAABox(JPH::AABox(middle - reach, middle + reach), nearby,
                                                           JPH::SpecifiedBroadPhaseLayerFilter(BPLayers::Static));
    for (const JPH::BodyID &id : nearby.mHits)
    {
        const JPH::BodyLockRead lock(_impl->physicsSystem.GetBodyLockInterface(), id);
        if (!lock.Succeeded() || EntityOfUserData(lock.GetBody().GetUserData()) != entity)
        {
            continue;
        }
        const JPH::Body &body = lock.GetBody();
        const JPH::Shape *shape = body.GetShape();
        const float size = SizeOf(*shape);
        if (shape->GetSubType() == JPH::EShapeSubType::Scaled)
        {
            shape = static_cast<const JPH::ScaledShape *>(shape)->GetInnerShape();
        }
        const glm::quat rotation = ToGlm(body.GetRotation());
        const glm::vec3 position{ToGlm(body.GetPosition()) - forest->second.origin};
        for (const glm::vec3 &corner : _impl->OutlineOfBuilt(shape))
        {
            out.push_back(position + rotation * (corner * size));
        }
    }
}

} // namespace Assisi::Physics
