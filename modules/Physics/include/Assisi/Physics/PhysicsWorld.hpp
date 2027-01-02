/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file PhysicsWorld.hpp
/// @brief Jolt physics simulation wrapper.
///
/// One PhysicsWorld per scene, bound to it for life. The scene's components are
/// the whole interface: an entity with a Collider or a Character and a
/// Transform has a body, an edit to any of its physics components is applied to
/// it, and a write to its Transform moves it. Reconcile() is what notices, and
/// Update() runs it before every step, so nothing outside this module creates,
/// moves or destroys a body.
///
/// Transform is the simulation pose: Update() ends by writing each moving
/// body's pose into it, with its BodyState or CharacterState beside it. Call
/// Update() inside an ECS::FixedStepScope, so the ECS draws those Transforms
/// blended between steps.

#include <Assisi/Core/InternedString.hpp>
#include <Assisi/ECS/SceneFwd.hpp>
#include <Assisi/ECS/Transform.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Physics/CollisionSource.hpp>
#include <Assisi/Physics/PhysicsComponents.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Assisi::Core
{
class JobSystem;
}

namespace Assisi::Physics
{

/// @brief Name and version of the library that simulates, e.g. "jolt 5.7.0".
///
/// Two versions step the same bodies to different places, so machines that
/// simulate the same world have to agree on it.
[[nodiscard]] std::string SimulationVersion();

/// @brief Motion type for newly created bodies.
enum class BodyMotion : std::uint8_t
{
    Static,    ///< Immovable; collides but is never moved by the simulation.
    Dynamic,   ///< Fully simulated; affected by gravity and collisions.
    Kinematic, ///< Moved only by what sets its pose; pushes dynamic bodies and is pushed by nothing.
    Count_,
};

/// @brief A position and orientation in world space.
///
/// Deliberately not ECS::Transform, which is a *local* pose — one under a parent
/// is an offset from that parent. It also carries a scale and a cached world
/// matrix that mean nothing to a body whose size comes from its collider.
struct Pose
{
    glm::quat rotation{1.f, 0.f, 0.f, 0.f};
    glm::dvec3 position{0.0};
};

/// @brief Everything one step of a character reads and leaves behind: enough
/// to put it back where it was and step it again.
///
/// Taken after a step, so @ref intent is what that step consumed and the rest is
/// where it left the character. A jump is cleared from CharacterIntent by the
/// step that takes it; here it is kept.
struct CharacterFrame
{
    /// The physics' own record of the character after the step: where it
    /// stood, on what, and what it was touching. A rewind to this frame puts
    /// that back as it was. Placing the character and asking again what it
    /// stands on does not always give the same answer: a step it has just
    /// climbed counts as ground even where the step's edge alone reads as too
    /// steep, and only what it ran into steers it along a wall. Put back only
    /// while `position` and `velocity` are the ones it was taken with: a frame
    /// given others, such as the host's word, is placed there and asks again.
    std::vector<std::byte> physicsState;
    glm::dvec3 position{0.0}; ///< The feet, in world space.
    CharacterIntent intent;
    /// While riding, its base's rotation when `localFeet` was taken.
    glm::quat baseRotation{1.f, 0.f, 0.f, 0.f};
    /// Its own velocity: relative to its base while it rides one.
    glm::vec3 velocity{0.f};
    /// Its velocity in the world, its base's included. Read back, never put
    /// back: it follows from `velocity` and the base.
    glm::vec3 worldVelocity{0.f};
    glm::vec3 facing{0.f, 0.f, -1.f}; ///< The way it looked during the step.
    /// While riding, its feet in its base's frame.
    glm::vec3 localFeet{0.f};
    /// The world velocity of the ground it last stood on, and while riding,
    /// its world velocity after the sweep.
    glm::vec3 lastGroundVelocity{0.f};
    glm::vec3 groundedWorldVelocity{0.f};
    /// The carrier it rides, or NullEntity.
    ECS::Entity base{ECS::NullEntity};
    float timeSinceGrounded = 0.f;
    float jumpBufferRemaining = 0.f;
    float eyeHeight = 0.f;
    /// While riding, seconds before a carrier that stopped holding it lets go.
    float graceRemaining = 0.f;
    /// CharacterState's counts, put back so a step stepped again does not count
    /// a jump or a landing the live step already did.
    std::uint32_t jumps = 0;
    std::uint32_t landings = 0;
    Stance stance = Stance::Standing;
    /// What it stood on after the step. Read back, never put back: a rewind
    /// finds the ground again where it places the character.
    GroundState ground = GroundState::InAir;
    bool jumpedSinceGrounded = false;
    bool sprinting = false;
    /// Riding: let go after its next carry; seated by gameplay; moving with
    /// other ground it stands on rather than with its base.
    bool leavingBase = false;
    bool basedByIntent = false;
    bool withGround = false;
};

/// @brief A character's jumps and landings, as another machine counts them for
/// a character whose motion that machine decides.
struct CharacterCounts
{
    std::uint32_t jumps = 0;    ///< CharacterState::jumps.
    std::uint32_t landings = 0; ///< CharacterState::landings.
    /// Whether it has jumped since it last stood: a character that has may not
    /// jump again, coyote time or not, so CharacterState::canJump follows it.
    bool jumpedSinceGrounded = false;
};

/// @brief Where a kinematic body, a dynamic body or a character is and how it
/// moves, as a step left it.
///
/// What a client stepping its own characters again puts the platforms,
/// carriers, crates and other players of the world back to, step by step, so
/// its characters ride and meet them as they did. A character's pose is its
/// feet, with no rotation and no turning: its capsule never turns.
struct FollowerFrame
{
    Pose pose;
    glm::vec3 linearVelocity{0.f};
    glm::vec3 angularVelocity{0.f};
    /// A dynamic body at rest, which a placement leaves asleep.
    bool asleep = false;
};

/// @brief One follower's part of a step stepped again: where it stood when the
/// step began, and where the step left it and how fast it moved through it.
struct FollowerStep
{
    FollowerFrame from;
    FollowerFrame to;
    ECS::Entity entity{ECS::NullEntity};
};

/// @brief What a participant is, and what it interacts with.
///
/// Carried by bodies and by queries alike, because a query is a participant: a
/// cast decides what it may hit by the same two-way rule a collision does.
struct CollisionFilter
{
    Core::Bitmask<CollisionChannel, std::uint32_t> collidesWith = AllChannels;

