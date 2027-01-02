/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file PhysicsComponents.hpp
/// @brief ECS components for Jolt physics integration.

#include <Assisi/Prelude.hpp>
#include <Assisi/Core/AssetId.hpp>
#include <Assisi/Core/Bitmask.hpp>
#include <Assisi/ECS/Entity.hpp>
#include <Assisi/Math/GLM.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

namespace Assisi::Physics
{

/// @brief Which shape a Collider builds: a primitive, or the collision a model
/// carries.
///
/// AENUM so it reflects as a dropdown and serializes by value. Each shape reads
/// a different subset of Collider's fields, which use AFIELD(radio) so the
/// inspector only shows the ones the chosen shape actually uses.
AENUM()
enum class ColliderShape : std::uint8_t
{
    Box,      ///< Axis-aligned box from `halfExtents`.
    Sphere,   ///< Sphere from `radius`.
    Capsule,  ///< Capsule (cylinder + hemispherical caps) from `radius` + `halfHeight`.
    Cylinder, ///< Cylinder from `radius` + `halfHeight`.

    /// The pieces `collisionAsset` authored, or the convex hull of the whole
    /// model when it authored none. Works on any body.
    Convex,

    /// The model's exact triangles. Static and kinematic bodies only: on a
    /// dynamic one it is an error, and the body takes Convex instead.
    Mesh,

    /// The ground drawn by the Terrain on the same entity, whose heights and
    /// size it takes. Static only: on or below something that moves it is an
    /// error, and the collider is left out.
    Terrain,

    /// The copies drawn by the PlacedMeshes on the same entity, each a body of
    /// its own, shaped by its kind's `collisionAsset`. Static only, as Terrain
    /// is. A query or a contact names the copy by its number.
    Placed,
    Count_,
};

/// @brief What kind of thing a body is, for deciding what it interacts with.
///
/// A body is on exactly one channel and carries a mask of the channels it
/// collides with; two bodies interact only if each one's mask includes the
/// other's channel. The same pair applies to a query, which is a participant
/// like any other — a line-of-sight ray is something on @ref Visibility, and a
/// surface opts out of being seen by dropping that channel from its own mask.
///
/// The enumerators are the engine's own channels. The slots between the last of
/// them and `Count_` belong to the game, which takes them with GameChannel and
/// names them in CollisionChannelNames.hpp.
///
/// An enumerator's value is its bit position in every mask stored in a level
/// file, so each is spelled out: renumbering one silently re-aims every mask
/// authored under the old numbering.
AENUM()
enum class CollisionChannel : std::uint8_t
{
    World = 0,      ///< Ordinary physical matter: floors, walls, props, crates.
    Character = 1,  ///< Player and NPC bodies.
    Trigger = 2,    ///< A volume that detects what enters it and blocks nothing.
    Visibility = 3, ///< Queries only: line of sight, editor picking.
    Camera = 4,     ///< Queries only: camera collision.

    /// The parts of a character a shot can hit. A convention, not a rule: the
    /// engine treats it like any other channel.
    Hitbox = 5,

    /// Queries only: what stands between a Simulated sound and its listener.
    Sound = 6,

    /// One past the last slot: a mask has a bit for every channel, the game's
    /// included.
    Count_ = 32,
};

static_assert(static_cast<std::uint32_t>(CollisionChannel::Count_) == Core::kBitmaskWidth<std::uint32_t>,
              "Every bit of a channel mask is a channel, and every channel has a bit.");

/// The first slot after the engine's own channels.
inline constexpr std::uint32_t kFirstGameChannel = static_cast<std::uint32_t>(CollisionChannel::Sound) + 1u;

/// How many channels a game may take.
inline constexpr std::uint32_t kGameChannelCount =
    static_cast<std::uint32_t>(CollisionChannel::Count_) - kFirstGameChannel;

/// Deliberately not constexpr: GameChannel calls it only for an index out of
/// range, and calling it while evaluating a consteval function is what turns that
/// index into a build error naming this function.
void GameChannelIndexIsOutOfRange();

/// @brief The game's channel @p index, from 0 to kGameChannelCount - 1.
///
/// consteval, so an index out of range is a build error rather than a channel
/// that aliases another.
consteval CollisionChannel GameChannel(std::uint32_t index)
{
    if (index >= kGameChannelCount)
    {
        GameChannelIndexIsOutOfRange();
    }
    return static_cast<CollisionChannel>(kFirstGameChannel + index);
}

/// The density of water, in kg/m³: what a collider weighs unless it says
/// otherwise.
inline constexpr float kWaterDensity = 1000.f;

/// Collider::collisionPiece naming every piece of the model.
inline constexpr std::int32_t kAllCollisionPieces = -1;

/// @brief What a Collider under a RigidBody becomes.
AENUM()
enum class ColliderAttach : std::uint8_t
{
    /// Part of the RigidBody's own shape: it turns with the body and adds to
    /// its mass.
    Piece,

    /// A body of its own that rides along at its entity's pose, adding no mass.
    Body,
    Count_,
};

/// @brief Every channel — the mask a body carries unless it narrows it, so a
/// body defaults to interacting with everything and an author subtracts rather
/// than having to enumerate.
inline constexpr Core::Bitmask<CollisionChannel, std::uint32_t> AllChannels =
    Core::Bitmask<CollisionChannel, std::uint32_t>::All();

/// @brief Which way a RigidBody moves.
///
/// There is no static: an immovable thing is a Collider with no RigidBody.
AENUM()
enum class MotionType : std::uint8_t
{
    Dynamic,   ///< Moved by the simulation: gravity, collisions, velocity.
    Kinematic, ///< Moved only by its Transform; pushes dynamic bodies and is pushed by nothing.
    Count_,
};

/// @brief One degree of freedom a RigidBody can be held in.
AENUM()
enum class LockedAxis : std::uint8_t
{
    LinearX,
    LinearY,
    LinearZ,
    AngularX,
    AngularY,
    AngularZ,
    Count_,
};

/// @brief A collision shape, and what touching it is like.
///
/// On its own it is static geometry: a wall, a floor, a trigger volume that
/// never moves. Add a RigidBody to make it move. What one on a child entity is
/// depends on what is above it; see ColliderRole. The shape is built at the
/// entity's world scale, composed through its parents; a sphere or a capsule
/// takes one scale on every axis and a cylinder one across its round axes, so
/// a non-uniform scale on those is clamped, with a warning. The Terrain and
/// Placed shapes lie as they are drawn: they take no scale, no turn and no
/// offset.
///
/// `shape` is a radio source: each dimension field lists the shapes it applies
/// to and vanishes from the inspector for the others.
///
/// Replicated, and load-bearing: a client builds its own body for a mirrored
/// entity from this and its RigidBody.
ACOMP(replicable, requires = {Transform}, excludes = {Character})
struct Collider
{
    /// Turns the shape about the entity's origin.
    AFIELD() glm::quat offsetRotation{1.f, 0.f, 0.f, 0.f};

