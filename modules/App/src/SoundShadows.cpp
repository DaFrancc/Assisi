/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/App/SoundShadows.hpp>

#include <Assisi/App/SimulatedSounds.hpp>
#include <Assisi/App/SystemRegistry.hpp>
#include <Assisi/App/World.hpp>
#include <Assisi/Audio/Mixer.hpp>
#include <Assisi/ECS/Scene.hpp>
#include <Assisi/Physics/PhysicsWorld.hpp>
#include <Assisi/Runtime/AudioEmitter.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace Assisi::App
{

namespace
{

/// What the deepest shadow leaves of a sound: this many times less power, which is a
/// quarter as loud, and dulled from this pitch (Hz).
///
/// Set by ear, with kDeepestDetour. The usual formula for noise barriers takes more,
/// and sooner past the edge, but it counts only what bends past the edge: outdoors
/// some of a sound also gets there off the ground and whatever else is around.
constexpr float kDeepestLoss = 16.f;
constexpr float kDeepestCutoff = 2500.f;

/// How much further than straight a sound goes to be in the deepest shadow (m).
constexpr float kDeepestDetour = 2.5f;

/// The least shadow told from none. One so slight cannot be heard.
constexpr float kFaintestShadow = 1.f / 32.f;

/// Times the gap between a bend that is blocked and one that is clear is halved.
constexpr std::int32_t kBendSteps = 5;

/// The ways past something: over it, and round it on either side.
constexpr std::size_t kWaysPast = 3;

/// How far up from level the ways round lead, as the sine and cosine of 30 degrees.
/// A level one from a sound lying on uneven ground would run into the ground.
constexpr float kWayRoundRise = 0.5f;
constexpr float kWayRoundAside = 0.866f;

/// The most rays one sound's shadow takes: one along the direct line from each end,
/// and one from each end to every bend tried.
constexpr std::int32_t kMostRaysPerSound = 2 + static_cast<std::int32_t>(kWaysPast) * 2 * (2 + kBendSteps);

/// How long a sound goes between measurements (s).
constexpr float kMeasureInterval = 0.2f;

/// How long a sound takes to get most of the way to its measured shadow (s): about
/// as long as between two of them, so it moves rather than steps.
constexpr float kFollowTime = 0.2f;

/// A line this close to straight up has no side that is more up than another.
constexpr float kSteepest = 0.999f;

/// Solid and still, and not opted out of blocking sound. A trigger is not solid.
Physics::CollisionFilter SoundFilter()
{
    return Physics::CollisionFilter{Physics::AllChannels, Physics::CollisionChannel::Sound}.Without(
        Physics::CollisionChannel::Trigger);
}

/// The straight line from a listener to a sound, and the bends over and round what is on it.
class SoundPath
{
  public:
    SoundPath(const Physics::PhysicsWorld &physics, const glm::dvec3 &ear, const glm::dvec3 &sound, ECS::Entity ignore)
        : _physics(physics), _ear(ear), _sound(sound), _direct(sound - ear), _length(glm::length(_direct)),
        _ignore(ignore)
    {
    }

    /// Whether anything is on the direct line.
    bool IsDirectBlocked()
    {
        const std::optional<float> near = Cast(_ear, _direct);
        if (near)
        {
            _along = *near;
        }
        return near.has_value();
    }

    /// Puts the bends beside the middle of what is on the direct line, which
    /// IsDirectBlocked has found the near side of.
    void FindMiddle()
    {
        const float far = _length - Cast(_sound, -_direct).value_or(0.f);
        _along = 0.5f * (_along + far);

        const glm::vec3 ahead = _direct / _length;
        const glm::vec3 reference = std::abs(ahead.y) < kSteepest ? glm::vec3{0.f, 1.f, 0.f} : glm::vec3{1.f, 0.f, 0.f};
        const glm::vec3 up = glm::normalize(reference - ahead * glm::dot(reference, ahead));
        const glm::vec3 aside = glm::cross(ahead, up);
        _ways = {up, up * kWayRoundRise + aside * kWayRoundAside, up * kWayRoundRise - aside * kWayRoundAside};
    }

    /// Whether @p way past the bend @p shadow deep is clear, from both ends. Cast
    /// towards it from the ends, which are in the open: from a bend that is inside
    /// the ground, rays would meet only the backs of surfaces and pass.
    [[nodiscard]] bool IsBendClear(std::size_t way, float shadow)
    {
        // Every way that much longer than the direct line bends on one ellipse,
        // with the two ends as its foci.
        const float detour = kDeepestDetour * shadow * shadow;
        const float halfLong = 0.5f * (_length + detour);
        const float halfWide = 0.5f * std::sqrt(detour * (2.f * _length + detour));
        const float across = (_along - 0.5f * _length) / halfLong;
        const float reach = halfWide * std::sqrt(std::max(1.f - across * across, 0.f));

        const glm::vec3 toBend = _direct * (_along / _length) + _ways[way] * reach;
        return !Cast(_ear, toBend) && !Cast(_sound, toBend - _direct);
    }

    [[nodiscard]] std::int32_t RaysCast() const { return _raysCast; }

  private:
    std::optional<float> Cast(const glm::dvec3 &from, const glm::vec3 &sweep)
    {
        ++_raysCast;
        return _physics.CastRayStatic(from, sweep, SoundFilter(), _ignore);
    }

    const Physics::PhysicsWorld &_physics;
    glm::dvec3 _ear;
    glm::dvec3 _sound;
    glm::vec3 _direct;
    std::array<glm::vec3, kWaysPast> _ways{}; ///< Square to the direct line.
    float _length;
    float _along = 0.f; ///< How far along the direct line from the listener bends are (m).
    ECS::Entity _ignore;
    std::int32_t _raysCast = 0;
};

/// The least shadow whose bend is clear on @p way past, or @p most if none less deep is.
float LeastClearBend(SoundPath &path, std::size_t way, float most)
{
    if (!path.IsBendClear(way, most))
    {
        return most;
    }
    float blocked = kFaintestShadow;
    float clear = most;
    for (std::int32_t step = 0; step < kBendSteps; ++step)
    {
        const float middle = 0.5f * (blocked + clear);
        if (path.IsBendClear(way, middle))
        {
            clear = middle;
        }
        else
        {
            blocked = middle;
        }
    }
    return clear;
}

/// The shadow of the easiest way past, once the direct line is known to be blocked.
float EasiestWayPast(SoundPath &path)
{
    path.FindMiddle();
    // First, since a sound lying on uneven ground is behind a little of it.
    for (std::size_t way = 0; way < kWaysPast; ++way)
    {
        if (path.IsBendClear(way, kFaintestShadow))
        {
            return 0.f;
        }
    }
    float least = 1.f;
    for (std::size_t way = 0; way < kWaysPast; ++way)
    {
        least = LeastClearBend(path, way, least);
    }
    return least;
}

/// Whether @p emitter has a sound that is heard, or on its way to be.
bool HasSounds(const ECS::Scene &scene, ECS::Entity entity, const Runtime::AudioEmitter &emitter)
{
    if (emitter.space != Runtime::EmitterSpace::Simulated || !emitter.placement || emitter.placement->gain <= 0.f)
    {
        return false;
    }
    const TravellingSounds *travelling = scene.Get<TravellingSounds>(entity);
    return !emitter.playing.empty() || emitter.queued > 0 || (travelling != nullptr && !travelling->requests.empty());
}

/// Gives every emitter with sounds a shadow, and takes it from those no longer Simulated.
void MatchShadows(ECS::Scene &scene)
{
    // Collected first: adding or removing a component while a query walks it can
    // move what it is walking.
    std::vector<ECS::Entity> entering;
    std::vector<ECS::Entity> leaving;
    for (auto [entity, emitter] : scene.Query<Runtime::AudioEmitter>())
    {
        const bool has = scene.Has<SoundShadow>(entity);
        if (has && emitter.space != Runtime::EmitterSpace::Simulated)
        {
            leaving.push_back(entity);
        }
        else if (!has && HasSounds(scene, entity, emitter))
        {
            entering.push_back(entity);
        }
    }
    for (const ECS::Entity entity : entering)
    {
        (void)scene.Add<SoundShadow>(entity);
    }
    for (const ECS::Entity entity : leaving)
    {
        (void)scene.Remove<SoundShadow>(entity);
    }
}

/// A shadow that is due to be measured.
struct DueShadow
{
    SoundShadow *shadow;
    glm::dvec3 position;
    ECS::Entity entity;
};

/// New sounds first, then the ones measured longest ago.
bool MoreUrgent(const DueShadow &a, const DueShadow &b)
{
    if (a.shadow->heard.has_value() != b.shadow->heard.has_value())
    {
        return !a.shadow->heard.has_value();
    }
    return a.shadow->age > b.shadow->age;
}

/// Measures as many of @p due as there are rays for. The rest wait for a later frame.
void MeasureShadows(const Physics::PhysicsWorld &physics, const glm::dvec3 &ear, std::vector<DueShadow> &due)
{
    std::sort(due.begin(), due.end(), MoreUrgent);
    std::int32_t rays = kShadowRaysPerFrame;
    // Each new sound still to come has a ray kept for it, so that none starts as
    // if nothing were in its way.
    std::int32_t kept = static_cast<std::int32_t>(
        std::count_if(due.begin(), due.end(), [](const DueShadow &sound) { return !sound.shadow->heard; }));
    for (const DueShadow &sound : due)
    {
        const bool isNew = !sound.shadow->heard;
        kept -= isNew ? 1 : 0;
        const bool whole = rays - kept >= kMostRaysPerSound;
        if (rays == 0 || (!whole && !isNew))
        {
            break;
        }
        const std::int32_t granted = whole ? kMostRaysPerSound : 1;
        std::int32_t left = granted;
        sound.shadow->measured = MeasureShadow(physics, ear, sound.position, sound.entity, left);
        rays -= granted - left;
        // One that got only the direct ray is still due next frame.
        sound.shadow->age = whole ? 0.f : kMeasureInterval;
        if (isNew)
        {
            sound.shadow->heard = sound.shadow->measured;
        }
    }
}

/// The cutoff of a sound dulled from both @p a and @p b (Hz).
float CombineCutoffs(float a, float b)
{
    return 1.f / std::hypot(1.f / a, 1.f / b);
}

} // namespace

ShadowLoss LossOf(float shadow)
{
    if (shadow <= 0.f)
    {
        return {};
    }
    // The power lost grows with the detour, which is the square of the shadow.
    return {.gain = 1.f / std::sqrt(1.f + (kDeepestLoss - 1.f) * shadow * shadow), .cutoff = kDeepestCutoff / shadow};
}

float MeasureShadow(const Physics::PhysicsWorld &physics, const glm::dvec3 &ear, const glm::dvec3 &sound,
                    ECS::Entity ignore, std::int32_t &rays)
{
    if (rays <= 0)
    {
        return 0.f;
    }
    SoundPath path{physics, ear, sound, ignore};
    float shadow = 0.f;
    if (path.IsDirectBlocked())
    {
        shadow = rays >= kMostRaysPerSound ? EasiestWayPast(path) : 1.f;
    }
    rays -= path.RaysCast();
    return shadow;
}

void ShadowSounds(const SystemContext &ctx, const std::optional<glm::dvec3> &listener)
{
    ECS::Scene &scene = ctx.world.scene;
    MatchShadows(scene);

    std::vector<DueShadow> due;
    for (auto [entity, shadow, emitter] : scene.Query<Mut<SoundShadow>, Runtime::AudioEmitter>())
    {
        if (!listener || !emitter.lastPosition || !HasSounds(scene, entity, emitter))
        {
            shadow.heard.reset();
            continue;
        }
        shadow.age += ctx.dt;
        if (!shadow.heard || shadow.age >= kMeasureInterval)
        {
            due.push_back({.shadow = &shadow, .position = *emitter.lastPosition, .entity = entity});
        }
    }
    if (!due.empty())
    {
        MeasureShadows(ctx.world.physics, *listener, due);
    }

    const float follow = 1.f - std::exp(-ctx.dt / kFollowTime);
    for (auto [entity, shadow, emitter] : scene.Query<Mut<SoundShadow>, Mut<Runtime::AudioEmitter>>())
    {
        (void)entity;
        if (!shadow.heard || !emitter.placement)
        {
            continue;
        }
        *shadow.heard += (shadow.measured - *shadow.heard) * follow;
        const ShadowLoss loss = LossOf(*shadow.heard);
        emitter.placement->gain *= loss.gain;
        emitter.placement->cutoff = CombineCutoffs(emitter.placement->cutoff, loss.cutoff);
    }
}

} // namespace Assisi::App