    CollisionChannel channel = CollisionChannel::World;

    /// @brief The same filter with @p channel removed from its mask.
    ///
    /// What a movement query wants: a character sweeping its capsule forward
    /// reuses its body's own filter minus Trigger, because a sensor reports the
    /// character but never stops it, and a cast that stopped at one would have
    /// the character walk into an invisible wall.
    [[nodiscard]] CollisionFilter Without(CollisionChannel excluded) const
    {
        return CollisionFilter{collidesWith.Without(excluded), channel};
    }
};

/// @brief Where a query met a body.
///
/// One shape for every kind of query: what a caller does with a hit — place a
/// cursor, stand a character on it, decide a shot connected — reads the same
/// fields whether a ray, a swept volume or a held one found it.
struct QueryHit
{
    glm::dvec3 position{0.0}; ///< World-space point on the struck surface.

    /// Unit surface normal at @ref position, pointing out of the surface and so
    /// back towards the caster. Reflecting a direction about it, or comparing it
    /// against up to decide whether a surface is walkable, both work without the
    /// caller knowing which query produced the hit.
    glm::vec3 normal{0.f};

    /// The entity whose body was struck: the owner, for a piece or a follower.
    /// The handle is the one the body was built for, so check it is still alive
    /// before acting on it.
    ECS::Entity entity{ECS::NullEntity};

    /// The entity whose Collider was struck: a piece or a follower of
    /// @ref entity, or @ref entity itself.
    ECS::Entity piece{ECS::NullEntity};

    /// For a cast, the distance from its origin to @ref position along it: zero
    /// when it began already overlapping, which is a hit, not a miss. For an
    /// overlap, how deep the shapes overlap.
    float distance = 0.f;

    /// Which copy was struck, by its number in the placement list, when
    /// @ref entity has a Placed collider. Nothing for anything else.
    std::optional<uint32_t> placed;
};

/// @brief Where one copy of a Placed collider stands, in world space.
struct PlacedCopy
{
    glm::dvec3 position{0.0};
    glm::quat rotation{1.f, 0.f, 0.f, 0.f};

    /// As the placement list spells it.
    Core::InternedString kind;

    /// How large it is; 1 is the size of its model.
    float size = 1.f;
};

/// @brief Where a pair of bodies is in the life of their contact.
enum class ContactPhase : std::uint8_t
{
    Enter, ///< They were not touching last step and are now.
    Stay,  ///< They were touching last step and still are. Reported only when asked for.
    Exit,  ///< They were touching last step and are not now.
    Count_,
};

/// @brief One side of one body pair's contact during the most recent Update().
///
/// Reported per participant rather than per pair: two bodies touching produce
/// two events, one from each point of view, so a consumer never has to work out
/// which end of the pair it is looking at.
///
/// At most one event per pair per participant per step, whatever the pair's
/// contact geometry did: several manifolds and several collision substeps
/// collapse into one.
struct ContactEvent
{
    /// Where the two touch, in world space: the middle of the contact the step
    /// last saw. On an Exit, where they last touched.
    glm::dvec3 point{0.0};

    /// Unit world-space normal pointing away from @ref other's surface — so a
    /// body arriving at a floor sees +Y here, whichever way the pair was ordered.
    glm::vec3 normal{0.f};

    /// @ref entity's linear velocity when the contact was observed, which is
    /// **before the solver ran**. This is the field that makes the record worth
    /// keeping: by the time a system sees it, the step has already absorbed the
    /// impact and the body's live velocity is whatever Jolt left it with. Zero
    /// for a static body. On an Exit, and on a Stay for a pair whose bodies are
    /// both asleep, this is the last value observed rather than a fresh one —
    /// nothing measured it this step.
    glm::vec3 velocity{0.f};