    /// The model whose collision a Convex or Mesh shape is. One cooked shape is
    /// shared by every collider that names the same model.
    AFIELD(radioListen = {source = shape, value = {Convex, Mesh}, behavior = vanish})
    Core::AssetId collisionAsset;

    AFIELD(radioListen = {source = shape, value = Box, behavior = vanish})
    glm::vec3 halfExtents{0.5f, 0.5f, 0.5f}; ///< Box half-extents, before scale.

    /// Moves the shape away from the entity's origin, in the entity's own
    /// axes, so it is scaled with the shape.
    AFIELD() glm::vec3 offsetPosition{0.f};

    AFIELD(min = 0.0, radioListen = {source = shape, value = {Sphere, Capsule, Cylinder}, behavior = vanish})
    float radius = 0.5f; ///< Sphere/Capsule/Cylinder radius, before scale.
    AFIELD(min = 0.0, radioListen = {source = shape, value = {Capsule, Cylinder}, behavior = vanish})
    float halfHeight = 0.5f; ///< Capsule/Cylinder half-height of the cylindrical part, before scale.

    /// How strongly a surface sliding across this one is held back. Two
    /// touching bodies use the geometric mean of theirs.
    AFIELD(min = 0.0) float friction = 0.2f;

    /// How much speed an impact gives back: 0 stops dead, 1 loses nothing, and
    /// above 1 the body gains speed on every bounce. Two touching bodies use the
    /// larger of theirs. An impact slower than 1 m/s does not bounce at all, so
    /// a body at rest stays at rest whatever this is.
    AFIELD(min = 0.0) float restitution = 0.f;

    /// kg/m³. With its volume, how much this collider adds to its body's mass,
    /// and where the body's centre of mass falls.
    AFIELD(min = 0.0) float density = kWaterDensity;

    /// One piece of a Convex model, by its place in the model's list of pieces,
    /// or -1 for all of them. One piece is built at the collider's own origin
    /// rather than where the model put it, so a child entity standing where the
    /// piece was is that piece, its shape still shared.
    AFIELD(min = -1, radioListen = {source = shape, value = Convex, behavior = vanish})
    int32_t collisionPiece = kAllCollisionPieces;

    /// The channels this collider collides with. Interaction needs both sides
    /// to agree, so clearing a bit here stops the pair whatever the other says.
    AFIELD() Core::Bitmask<CollisionChannel, std::uint32_t> collidesWith = AllChannels;

    /// @brief Which channel this collider is on.
    ///
    /// `Trigger` is not just a label: it makes the collider a sensor, detected
    /// by what enters it and blocking nothing. That is why there is no
    /// separate "is trigger" flag — a solid body on the trigger channel, or a
    /// pass-through body on any other, cannot be expressed and could only be a
    /// mistake.
    AFIELD() CollisionChannel channel = CollisionChannel::World;

    AFIELD(radioBroadcast) ColliderShape shape = ColliderShape::Box; ///< Collision primitive to build.

    /// Under a RigidBody, whether this is part of the body or rides along as a
    /// body of its own. A collider on the Trigger channel always rides along:
    /// Jolt makes a whole body a sensor or none of it.
    AFIELD() ColliderAttach attach = ColliderAttach::Piece;

    /// False takes the collider out of the simulation without removing it: no
    /// body, no piece, never hit. For a hitbox live only during an attack.
    AFIELD() bool enabled = true;
};

/// @brief Makes a Collider move.
///
/// Every field is about responding to forces, which is why a wall has none of
/// them: static geometry is a Collider with no RigidBody. Edits apply to the
/// live body; adding or removing a RigidBody rebuilds it.
///
/// No Parent: the simulation owns this entity's pose, so it cannot also be
/// relative to another entity's.
ACOMP(replicable, requires = {Transform, BodyState}, excludes = {Parent, Character})
struct RigidBody
{
    /// Kilograms. 0 adds up every collider of the body, each by its volume and
    /// density; anything else scales that total to this.
    AFIELD(min = 0.0) float mass = 0.f;

    /// Fraction of linear speed lost per second, as though through air.
    AFIELD(min = 0.0) float linearDamping = 0.05f;

    /// Fraction of spin lost per second.
    AFIELD(min = 0.0) float angularDamping = 0.05f;

    /// Multiplies the world's gravity for this body alone. 0 floats.
    AFIELD() float gravityScale = 1.f;

    /// The degrees of freedom the body may not move in. Locking every
    /// rotation keeps a body upright; locking a translation keeps it in a
    /// plane.
    AFIELD() Core::Bitmask<LockedAxis, std::uint8_t> lockedAxes;

    AFIELD() MotionType motion = MotionType::Dynamic;

    /// Continuous collision detection: a fast small body is swept rather than
    /// moved, so it cannot pass through a thin wall between two steps.
    AFIELD() bool ccd = false;

