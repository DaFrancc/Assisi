/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file PhysicsCharacters.cpp
/// @brief Locomotion: the swept capsule a player or an NPC is, and everything
///        about how it moves.
///
/// A character is not a rigid body being pushed around. Rigid body physics has
/// no concept of a step height, skates down slopes it should hold on, and turns
/// a jump into a guess about impulses. A character is swept through the world
/// instead, under rules this file owns: speed up and slow down the way its
/// SourceMovement or ArcadeMovement says, climb what is short enough, slide off
/// what is too steep, and stay on the floor while walking down stairs.
///
/// All of that lives here rather than in a gameplay system because it needs the
/// ground state the sweep produces, and that is stale by a tick anywhere else.
/// What a gameplay system supplies is intent — a direction, a stance and a
/// jump — through the character's CharacterIntent.

#include "PhysicsInternal.hpp"

#include <Assisi/Core/Assert.hpp>
#include <Assisi/Core/Logger.hpp>
#include <Assisi/ECS/Hierarchy.hpp>
#include <Assisi/ECS/Scene.hpp>
#include <Assisi/ECS/TransformPose.hpp>

#include <Jolt/Core/FPFlushDenormals.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseQuery.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/StateRecorder.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <map>
#include <span>
#include <utility>
#include <vector>

namespace Assisi::Physics
{

JPH::RefConst<JPH::Shape> MakeCharacterShape(float radius, float halfHeight)
{
    const float shapeRadius = glm::max(radius, JPH::cDefaultConvexRadius);
    const float shapeHalfHeight = glm::max(halfHeight, JPH::cDefaultConvexRadius);

    const JPH::RefConst<JPH::Shape> capsule = new JPH::CapsuleShape(shapeHalfHeight, shapeRadius);
    return JPH::RotatedTranslatedShapeSettings(kCharacterUp * (shapeHalfHeight + shapeRadius), JPH::Quat::sIdentity(),
                                               capsule)
           .Create()
           .Get();
}

float CharacterHalfHeight(float radius, float halfHeight)
{
    return glm::max(halfHeight, JPH::cDefaultConvexRadius) + glm::max(radius, JPH::cDefaultConvexRadius);
}

CollisionFilter CharacterFilter(const Character &character)
{
    const bool ownChannel = character.channel == CollisionChannel::Character ||
                            static_cast<std::uint32_t>(character.channel) >= kFirstGameChannel;
    return CollisionFilter{character.collidesWith, ownChannel ? character.channel : CollisionChannel::Character};
}

JPH::Vec3 ApplyFriction(JPH::Vec3Arg velocity, float friction, float stopSpeed, float deltaTime)
{
    const float speed = velocity.Length();
    if (speed < kFrictionMinSpeed)
    {
        return JPH::Vec3::sZero();
    }

    const float drop = glm::max(speed, stopSpeed) * friction * deltaTime;
    return velocity * (glm::max(speed - drop, 0.f) / speed);
}

JPH::Vec3 Accelerate(JPH::Vec3Arg velocity, JPH::Vec3Arg wishDirection, float targetSpeed, float maxGain)
{
    const float addSpeed = targetSpeed - velocity.Dot(wishDirection);
    if (addSpeed <= 0.f)
    {
        return velocity;
    }
    return velocity + wishDirection * glm::min(addSpeed, maxGain);
}

JPH::Vec3 LimitSpeed(JPH::Vec3Arg velocity, float maxSpeed)
{
    const float speed = velocity.Length();
    if (speed <= maxSpeed)
    {
        return velocity;
    }
    return velocity * (maxSpeed / speed);
}

JPH::Vec3 MoveToward(JPH::Vec3Arg from, JPH::Vec3Arg to, float maxDelta)
{
    const JPH::Vec3 delta = to - from;
    const float length = delta.Length();
    if (length <= maxDelta)
    {
        return to;
    }
    return from + delta * (maxDelta / length);
}

JPH::Vec3 PhysicsWorld::Impl::CharacterRecord::Steer(JPH::Vec3Arg velocity, JPH::Vec3Arg wish, bool standing,
                                                     bool jumping, float deltaTime) const
{
    switch (movement)
    {
    case MovementModel::Source:
        // A character that jumps this step has already left the ground as far
        // as movement goes: it takes no friction and steers by the air rules.
        // That is what lets a jump on the landing step keep its speed.
        return SteerSource(velocity, wish, standing && !jumping, deltaTime);
    case MovementModel::Arcade:
        return SteerArcade(velocity, wish, standing, deltaTime);
    case MovementModel::None:
    case MovementModel::Count_:
        break;
    }
    // Still on what it stands on, and carried on by what it had in the air.
    return standing ? JPH::Vec3::sZero() : JPH::Vec3(velocity);
}

JPH::Vec3 PhysicsWorld::Impl::CharacterRecord::SteerSource(JPH::Vec3Arg velocity, JPH::Vec3Arg wish, bool grounded,
                                                           float deltaTime) const
{
    const JPH::Vec3 slowed =
        grounded ? ApplyFriction(velocity, source.friction, source.stopSpeed, deltaTime) : JPH::Vec3(velocity);

    const float wishSpeed = wish.Length();
    if (wishSpeed < kMinWishSpeed)
    {
        return slowed;
    }
    const JPH::Vec3 wishDirection = wish / wishSpeed;

    if (grounded)
    {
        return Accelerate(slowed, wishDirection, wishSpeed, source.groundAcceleration * wishSpeed * deltaTime);
    }

    // The target is cut down and the gain is not. A request held straight ahead
    // is already past the small target and adds nothing; one turned away from
    // the velocity is short of it every step and keeps adding at the full rate.
    return Accelerate(slowed, wishDirection, glm::min(wishSpeed, source.airWishSpeedCap),
                      source.airAcceleration * wishSpeed * deltaTime);
}

JPH::Vec3 PhysicsWorld::Impl::CharacterRecord::SteerArcade(JPH::Vec3Arg velocity, JPH::Vec3Arg wish, bool standing,
                                                           float deltaTime) const
{
    const float wishSpeed = wish.Length();
    if (wishSpeed < kMinWishSpeed)
    {
        const float braking = standing ? arcade.brakingDeceleration : arcade.airBrakingDeceleration;
        return MoveToward(velocity, JPH::Vec3::sZero(), braking * deltaTime);
    }

    // Turned about up toward the direction asked for, by a share of the angle
    // between them, so a turn keeps the speed it had instead of braking and
    // accelerating again. Blending the two vectors would cut the corner and
    // slow it through the turn.
    JPH::Vec3 turned = velocity;
    if (standing && arcade.turnFriction > 0.f)
    {
        const float angle = std::atan2(velocity.Cross(wish).Dot(kCharacterUp), velocity.Dot(wish));
        const float share = glm::min(arcade.turnFriction * deltaTime, 1.f);
        turned = JPH::Quat::sRotation(kCharacterUp, angle * share) * velocity;
    }

    const float acceleration = standing ? arcade.groundAcceleration : arcade.airAcceleration;
    return MoveToward(turned, wish, acceleration * deltaTime);
}

JPH::Vec3 PhysicsWorld::Impl::CharacterRecord::TakeOff(JPH::Vec3Arg velocity, JPH::Vec3Arg wish) const
{
    if (movement != MovementModel::Source)
    {
        return velocity;
    }
    return source.bunnyHop == BunnyHopPolicy::Boost ? BoostTakeOff(velocity, wish)
                                                    : LimitSpeed(velocity, TakeOffSpeedLimit());
}

bool PhysicsWorld::Impl::CharacterRecord::Sprints(const CharacterIntent &intent, bool standing) const
{
    // A crouch rules a sprint out rather than scaling it.
    if (!canSprint || stance == Stance::Crouching)
    {
        return false;
    }

    if (!standing && !sprintInAir)
    {
        return sprinting;
    }

    const glm::vec2 asked{intent.move.x, intent.move.z};
    const float askedLength = glm::length(asked);
    if (!intent.sprint || askedLength < kMinSprintMove)
    {
        return false;
    }
    // With no way it faces along the ground, there is no forward to measure
    // the direction asked for against.
    const glm::vec2 forward{facing.x, facing.z};
    const float forwardLength = glm::length(forward);
    if (forwardLength < kMinSprintMove)
    {
        return true;
    }
    const float agreement = glm::dot(asked / askedLength, forward / forwardLength);
    return glm::clamp(agreement, -1.f, 1.f) >= sprintMinCosine;
}

float PhysicsWorld::Impl::CharacterRecord::ScaledWalkSpeed() const
{
    return locomotion.walkSpeed * (sprinting ? sprintSpeedScale : 1.f) * lastIntent.speedScale;
}

float PhysicsWorld::Impl::CharacterRecord::TakeOffSpeedLimit() const
{
    if (source.bunnyHop == BunnyHopPolicy::Cap)
    {
        return source.bunnyHopSpeedCap * ScaledWalkSpeed();
    }
    if (source.bunnyHop == BunnyHopPolicy::Disallow)
    {
        return ScaledWalkSpeed();
    }
    return std::numeric_limits<float>::max();
}

bool PhysicsWorld::Impl::CharacterRecord::MayJump() const
{
    // Late within coyote time, but only once per time in the air: without the
    // flag, a character that jumped inside the coyote window would still be
    // inside it on the next step and jump again.
    return movement != MovementModel::None && !jumpedSinceGrounded && timeSinceGrounded <= coyoteTime;
}

JPH::Vec3 PhysicsWorld::Impl::CharacterRecord::BoostTakeOff(JPH::Vec3Arg velocity, JPH::Vec3Arg wish) const
{
    JPH::Vec3 forward{facing.x, facing.y, facing.z};
    forward -= kCharacterUp * forward.Dot(kCharacterUp);
    forward = forward.NormalizedOr(JPH::Vec3::sZero());

    const float boost = stance == Stance::Crouching ? kJumpBoostCrouching : kJumpBoostStanding;
    const float forwardMove = wish.Dot(forward);
    const float maxSpeed = ScaledWalkSpeed() * (1.f + boost);

    // The excess is taken out of the boost, so a character already over the
    // limit gets a negative one. It is applied along the facing whichever way
    // the character is travelling: facing its travel it is slowed to the limit,
    // and facing away from it the same subtraction speeds it up.
    float addition = glm::abs(forwardMove) * boost;
    const float newSpeed = addition + velocity.Length();
    if (newSpeed > maxSpeed)
    {
        addition -= newSpeed - maxSpeed;
    }
    if (forwardMove < 0.f)
    {
        addition = -addition;
    }
    return velocity + forward * addition;
}

namespace
{

/// Moves @p from toward @p to by at most @p maxDelta without passing it.
float Approach(float from, float to, float maxDelta)
{
    return from < to ? glm::min(from + maxDelta, to) : glm::max(from - maxDelta, to);
}

/// The one of @p steps that moves @p entity, or null.
const FollowerStep *StepOf(std::span<const FollowerStep> steps, ECS::Entity entity)
{
    const std::span<const FollowerStep>::iterator found =
        std::find_if(steps.begin(), steps.end(), [entity](const FollowerStep &step) { return step.entity == entity; });
    return found == steps.end() ? nullptr : &*found;
}

/// How far past where a body solved again moves in a step another can be and
/// still be met by it (m): past Jolt's speculative contact distance, which is
/// how near a contact is found before the two touch.
constexpr float kSolveReach = 0.1f;

} // namespace

PhysicsWorld::Impl::StepOrderKey PhysicsWorld::Impl::StepOrderOf(const CharacterRecord &record) const
{
    const std::map<std::uint32_t, OrderKey>::const_iterator it = characterOrderKeys.find(record.entity.index);
    if (it != characterOrderKeys.end() && it->second.generation == record.entity.generation)
    {
        return {false, it->second.key};
    }
    return {true, record.entity.index};
}

void PhysicsWorld::Impl::OrderCharacters()
{
    stepOrder.clear();
    for (std::pair<const std::uint32_t, CharacterRecord> &entry : characters)
    {
        stepOrder.push_back(&entry.second);
    }
    std::sort(stepOrder.begin(), stepOrder.end(), [this](const CharacterRecord *a, const CharacterRecord *b)
              { return StepOrderOf(*a) < StepOrderOf(*b); });

    std::vector<JPH::CharacterVirtual *> crowd;
    crowd.reserve(stepOrder.size());
    for (const CharacterRecord *record : stepOrder)
    {
        crowd.push_back(record->character.GetPtr());
    }
    characterVsCharacter.Assign(crowd);
}

void PhysicsWorld::Impl::StepCharacters(float deltaTime)
{
    OrderCharacters();
    for (CharacterRecord *record : stepOrder)
    {
        StepCharacter(*record, deltaTime);
    }
}

void PhysicsWorld::Impl::StepCharacter(CharacterRecord &record, float deltaTime)
{
    JPH::CharacterVirtual &character = *record.character;

    // The intent as gameplay left it. A jump is a request, so it is taken
    // here and cleared; the rest is held for as long as it is wanted.
    CharacterIntent intent;
    if (const CharacterIntent *written = scene.Get<CharacterIntent>(record.entity); written != nullptr)
    {
        intent = *written;
    }
    if (intent.jump)
    {
        scene.GetMut<CharacterIntent>(record.entity)->jump = false;
    }
    if (!IsFinite(intent.move))
    {
        intent.move = glm::vec3(0.f);
    }
    if (!std::isfinite(intent.speedScale) || intent.speedScale < 0.f)
    {
        intent.speedScale = 0.f;
    }
    if (const ECS::Transform *transform = scene.Get<ECS::Transform>(record.entity); transform != nullptr)
    {
        record.facing = transform->rotation * glm::vec3(0.f, 0.f, -1.f);
    }

    // Before anything reads the velocity, which is relative to the base
    // only while the base still carries it.
    if (record.base != ECS::NullEntity && !StillCarried(record))
    {
        ReleaseRider(record);
    }

    // A base driven by its Transform takes its new speed before this step,
    // and a velocity relative to it would take that change along.
    if (record.base != ECS::NullEntity && record.withGround)
    {
        character.SetLinearVelocity(record.groundedWorldVelocity - BaseVelocityAt(record));
    }

    GroundContact contact = SenseGround(record);

    // From this step on the velocity is relative to the base boarded, and
    // the sweep below already sees it as still.
    if (!RideIntentBase(record, intent.base, contact.velocity, contact.groundVelocity))
    {
        BoardBestCarrier(record, contact.standing, contact.velocity, contact.groundVelocity);
    }

    // Standing on other ground, a rider steers against that ground and so
    // stays with it — unless its carrier's footing says the carrier wins,
    // when it stays still in the carrier's frame and slides over it.
    const Carrier *carrier = record.base == ECS::NullEntity ? nullptr : scene.Get<Carrier>(record.base);
    if (carrier != nullptr && carrier->footing == CarrierFooting::Carrier)
    {
        contact.groundVelocity = JPH::Vec3::sZero();
    }

    // After boarding, so the step that walks from a dock onto a deck still
    // remembers the dock.
    if (contact.standing)
    {
        record.lastGroundVelocity = contact.groundVelocity + BaseVelocityAt(record);
    }

    const bool jumping = MoveCharacter(record, intent, contact, deltaTime);

    if (record.base != ECS::NullEntity)
    {
        RecordRiderPose(record, jumping, deltaTime);
    }
}

PhysicsWorld::Impl::GroundContact PhysicsWorld::Impl::SenseGround(CharacterRecord &record)
{
    JPH::CharacterVirtual &character = *record.character;

    // Fold in the motion of whatever is underfoot before reading it, or a
    // character on a platform rides last step's velocity. A base reads as
    // still: its motion is the carry's.
    character.UpdateGroundVelocity();

    // Pushes first, so a kick upward is what lifts it off the ground below
    // and everything after steers from the velocity it was left with.
    GroundContact contact;
    contact.velocity = character.GetLinearVelocity() + record.push;
    record.push = JPH::Vec3::sZero();
    contact.groundVelocity = character.GetGroundVelocity();

    // "Standing" for movement purposes is narrower than Jolt's OnGround: a
    // character that has just jumped is still touching the floor for a step,
    // and taking the ground's velocity there would swallow the jump whole.
    const bool onGround = character.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
    const float risingSpeed = (contact.velocity - contact.groundVelocity).Dot(kCharacterUp);
    contact.standing = onGround && risingSpeed < kMaxRisingSpeedWhileGrounded;
    return contact;
}

bool PhysicsWorld::Impl::MoveCharacter(CharacterRecord &record, const CharacterIntent &intent,
                                       const GroundContact &contact, float deltaTime)
{
    JPH::CharacterVirtual &character = *record.character;
    const bool standing = contact.standing;
    const JPH::Vec3 currentVelocity = contact.velocity;
    const JPH::Vec3 groundVelocity = contact.groundVelocity;
    record.lastIntent = intent;

    // The crouch speed applies to the stance the character reached, not the
    // one it asked for, so one held under a ledge walks crouched.
    const LocomotionSettings &locomotion = record.locomotion;
    const bool crouching = record.stance == Stance::Crouching;
    record.sprinting = record.Sprints(intent, standing);
    const float speed =
        crouching ? record.ScaledWalkSpeed() * locomotion.crouchSpeedScale : record.ScaledWalkSpeed();
    const glm::vec3 wishVelocity = intent.move * speed;

    const float currentUpSpeed = currentVelocity.Dot(kCharacterUp);
    const float groundUpSpeed = groundVelocity.Dot(kCharacterUp);

    if (standing)
    {
        if (record.countsItself && (record.jumpedSinceGrounded || record.timeSinceGrounded >= kLandingAirTime))
        {
            ++record.landings;
        }
        record.timeSinceGrounded = 0.f;
        record.jumpedSinceGrounded = false;
    }
    else
    {
        record.timeSinceGrounded += deltaTime;
    }

    // A request is live on the step it arrives and for jumpBufferTime after,
    // so a character with no buffer at all still jumps on the step it was
    // asked — the buffer lengthens the request rather than creating it.
    if (intent.jump)
    {
        record.jumpBufferRemaining = record.jumpBufferTime;
    }
    const bool pending = intent.jump || record.jumpBufferRemaining > 0.f;
    const bool jumping = pending && record.MayJump();
    if (jumping)
    {
        record.jumpedSinceGrounded = true;
        record.jumpBufferRemaining = 0.f;
        record.jumps += record.countsItself ? 1u : 0u;
    }
    else
    {
        record.jumpBufferRemaining = glm::max(record.jumpBufferRemaining - deltaTime, 0.f);
    }

    const float eyeTarget = record.stance == Stance::Crouching ? record.crouchEyeHeight : record.standingEyeHeight;
    record.eyeHeight = Approach(record.eyeHeight, eyeTarget, record.eyeSpeed * deltaTime);

    // Steering is done relative to the ground, so a character walking on a
    // moving platform accelerates from a standstill *on the platform* rather
    // than having to out-accelerate the platform's own speed to stay put —
    // and friction holds it still on the platform rather than in the world.
    const JPH::Vec3 reference = standing ? groundVelocity : JPH::Vec3::sZero();
    const JPH::Vec3 relative = currentVelocity - reference;
    JPH::Vec3 relativeHorizontal = relative - kCharacterUp * relative.Dot(kCharacterUp);

    JPH::Vec3 wish{wishVelocity.x, wishVelocity.y, wishVelocity.z};
    wish -= kCharacterUp * wish.Dot(kCharacterUp);
    if (standing)
    {
        // Walking into a slope too steep to climb must not press the
        // character into it — the component heading uphill is dropped, so
        // what is left slides along.
        wish = character.CancelVelocityTowardsSteepSlopes(wish);
    }

    if (jumping)
    {
        relativeHorizontal = record.TakeOff(relativeHorizontal, wish);
    }

    const JPH::Vec3 steered = record.Steer(relativeHorizontal, wish, standing, jumping, deltaTime);

    JPH::Vec3 newVelocity = reference - kCharacterUp * reference.Dot(kCharacterUp) + steered +
                            kCharacterUp * (standing ? groundUpSpeed : currentUpSpeed);
    if (jumping)
    {
        newVelocity += kCharacterUp * locomotion.jumpSpeed;
    }

    // Added even to a character standing still: a sweep that nothing presses
    // into the ground does not report touching it.
    const JPH::Vec3 gravity = physicsSystem.GetGravity() * locomotion.gravityScale;
    record.gravityStep = gravity * deltaTime;
    newVelocity += record.gravityStep;

    // After gravity, so a long fall reaches the limit and holds it.
    const float fallingSpeed = -newVelocity.Dot(kCharacterUp);
    if (record.maxFallSpeed > 0.f && fallingSpeed > record.maxFallSpeed)
    {
        newVelocity += kCharacterUp * (fallingSpeed - record.maxFallSpeed);
    }
    character.SetLinearVelocity(newVelocity);

    JPH::CharacterVirtual::ExtendedUpdateSettings settings;
    settings.mWalkStairsStepUp = kCharacterUp * record.maxStepHeight;

    // Held down to the floor by as much as it can climb: a stair walked up
    // has to be walkable back down, and without this the character leaves
    // the ground at every descending edge and arrives as a series of little
    // falls.
    settings.mStickToFloorStepDown = -kCharacterUp * record.maxStepHeight;

    // Its own hitboxes ride inside it, and what IgnoreCollision excepted
    // does not stop it.
    const FilterLayerFilter layerFilter{layers, record.queryFilter};
    const OwnerBodiesFilter bodyFilter{*this, record.entity, /*exceptions=*/ true};

    character.ExtendedUpdate(deltaTime, gravity, settings, {}, layerFilter, bodyFilter, {}, tempAlloc);
    return jumping;
}

namespace
{

/// The physics' state stream, written onto the end of a frame's bytes.
class StateWriter final : public JPH::StateRecorder
{
public:
    explicit StateWriter(std::vector<std::byte> &bytes) : _bytes(bytes) {}