    ECS::Entity entity{ECS::NullEntity}; ///< The entity this record speaks for.
    ECS::Entity other{ECS::NullEntity};  ///< What it touched; NullEntity if that body has no entity.

    /// The entities whose Colliders touched, on @ref entity's side and on
    /// @ref other's: a piece or a follower of each, or the entity itself. Of
    /// several touching parts, the most deeply overlapping.
    ECS::Entity piece{ECS::NullEntity};
    ECS::Entity otherPiece{ECS::NullEntity};

    /// Which copy touched, by its number in the placement list, on a side whose
    /// entity has a Placed collider: @ref entity's side and @ref other's. Two
    /// copies touched at once are two contacts.
    std::optional<uint32_t> placed;
    std::optional<uint32_t> otherPlaced;

    ContactPhase phase = ContactPhase::Enter;

    /// True when either body is a sensor, which is to say on the Trigger channel.
    /// A response that pushes back — a bounce, a damage impulse — wants only the
    /// contacts that actually resisted something, and a sensor resisted nothing.
    bool sensor = false;
};

/// @brief Which joint component a joint is.
enum class JointKind : std::uint8_t
{
    Fixed,      ///< FixedJoint
    Point,      ///< PointJoint
    Hinge,      ///< HingeJoint
    Slider,     ///< SliderJoint
    Distance,   ///< DistanceJoint
    SwingTwist, ///< SwingTwistJoint
    Count_,
};

/// @brief A joint that broke during the most recent Update().
///
/// By the time a system reads this the joint's component, and its motor's, are
/// already gone from @ref owner, and the two bodies are free of each other.
struct JointBroke
{
    ECS::Entity owner{ECS::NullEntity}; ///< The entity that carried the joint.
    ECS::Entity other{ECS::NullEntity}; ///< The body it was attached to; NullEntity for the world.
    float force = 0.f;                  ///< The pull it bore in the step it broke (N).
    float torque = 0.f;                 ///< The twist it bore in the step it broke (N·m).
    JointKind kind = JointKind::Fixed;
};

/// @brief The most bodies a PhysicsWorld holds unless told otherwise: enough
/// for several forests of 50,000 trees. Jolt reserves room for all of them up
/// front, about 30 bytes apiece.
inline constexpr uint32_t kDefaultMaxBodies = 262144;

/// @brief Wraps a Jolt PhysicsSystem and keeps it in step with one scene.
///
/// Construction brings the shared Jolt runtime up if this is the first world.
/// Destruction destroys every body and character this world built.
class PhysicsWorld
{
public:
    /// @param scene      The scene whose bodies this world simulates. Must
    ///                   outlive the world.
    /// @param collision  Where a Convex or Mesh collider's model is read from.
    ///                   Must outlive the world.
    /// @param maxBodies  The most bodies this world can hold, characters'
    ///                   included. A body past it is not built, and the entity
    ///                   is named in the log.
    PhysicsWorld(ECS::Scene &scene, const CollisionSource &collision, uint32_t maxBodies = kDefaultMaxBodies);
    ~PhysicsWorld();

    PhysicsWorld(const PhysicsWorld &) = delete;
    PhysicsWorld &operator=(const PhysicsWorld &) = delete;

    /// @brief Brings the simulation into line with the scene.
    ///
    /// Builds a body or character for every entity that gained a Collider or a
    /// Character, applies edits to Collider, RigidBody and Character in place,
    /// destroys what lost them or its Transform or was destroyed, pushes every
    /// BodyState velocity written by anything but this world to the body, and
    /// pushes every Transform written by anything but this world:
    ///
    ///   - a static body is placed;
    ///   - a kinematic body is swept there over the step Update() is about to
    ///     run, so it pushes what it meets; called on its own it is placed;
    ///   - a dynamic body is placed and keeps its velocity;
    ///   - a character is placed when its position changed. Its rotation is the
    ///     way it faces, which the controller does not use.
    ///
    /// A changed scale rebuilds the shape at the new size, and a character whose
    /// CharacterIntent asks for another stance takes it, if it fits.
    ///
    /// Update() calls this first. Call it yourself when the scene changed and no
    /// step is coming: a loader that wants bodies in place before the world is
    /// handed over, or an editor that is not simulating but still casts rays.
    ///
    /// Building large ground takes most of a second. Given @p groundJobs, that
    /// happens on a worker: ground that changed stays as it was, and new ground
    /// is missing, until a later reconcile finds it built. Any reconcile without
    /// it, and so every Update(), waits for ground still being built.
    void Reconcile(Core::JobSystem *groundJobs = nullptr);

    /// @brief Drops every body and character and builds them again from the scene.
    ///
    /// For a scene that was replaced wholesale — a level load, or the editor
    /// putting back the scene it had before play — where nothing simulated
    /// should carry over: every body starts at its Transform, at rest, and every
    /// character with no momentum and its default stance.
    void Rebuild();