    /// @brief Whether the body may fall asleep when it comes to rest.
    ///
    /// A sleeping body costs nothing until something wakes it. A kinematic
    /// sensor that is never allowed to sleep notices bodies already at rest,
    /// including when the volume is moved onto them; one that may sleep learns
    /// about a resting body only when that body is woken.
    AFIELD() bool allowSleep = true;
};

/// @brief How a rider is in touch with a carrier. Each value reaches further
/// than the one before and includes it.
AENUM()
enum class CarrierContact : std::uint8_t
{
    Touch,  ///< Standing on one of the carrier's colliders; brushing its side is not enough.
    Volume, ///< Touch, or inside one of the carrier's CarrierVolume triggers.
    Count_,
};

/// @brief What a rider a carrier holds moves with while it stands on ground
/// that is not the carrier.
AENUM()
enum class CarrierFooting : std::uint8_t
{
    Ground,  ///< The ground it stands on, as any character does: the carrier sweeps past it.
    Carrier, ///< The carrier: it stays still in the carrier's frame and slides over the ground.
    Count_,
};

/// @brief A body that carries the characters riding it in its own frame.
///
/// A rider is moved with its carrier every step, turning with it, so it
/// neither slides on a rocking deck nor lags on a fast one. A body without one
/// still lends a character standing on it its velocity, which is enough for a
/// slow, flat platform. Characters opt out with CharacterOption::RidesBases.
///
/// A rider kept while in the air stays in the carrier's frame: it is carried,
/// steers and falls relative to the carrier, and so turns and speeds up with
/// it.
ACOMP(replicable, requires = {RigidBody})
struct Carrier
{
    /// Seconds a rider is kept after @ref hold stops holding it, so a hop or
    /// a bump does not let go. Standing on anything else lets go at once.
    AFIELD(min = 0.0) float graceTime = 0.f;

    /// How much of the carrier's horizontal speed, over the ground it last
    /// stood on, a rider takes up when it boards. At 1 it lands moving with
    /// the deck as it moved over where it came from; at 0 it keeps its speed
    /// and slides until friction stops it.
    AFIELD(min = 0.0, max = 1.0) float grip = 1.f;

    /// What starts a ride.
    AFIELD() CarrierContact join = CarrierContact::Touch;

    /// What keeps a ride going.
    AFIELD() CarrierContact hold = CarrierContact::Touch;

    /// What a held rider standing on other ground moves with. Only a rider
    /// held by its volume, or by gameplay, can be standing on other ground.
    AFIELD() CarrierFooting footing = CarrierFooting::Ground;

    /// A carrier that would take a rider takes it from one with a lower
    /// priority. On a tie the rider keeps the one it is on.
    AFIELD() uint8_t priority = 0;
};

/// @brief Marks a trigger under a Carrier as the carrier's volume: being inside
/// it is CarrierContact::Volume. A trigger under a carrier is no volume unless
/// marked, since it may be a pickup zone or anything else.
ACOMP(replicable, requires = {Collider})
struct CarrierVolume
{
};

/// @brief What a RigidBody is doing, after the last step.
///
/// The physics world writes it after every step for each body that moved.
/// Writing `linearVelocity` or `angularVelocity` sets the body's velocity
/// before the next step, waking it; a velocity written before the body exists
/// is the one it starts with. `asleep` is the simulation's answer and a write
/// to it does nothing. When the body is destroyed this goes back to rest.
ACOMP(transient, tracked)
struct BodyState
{
    AFIELD() glm::vec3 linearVelocity{0.f};  ///< m/s.
    AFIELD() glm::vec3 angularVelocity{0.f}; ///< rad/s.
    AFIELD() bool asleep = false;
};

// ---------------------------------------------------------------------------
// Joints
// ---------------------------------------------------------------------------
//
// A joint attaches the body of the entity carrying it to another body, or to
// the world, and comes in one component per kind. Whichever of the two bodies
// carries it, it holds both ways. The two need not touch: each is held where
// it was relative to the other when the joint was built, and bodies joined
// directly do not collide with each other unless `collideConnected` says so.
//
// The entity must have a body of its own: a Collider and a Transform, with or
// without a RigidBody, and no Parent. Anchors and axes are in its own axes,
// scaled with it as a Collider's offset is. A joint is built once both bodies
// exist, and is gone when either body or the component goes.
//
// `breakForce` and `breakTorque` break the joint when one step pulls or twists
// it harder; 0 never breaks. A broken joint is reported by
// PhysicsWorld::BrokenJoints and its component removed.

/// @brief Holds two bodies in the pose they were built in, as if welded.
ACOMP(replicable, requires = {Transform}, excludes = {Character})
struct FixedJoint
{
    AFIELD() glm::vec3 anchor{0.f}; ///< Where the weld is drawn. It holds the two as they stand wherever it is.
    AFIELD() ECS::Entity other{ECS::NullEntity}; ///< The other body, or nothing for the world.
    AFIELD(min = 0.0) float breakForce = 0.f; ///< N.
    AFIELD(min = 0.0) float breakTorque = 0.f; ///< N·m.
    AFIELD() bool collideConnected = false;
};

/// @brief Lets two bodies turn freely about a shared point: a ball and socket,
/// or a link of a chain.
ACOMP(replicable, requires = {Transform}, excludes = {Character})
struct PointJoint
{
    AFIELD() glm::vec3 anchor{0.f}; ///< The pivot.
    AFIELD() ECS::Entity other{ECS::NullEntity}; ///< The other body, or nothing for the world.
    AFIELD(min = 0.0) float breakForce = 0.f; ///< N.
    AFIELD() bool collideConnected = false;
};

/// @brief Lets two bodies turn about one axis through a shared point: a door,
/// a wheel, a lever.
ACOMP(replicable, requires = {Transform}, excludes = {Character})
struct HingeJoint
{
    AFIELD() glm::vec3 anchor{0.f}; ///< A point on the axle.
    AFIELD() glm::vec3 axis{0.f, 1.f, 0.f}; ///< The axle's direction.
    AFIELD() ECS::Entity other{ECS::NullEntity}; ///< The other body, or nothing for the world.

    /// Degrees either way from the angle it was built at. -180 to 180 is free.
    AFIELD(min = -180.0, max = 0.0) float minAngle = -180.f;
    AFIELD(min = 0.0, max = 180.0) float maxAngle = 180.f;

