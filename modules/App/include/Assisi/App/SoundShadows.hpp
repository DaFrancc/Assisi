/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file SoundShadows.hpp
/// @brief What a Simulated emitter's sounds lose to the ground, rocks and walls
///        between it and the listener.
///
/// A sound behind something is heard over the top of it or round its side, by
/// whichever is easier, and the further it has to bend the quieter and duller it is. Only colliders that never
/// move, and collide with CollisionChannel::Sound, are in its way.
///
/// PlayWorldSounds takes this step itself, so nothing has to name it.

#include <Assisi/Audio/SoundOutput.hpp>
#include <Assisi/Core/Reflect/Annotations.hpp>
#include <Assisi/ECS/Entity.hpp>
#include <Assisi/Math/GLM.hpp>

#include <cstdint>
#include <optional>

namespace Assisi::Physics
{
class PhysicsWorld;
}

namespace Assisi::App
{

struct SystemContext;

/// @brief How deep in shadow a Simulated emitter is, from 0, nothing in its way, to
///        1, as muffled as a sound gets. Added to an emitter by its first sound.
ACOMP(transient)
struct SoundShadow
{
    /// As last measured.
    float measured = 0.f;

    /// As its sounds are heard, which follows `measured` smoothly. Empty while it
    /// has nothing to play, so its next sound starts as muffled as it should be.
    std::optional<float> heard;

    /// How long ago it was measured (s).
    float age = 0.f;
};

/// @brief What a sound keeps in shadow.
struct ShadowLoss
{
    float gain = 1.f; ///< How much of its loudness, from 0 to 1.

    /// The pitch from which it is dulled (Hz), as Audio::SoundPlacement::cutoff has it.
    float cutoff = Audio::kNoCutoff;
};

/// @brief The most rays a frame casts for all the sounds of a world.
inline constexpr std::int32_t kShadowRaysPerFrame = 128;

/// @brief What a sound @p shadow deep in shadow, from 0 to 1, keeps.
[[nodiscard]] ShadowLoss LossOf(float shadow);

/// @brief How deep in shadow a sound at @p sound is for a listener at @p ear.
/// @param ignore  The emitter, whose own collider is not in its way.
/// @param rays    How many rays there are to cast, less those it cast.
///
/// Casts none when there are none left, and only the direct one when there are too
/// few to find how far the sound has to bend: it is then as deep as can be if
/// anything is in the way.
[[nodiscard]] float MeasureShadow(const Physics::PhysicsWorld &physics, const glm::dvec3 &ear, const glm::dvec3 &sound,
                                  ECS::Entity ignore, std::int32_t &rays);

/// @brief Once a frame, after events are answered and before any sound starts:
///        muffle every Simulated emitter that has something to play by what is
///        between it and @p listener.
void ShadowSounds(const SystemContext &ctx, const std::optional<glm::dvec3> &listener);

} // namespace Assisi::App