    /// @brief Whether @p entity has a body or a character of its own in this
    /// world. False for a piece or a follower, whose body is its owner's, and
    /// for a Placed collider, which has a body per copy.
    ///
    /// Every other call that takes an entity — the requests, the reads, the
    /// contact queries, a query's `ignore` — answers for or acts on the owner
    /// when given a piece or a follower.
    [[nodiscard]] bool HasBody(ECS::Entity entity) const;

    /// @brief Moves @p entity's body or character to a world-space @p pose and
    /// stops it, writing its Transform to match.
    ///
    /// Unlike a Transform write, which keeps a dynamic body's velocity, this
    /// zeroes it, and the render blend does not slide the body across the gap.
    void Teleport(ECS::Entity entity, const Pose &pose);

    // --- Requests --------------------------------------------------------------
    //
    // Pushes and sleep changes, queued in the order they are made and applied
    // at the start of the next Update(), after its reconcile: an entity spawned
    // this frame has its body by then, and a Transform written before the
    // request has already moved it. Reconcile() on its own applies none of them.
    // An entity with no body by then is skipped.
    //
    // A force acts over the one step it is applied to, so a steady push is one
    // AddForce every fixed step; an impulse is a single kick. Both change a
    // dynamic body's velocity by their amount over its mass, and wake it. A
    // character takes forces and impulses too, as a change to its velocity that
    // its movement rules then carry on from — a knockback, a wind pushing it.
    // Nothing else moves: a static body, a kinematic body, and everything a
    // character cannot do — spin, sleep, be pushed off its centre — ignore them.

    /// @brief Pushes @p entity through its centre of mass by @p force (N) for
    /// the next step.
    void AddForce(ECS::Entity entity, glm::vec3 force);

    /// @brief Pushes @p entity by @p force (N) at a world-space @p point for the
    /// next step, which spins it as well when the point is off its centre.
    void AddForceAt(ECS::Entity entity, glm::vec3 force, const glm::dvec3 &point);

    /// @brief Kicks @p entity through its centre of mass by @p impulse (N·s).
    void AddImpulse(ECS::Entity entity, glm::vec3 impulse);

    /// @brief Kicks @p entity by @p impulse (N·s) at a world-space @p point.
    void AddImpulseAt(ECS::Entity entity, glm::vec3 impulse, const glm::dvec3 &point);

    /// @brief Twists @p entity by @p torque (N·m), about world axes, for the
    /// next step.
    void AddTorque(ECS::Entity entity, glm::vec3 torque);

    /// @brief Spins @p entity by @p angularImpulse (N·m·s) about world axes.
    void AddAngularImpulse(ECS::Entity entity, glm::vec3 angularImpulse);

    /// @brief Wakes @p entity's body, so it is simulated from the next step.
    void Wake(ECS::Entity entity);

    /// @brief Puts @p entity's body to sleep where it is, at rest. It wakes
    /// again as soon as something touches it or pushes it.
    void Sleep(ECS::Entity entity);

    /// @brief Reconciles, advances the simulation by `deltaTime` seconds, and
    /// writes the result into the Transforms of the bodies that moved.
    ///
    /// Each character reads its CharacterIntent, then the characters are swept,
    /// then the bodies are solved. That order is
    /// what lets a character shove a crate and the crate move in the same step,
    /// and what lets it ride a platform whose velocity was set before this call.
    ///
    /// A body that fell asleep is written once more, at rest, and then costs
    /// nothing until something wakes it. A character's rotation is never
    /// written: the capsule is symmetric about its up axis, so the way it faces
    /// belongs to whatever aims it.
    void Update(float deltaTime);

    // --- Contact events ------------------------------------------------------
    //
    // Enter and Exit are always on. Trigger volumes are authored data, and a
    // switch a level had to remember to flip would make one silently do nothing.
    // Stay is off unless asked for: it repeats every step for every resting
    // pair, and what it would say is a question IsTouching answers.
    //
    // Jolt's own contact callbacks cannot be the source of these. Its
    // "contact removed" callback fires when a body falls *asleep*, and forbids
    // touching either body because one may already have been destroyed — so a
    // design that trusted it would report a motionless character as having left
    // the volume it is standing in. Instead the callbacks only record which pairs
    // touched, and the phases are derived after the step by comparing that
    // against the previous step's pairs.

    /// @brief Every contact event produced by the most recent Update().
    ///
    /// Cleared at the top of every Update(), so the span describes exactly one
    /// fixed step and a consumer cannot process the same event twice, and by
    /// StepCharacters(), which reports none. Valid until the next Update(),
    /// StepCharacters() or Clear().
    ///
    /// Ordered by entity, then by what it touched, then by phase — the order Jolt
    /// discovers contacts in depends on how its jobs were scheduled, and a
    /// consumer that accumulated in that order would produce a different answer
    /// from one run to the next.
    ///
    /// A pair whose bodies are *both* asleep counts as still touching: a
    /// sleeping body has not moved, the simulation merely stopped testing it.
    /// With Stay reported it keeps producing Stay. A static body moved out from
    /// under a sleeping one wakes it, and the pair ends on the step after.
    ///
    /// A settled scene produces nothing here and costs nothing to resolve: a
    /// pair is looked at only when something about it may have changed.
    ///
    /// Characters appear here too, including against static floors — which their
    /// inner bodies alone could never report, a kinematic body resting on a
    /// static one generating no contact at all. The character's own sweep is
    /// what sees those, so a character's contacts are found a different way from
    /// a body's and arrive looking identical.
    ///
    /// A **frozen** character reports nothing while it is frozen: it is not
    /// being swept, so nothing is measuring what it touches.
    [[nodiscard]] std::span<const ContactEvent> ContactEvents() const;