    /// Hz. 0 stops dead at a limit; above 0 a limit gives like a spring of
    /// this frequency and pulls back. Higher is stiffer.
    AFIELD(min = 0.0) float limitSpringFrequency = 0.f;

    /// How quickly a soft limit stops bouncing: 0 never, 1 without overshooting.
    AFIELD(min = 0.0) float limitSpringDamping = 1.f;

    /// N·m resisting the turn while no HingeMotor drives it. A door with
    /// friction stays where it is pushed.
    AFIELD(min = 0.0) float friction = 0.f;

    AFIELD(min = 0.0) float breakForce = 0.f; ///< N.
    AFIELD(min = 0.0) float breakTorque = 0.f; ///< N·m.
    AFIELD() bool collideConnected = false;
};

/// @brief Lets two bodies slide along one axis without turning: a drawer, a
/// piston, a lift on a rail.
ACOMP(replicable, requires = {Transform}, excludes = {Character})
struct SliderJoint
{
    AFIELD() glm::vec3 anchor{0.f};
    AFIELD() glm::vec3 axis{0.f, 1.f, 0.f}; ///< The rail's direction.
    AFIELD() ECS::Entity other{ECS::NullEntity}; ///< The other body, or nothing for the world.

    /// Metres along the axis from where it was built.
    AFIELD() float minDistance = -1.f;
    AFIELD() float maxDistance = 1.f;

    /// Hz. 0 stops dead at a limit; above 0 a limit gives like a spring.
    AFIELD(min = 0.0) float limitSpringFrequency = 0.f;

    /// How quickly a soft limit stops bouncing: 0 never, 1 without overshooting.
    AFIELD(min = 0.0) float limitSpringDamping = 1.f;

    /// N resisting the slide while no SliderMotor drives it.
    AFIELD(min = 0.0) float friction = 0.f;

    AFIELD(min = 0.0) float breakForce = 0.f; ///< N.
    AFIELD(min = 0.0) float breakTorque = 0.f; ///< N·m.
    AFIELD() bool collideConnected = false;
};

/// @brief Keeps a point on each body within a range of each other: a rope
/// when the range is wide, a rod when its ends are equal.
ACOMP(replicable, requires = {Transform}, excludes = {Character})
struct DistanceJoint
{
    AFIELD() glm::vec3 anchor{0.f}; ///< This body's end.

    /// The other end, in this entity's space when the joint is built: a point
    /// on the other body, or in the world when there is none.
    AFIELD() glm::vec3 otherAnchor{0.f};

    AFIELD() ECS::Entity other{ECS::NullEntity}; ///< The other body, or nothing for the world.

    /// Metres between the two ends.
    AFIELD(min = 0.0) float minDistance = 0.f;
    AFIELD(min = 0.0) float maxDistance = 1.f;

    /// Hz. 0 stops dead at a limit; above 0 a limit stretches like a spring.
    AFIELD(min = 0.0) float limitSpringFrequency = 0.f;

    /// How quickly a soft limit stops bouncing: 0 never, 1 without overshooting.
    AFIELD(min = 0.0) float limitSpringDamping = 1.f;

    AFIELD(min = 0.0) float breakForce = 0.f; ///< N.
    AFIELD() bool collideConnected = false;
};

/// @brief Lets two bodies tilt their axis within a cone and twist about it: a
/// shoulder, a hip, a neck.
ACOMP(replicable, requires = {Transform}, excludes = {Character})
struct SwingTwistJoint
{
    AFIELD() glm::vec3 anchor{0.f}; ///< The pivot.
    AFIELD() glm::vec3 axis{0.f, 1.f, 0.f}; ///< The axis that tilts and twists, like an upper arm.
    AFIELD() ECS::Entity other{ECS::NullEntity}; ///< The other body, or nothing for the world.

    /// Degrees the axis may tilt from where it was built, any way.
    AFIELD(min = 0.0, max = 180.0) float swingAngle = 45.f;

    /// Degrees of twist about the axis either way from where it was built.
    AFIELD(min = -180.0, max = 0.0) float minTwist = -45.f;
    AFIELD(min = 0.0, max = 180.0) float maxTwist = 45.f;

    /// N·m resisting any turn. What makes a ragdoll's limbs stiff rather
    /// than floppy.
    AFIELD(min = 0.0) float friction = 0.f;

    AFIELD(min = 0.0) float breakForce = 0.f; ///< N.
    AFIELD(min = 0.0) float breakTorque = 0.f; ///< N·m.
    AFIELD() bool collideConnected = false;
};

/// @brief How a motor drives its joint.
AENUM()
enum class MotorMode : std::uint8_t
{
    Velocity, ///< At `target` per second, for as long as it has the strength.
    Position, ///< To `target`, springing there and holding.
    Count_,
};

/// @brief Turns a HingeJoint by itself: a powered door, a drawbridge, a fan.
ACOMP(replicable, requires = {HingeJoint})
struct HingeMotor
{
    /// Degrees per second, or degrees from the angle the hinge was built at.
    AFIELD() float target = 0.f;

    /// The most torque it turns with (N·m). 0 is no limit.
    AFIELD(min = 0.0) float maxTorque = 0.f;

    AFIELD() MotorMode mode = MotorMode::Velocity;
};

/// @brief Slides a SliderJoint by itself: a lift, a piston, a sliding door.
ACOMP(replicable, requires = {SliderJoint})
struct SliderMotor
{
    /// Metres per second, or metres from where the slider was built.
    AFIELD() float target = 0.f;

    /// The most force it pushes with (N). 0 is no limit.
    AFIELD(min = 0.0) float maxForce = 0.f;