    void WriteBytes(const void *inData, size_t inNumBytes) override
    {
        const std::byte *const from = static_cast<const std::byte *>(inData);
        _bytes.insert(_bytes.end(), from, from + inNumBytes);
    }
    void ReadBytes(void *outData, size_t inNumBytes) override
    {
        std::memset(outData, 0, inNumBytes);
        _failed = true;
    }
    [[nodiscard]] bool IsEOF() const override { return true; }
    [[nodiscard]] bool IsFailed() const override { return _failed; }

private:
    std::vector<std::byte> &_bytes;
    bool _failed = false;
};

/// The physics' state stream, read from a frame's bytes. Reading past their
/// end fails rather than reading anything else.
class StateReader final : public JPH::StateRecorder
{
public:
    explicit StateReader(std::span<const std::byte> bytes) : _bytes(bytes) {}

    void WriteBytes(const void *inData, size_t inNumBytes) override
    {
        (void)inData;
        (void)inNumBytes;
        _failed = true;
    }
    void ReadBytes(void *outData, size_t inNumBytes) override
    {
        if (inNumBytes > _bytes.size() - _read)
        {
            std::memset(outData, 0, inNumBytes);
            _failed = true;
            return;
        }
        std::memcpy(outData, _bytes.data() + _read, inNumBytes);
        _read += inNumBytes;
    }
    [[nodiscard]] bool IsEOF() const override { return _read >= _bytes.size(); }
    [[nodiscard]] bool IsFailed() const override { return _failed; }

private:
    std::span<const std::byte> _bytes;
    std::size_t _read = 0;
    bool _failed = false;
};

} // namespace

void PhysicsWorld::Impl::RestoreCharacter(CharacterRecord &record, const CharacterFrame &frame)
{
    StateReader reader(frame.physicsState);
    record.character->RestoreState(reader);
    const JPH::Vec3 restoredVelocity = record.character->GetLinearVelocity();
    const JPH::RVec3 restoredFeet = record.character->GetPosition();
    // The state is where the frame was taken; a frame since moved or set going
    // another way is placed there instead, and finds its ground again.
    const bool taken = ToGlm(restoredFeet) == frame.position &&
                       ToGlm(restoredVelocity) == frame.velocity;
    if (reader.IsFailed() || !reader.IsEOF() || !taken)
    {
        PlaceCharacter(record, frame.position, frame.velocity);
        return;
    }
    const JPH::RVec3 feet = record.character->GetPosition();
    physicsSystem.GetBodyInterface().SetPosition(SlotFor(record.entity)->body, feet, JPH::EActivation::Activate);
    WritePose(record.entity,
              Pose{glm::quat(1.f, 0.f, 0.f, 0.f), ToGlm(feet)},
              /*writeRotation=*/ false);
    ECS::SnapTransform(scene, record.entity);
}

void PhysicsWorld::Impl::PlaceCharacter(CharacterRecord &record, const glm::dvec3 &feet, glm::vec3 velocity)
{
    const JPH::RVec3 position = ToJolt(feet);
    record.character->SetPosition(position);
    record.character->SetLinearVelocity(JPH::Vec3(velocity.x, velocity.y, velocity.z));
    physicsSystem.GetBodyInterface().SetPosition(SlotFor(record.entity)->body, position,
                                                 JPH::EActivation::Activate);
    const FilterLayerFilter layerFilter{layers, record.queryFilter};
    const OwnerBodiesFilter bodyFilter{*this, record.entity, /*exceptions=*/ true};
    record.character->RefreshContacts({}, layerFilter, bodyFilter, {}, tempAlloc);
    WritePose(record.entity, Pose{glm::quat(1.f, 0.f, 0.f, 0.f), feet}, /*writeRotation=*/ false);
    ECS::SnapTransform(scene, record.entity);
}

void PhysicsWorld::SetCharacterPushable(ECS::Entity entity, bool pushable)
{
    if (Impl::CharacterRecord *record = _impl->FindCharacter(entity); record != nullptr)
    {
        record->pushable = pushable;
    }
}

void PhysicsWorld::SetCharacterCountsItself(ECS::Entity entity, bool countsItself)
{
    if (Impl::CharacterRecord *record = _impl->FindCharacter(entity); record != nullptr)
    {
        record->countsItself = countsItself;
    }
}

void PhysicsWorld::SetCharacterCounts(ECS::Entity entity, const CharacterCounts &counts)
{
    ASSISI_ASSERT(!_impl->stepping, "PhysicsWorld::SetCharacterCounts while the world is stepping");
    Impl::CharacterRecord *record = _impl->FindCharacter(entity);
    if (record == nullptr)
    {
        return;
    }
    record->jumps = counts.jumps;
    record->landings = counts.landings;
    record->jumpedSinceGrounded = counts.jumpedSinceGrounded;
    if (CharacterState *state = _impl->scene.GetMut<CharacterState>(entity); state != nullptr)
    {
        state->jumps = record->jumps;
        state->landings = record->landings;
        state->canJump = record->MayJump();
    }
}

CharacterCounts PhysicsWorld::CharacterCountsOf(ECS::Entity entity) const
{
    const Impl::CharacterRecord *record = _impl->FindCharacter(entity);
    if (record == nullptr)
    {
        return CharacterCounts{};
    }
    return CharacterCounts{.jumps = record->jumps,
                           .landings = record->landings,
                           .jumpedSinceGrounded = record->jumpedSinceGrounded};
}

CharacterFrame PhysicsWorld::CaptureCharacter(ECS::Entity entity) const
{
    const Impl::CharacterRecord *record = _impl->FindCharacter(entity);
    if (record == nullptr)
    {
        return CharacterFrame{};
    }
    const JPH::RVec3 position = record->character->GetPosition();
    const CharacterState state = _impl->BuildCharacterState(*record);
    std::vector<std::byte> physicsState;
    StateWriter writer(physicsState);
    record->character->SaveState(writer);
    return CharacterFrame{.physicsState = std::move(physicsState),
                          .position = ToGlm(position),
                          .intent = record->lastIntent,
                          .baseRotation = ToGlm(record->baseRotation),
                          .velocity = ToGlm(record->character->GetLinearVelocity()),
                          .worldVelocity = state.velocity,
                          .facing = record->facing,
                          .localFeet = ToGlm(record->localFeet),
                          .lastGroundVelocity = ToGlm(record->lastGroundVelocity),
                          .groundedWorldVelocity = ToGlm(record->groundedWorldVelocity),
                          .base = record->base,
                          .timeSinceGrounded = record->timeSinceGrounded,
                          .jumpBufferRemaining = record->jumpBufferRemaining,
                          .eyeHeight = record->eyeHeight,
                          .graceRemaining = record->graceRemaining,
                          .jumps = record->jumps,
                          .landings = record->landings,
                          .stance = record->stance,
                          .ground = state.ground,
                          .jumpedSinceGrounded = record->jumpedSinceGrounded,
                          .sprinting = record->sprinting,
                          .leavingBase = record->leavingBase,
                          .basedByIntent = record->basedByIntent,
                          .withGround = record->withGround};
}

FollowerFrame PhysicsWorld::CaptureFollower(ECS::Entity entity) const
{
    if (const Impl::CharacterRecord *record = _impl->FindCharacter(entity); record != nullptr)
    {
        const JPH::RVec3 feet = record->character->GetPosition();
        return FollowerFrame{.pose = Pose{glm::quat(1.f, 0.f, 0.f, 0.f), ToGlm(feet)},
                             .linearVelocity = ToGlm(record->character->GetLinearVelocity())};
    }
    const Impl::BodySlot *slot = _impl->SlotFor(entity);
    if (slot == nullptr || slot->kind != Impl::SlotKind::Body || slot->motion == BodyMotion::Static)
    {
        return FollowerFrame{};
    }
    const JPH::BodyInterface &bodies = _impl->physicsSystem.GetBodyInterface();
    const JPH::RVec3 position = bodies.GetPosition(slot->body);
    return FollowerFrame{.pose = Pose{ToGlm(bodies.GetRotation(slot->body)),
                                      ToGlm(position)},
                         .linearVelocity = ToGlm(bodies.GetLinearVelocity(slot->body)),
                         .angularVelocity = ToGlm(bodies.GetAngularVelocity(slot->body)),
                         .asleep = slot->motion == BodyMotion::Dynamic && !bodies.IsActive(slot->body)};
}

void PhysicsWorld::PlaceFollower(ECS::Entity entity, const FollowerFrame &frame)
{
    ASSISI_ASSERT(!_impl->stepping, "PhysicsWorld::PlaceFollower called while the world is stepping");
    _impl->PlaceFollower(entity, frame);
}

void PhysicsWorld::Followers(std::vector<ECS::Entity> &out) const
{
    for (std::uint32_t index = 0; index < _impl->slots.size(); ++index)
    {
        const Impl::BodySlot &slot = _impl->slots[index];
        if ((slot.kind == Impl::SlotKind::Body && slot.motion == BodyMotion::Kinematic) ||
            slot.kind == Impl::SlotKind::Character)
        {
            out.push_back(ECS::Entity{index, slot.generation});
        }
    }
}

void PhysicsWorld::RewindCharacter(ECS::Entity entity, const CharacterFrame &frame)
{
    ASSISI_ASSERT(!_impl->stepping, "PhysicsWorld::RewindCharacter called while the world is stepping");
    if (!IsFinite(frame.position) || !IsFinite(frame.velocity))
    {
        Core::Log::Warn("PhysicsWorld: a rewind of character {} (gen {}) is not a number and is ignored.",
                        entity.index, entity.generation);
        return;
    }
    Impl::CharacterRecord *record = _impl->FindCharacter(entity);
    if (record == nullptr)
    {
        return;
    }

    // The stance first: in the air a change of stance moves the feet, and the
    // frame's feet are the ones that count.
    (void)_impl->ApplyStance(*record, frame.stance);
    if (frame.physicsState.empty())
    {
        _impl->PlaceCharacter(*record, frame.position, frame.velocity);
    }
    else
    {
        _impl->RestoreCharacter(*record, frame);
    }

    record->lastIntent = frame.intent;
    record->facing = frame.facing;
    record->timeSinceGrounded = frame.timeSinceGrounded;
    record->jumpBufferRemaining = frame.jumpBufferRemaining;
    record->eyeHeight = frame.eyeHeight;
    record->jumpedSinceGrounded = frame.jumpedSinceGrounded;
    record->sprinting = frame.sprinting;
    record->jumps = frame.jumps;
    record->landings = frame.landings;
    record->lastGroundVelocity = ToJoltVector(frame.lastGroundVelocity);

    // Back on the base it rode then, if that is still a body; with none, it
    // rides nothing, as a rider whose base was destroyed does.
    const Impl::BodySlot *base = frame.base == ECS::NullEntity ? nullptr : _impl->SlotFor(frame.base);
    if (base != nullptr && base->kind == Impl::SlotKind::Body)
    {
        record->base = frame.base;
        record->baseBody = base->body;
        record->baseRotation = ToJolt(frame.baseRotation);
        record->localFeet = ToJoltVector(frame.localFeet);
        record->groundedWorldVelocity = ToJoltVector(frame.groundedWorldVelocity);
        record->graceRemaining = frame.graceRemaining;
        record->leavingBase = frame.leavingBase;
        record->basedByIntent = frame.basedByIntent;
        record->withGround = frame.withGround;
    }
    else
    {
        record->base = ECS::NullEntity;
        record->baseBody = JPH::BodyID{};
        record->graceRemaining = 0.f;
        record->leavingBase = false;
        record->basedByIntent = false;
        record->withGround = false;
    }
    _impl->WriteCharacterState(entity, _impl->BuildCharacterState(*record));
}

void PhysicsWorld::SetCharacterOrderKey(ECS::Entity entity, std::uint64_t key)
{
    _impl->characterOrderKeys.insert_or_assign(entity.index, Impl::OrderKey{.key = key, .generation = entity.generation});
}

void PhysicsWorld::ClearCharacterOrderKey(ECS::Entity entity)
{
    const std::map<std::uint32_t, Impl::OrderKey>::iterator it = _impl->characterOrderKeys.find(entity.index);
    if (it != _impl->characterOrderKeys.end() && it->second.generation == entity.generation)
    {
        _impl->characterOrderKeys.erase(it);
    }
}

void PhysicsWorld::Impl::SolveAgain(std::span<const ECS::Entity> bodies, float deltaTime)
{
    // Every other awake body is put back as it was after the solve, velocities
    // and all: what the sweeps pushed of it, and what the solve would have
    // moved, is the live step's to have done. A dynamic one sleeps through it;
    // a kinematic one, a character's capsule among them, moves through it as
    // it did live, so what it carries or pushes is carried or pushed.
    struct HeldBody
    {
        JPH::RVec3 position;
        JPH::Quat rotation;
        JPH::Vec3 linearVelocity;
        JPH::Vec3 angularVelocity;
        JPH::BodyID body;
    };
    JPH::BodyInterface &bodyInterface = physicsSystem.GetBodyInterface();
    JPH::BodyIDVector active;
    physicsSystem.GetActiveBodies(JPH::EBodyType::RigidBody, active);
    std::vector<HeldBody> held;
    JPH::BodyIDVector heldIds;
    for (const JPH::BodyID &id : active)
    {
        if (std::find(solvedBodies.begin(), solvedBodies.end(), id) != solvedBodies.end())
        {
            continue;
        }
        held.push_back(HeldBody{.position = bodyInterface.GetPosition(id),
                                .rotation = bodyInterface.GetRotation(id),
                                .linearVelocity = bodyInterface.GetLinearVelocity(id),
                                .angularVelocity = bodyInterface.GetAngularVelocity(id),
                                .body = id});
        if (bodyInterface.GetMotionType(id) == JPH::EMotionType::Dynamic)
        {
            heldIds.push_back(id);
        }
    }
    // A sleeping body is woken by a solved one coming against it, and is put
    // back where it slept after; only one this near can be.
    JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> near;
    for (const JPH::BodyID &id : solvedBodies)
    {
        JPH::AABox bounds = BoundsOf(id);
        bounds.ExpandBy(JPH::Vec3::sReplicate(bodyInterface.GetLinearVelocity(id).Length() * deltaTime + kSolveReach));
        physicsSystem.GetBroadPhaseQuery().CollideAABox(bounds, near);
    }
    std::sort(near.mHits.begin(), near.mHits.end());
    near.mHits.erase(std::unique(near.mHits.begin(), near.mHits.end()), near.mHits.end());
    std::vector<HeldBody> sleeping;
    for (const JPH::BodyID &id : near.mHits)
    {
        const bool solved = std::find(solvedBodies.begin(), solvedBodies.end(), id) != solvedBodies.end();
        if (!solved && !bodyInterface.IsActive(id) && bodyInterface.GetMotionType(id) == JPH::EMotionType::Dynamic)
        {
            sleeping.push_back(HeldBody{.position = bodyInterface.GetPosition(id),
                                        .rotation = bodyInterface.GetRotation(id),
                                        .linearVelocity = JPH::Vec3::sZero(),
                                        .angularVelocity = JPH::Vec3::sZero(),
                                        .body = id});
        }
    }

    bodyInterface.DeactivateBodies(heldIds.data(), static_cast<int32_t>(heldIds.size()));

    // What the solve wakes, and what it says of the pairs it saw end, are the
    // live step's to have found.
    const std::size_t activatedBefore = activated.size();
    const std::size_t removedBefore = removedThisStep.size();
    stepping = true;
    physicsSystem.Update(deltaTime, collisionSteps, &tempAlloc, &jolt.JobSystem());
    stepping = false;

    JPH::BodyIDVector woken;
    for (std::size_t i = activatedBefore; i < activated.size(); ++i)
    {
        const JPH::BodyID id = activated[i];
        const bool solved = std::find(solvedBodies.begin(), solvedBodies.end(), id) != solvedBodies.end();
        if (!solved && std::find(heldIds.begin(), heldIds.end(), id) == heldIds.end())
        {
            woken.push_back(id);
        }
    }
    for (const HeldBody &body : sleeping)
    {
        bodyInterface.SetPositionAndRotation(body.body, body.position, body.rotation, JPH::EActivation::DontActivate);
    }
    bodyInterface.DeactivateBodies(woken.data(), static_cast<int32_t>(woken.size()));
    for (const HeldBody &body : held)
    {
        bodyInterface.SetPositionAndRotation(body.body, body.position, body.rotation, JPH::EActivation::Activate);
        bodyInterface.SetLinearAndAngularVelocity(body.body, body.linearVelocity, body.angularVelocity);
    }
    activated.resize(activatedBefore);
    removedThisStep.resize(removedBefore);

    for (const ECS::Entity entity : bodies)
    {
        const BodySlot *slot = SlotFor(entity);
        if (slot == nullptr || slot->kind != SlotKind::Body)
        {
            continue;
        }
        const JPH::RVec3 position = bodyInterface.GetPosition(slot->body);
        WritePose(entity,
                  Pose{ToGlm(bodyInterface.GetRotation(slot->body)),
                       ToGlm(position)},
                  /*writeRotation=*/ true);
        WriteBodyState(entity, BodyState{.linearVelocity = ToGlm(bodyInterface.GetLinearVelocity(slot->body)),
                                         .angularVelocity = ToGlm(bodyInterface.GetAngularVelocity(slot->body)),
                                         .asleep = !bodyInterface.IsActive(slot->body)});
        ECS::SnapTransform(scene, entity);
    }
}

void PhysicsWorld::StepCharacters(std::span<const ECS::Entity> entities, std::span<const FollowerStep> followers,
                                  float deltaTime, std::span<const ECS::Entity> bodies)
{
    ASSISI_ASSERT(!_impl->stepping, "PhysicsWorld::StepCharacters called while the world is stepping");

    // A character-only step reports no contacts and leaves the pairs as the last
    // Update left them: those are made by comparing a whole step's touches with
    // the step before it, which this step has neither of. What its sweeps and
    // its solve touch is dropped at the end, or the next Update would resolve
    // it as its own.
    _impl->events.clear();
    const std::size_t touchedBefore = _impl->touchedThisStep.size();
    _impl->characterOnlyStep = true;
    _impl->solvedBodies.clear();
    for (const ECS::Entity entity : bodies)
    {
        const Impl::BodySlot *slot = _impl->SlotFor(entity);
        if (slot != nullptr && slot->kind == Impl::SlotKind::Body && slot->motion == BodyMotion::Dynamic)
        {
            _impl->solvedBodies.push_back(slot->body);
        }
    }

    // As Update runs them: the stance each asks for taken at the reconcile
    // before the step, then the sweeps in step order with denormals flushed.
    std::vector<Impl::CharacterRecord *> stepped;
    for (const ECS::Entity entity : entities)
    {
        Impl::CharacterRecord *record = _impl->FindCharacter(entity);
        if (record == nullptr)
        {
            continue;
        }
        const CharacterIntent *intent = _impl->scene.Get<CharacterIntent>(entity);
        if (intent != nullptr && intent->stance != record->stance)
        {
            (void)_impl->ApplyStance(*record, intent->stance);
        }
        stepped.push_back(record);
    }
    // The pushes the replayed step's systems gave them, which Update would
    // take; one for anything else stays for the next Update.
    _impl->ApplyCharacterRequests(stepped, deltaTime);

    // A character among the stepped ones steps, and a body among the solved
    // ones is solved; placing it too would undo its own step.
    std::vector<FollowerStep> placed;
    for (const FollowerStep &follower : followers)
    {
        if (std::find(entities.begin(), entities.end(), follower.entity) == entities.end() &&
            std::find(bodies.begin(), bodies.end(), follower.entity) == bodies.end())
        {
            placed.push_back(follower);
        }
    }

    // Where each follower stood as the step began, moving as it moved through
    // it: what a character riding or meeting it reads during its sweep. A
    // kinematic body moves through a step as fast as the step leaves it; a
    // dynamic body or a character as fast as it moved when the step began.
    for (const FollowerStep &follower : placed)
    {
        const Impl::BodySlot *slot = _impl->SlotFor(follower.entity);
        if (slot != nullptr && slot->kind == Impl::SlotKind::Body)
        {
            _impl->followerBodies.push_back(slot->body);
        }
        if (slot == nullptr || slot->kind != Impl::SlotKind::Body || slot->motion != BodyMotion::Kinematic)
        {
            _impl->PlaceFollower(follower.entity, follower.from);
            continue;
        }
        _impl->PlaceFollower(follower.entity, FollowerFrame{.pose = follower.from.pose,
                                                            .linearVelocity = follower.to.linearVelocity,
                                                            .angularVelocity = follower.to.angularVelocity});
    }

    _impl->OrderCharacters();
    {
        const JPH::FPFlushDenormals flushDenormals;
        for (Impl::CharacterRecord *record : _impl->stepOrder)
        {
            if (std::find(stepped.begin(), stepped.end(), record) != stepped.end())
            {
                _impl->StepCharacter(*record, deltaTime);
                continue;
            }
            // A character follower moves in its turn, so one that sweeps
            // before a stepped character is met where its step left it.
            if (const FollowerStep *follower = StepOf(placed, record->entity); follower != nullptr)
            {
                _impl->PlaceFollower(follower->entity, follower->to);
            }
        }
    }

    // As Update solves after the sweeps: what they pushed answers this step.
    if (!_impl->solvedBodies.empty())
    {
        const JPH::FPFlushDenormals flushDenormals;
        _impl->SolveAgain(bodies, deltaTime);
    }

    // Where the solve took each follower, and its riders with it.
    for (const FollowerStep &follower : placed)
    {
        _impl->PlaceFollower(follower.entity, follower.to);
    }
    for (Impl::CharacterRecord *record : stepped)
    {
        if (record->base != ECS::NullEntity)
        {
            _impl->CarryRider(*record);
        }
    }

    for (Impl::CharacterRecord *record : stepped)
    {
        const JPH::RVec3 feet = record->character->GetPosition();
        _impl->WritePose(record->entity,
                         Pose{glm::quat(1.f, 0.f, 0.f, 0.f), ToGlm(feet)},
                         /*writeRotation=*/ false);
        ECS::SnapTransform(_impl->scene, record->entity);
        _impl->WriteCharacterState(record->entity, _impl->BuildCharacterState(*record));
    }

    _impl->touchedThisStep.erase(_impl->touchedThisStep.begin() + static_cast<std::ptrdiff_t>(touchedBefore),
                                 _impl->touchedThisStep.end());
    _impl->characterOnlyStep = false;
    _impl->solvedBodies.clear();
    _impl->followerBodies.clear();
}

ECS::Entity PhysicsWorld::Impl::CarrierUnder(const CharacterRecord &record) const
{
    if (!record.options.Has(CharacterOption::RidesBases))
    {
        return ECS::NullEntity;
    }
    const ECS::Entity owner = OwnerOf(EntityFor(record.character->GetGroundBodyID()));
    const BodySlot *slot = SlotFor(owner);
    if (slot == nullptr || slot->kind != SlotKind::Body || !scene.Has<Carrier>(owner))
    {
        return ECS::NullEntity;
    }
    return owner;
}

bool PhysicsWorld::Impl::InsideVolumeOf(const CharacterRecord &record, ECS::Entity carrier) const
{
    const BodySlot *slot = SlotFor(record.entity);
    if (slot == nullptr)
    {
        return false;
    }
    for (const PairKey key : slot->pairKeys)
    {
        const PairState &pair = pairs.at(key);
        const ECS::Entity other = pair.entity1 == record.entity ? pair.entity2 : pair.entity1;
        if (pair.sensor && scene.Has<CarrierVolume>(other) && OwnerOf(other) == carrier)
        {
            return true;
        }
    }
    return false;
}

uint8_t PhysicsWorld::Impl::PriorityOf(ECS::Entity carrier) const
{
    const Carrier *settings = scene.Get<Carrier>(carrier);
    return settings == nullptr ? uint8_t{0} : settings->priority;
}

ECS::Entity PhysicsWorld::Impl::BestCarrierFor(const CharacterRecord &record, bool standing) const
{
    const BodySlot *slot = SlotFor(record.entity);
    if (!record.options.Has(CharacterOption::RidesBases) || slot == nullptr)
    {
        return ECS::NullEntity;
    }

    ECS::Entity best = standing ? CarrierUnder(record) : ECS::NullEntity;
    for (const PairKey key : slot->pairKeys)
    {
        const PairState &pair = pairs.at(key);
        const ECS::Entity other = pair.entity1 == record.entity ? pair.entity2 : pair.entity1;
        if (!pair.sensor || !scene.Has<CarrierVolume>(other))
        {
            continue;
        }
        const ECS::Entity owner = OwnerOf(other);
        const BodySlot *ownerSlot = SlotFor(owner);
        const Carrier *carrier = scene.Get<Carrier>(owner);
        if (ownerSlot == nullptr || ownerSlot->kind != SlotKind::Body || carrier == nullptr ||
            carrier->join != CarrierContact::Volume)
        {
            continue;
        }
        if (standing && carrier->hold == CarrierContact::Touch)
        {
            continue;
        }
        const bool outranks = best == ECS::NullEntity || carrier->priority > PriorityOf(best) ||
                              (carrier->priority == PriorityOf(best) && owner.index < best.index);
        if (outranks)
        {
            best = owner;
        }
    }
    return best;
}

void PhysicsWorld::Impl::BoardBestCarrier(CharacterRecord &record, bool standing, JPH::Vec3 &velocity,
                                          JPH::Vec3 &groundVelocity)
{
    const ECS::Entity carrier = BestCarrierFor(record, standing);
    if (carrier == ECS::NullEntity || carrier == record.base)
    {
        return;
    }

    // A rider keeps the carrier it rides against an equal one: first come,
    // first served. Taken by a higher one, it goes back to the world first.
    if (record.base != ECS::NullEntity)
    {
        if (PriorityOf(carrier) <= PriorityOf(record.base))
        {
            return;
        }
        ReleaseMidStep(record, velocity, groundVelocity);
    }

    // Standing on the carrier itself, its ground velocity is the carrier's;
    // on other ground inside a volume it keeps its own.
    const bool onCarrier = standing && OwnerOf(EntityFor(record.character->GetGroundBodyID())) == carrier;
    const JPH::Vec3 worldGround = groundVelocity;
    AttachRider(record, carrier, velocity);
    groundVelocity = onCarrier ? JPH::Vec3::sZero() : worldGround - BaseVelocityAt(record);
}

void PhysicsWorld::Impl::ReleaseMidStep(CharacterRecord &record, JPH::Vec3 &velocity, JPH::Vec3 &groundVelocity)
{
    const JPH::Vec3 oldBase = BaseVelocityAt(record);
    velocity += oldBase;
    groundVelocity += oldBase;
    ReleaseRider(record);
}

bool PhysicsWorld::Impl::RideIntentBase(CharacterRecord &record, ECS::Entity wanted, JPH::Vec3 &velocity,
                                        JPH::Vec3 &groundVelocity)
{
    if (wanted == ECS::NullEntity)
    {
        // Handed back to the carriers, which take it again this step if they
        // hold it; through grip the velocity carries on unbroken.
        if (record.basedByIntent)
        {
            ReleaseMidStep(record, velocity, groundVelocity);
        }
        return false;
    }

    const BodySlot *slot = SlotFor(wanted);
    if (slot == nullptr || slot->kind != SlotKind::Body)
    {
        if (record.basedByIntent)
        {
            ReleaseMidStep(record, velocity, groundVelocity);
        }
        // Cleared rather than ignored, so gameplay sees the ride is over. The
        // write marks the intent changed, which is what it is.
        scene.GetMut<CharacterIntent>(record.entity)->base = ECS::NullEntity;
        return false;
    }

    if (record.base != wanted)
    {
        if (record.base != ECS::NullEntity)
        {
            ReleaseMidStep(record, velocity, groundVelocity);
        }
        const bool onBody = OwnerOf(EntityFor(record.character->GetGroundBodyID())) == wanted;
        const JPH::Vec3 worldGround = groundVelocity;
        AttachRider(record, wanted, velocity);
        groundVelocity = onBody ? JPH::Vec3::sZero() : worldGround - BaseVelocityAt(record);
    }
    record.basedByIntent = true;
    return true;
}

bool PhysicsWorld::Impl::StillCarried(const CharacterRecord &record) const
{
    const BodySlot *slot = SlotFor(record.base);
    if (slot == nullptr || slot->kind != SlotKind::Body || slot->body != record.baseBody)
    {
        return false;
    }
    return record.basedByIntent ||
           (record.options.Has(CharacterOption::RidesBases) && scene.Has<Carrier>(record.base));
}

void PhysicsWorld::Impl::AttachRider(CharacterRecord &record, ECS::Entity carrier, JPH::Vec3 &velocity)
{
    record.base = carrier;
    record.baseBody = SlotFor(carrier)->body;
    record.leavingBase = false;

    // A body gameplay seats a rider on need not be a Carrier; it grips fully
    // and keeps no grace, since nothing but gameplay lets go of the rider.
    const Carrier *settings = scene.Get<Carrier>(carrier);
    record.graceRemaining = settings == nullptr ? 0.f : settings->graceTime;

    // Boarded while standing on other ground that it stays with, the rider
    // takes up none of the carrier's speed: grip there is a shove that the
    // ground's friction then takes back.
    const JPH::CharacterVirtual &character = *record.character;
    const bool onOtherGround = character.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround &&
                               OwnerOf(EntityFor(character.GetGroundBodyID())) != carrier;
    const bool staysWithGround = settings == nullptr || settings->footing == CarrierFooting::Ground;
    const float grip = onOtherGround && staysWithGround ? 0.f : (settings == nullptr ? 1.f : settings->grip);

    // Relative to the carrier, the rider moves at its world velocity less the
    // carrier's. Grip gives back the carrier's horizontal speed over the last
    // ground, so a rider dropped onto a train does not slide and one walking
    // on from a dock keeps its walk.
    const JPH::Vec3 baseVelocity = BaseVelocityAt(record);
    JPH::Vec3 gained = baseVelocity - record.lastGroundVelocity;
    gained -= kCharacterUp * gained.Dot(kCharacterUp);
    velocity += grip * gained - baseVelocity;
}

JPH::Vec3 PhysicsWorld::Impl::BaseVelocityAt(const CharacterRecord &record) const
{
    const BodySlot *slot = SlotFor(record.base);
    if (record.base == ECS::NullEntity || slot == nullptr || slot->body != record.baseBody)
    {
        return JPH::Vec3::sZero();
    }
    return physicsSystem.GetBodyInterface().GetPointVelocity(record.baseBody, record.character->GetPosition());
}

void PhysicsWorld::Impl::ReleaseRider(CharacterRecord &record)
{
    record.character->SetLinearVelocity(record.character->GetLinearVelocity() + BaseVelocityAt(record));
    record.base = ECS::NullEntity;
    record.baseBody = JPH::BodyID{};
    record.leavingBase = false;
    record.basedByIntent = false;
    record.graceRemaining = 0.f;
}

void PhysicsWorld::Impl::RecordRiderPose(CharacterRecord &record, bool jumping, float deltaTime)
{
    const JPH::BodyInterface &bodies = physicsSystem.GetBodyInterface();
    const JPH::RVec3 basePosition = bodies.GetPosition(record.baseBody);
    record.baseRotation = bodies.GetRotation(record.baseBody);
    record.localFeet =
        record.baseRotation.Conjugated() * JPH::Vec3(record.character->GetPosition() - basePosition);
    record.groundedWorldVelocity = record.character->GetLinearVelocity() + BaseVelocityAt(record);

    const JPH::CharacterVirtual &character = *record.character;
    const bool onGround = character.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
    const bool onBase = onGround && OwnerOf(EntityFor(character.GetGroundBodyID())) == record.base;
    const Carrier *settings = scene.Get<Carrier>(record.base);
    record.withGround = onGround && !onBase && (settings == nullptr || settings->footing == CarrierFooting::Ground);

    // Only gameplay lets go of a base it set.
    if (record.basedByIntent)
    {
        record.leavingBase = false;
        return;
    }

    // A jump has left the deck on the step it fires, though the sweep may
    // still find the deck under its feet.
    const Carrier &carrier = *settings;
    const bool touching = onBase && !jumping;
    const bool held =
        touching || (carrier.hold == CarrierContact::Volume && InsideVolumeOf(record, record.base));
    if (held)
    {
        record.graceRemaining = carrier.graceTime;
        record.leavingBase = false;
    }
    else if (onGround && !onBase)
    {
        // Held to a moving frame while standing on other ground, it would be
        // dragged across that ground.
        record.leavingBase = true;
    }
    else
    {
        record.graceRemaining -= deltaTime;
        record.leavingBase = record.graceRemaining <= 0.f;
    }
}

namespace
{

/// The part of @p rotation about @p up, as a rotation of the same handedness;
/// identity when @p rotation has no part about it.
glm::quat YawOf(JPH::QuatArg rotation, JPH::Vec3Arg up)
{
    const JPH::Quat twist = rotation.GetTwist(up);
    return glm::quat(twist.GetW(), twist.GetX(), twist.GetY(), twist.GetZ());
}

} // namespace

void PhysicsWorld::Impl::CarryRiders()
{
    for (std::pair<const std::uint32_t, CharacterRecord> &entry : characters)
    {
        if (entry.second.base != ECS::NullEntity)
        {
            CarryRider(entry.second);
        }
    }
}

void PhysicsWorld::Impl::CarryRider(CharacterRecord &record)
{
    const JPH::BodyInterface &bodies = physicsSystem.GetBodyInterface();
    const JPH::RVec3 basePosition = bodies.GetPosition(record.baseBody);
    const JPH::Quat baseRotation = bodies.GetRotation(record.baseBody);
    const JPH::Quat turned = baseRotation * record.baseRotation.Conjugated();
    const JPH::RVec3 feet = basePosition + baseRotation * record.localFeet;
    record.character->SetPosition(feet);

    // The velocity is the deck's, held in world axes, so it turns with the
    // deck; left alone, a walk across a turning deck would curve. One that
    // stays with other ground keeps its world velocity instead, so the
    // base speeding up or turning is not passed on to it as a shove.
    if (record.withGround)
    {
        record.character->SetLinearVelocity(record.groundedWorldVelocity - BaseVelocityAt(record));
    }
    else
    {
        record.character->SetLinearVelocity(turned * record.character->GetLinearVelocity());
    }

    // Only the yaw: the capsule stays upright on a rocking deck, and so
    // does the view. One that stays with other ground does not turn.
    const ECS::Transform *transform = scene.Get<ECS::Transform>(record.entity);
    if (record.options.Has(CharacterOption::TurnsWithBase) && !record.withGround && transform != nullptr)
    {
        const glm::quat yaw = YawOf(turned, kCharacterUp);
        WritePose(record.entity,
                  Pose{glm::normalize(yaw * transform->rotation), ToGlm(feet)},
                  /*writeRotation=*/ true);
    }

    if (record.leavingBase)
    {
        ReleaseRider(record);
    }
}

void PhysicsWorld::Impl::PlaceFollower(ECS::Entity entity, const FollowerFrame &frame)
{
    // Only what a sweep meets: the Transform is the live step's to write, and
    // the character's own contacts are not read until it steps.
    if (CharacterRecord *record = FindCharacter(entity); record != nullptr)
    {
        const JPH::RVec3 feet(frame.pose.position.x, frame.pose.position.y, frame.pose.position.z);
        record->character->SetPosition(feet);
        record->character->SetLinearVelocity(ToJoltVector(frame.linearVelocity));
        physicsSystem.GetBodyInterface().SetPosition(SlotFor(entity)->body, feet, JPH::EActivation::Activate);
        return;
    }
    const BodySlot *slot = SlotFor(entity);
    if (slot == nullptr || slot->kind != SlotKind::Body || slot->motion == BodyMotion::Static)
    {
        return;
    }
    JPH::BodyInterface &bodies = physicsSystem.GetBodyInterface();
    // A dynamic body wakes for anything but a frame at rest: asleep, Jolt
    // would ignore the velocities written to it.
    const bool moving = slot->motion == BodyMotion::Dynamic
                            ? !frame.asleep
                            : glm::length(frame.linearVelocity) > 0.f || glm::length(frame.angularVelocity) > 0.f;
    bodies.SetPositionAndRotation(slot->body, ToJolt(frame.pose.position), ToJolt(frame.pose.rotation),
                                  moving ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
    bodies.SetLinearAndAngularVelocity(slot->body, ToJoltVector(frame.linearVelocity),
                                       ToJoltVector(frame.angularVelocity));
    if (slot->motion == BodyMotion::Dynamic && frame.asleep)
    {
        bodies.DeactivateBody(slot->body);
    }
}

void PhysicsWorld::Impl::CharacterRecord::Retune(const Character &tuning)
{
    // A crouch taller than standing is not a crouch, and a step taller than the
    // character is a wall. Both are clamped rather than refused: they arrive from
    // an inspector drag, where a refusal would mean a character that vanishes
    // partway through typing a number.
    const float clampedCrouch = glm::min(tuning.crouchHalfHeight, tuning.halfHeight);
    const float standingHeight = CharacterHalfHeight(tuning.radius, tuning.halfHeight);

    // The sweep must not be stopped by sensors; the inner body still is seen by
    // them.
    queryFilter = CharacterFilter(tuning).Without(CollisionChannel::Trigger);

    standingEyeHeight = tuning.eyeHeight;
    crouchEyeHeight = tuning.crouchEyeHeight;
    eyeSpeed = tuning.eyeSpeed;
    stanceLift = 2.f * (standingHeight - CharacterHalfHeight(tuning.radius, clampedCrouch));
    maxStepHeight = glm::min(tuning.maxStepHeight, standingHeight * kMaxStepHeightFraction);
    radius = tuning.radius;
    standingHalfHeight = tuning.halfHeight;
    crouchHalfHeight = clampedCrouch;
    mass = tuning.mass;
    options = tuning.options;
}

void PhysicsWorld::Impl::CharacterRecord::RetuneMovement(const CharacterLocomotion *locomotionTuning,
                                                         const SourceMovement *sourceTuning,
                                                         const ArcadeMovement *arcadeTuning)
{
    movement = MovementModel::None;
    if (sourceTuning != nullptr)
    {
        movement = MovementModel::Source;
    }
    else if (arcadeTuning != nullptr)
    {
        movement = MovementModel::Arcade;
    }
    source = sourceTuning != nullptr ? *sourceTuning : SourceMovement{};
    arcade = arcadeTuning != nullptr ? *arcadeTuning : ArcadeMovement{};

    const CharacterLocomotion shared = locomotionTuning != nullptr ? *locomotionTuning : CharacterLocomotion{};
    locomotion = movement == MovementModel::None ? kNoLocomotion : ToLocomotionSettings(shared);
    coyoteTime = shared.coyoteTime;
    jumpBufferTime = shared.jumpBufferTime;
    maxFallSpeed = movement == MovementModel::None ? 0.f : shared.maxFallSpeed;
    canSprint = movement != MovementModel::None && shared.canSprint;
    sprintInAir = shared.sprintInAir;
    sprintSpeedScale = shared.sprintSpeedScale;
    sprintMinCosine = std::cos(glm::radians(glm::clamp(shared.sprintMaxAngle, 0.f, kMaxSprintAngleDegrees)));
}

void PhysicsWorld::Impl::ReadMovement(CharacterRecord &record) const
{
    record.RetuneMovement(scene.Get<CharacterLocomotion>(record.entity), scene.Get<SourceMovement>(record.entity),
                          scene.Get<ArcadeMovement>(record.entity));
}

PhysicsWorld::Impl::CharacterRecord *PhysicsWorld::Impl::FindCharacter(ECS::Entity entity)
{
    if (SlotFor(entity) == nullptr)
    {
        return nullptr;
    }
    const std::map<std::uint32_t, CharacterRecord>::iterator it = characters.find(entity.index);
    return it == characters.end() ? nullptr : &it->second;
}

const PhysicsWorld::Impl::CharacterRecord *PhysicsWorld::Impl::FindCharacter(ECS::Entity entity) const
{
    if (SlotFor(entity) == nullptr)
    {
        return nullptr;
    }
    const std::map<std::uint32_t, CharacterRecord>::const_iterator it = characters.find(entity.index);
    return it == characters.end() ? nullptr : &it->second;
}

bool PhysicsWorld::Impl::BuildCharacterVirtual(CharacterRecord &record, const Character &tuning,
                                               const Pose &pose)
{
    const float crouchHalfHeight = glm::min(tuning.crouchHalfHeight, tuning.halfHeight);
    record.standingShape = MakeCharacterShape(tuning.radius, tuning.halfHeight);
    record.crouchingShape = MakeCharacterShape(tuning.radius, crouchHalfHeight);

    JPH::CharacterVirtualSettings settings;
    settings.mShape = record.standingShape;
    settings.mUp = kCharacterUp;
    settings.mMaxSlopeAngle = glm::radians(tuning.maxSlopeDegrees);
    settings.mMass = tuning.mass;
    settings.mMaxStrength = tuning.options.Has(CharacterOption::PushesBodies) ? tuning.pushStrength : 0.f;

    // Only contacts behind this plane hold the character up. At the bottom of
    // the capsule, so a hand brushing a wall at head height is something it
    // collides with rather than something it stands on.
    settings.mSupportingVolume = JPH::Plane(kCharacterUp, -tuning.radius);

    settings.mPredictiveContactDistance = kCharacterPredictiveContactDistance;
    settings.mPenetrationRecoverySpeed = kCharacterPenetrationRecoverySpeed;
    settings.mCharacterPadding = kCharacterPadding;
    settings.mEnhancedInternalEdgeRemoval = kCharacterEnhancedInternalEdgeRemoval;

    // The inner body is what the rest of the simulation sees: without it a cast
    // passes through the character, a sensor never reports it, and a fast body
    // tunnels through it. It keeps the Character's full mask, Trigger included,
    // which is what lets a trigger volume find it.
    settings.mInnerBodyShape = record.standingShape;
    settings.mInnerBodyLayer = LayerFor(CharacterFilter(tuning), BodyMotion::Kinematic);

    // The entity rides in the character's user data, which Jolt copies onto the
    // inner body, so a contact or a cast that finds a character names it exactly
    // as it does a rigid body.
    JPH::Ref<JPH::CharacterVirtual> built = new JPH::CharacterVirtual(
        &settings, JPH::RVec3(pose.position.x, pose.position.y, pose.position.z),
        JPH::Quat(pose.rotation.x, pose.rotation.y, pose.rotation.z, pose.rotation.w).Normalized(),
        UserDataOf(record.entity), &physicsSystem);
    if (built->GetInnerBodyID().IsInvalid())
    {
        return false;
    }

    if (record.character != nullptr)
    {
        characterVsCharacter.Remove(record.character);
    }
    record.character = built;
    record.character->SetListener(&characterContacts);
    record.character->SetCharacterVsCharacterCollision(&characterVsCharacter);
    characterVsCharacter.Add(record.character);
    return true;
}

void PhysicsWorld::Impl::CreateCharacter(ECS::Entity entity, const Character &tuning)
{
    const ECS::Transform &transform = *scene.Get<ECS::Transform>(entity);

    // A character is placed in world space, and a parented Transform is an
    // offset from its parent.
    Pose pose{transform.rotation, transform.position};
    if (const std::optional<ECS::Transform> parent = SimulationParentPose(scene, entity); parent.has_value())
    {
        const ECS::Transform world = ECS::PoseUnderParent(transform, *parent);
        pose = Pose{world.rotation, world.position};
    }

    if (!IsFinite(pose))
    {
        Core::Log::Error("PhysicsWorld: entity {} (gen {}) gets no character - its Transform is not a number.",
                         entity.index, entity.generation);
        return;
    }

    CharacterRecord record;
    record.entity = entity;
    record.Retune(tuning);
    ReadMovement(record);
    record.eyeHeight = tuning.eyeHeight;
    if (!BuildCharacterVirtual(record, tuning, pose))
    {
        Core::Log::Error("PhysicsWorld: entity {} (gen {}) gets no character - the world holds at most {} bodies.",
                         entity.index, entity.generation, maxBodies);
        return;
    }

    BodySlot &slot = SlotAt(entity);
    slot = BodySlot{};
    slot.body = record.character->GetInnerBodyID();
    slot.filter = CharacterFilter(tuning);
    slot.generation = entity.generation;
    slot.motion = BodyMotion::Kinematic;
    slot.kind = SlotKind::Character;

    CharacterRecord &placed = characters.insert_or_assign(entity.index, std::move(record)).first->second;
    StampTransform(entity);

    // Found now rather than on the first step: a stance asked for before then
    // has to know whether the character is standing on something, or a crouch
    // at spawn is taken for one in the air and lifts the feet off the floor.
    const FilterLayerFilter layerFilter{layers, placed.queryFilter};
    const OwnerBodiesFilter bodyFilter{*this, entity, /*exceptions=*/ true};
    placed.character->RefreshContacts({}, layerFilter, bodyFilter, {}, tempAlloc);
    WriteCharacterState(entity, BuildCharacterState(placed));
}

void PhysicsWorld::Impl::EditCharacter(ECS::Entity entity, const Character &tuning)
{
    CharacterRecord &record = *FindCharacter(entity);
    BodySlot &slot = *SlotFor(entity);
    const float crouchHalfHeight = glm::min(tuning.crouchHalfHeight, tuning.halfHeight);
    const bool resized = !Math::Identical(tuning.radius, record.radius) ||
                         !Math::Identical(tuning.halfHeight, record.standingHalfHeight) ||
                         !Math::Identical(crouchHalfHeight, record.crouchHalfHeight);

    record.Retune(tuning);
    ReadMovement(record);

    // Before either path: a resize builds the inner body on the new layer
    // already, and other characters read what this one is from here.
    const CollisionFilter filter = CharacterFilter(tuning);
    slot.filter = filter;

    JPH::CharacterVirtual &character = *record.character;
    if (resized)
    {
        // The capsule is baked into the solver, so a new one is built where the
        // old one stands, carrying its velocity across. The timers, stance and
        // intent live on the record and are untouched.
        const JPH::Vec3 velocity = character.GetLinearVelocity();
        const JPH::RVec3 position = character.GetPosition();
        const JPH::Quat rotation = character.GetRotation();
        const Pose pose{glm::quat(rotation.GetW(), rotation.GetX(), rotation.GetY(), rotation.GetZ()),
                        ToGlm(position)};
        const Stance stance = record.stance;

        // The old inner body goes with the old capsule, and its pairs with it.
        EmitExitsFor(slot.body, pendingExits);
        if (!BuildCharacterVirtual(record, tuning, pose))
        {
            Core::Log::Error("PhysicsWorld: entity {} (gen {}) could not be resized - the world is full.",
                             entity.index, entity.generation);
            return;
        }
        record.character->SetLinearVelocity(velocity);
        slot.body = record.character->GetInnerBodyID();

        // Built standing; a crouched character goes back into its crouch,
        // which is a shrink and always fits.
        if (stance == Stance::Crouching)
        {
            const FilterLayerFilter layerFilter{layers, record.queryFilter};
            const OwnerBodiesFilter bodyFilter{*this, entity, /*exceptions=*/ true};
            const float maxPenetration =
                kStanceChangePenetrationSlopFactor * physicsSystem.GetPhysicsSettings().mPenetrationSlop;
            (void)record.character->SetShape(record.crouchingShape, maxPenetration, {}, layerFilter, bodyFilter, {},
                                             tempAlloc);
            record.character->SetInnerBodyShape(record.crouchingShape);
        }
        return;
    }

    // Everything else the solver holds can be changed on the one it has.
    character.SetMaxSlopeAngle(glm::radians(tuning.maxSlopeDegrees));
    character.SetMass(tuning.mass);
    character.SetMaxStrength(tuning.options.Has(CharacterOption::PushesBodies) ? tuning.pushStrength : 0.f);

    physicsSystem.GetBodyInterface().SetObjectLayer(slot.body, LayerFor(filter, BodyMotion::Kinematic));
}

bool PhysicsWorld::Impl::ApplyStance(CharacterRecord &record, Stance stance)
{
    if (record.stance == stance)
    {
        return true;
    }

    const JPH::Shape *shape =
        stance == Stance::Crouching ? record.crouchingShape.GetPtr() : record.standingShape.GetPtr();

    const FilterLayerFilter layerFilter{layers, record.queryFilter};
    const OwnerBodiesFilter bodyFilter{*this, record.entity, /*exceptions=*/ true};
    const float maxPenetration =
        kStanceChangePenetrationSlopFactor * physicsSystem.GetPhysicsSettings().mPenetrationSlop;

    // On the ground the two shapes share their feet and the head moves. In the
    // air they share their head instead and the feet move: crouching pulls them
    // up, which is what lets a crouched jump clear a ledge the jump alone does
    // not, and standing puts them back down.
    const bool airborne = record.character->GetGroundState() != JPH::CharacterBase::EGroundState::OnGround;
    const float feetShift = !airborne ? 0.f : (stance == Stance::Crouching ? record.stanceLift : -record.stanceLift);

    const JPH::RVec3 position = record.character->GetPosition();
    record.character->SetPosition(position + kCharacterUp * feetShift);

    // Growing into something solid fails and changes nothing, which is what makes
    // "stand up" a question rather than a command. Shrinking always succeeds.
    if (!record.character->SetShape(shape, maxPenetration, {}, layerFilter, bodyFilter, {}, tempAlloc))
    {
        record.character->SetPosition(position);
        return false;
    }

    // The inner body is a separate shape and Jolt does not carry this across to
    // it. Left out, a crouched character is still shot at head height.
    record.character->SetInnerBodyShape(shape);
    record.stance = stance;

    // The feet moved and the eye did not, so the eye is that much nearer to or
    // further from them. The Transform follows now rather than at the next
    // writeback, so nothing reading it in between sees the feet where they were.
    record.eyeHeight -= feetShift;
    if (feetShift != 0.f)
    {
        const JPH::RVec3 feet = record.character->GetPosition();
        WritePose(record.entity, Pose{glm::quat(1.f, 0.f, 0.f, 0.f), ToGlm(feet)},
                         /*writeRotation=*/ false);
    }
    return true;
}

CharacterState PhysicsWorld::Impl::BuildCharacterState(const CharacterRecord &record) const
{
    const JPH::CharacterVirtual &virtualCharacter = *record.character;

    CharacterState state;

    // A rider's own velocity is relative to its base and the base reads as
    // still to it; the state reports both in the world.
    const JPH::Vec3 baseVelocity = BaseVelocityAt(record);

    const JPH::Vec3 normal = virtualCharacter.GetGroundNormal();
    state.groundNormal = ToGlm(normal);

    const JPH::Vec3 groundVelocity = virtualCharacter.GetGroundVelocity() + baseVelocity;
    state.groundVelocity = ToGlm(groundVelocity);

    // What the step asked for. Standing, part of that is the step's gravity
    // pressed into the ground, which the ground stopped: left in, a character
    // standing still reads as sinking. What heads into the surface, measured
    // against the surface's own motion, is taken off, which also turns a walk
    // into a slope into the walk along it that the step made.
    JPH::Vec3 velocity = virtualCharacter.GetLinearVelocity() + baseVelocity;
    if (virtualCharacter.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround)
    {
        const float into = (velocity - groundVelocity).Dot(normal);
        if (into < 0.f)
        {
            velocity -= normal * into;
        }
    }
    state.velocity = ToGlm(velocity);

    state.groundEntity = OwnerOf(EntityFor(virtualCharacter.GetGroundBodyID()));
    state.baseEntity = record.base;
    state.timeSinceGrounded = record.timeSinceGrounded;
    state.eyeHeight = record.eyeHeight;
    state.stance = record.stance;
    state.canJump = record.MayJump();
    state.sprinting = record.sprinting;
    state.jumps = record.jumps;
    state.landings = record.landings;

    const JPH::Vec3 across = velocity - groundVelocity;
    state.groundSpeed = (across - kCharacterUp * across.Dot(kCharacterUp)).Length();

    // Every enumerator is spelled out rather than defaulted, so a Jolt release
    // that adds one fails the build here instead of silently reading as InAir.
    switch (virtualCharacter.GetGroundState())
    {
    case JPH::CharacterBase::EGroundState::OnGround:
        state.ground = GroundState::OnGround;
        break;
    case JPH::CharacterBase::EGroundState::OnSteepGround:
        state.ground = GroundState::OnSteepGround;
        break;
    case JPH::CharacterBase::EGroundState::NotSupported:
        state.ground = GroundState::NotSupported;
        break;
    case JPH::CharacterBase::EGroundState::InAir:
        state.ground = GroundState::InAir;
        break;
    }

    return state;
}

} // namespace Assisi::Physics