    /// @brief Whether ContactEvents() reports Stay: every touching pair, every
    /// step, from both sides. Off by default; per world.
    void SetStayEventsReported(bool reported);
    [[nodiscard]] bool StayEventsReported() const;

    /// @brief Whether the bodies of @p a and @p b are touching as of the most
    /// recent Update(), with the same meaning ContactEvents() gives touching.
    [[nodiscard]] bool IsTouching(ECS::Entity a, ECS::Entity b) const;

    /// @brief Every entity @p entity's body is touching as of the most recent
    /// Update(), into @p out, which is cleared first. In no particular order.
    void Touching(ECS::Entity entity, std::vector<ECS::Entity> &out) const;

    /// @brief Stops the bodies of @p a and @p b colliding with or reporting
    /// each other, or with @p ignore false, lets them again.
    ///
    /// The exception channels and masks cannot express: one projectile and the
    /// one character that fired it. A piece or a follower names its owner, so
    /// the exception covers every part of both. Kept until it is undone or
    /// either entity is destroyed, through any rebuild of their bodies.
    void IgnoreCollision(ECS::Entity a, ECS::Entity b, bool ignore = true);

    // --- Joints ----------------------------------------------------------------

    /// @brief Every joint the most recent Update() broke, in owner order.
    ///
    /// A joint breaks when the force or the torque holding it together in a
    /// step exceeds its breakForce or breakTorque; its component is removed
    /// from the owner in the same step. Cleared at the top of every Update(),
    /// like ContactEvents(). With several collision steps a joint is measured
    /// by the last of them.
    [[nodiscard]] std::span<const JointBroke> BrokenJoints() const;

    /// @brief Whether this world breaks joints itself. On by default.
    ///
    /// Off for a world that mirrors another's simulation, which loses a Joint
    /// when the authority removes it rather than deciding for itself.
    void SetBreaksJoints(bool breaks);
    [[nodiscard]] bool BreaksJoints() const;

    // --- World queries -------------------------------------------------------
    //
    // Each is filtered by the same two-way rule as a collision: it finds a body
    // only if its own mask includes that body's channel and the body's mask
    // includes its channel. A ray takes the filter of the thing asking; a shape
    // query takes a Collider and is that collider asking, so it finds what the
    // collider would touch there — its channel, its mask, its offset.
    //
    // The single-hit form gives the nearest hit; the All form fills a caller's
    // vector, cleared first, with one hit per piece struck, nearest first (an
    // overlap's deepest first), so a
    // query a frame allocates nothing once the vector has grown.
    //
    // A sweep is given as a displacement rather than a direction and a length,
    // which is the one spelling that cannot disagree with itself. Distances in
    // the result are along it.
    //
    // None of these may be called from inside a contact callback — Jolt asserts,
    // because the bodies are already locked.

    /// @brief The first body a ray meets, or nothing if it meets none.
    ///
    /// A ray starting inside a body reports that body at distance 0. That is
    /// what @p ignore is for: a character casting from its own centre passes
    /// itself and gets the first thing that is not itself.
    ///
    /// @param origin  Where the ray starts, in world space.
    /// @param sweep   Direction and length together; a zero sweep finds nothing.
    /// @param filter  What is asking, and what it may find.
    /// @param ignore  An entity to skip, or NullEntity to skip nothing.
    [[nodiscard]] std::optional<QueryHit> CastRay(const glm::dvec3 &origin, glm::vec3 sweep, CollisionFilter filter,
                                                  ECS::Entity ignore) const;

    /// @brief How far along @p sweep a ray first enters a body that never moves
    ///        (m), or nothing if it enters none.
    ///
    /// Unlike CastRay's, a body the ray starts in is not in its way, so a ray up
    /// from a point resting on a floor is clear. Cheaper too: moving bodies are
    /// never looked at.
    [[nodiscard]] std::optional<float> CastRayStatic(const glm::dvec3 &origin, glm::vec3 sweep, CollisionFilter filter,
                                                     ECS::Entity ignore) const;

    /// @brief Every body a ray meets. See CastRay and the All form above.
    void CastRayAll(const glm::dvec3 &origin, glm::vec3 sweep, CollisionFilter filter, ECS::Entity ignore,
                    std::vector<QueryHit> &out) const;