    AFIELD() MotorMode mode = MotorMode::Velocity;
};

/// @brief What is under a character, and therefore what it may do next.
///
/// Mirrors the four cases the character solver distinguishes rather than
/// collapsing them to a bool, because each one wants a different response:
/// @ref OnGround may jump, @ref OnSteepGround is sliding and must not,
/// @ref NotSupported is touching something that cannot hold it, and @ref InAir
/// is touching nothing at all.
AENUM()
enum class GroundState : std::uint8_t
{
    OnGround,      ///< Standing on a surface within the walkable slope.
    OnSteepGround, ///< On a surface too steep to hold; sliding down it.
    NotSupported,  ///< Touching something, held up by none of it.
    InAir,         ///< Touching nothing.
    Count_,
};

/// @brief Which of a character's two shapes is current.
///
/// Two rather than a continuous height because standing up is a question that
/// can be refused — the shape has to fit — and a refusal is only answerable
/// about a specific shape.
AENUM()
enum class Stance : std::uint8_t
{
    Standing,
    Crouching,
    Count_,
};

/// @brief What a character's last simulation step left behind.
///
/// Every Character brings one, and the physics world writes it after every
/// step. Read rather than written: a system that wants to *change* a character
/// writes its CharacterIntent instead.
ACOMP(transient)
struct CharacterState
{
    /// Velocity after the step, so an animation graph reads what the character
    /// actually did rather than what it asked for. World space, including the
    /// ground's own motion when riding a platform or a base. Standing, it holds
    /// nothing heading into the ground, so standing still reads as zero.
    AFIELD() glm::vec3 velocity{0.f};

    /// Unit normal of the surface below, pointing up out of it. Zero when
    /// @ref ground is InAir. Meaningful even when the slope is too steep, which
    /// is what lets a slide be aimed down the fall line.
    AFIELD() glm::vec3 groundNormal{0.f};

    /// World-space velocity of whatever is underfoot, zero for static ground.
    /// Already folded into @ref velocity; exposed separately so gameplay can
    /// tell "moving because the floor moved" from "moving because I walked".
    AFIELD() glm::vec3 groundVelocity{0.f};

    /// The entity underfoot, or NullEntity when there is none or its body has
    /// no entity. Check it is still alive before acting on it — the body may
    /// have been destroyed since the step that recorded it.
    AFIELD() ECS::Entity groundEntity{ECS::NullEntity};

    /// The carrier the character is riding, moving in its frame, or NullEntity
    /// when it rides nothing. See Carrier.
    AFIELD() ECS::Entity baseEntity{ECS::NullEntity};

    /// Seconds since the character was last @ref GroundState::OnGround, zero
    /// while it still is. What an animation graph filters a one-frame stair
    /// flicker with.
    AFIELD() float timeSinceGrounded = 0.f;

    /// Height of the eye above the feet right now (m). Eases between the
    /// Character's two eye heights as the stance changes, and jumps by the
    /// difference between the two capsule heights when a stance change in the
    /// air moves the feet, so the eye itself stays where it was.
    AFIELD() float eyeHeight = 0.f;

    /// How fast it moves across what it stands on (m/s): @ref velocity less
    /// @ref groundVelocity, along the ground. What an animation's walk and run
    /// speed reads, so a character standing still on a moving deck stands
    /// rather than runs.
    AFIELD() float groundSpeed = 0.f;

    /// How many times it has jumped. Goes up by one on the step a jump fires,
    /// so something that reads it once a frame sees every jump even when a
    /// frame runs several steps: a jump animation fires when it changes.
    AFIELD() std::uint32_t jumps = 0;

    /// How many times it has landed: touched walkable ground after a jump, or
    /// after a fall longer than a stair edge's. Counted like @ref jumps.
    AFIELD() std::uint32_t landings = 0;

    AFIELD() GroundState ground = GroundState::InAir;

    /// The stance the character is **actually** in, which is not always the one
    /// it was asked for: standing up under a low ceiling leaves it crouched.
    AFIELD() Stance stance = Stance::Standing;

    /// Whether a jump asked for now would fire.
    ///
    /// Deliberately not `ground == OnGround`. Within the CharacterLocomotion's
    /// coyote time a character that has already left the ground may still jump,
    /// and one that has jumped and not yet landed may not even if it is
    /// momentarily touching something. Gameplay and animation should ask this;
    /// @ref ground stays the simulation's plain answer about what is underfoot.
    /// Always false for a character with no movement component.
    AFIELD() bool canJump = false;

    /// Whether the last step sprinted: asked to while moving, within its
    /// CharacterLocomotion's rules, and not crouched.
    AFIELD() bool sprinting = false;
};

/// @brief What happens to a character's speed when it jumps on the step it
/// lands.
///
/// Friction is a ground force and a jumping character is not on the ground, so
/// a jump timed to the landing step keeps all the speed gained in the air. This
/// says how much of it survives the take-off.
AENUM()
enum class BunnyHopPolicy : std::uint8_t
{
    Allow,    ///< Nothing is taken away; chained hops keep building speed.
    Cap,      ///< Take-off speed is limited to bunnyHopSpeedCap times walkSpeed.
    Disallow, ///< Take-off speed is limited to walkSpeed, so hopping gains nothing.

