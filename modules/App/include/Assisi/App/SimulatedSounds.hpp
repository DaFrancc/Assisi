/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file SimulatedSounds.hpp
/// @brief What happens to a Simulated emitter's sounds on their way to the
///        listener: they lose their highs, and they arrive late.
///
/// PlayWorldSounds takes these steps itself, so nothing has to name them. They
/// do nothing in a world with no Simulated emitter.

#include <Assisi/Core/Reflect/Annotations.hpp>
#include <Assisi/ECS/Entity.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Runtime/AudioEmitter.hpp>

#include <cstdint>
#include <optional>
#include <vector>

namespace Assisi::App
{

struct SystemContext;

/// @brief What a Simulated emitter was asked to do.
enum class SoundRequest : std::uint8_t
{
    Play,
    Stop,
    Count_
};

/// @brief A request whose sound has not reached the listener yet.
struct TravellingRequest
{
    /// Where the emitter was when it was asked, which is where the sound set out from.
    glm::dvec3 from{0.0};

    /// How long it has been on its way (s).
    float age = 0.f;

    SoundRequest request = SoundRequest::Play;
};

/// @brief The requests still on their way from a Simulated emitter, in the order
///        they were made. Added to an emitter by its first request.
///
/// They hold no sound of the mixer's and count towards none of the emitter's
/// limits: each is answered as it arrives, by what the emitter is playing then.
ACOMP(transient)
struct TravellingSounds
{
    std::vector<TravellingRequest> requests;
};

/// @brief The pitch from which air dulls a sound that came @p distance metres (Hz),
///        as Audio::SoundPlacement::cutoff has it.
[[nodiscard]] float AirCutoff(float distance);

/// @brief Once a frame, after emitters are placed and before their events are
///        answered: dull every Simulated emitter's sounds by their distance.
///
/// An emitter that is no longer Simulated has everything it was asked for
/// answered at once, so a stop still on its way is not lost.
void SimulateSounds(const SystemContext &ctx);

/// @brief Send @p request on its way from @p entity's @p emitter.
void SendRequest(const SystemContext &ctx, ECS::Entity entity, const Runtime::AudioEmitter &emitter,
                 SoundRequest request);

/// @brief Once a frame, after events are answered: answer every request that
///        reaches @p listener before the next frame, and move the rest along.
///
/// With no listener, or for an emitter that is nowhere, all of them arrive. A
/// paused emitter's wait where they are.
void DeliverRequests(const SystemContext &ctx, const std::optional<glm::dvec3> &listener);

} // namespace Assisi::App