    /// @brief The first body a swept collider meets, or nothing if it meets none.
    ///
    /// The character-controller query: "if this capsule moved by @p sweep, what
    /// would stop it?" A cast that begins already overlapping something reports
    /// it at distance 0 rather than missing.
    ///
    /// @param collider  The shape to sweep, at its own offset and unscaled, and
    ///                  the filter it asks with. A collision asset is not
    ///                  supported here yet and sweeps the primitive.
    /// @param start     Where the collider's entity would begin, in world space.
    /// @param sweep     Direction and length together; a zero sweep finds nothing.
    /// @param ignore    An entity to skip, or NullEntity to skip nothing.
    [[nodiscard]] std::optional<QueryHit> CastShape(const Collider &collider, const Pose &start, glm::vec3 sweep,
                                                    ECS::Entity ignore) const;

    /// @brief Every body a swept collider meets. See CastShape and the All
    /// form above.
    void CastShapeAll(const Collider &collider, const Pose &start, glm::vec3 sweep, ECS::Entity ignore,
                      std::vector<QueryHit> &out) const;

    /// @brief The body a collider held still at @p at overlaps most deeply, or
    /// nothing if it overlaps none.
    ///
    /// Answers the question a sensor cannot: what is inside this volume right
    /// now, static scenery included. A trigger reports bodies that move, because
    /// that is what a contact is; walls and floors never generate one, so asking
    /// once is the only way to hear about them.
    ///
    /// A hit's `distance` is how deep it overlaps, and its `normal` points out of
    /// the body struck.
    [[nodiscard]] std::optional<QueryHit> Overlap(const Collider &collider, const Pose &at, ECS::Entity ignore) const;

    /// @brief Every body a collider held still overlaps, deepest first. See
    /// Overlap and the All form above.
    void OverlapAll(const Collider &collider, const Pose &at, ECS::Entity ignore, std::vector<QueryHit> &out) const;

    /// @brief Number of collision substeps Jolt runs per Update() call.
    ///
    /// Splitting a step into more substeps shrinks how far a fast body can move
    /// before the solver sees a contact, which reduces — and at a high enough
    /// count effectively eliminates — the impact penetration that reads as a
    /// body sinking into a surface and popping back out. Cost is roughly linear:
    /// N substeps ≈ N× the collision work per step. Clamped to [1, 16].
    void SetCollisionSteps(int32_t steps);

    /// @brief Current collision-substep count (see SetCollisionSteps).
    int32_t GetCollisionSteps() const;

    // --- Facts ------------------------------------------------------------------

    /// @brief Every entity whose own body or character the simulation has
    /// awake. A follower's body is not listed; its owner is.
    ///
    /// The order Jolt returns active bodies in is unspecified, which is fine:
    /// every consumer of this re-sorts by its own identity.
    void ActiveBodies(std::vector<ECS::Entity> &out) const;

    /// @brief Whether the simulation currently considers @p entity's body awake.
    [[nodiscard]] bool IsBodyActive(ECS::Entity entity) const;

    /// @brief Every entity whose body or character gameplay pushed, woke, put
    /// to sleep, teleported, or moved by writing its Transform or its
    /// BodyState, for the most recent Update(): each once, in no particular
    /// order. A piece or a follower is listed as its owner.
    ///
    /// ApplyCorrection is not gameplay and never lists one: it tells the world
    /// where a body is. Cleared at the top of every Update(), like
    /// ContactEvents(); a Teleport between two Updates is listed by the second.
    [[nodiscard]] std::span<const ECS::Entity> MovedByGameplay() const;

    /// @brief The entity whose body @p piece's collider answers for: @p piece
    /// itself when it has a body, its owner when it is a piece or a follower,
    /// NullEntity when there is none, or one per copy as a Placed collider has.
    [[nodiscard]] ECS::Entity BodyOf(ECS::Entity piece) const;

    /// @brief The mass the simulation gives @p entity's body (kg):
    /// RigidBody::mass when set, every piece's volume at its density otherwise,
    /// Character::mass for a character. Zero for a static or kinematic body,
    /// which nothing can push, and for an entity with no body.
    [[nodiscard]] float Mass(ECS::Entity entity) const;

    /// @brief Sets pose, velocities and sleep in one call — what a replication
    /// correction is.
    ///
    /// Deliberately not composed from a Transform write and a BodyState write: a
    /// correction must be able to leave a body asleep, and land in this step
    /// rather than the next reconcile. @p state's `asleep` is obeyed here, unlike
    /// a write to the component.
    ///
    /// For a character, only the position and the linear velocity are taken:
    /// it faces wherever gameplay turns it, and it never sleeps.
    ///
    /// Writes the Transform and snaps it, so the drawn pose jumps with the
    /// correction. The replication view offset relies on that: it hides the
    /// jump, and a blend sliding after it would show twice.
    ///
    /// No-op for an entity with no body. A static body is placed and nothing more.
    void ApplyCorrection(ECS::Entity entity, const Pose &pose, const BodyState &state);

    /// @brief The current world-space pose of @p entity's body, or the identity
    /// pose when it has none.
    [[nodiscard]] Pose GetBodyPose(ECS::Entity entity) const;