    /// Half-Life 2's rule. A jump adds speed along the way the character faces
    /// when it is asking to go forward, and takes away whatever that leaves over
    /// the limit — also along the way it faces, not the way it is moving. A
    /// character travelling backwards over the limit is therefore pushed faster
    /// by every jump, which is the accelerated back hop.
    Boost,
    Count_,
};

/// @brief Something a character does unless the game turns it off.
AENUM()
enum class CharacterOption : std::uint8_t
{
    PushesBodies,  ///< Shoves the bodies it walks into.
    Pushable,      ///< Is shoved by bodies that move or fall into it. Never by another character: characters block each other.
    RidesBases,    ///< Rides a Carrier it is in touch with.
    TurnsWithBase, ///< While riding, its facing turns with the carrier's yaw.
    Count_,
};

/// Every CharacterOption: what a character does by default.
inline constexpr Core::Bitmask<CharacterOption, std::uint8_t> AllCharacterOptions =
    Core::Bitmask<CharacterOption, std::uint8_t>::All();

/// @brief A character: the capsule a player or an NPC is, and how it meets the
/// world.
///
/// How it walks and jumps is not here. A SourceMovement or an ArcadeMovement
/// beside it chooses the movement, and CharacterLocomotion holds the speeds
/// both read. A Character with neither does not walk or jump: on the ground it
/// stays still on what it stands on, and in the air it keeps its horizontal
/// speed and falls at the world's gravity.
///
/// Every field here is something a designer tunes. The solver tolerances that
/// only a physics programmer would touch are named constants inside the
/// physics module instead, so this struct stays a list of decisions about feel
/// rather than a wall of numbers.
///
/// A character is on CollisionChannel::Character or on one of the game's own
/// channels, never on another of the engine's: one on World would be a rigid
/// body with extra steps, and one on Trigger could not be a sensor and a solid
/// volume at once.
///
/// No Collider or RigidBody beside it: a character already owns a body (its
/// inner capsule), and a second one would collide with its own character. No
/// Parent either: the simulation owns its pose.
///
/// **The entity's Transform sits at the character's feet**, not at the middle
/// of the capsule, so an author places a character by standing it on the floor.
ACOMP(replicable, requires = {Transform, CharacterIntent, CharacterState}, excludes = {Parent, RigidBody, Collider})
struct Character
{
    /// The channels this character collides with. Interaction needs both sides to
    /// agree, so clearing a bit here stops the pair whatever the other body says.
    AFIELD() Core::Bitmask<CollisionChannel, std::uint32_t> collidesWith = AllChannels;

    AFIELD(min = 0.0) float radius = 0.3f; ///< Capsule radius; half the character's width.

    /// Half the height of the capsule's cylindrical part, so the standing
    /// character is `2 * (halfHeight + radius)` tall. The default is a 1.8 m
    /// figure.
    AFIELD(min = 0.0) float halfHeight = 0.6f;

    /// @ref halfHeight while crouching. Clamped to @ref halfHeight on use: a
    /// crouch taller than standing is not a crouch.
    AFIELD(min = 0.0) float crouchHalfHeight = 0.3f;

    /// Steepest surface that still counts as ground. Above it the character is
    /// OnSteepGround and slides. Capped below 90 because a vertical surface is a
    /// wall — at exactly 90 every wall becomes a floor and the character walks
    /// up it.
    AFIELD(min = 0.0, max = 89.0) float maxSlopeDegrees = 50.f;

    /// Tallest step the character climbs without jumping, and equally the
    /// furthest it is held down to the floor while descending one — a stair
    /// walked up must be walkable back down. Clamped to the capsule's standing
    /// half-height on use: a step taller than that is a wall, whatever the
    /// author typed.
    AFIELD(min = 0.0) float maxStepHeight = 0.4f;

    /// Height of the eye above the feet while standing (m). A camera parented
    /// to the character is kept at the character's eye height, which rests here.
    AFIELD(min = 0.0) float eyeHeight = 1.5f;

    /// @ref eyeHeight while crouching. The default is lower by exactly the
    /// difference between the two capsule heights, which is what makes a crouch
    /// in the air leave the view where it was while the feet come up.
    AFIELD(min = 0.0) float crouchEyeHeight = 0.9f;

    /// How fast the eye moves between the two heights (m/s). The default covers
    /// the distance in a fifth of a second.
    AFIELD(min = 0.0) float eyeSpeed = 3.f;

    /// Mass used when pushing down on what it stands on, and when deciding how
    /// far a push moves it (kg).
    AFIELD(min = 0.0) float mass = 70.f;

    /// Greatest force the character can push another body with (N). Zero makes
    /// it unable to shift anything: bodies become immovable walls to it.
    AFIELD(min = 0.0) float pushStrength = 100.f;

    /// What the character does; see CharacterOption. Clearing Pushable makes
    /// it immovable by anything but its own movement, which an NPC that must
    /// hold its mark wants. Clearing PushesBodies differs from a zero
    /// @ref pushStrength only in intent; both are honoured.
    AFIELD() Core::Bitmask<CharacterOption, std::uint8_t> options = AllCharacterOptions;

    /// What this character is, to everything deciding whether to meet it, other
    /// characters included. Character, or one of the game's own channels to
    /// tell kinds of character apart: players on their own channel, with it left
    /// out of their @ref collidesWith, walk through each other and still meet
    /// everyone else. Any other of the engine's channels is taken as Character.
    AFIELD() CollisionChannel channel = CollisionChannel::Character;
};

/// @brief A named set of the speeds and jump arc in CharacterLocomotion.
AENUM()
enum class LocomotionPreset : std::uint8_t
{
    /// A brisk run and a short, heavy jump whose arc rises about 0.4 m: what
    /// SourceMovement is tuned for.
    Source,
    /// Faster on the ground, with a jump that rises about 1 m under the world's
    /// own gravity: what ArcadeMovement is tuned for.
    Arcade,
    /// The fields of CharacterLocomotion, as authored.
    Custom,
    Count_,
};

/// @brief The values a LocomotionPreset stands for.
struct LocomotionSettings
{
    float walkSpeed = 0.f;
    float crouchSpeedScale = 0.f;
    float jumpSpeed = 0.f;
    float gravityScale = 0.f;
};

/// LocomotionPreset::Source.
inline constexpr LocomotionSettings kSourceLocomotion{
    .walkSpeed = 3.62f, .crouchSpeedScale = 0.333f, .jumpSpeed = 3.05f, .gravityScale = 1.165f};

/// LocomotionPreset::Arcade.
inline constexpr LocomotionSettings kArcadeLocomotion{
    .walkSpeed = 5.f, .crouchSpeedScale = 0.4f, .jumpSpeed = 4.5f, .gravityScale = 1.f};

/// Every preset but Custom, in the order LocomotionPreset declares them.
inline constexpr std::array<LocomotionSettings, static_cast<std::size_t>(LocomotionPreset::Custom)>
kLocomotionPresets{{kSourceLocomotion, kArcadeLocomotion}};

static_assert(static_cast<std::size_t>(LocomotionPreset::Custom) + 1 ==
              static_cast<std::size_t>(LocomotionPreset::Count_),
              "Custom stays the last LocomotionPreset; every other one needs a row in kLocomotionPresets.");

/// @brief How fast a character walks and how it jumps, whichever movement it
/// has.
///
/// Brought by SourceMovement and ArcadeMovement, which both read it. On a
/// Character with neither it does nothing.
ACOMP(replicable)
struct CharacterLocomotion
{
    /// The speed the character asks for with a full `move` (m/s). Not a hard
    /// limit under SourceMovement: speed gained in the air or carried off a
    /// moving platform is kept until friction takes it.
    AFIELD(min = 0.0, radioListen = {source = preset, value = Custom, behavior = grey}) float walkSpeed = kSourceLocomotion.walkSpeed;

    /// @ref walkSpeed multiplier while crouching. A scale rather than a second
    /// speed so retuning the walk carries the crouch with it.
    AFIELD(min = 0.0, radioListen = {source = preset, value = Custom, behavior = grey}) float crouchSpeedScale = kSourceLocomotion.crouchSpeedScale;

    /// Upward speed a jump starts with (m/s).
    AFIELD(min = 0.0, radioListen = {source = preset, value = Custom, behavior = grey}) float jumpSpeed = kSourceLocomotion.jumpSpeed;

    /// Multiplies the world's gravity for this character alone. Above 1 falls
    /// heavier and jumps shorter; the arc is what most of a character's weight
    /// reads as.
    AFIELD(min = 0.0, radioListen = {source = preset, value = Custom, behavior = grey}) float gravityScale = kSourceLocomotion.gravityScale;

    /// How long after walking off a ledge a jump still counts as a ground jump
    /// (seconds). Zero is literal ground-only, which reads as a jump that
    /// sometimes ignores the button — the player pressed it a frame after the
    /// edge and nothing happened. Not part of a preset: it forgives the
    /// player's timing rather than shaping the movement.
    AFIELD(min = 0.0) float coyoteTime = 0.1f;

    /// How long before landing a jump request is remembered (seconds). Covers
    /// the opposite mistake: the button pressed a frame before touching down.
    AFIELD(min = 0.0) float jumpBufferTime = 0.15f;

    /// The fastest the character falls (m/s). Zero sets no limit. Not part of a
    /// preset.
    AFIELD(min = 0.0) float maxFallSpeed = 0.f;

    /// @ref walkSpeed multiplier while sprinting: while CharacterIntent::sprint
    /// is asked for, @ref canSprint is set, the character is not crouched, and
    /// it is moving within @ref sprintMaxAngle of where it faces. Not part of a
    /// preset.
    AFIELD(min = 0.0, radioListen = {source = canSprint, value = true, behavior = grey}) float sprintSpeedScale = 1.6f;

    /// The widest angle between where the character faces and where it is
    /// asked to go that it still sprints at (degrees). 180 sprints in any
    /// direction; the default takes in the forward diagonals and leaves out
    /// sideways and backwards.
    AFIELD(min = 0.0, max = 180.0, radioListen = {source = canSprint, value = true, behavior = grey}) float sprintMaxAngle = 50.f;

    /// Which speeds and jump arc these are. Every value but Custom answers for
    /// the four fields it greys out, and follows the preset if its numbers
    /// change; Custom keeps exactly what was typed.
    AFIELD(radioBroadcast) LocomotionPreset preset = LocomotionPreset::Source;

    /// Whether the character may sprint at all. Cleared, asking to sprint
    /// changes nothing.
    AFIELD(radioBroadcast) bool canSprint = true;

    /// Whether a sprint can start and stop in the air. Cleared, the character
    /// keeps the sprint it left the ground with until it lands, so a sprinting
    /// jump carries its speed and asking to sprint mid-air does nothing.
    AFIELD(radioListen = {source = canSprint, value = true, behavior = grey}) bool sprintInAir = false;
};

/// @brief The speeds and jump arc @p locomotion's preset stands for.
[[nodiscard]] inline LocomotionSettings ToLocomotionSettings(const CharacterLocomotion &locomotion)
{
    if (locomotion.preset < LocomotionPreset::Custom)
    {
        return kLocomotionPresets[static_cast<std::size_t>(locomotion.preset)];
    }
    return LocomotionSettings{.walkSpeed = locomotion.walkSpeed,
                              .crouchSpeedScale = locomotion.crouchSpeedScale,
                              .jumpSpeed = locomotion.jumpSpeed,
                              .gravityScale = locomotion.gravityScale};
}

/// @brief After an edit moved @p locomotion's preset off @p previous, fills the
/// four fields it greys out with the preset's numbers: they then show what the
/// character uses, and a switch to Custom starts from the preset that was
/// showing. Nothing if the preset did not change.
inline void SettleLocomotionPreset(CharacterLocomotion &locomotion, LocomotionPreset previous)
{
    if (locomotion.preset == previous)
    {
        return;
    }
    const LocomotionPreset source = locomotion.preset == LocomotionPreset::Custom ? previous : locomotion.preset;
    if (!(source < LocomotionPreset::Custom))
    {
        return;
    }
    const LocomotionSettings &settings = kLocomotionPresets[static_cast<std::size_t>(source)];
    locomotion.walkSpeed = settings.walkSpeed;
    locomotion.crouchSpeedScale = settings.crouchSpeedScale;
    locomotion.jumpSpeed = settings.jumpSpeed;
    locomotion.gravityScale = settings.gravityScale;
}

/// @brief Half-Life 2's movement: friction, then speed gained only along the
/// direction asked for.
///
/// Each step on walkable ground, friction takes speed away first, whether or
/// not the character asks to move. Then speed is added along the requested
/// direction until the velocity's part *along* it reaches the requested speed;
/// what it has sideways is left to friction, which is the short slide of a
/// turn. In the air the requested speed is capped before that test, so holding
/// a direction adds almost nothing and turning the request keeps adding: air
/// strafing. A jump on the landing step skips friction, and @ref bunnyHop says
/// how much of that speed it keeps.
///
/// The defaults are Half-Life 2's, at 1.905 cm to one of its units.
ACOMP(replicable, requires = {Character, CharacterLocomotion}, excludes = {ArcadeMovement})
struct SourceMovement
{
    /// How strongly the ground slows the character, as the fraction of its
    /// speed lost per second.
    AFIELD(min = 0.0) float friction = 4.f;