    /// @brief @p entity's velocities and sleep as the simulation holds them now.
    ///
    /// Read from the body rather than from the BodyState component, which is
    /// written only after a step. At rest for a static body or an entity with
    /// no body, so callers can display the result unconditionally; a character
    /// reports its velocity and is never asleep.
    [[nodiscard]] BodyState GetBodyState(ECS::Entity entity) const;

    /// @brief Whether a body's motion quality is currently LinearCast (CCD on).
    /// False for Discrete bodies, static bodies, or an entity with no body.
    [[nodiscard]] bool IsBodyCCDEnabled(ECS::Entity entity) const;

    /// @brief The scale @p entity's collider was built at, in its own axes.
    ///
    /// The Transform's world scale where the shape can take it. A sphere or a
    /// capsule has one radius, so it is built at one scale on every axis, and a
    /// cylinder at one across its round axes. One on every axis for an unscaled
    /// collider, a character, or an entity with no body.
    [[nodiscard]] glm::vec3 GetColliderScale(ECS::Entity entity) const;

    /// @brief What @p entity's body is, and what it interacts with.
    [[nodiscard]] CollisionFilter GetBodyCollisionFilter(ECS::Entity entity) const;

    // --- Collision models -----------------------------------------------------
    //
    // A Convex or Mesh collider's shape is built from its model the first time
    // any collider asks for it, and shared by every collider that asks for the
    // same one afterwards, whatever its scale. A model is read once per world.

    /// @brief The edges of the shape @p collider builds, as pairs of points in
    /// the collider's own space, before its scale and offset. Empty for a
    /// primitive, or a model that could not be built. For drawing it.
    void CollisionAssetEdges(const Collider &collider, std::vector<glm::vec3> &out) const;

    /// @brief The edges of the ground @p entity's Terrain collider is, around
    /// @p centre in world space, as pairs of points measured from the entity.
    /// Only the squares nearby, since a whole map has millions; none when
    /// @p entity has no such ground. For drawing it.
    void TerrainEdges(ECS::Entity entity, const glm::dvec3 &centre, std::vector<glm::vec3> &out) const;

    /// @brief The edges of the copies @p entity's Placed collider makes solid,
    /// around @p centre in world space, as pairs of points measured from the
    /// entity. Only the copies nearby, since a forest has tens of thousands;
    /// none when @p entity has no such collider. For drawing them.
    void PlacedEdges(ECS::Entity entity, const glm::dvec3 &centre, std::vector<glm::vec3> &out) const;

    /// @brief Copy @p number of @p entity's Placed collider, hidden or not.
    /// @return nothing when there is none, it is not solid, or no reconcile has
    ///         built it yet.
    [[nodiscard]] std::optional<PlacedCopy> PlacedCopyOf(ECS::Entity entity, uint32_t number) const;

    /// @brief How many shapes this world has built from models.
    [[nodiscard]] uint32_t CookedShapeCount() const;

    /// @brief Forgets every model and shape built from one, and builds every
    /// body again from the scene, reading the models afresh. For the editor,
    /// after a model's file changed; not for use while simulating, since it is
    /// a Rebuild().
    void InvalidateCollisionAssets();

    /// @brief Has the next reconcile read the heightmap or placement list @p id
    /// again and build what is made of it, leaving every other body alone. For
    /// the editor, after that file changed. Nothing here uses it: no effect.
    void ReloadCollisionAsset(Core::AssetId id);

    // --- Characters -----------------------------------------------------------
    //
    // A character is not a rigid body being pushed around. It is swept through
    // the world under its own rules — climbing steps, sliding off slopes,
    // stopping dead at walls — because a body given a walking speed stumbles on
    // stairs, skates down ramps, and turns a jump into a guess about impulses.
    //
    // Every character carries an ordinary kinematic body inside it, on
    // CollisionChannel::Character. That inner body is what makes a character
    // *exist* to the rest of the simulation: queries, contact events and
    // collision filtering all reach a character through it.
    //
    // A character is driven through its CharacterIntent and reports through its
    // CharacterState. Beyond those, only AddForce and AddImpulse reach it.

    /// @brief Sets the gravity vector (default: {0, −9.81, 0}).
    void SetGravity(glm::vec3 gravity);

    /// @brief Returns the current gravity vector.
    glm::vec3 GetGravity() const;

    /// @brief Whether bodies may push @p entity's character, whatever its
    /// Character says. On by default; off, bodies moving into it are blocked by
    /// it and do not move it. Another character never pushes one either way:
    /// characters block each other.
    ///
    /// For a character whose motion another machine decides: shoved here, it
    /// would only be put back where it was by the next word from there.
    /// Kept until set again or the character is destroyed.
    void SetCharacterPushable(ECS::Entity entity, bool pushable);

    /// @brief Whether @p entity's character counts its own jumps and landings.
    /// On until turned off.
    ///
    /// Off for a character whose motion another machine decides: it is moved
    /// into the air by that machine's word rather than jumping, so it would
    /// miss jumps and count landings at its own moments. SetCharacterCounts
    /// gives it that machine's counts instead. It still jumps and lands as
    /// before. Kept until set again or the character is destroyed.
    void SetCharacterCountsItself(ECS::Entity entity, bool countsItself);