    /// Below this speed friction acts as though the character were moving this
    /// fast (m/s). Without it the loss shrinks with the speed and a stop creeps
    /// toward zero forever; with it the last of the speed goes at a constant
    /// rate and the stop is firm.
    AFIELD(min = 0.0) float stopSpeed = 1.905f;

    /// How fast speed is gained along the requested direction on the ground, as
    /// a fraction of the requested speed per second: at 10, a tenth of a second
    /// of gain reaches it.
    AFIELD(min = 0.0) float groundAcceleration = 10.f;

    /// The same while airborne. Zero keeps whatever horizontal velocity the
    /// jump launched with and ignores steering entirely.
    AFIELD(min = 0.0) float airAcceleration = 10.f;

    /// In the air, the requested speed is cut down to this before deciding how
    /// much may be added (m/s), while the gain per second still uses the full
    /// requested speed. Holding a direction therefore adds almost nothing, and
    /// turning the request away from the current velocity keeps adding — which
    /// is what lets a strafing jump curve and gain speed.
    AFIELD(min = 0.0) float airWishSpeedCap = 0.5715f;

    /// With BunnyHopPolicy::Cap, the most horizontal speed a jump may leave the
    /// ground with, as a multiple of the walk speed.
    AFIELD(min = 0.0) float bunnyHopSpeedCap = 1.7f;

    /// What a jump on the landing step does with speed gained in the air.
    AFIELD() BunnyHopPolicy bunnyHop = BunnyHopPolicy::Cap;
};

/// @brief Movement that heads straight for the velocity asked for.
///
/// Each step the horizontal velocity, relative to the ground, moves toward the
/// requested one by at most the acceleration times the step, and stops exactly
/// on it. Once nothing is asked for it slows to a stop at the braking rate
/// instead. It never goes faster than it asks to, and in the air it blends
/// toward the request.
///
/// The defaults brake as hard as they accelerate and leave turning to the
/// acceleration.
ACOMP(replicable, requires = {Character, CharacterLocomotion}, excludes = {SourceMovement})
struct ArcadeMovement
{
    /// How hard the character speeds up toward the velocity asked for on the
    /// ground (m/s²). The default reaches walk speed in under a tenth of a
    /// second, which reads as instant; lower it for weight.
    AFIELD(min = 0.0) float groundAcceleration = 60.f;

    /// How hard it slows down on the ground once nothing is asked for (m/s²).
    /// Lower it for a slide to a stop, and far lower for ice.
    AFIELD(min = 0.0) float brakingDeceleration = 60.f;

    /// How quickly, on the ground, its velocity swings round to a new
    /// direction while keeping its speed, as a rate per second: at 10, a tenth
    /// of a second makes up about two thirds of the turn. Zero leaves a turn to
    /// @ref groundAcceleration, which slows the character through it.
    AFIELD(min = 0.0) float turnFriction = 0.f;

    /// How hard it steers toward the velocity asked for in the air (m/s²).
    /// Zero keeps whatever horizontal velocity the jump launched with and
    /// ignores steering entirely.
    AFIELD(min = 0.0) float airAcceleration = 10.f;

    /// How hard it slows down in the air once nothing is asked for (m/s²).
    /// Zero keeps all the momentum it jumped or fell with.
    AFIELD(min = 0.0) float airBrakingDeceleration = 10.f;
};

/// @brief What a character is being asked to do.
///
/// Every Character brings one. The fields are the whole input surface:
/// whatever fills them — a keyboard, an AI, a replicated command — the
/// character behaves the same, which is what lets one controller serve players
/// and NPCs. The physics world reads them every fixed step, and clears @ref jump
/// once it is consumed.
ACOMP(transient)
struct CharacterIntent
{
    /// Where the character is trying to go, in world space. A unit direction
    /// asks for the CharacterLocomotion's walk speed (scaled while crouching),
    /// and a shorter one for proportionally less. The vertical component is
    /// ignored: going up is @ref jump's business and going down is gravity's.
    AFIELD() glm::vec3 move{0.f};

    /// The body to ride whatever the contact, held for as long as it is set,
    /// or NullEntity to leave riding to the carriers the character is in touch
    /// with. Any body with a RigidBody will do, Carrier or not: neither a
    /// Carrier's rules nor CharacterOption::RidesBases apply to it. The physics
    /// world clears it when the body is gone or has no RigidBody.
    AFIELD() ECS::Entity base{ECS::NullEntity};

    /// Multiplies the speed @ref move asks for, whatever CharacterLocomotion's
    /// preset says, sprinting included: below 1 for a slowing effect or an NPC
    /// walking calmly. Held for as long as it is wanted. Negative is taken as
    /// zero.
    AFIELD(min = 0.0) float speedScale = 1.f;

    /// The stance being asked for, held for as long as it is wanted rather than
    /// pulsed. Asking to stand under something too low fails silently and is
    /// retried every step, so a character stands back up by itself once it walks
    /// clear; CharacterState::stance is what it actually managed.
    AFIELD() Stance stance = Stance::Standing;

    /// A request, not a state: set it to ask for a jump, and the step clears it
    /// once it has been taken.
    ///
    /// Remembered briefly rather than only on the step it arrives, so a jump
    /// asked for a few milliseconds before landing still fires on the landing
    /// step instead of being swallowed. Set again every step, the character
    /// jumps again as soon as it may.
    AFIELD() bool jump = false;

    /// Whether to sprint, held for as long as it is wanted like @ref stance.
    /// Speeds the character up by CharacterLocomotion's sprintSpeedScale within
    /// that component's rules; CharacterState::sprinting is whether it did.
    AFIELD() bool sprint = false;
};

} // namespace Assisi::Physics