    /// @brief Gives @p entity's character @p counts, shown in its
    /// CharacterState at once. Not while the world is stepping.
    void SetCharacterCounts(ECS::Entity entity, const CharacterCounts &counts);

    /// @brief @p entity's character's counts, for another machine to give its
    /// copy. Default counts for an entity with no character.
    [[nodiscard]] CharacterCounts CharacterCountsOf(ECS::Entity entity) const;

    /// @brief Where @p entity's character is now and what its last step
    /// consumed. A default frame for an entity with no character.
    [[nodiscard]] CharacterFrame CaptureCharacter(ECS::Entity entity) const;

    /// @brief Puts @p entity's character back into @p frame: its feet, velocity,
    /// stance, eye height and jump timers. Writes and snaps the Transform, as
    /// ApplyCorrection does. Not while the world is stepping.
    ///
    /// A stance that no longer fits where the character stands is left as it is,
    /// as standing up under something low is.
    void RewindCharacter(ECS::Entity entity, const CharacterFrame &frame);

    /// @brief Gives @p entity's character its place in the order characters
    /// step in: by @p key, before every character without one, which step by
    /// entity index.
    ///
    /// Which of two touching characters sweeps first decides part of where both
    /// end up. Machines that must step them alike give each the same key, such
    /// as the id a network session names it by, since their entity indices
    /// differ. May be given before the character exists, and outlives its
    /// rebuilds; ends with ClearCharacterOrderKey or when another entity takes
    /// the index.
    void SetCharacterOrderKey(ECS::Entity entity, std::uint64_t key);

    /// @brief Takes back what SetCharacterOrderKey gave @p entity.
    void ClearCharacterOrderKey(ECS::Entity entity);

    /// @brief Steps the characters of @p entities by @p deltaTime exactly as
    /// Update steps them, and nothing else but @p followers. Writes and snaps
    /// their Transforms. Not while the world is stepping.
    ///
    /// They step in Update's order and meet each other, so two of them pushing
    /// each other step as they did live. Each follower, a kinematic body, a
    /// dynamic body or a character not in @p entities, stands where its step
    /// began and moves as fast as it did while they sweep, then is put where
    /// its step left it, and the characters riding it are carried with it. A
    /// kinematic body moves through the sweep as fast as its step left it,
    /// which is how fast it was swept; a dynamic body or a character as fast as
    /// it moved when its step began. A character follower is put where its step
    /// left it in its turn in the order, so one that sweeps before a stepped
    /// character is met there. A follower in @p entities or @p bodies is
    /// stepped or solved, not placed. A character follower's Transform and
    /// stance are left as they are.
    ///
    /// After the sweeps the dynamic bodies of @p bodies are solved as Update
    /// solves them, every other awake body held where it is, and their
    /// Transforms written and snapped. A body the solve wakes that is not one
    /// of them is put back to sleep. Everything else stays where it is, and the
    /// scene is not reconciled.
    ///
    /// A character pushes only the bodies of @p bodies here: any other dynamic
    /// body it meets stops it as it did live, and is not given the push again,
    /// which the body's own step, live, already took.
    ///
    /// Reports no contacts: ContactEvents() is empty after it, and the next
    /// Update finds touching pairs as the last Update left them.
    void StepCharacters(std::span<const ECS::Entity> entities, std::span<const FollowerStep> followers,
                        float deltaTime, std::span<const ECS::Entity> bodies = {});

    /// @brief Where @p entity's kinematic body, dynamic body or character is
    /// now and how it moves, for StepCharacters to put it back to. A default
    /// frame for any other entity.
    [[nodiscard]] FollowerFrame CaptureFollower(ECS::Entity entity) const;

    /// @brief Puts @p entity's kinematic body, dynamic body or character where
    /// @p frame has it, moving as fast, as StepCharacters puts a follower; a
    /// dynamic body at rest in @p frame is put to sleep there. Leaves the
    /// Transform alone. Nothing for any other entity, and not while the world
    /// is stepping.
    void PlaceFollower(ECS::Entity entity, const FollowerFrame &frame);

    /// @brief Appends every entity with a kinematic body or a character, in an
    /// order that does not change between calls while none is added or
    /// removed: the followers every step stepped again needs. A dynamic body
    /// can follow too, but is never listed: which ones a step meets where they
    /// were is the caller's to say.
    void Followers(std::vector<ECS::Entity> &out) const;

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

/// @brief Running totals of what Jolt has allocated since the runtime came up.
///
/// **Churn, not residency.** JPH::FreeFunction takes no size, so tracking live
/// bytes would mean putting a header on every block, which breaks the aligned
/// allocation Jolt relies on. Churn is the more useful signal anyway: a physics
/// frame that allocates is a physics frame that will pay for the free later.
/// Sample once a frame and difference it to get a per-frame rate.
struct JoltAllocationStats
{
    uint64_t count = 0;
    uint64_t bytes = 0;
};

[[nodiscard]] JoltAllocationStats GetJoltAllocationStats();

} // namespace Assisi::Physics