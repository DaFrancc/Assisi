/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file AudioSystems.hpp
/// @brief The events that make an AudioEmitter play, stop, pause and resume, and
///        the engine step that answers them.
///
/// Every sound is asked for through these events, so gameplay and UI use one
/// path. Each names the entity whose emitter it is for; one that names none, or
/// an entity with no AudioEmitter, is logged and does nothing.
///
/// The engine answers them each frame after the Ui phase, so an event pushed
/// from any phase is answered the same frame. Within a frame, stops, pauses and
/// resumes are answered before plays: a stop and a play for one emitter restart
/// it.
///
/// They are world events, so the entity one names is looked for only in the
/// world it was pushed in.

#include <Assisi/Audio/Clip.hpp>
#include <Assisi/Audio/SoundOutput.hpp>
#include <Assisi/Core/Reflect/Annotations.hpp>
#include <Assisi/ECS/Entity.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Runtime/AudioEmitter.hpp>

#include <memory>
#include <optional>

namespace Assisi::App
{

struct SystemContext;
struct World;

/// @brief Play the target's clip once, or as its emitter's `whenFull` says when
///        it already plays as many sounds as it may.
AEVENT()
struct PlaySound
{
    ECS::Entity target = ECS::NullEntity;
};

/// @brief Fade out everything the target's emitter plays, and forget what it has queued.
///        A Simulated emitter's stop is heard as late as its sounds are.
AEVENT()
struct StopEmitter
{
    ECS::Entity target = ECS::NullEntity;
};

/// @brief Pause everything the target's emitter plays, where it is. Sounds it
///        starts while paused start silent.
AEVENT()
struct PauseEmitter
{
    ECS::Entity target = ECS::NullEntity;
};

/// @brief Undo a PauseEmitter. An emitter paused by its world stays paused
///        until the world resumes too.
AEVENT()
struct ResumeEmitter
{
    ECS::Entity target = ECS::NullEntity;
};

/// @brief Answers the events above, keeps every emitter's sounds alive, starts
///        queued requests as slots free up, pauses emitters with their world, and
///        places the sounds of emitters in the world.
///
/// An InWorld or Simulated emitter is placed from the world's AudioListener, or its active
/// camera when it has none, as both are drawn this frame. One with doppler is
/// given a velocity, which is how far it moved since the last frame, so anything
/// that moves has one, not only physics bodies.
///
/// What a Simulated emitter is asked to play or stop is answered when the sound
/// would reach the listener (SimulatedSounds.hpp), and its sounds are muffled by
/// what is in between (SoundShadows.hpp).
///
/// An emitter whose clip is a movie is asked to play when a screen starts to show
/// that movie, and to stop when none does any more. Whatever it starts in between
/// starts where the picture is, and starts over when the picture does.
///
/// Asks for every emitter's clip each frame, so a clip is loading from the
/// moment its emitter is placed. A request that arrives before the clip has
/// loaded waits as a queued one does. Does nothing in a host with no audio.
///
/// Not a system: the engine runs it once a frame for every world whose Update
/// runs, after its Ui phase (App::PresentWorld), so nothing has to name it.
void PlayWorldSounds(const SystemContext &ctx);

/// @brief Whether @p emitter has any sound playing, paused ones included. One still
///        on its way to the listener does not count.
[[nodiscard]] bool IsPlaying(const Runtime::AudioEmitter &emitter);

/// @brief Whether @p emitter is paused, by request or by its world.
[[nodiscard]] bool IsPaused(const Runtime::AudioEmitter &emitter);

/// @brief The entity carrying Runtime::DefaultEmitter in @p world. Empty, with a
///        warning, when none does, when one has no AudioEmitter, or when more
///        than one does.
[[nodiscard]] std::optional<ECS::Entity> FindDefaultEmitter(World &world);

// The steps the system takes for one emitter, on their own so each can be
// driven directly. @p clip is null while the emitter's clip is loading or when
// it failed to load.

/// @brief How much of its loudness @p emitter keeps @p distance metres from the
///        listener, as its falloff says: 1 up to its minDistance, 0 from its
///        maxDistance.
[[nodiscard]] float DistanceGain(const Runtime::AudioEmitter &emitter, float distance);

/// @brief How much of its loudness @p emitter keeps for a listener @p toListener
///        metres from it, when it faces along @p facing: 1 ahead of it, its
///        rearVolume directly behind, and halfway between the two at its sides.
///
/// Neither vector need be of unit length. Within Audio::kCentringDistance the
/// difference fades out, so a sound passing through the listener does not jump.
[[nodiscard]] float FacingGain(const Runtime::AudioEmitter &emitter, const glm::vec3 &facing,
                               const glm::vec3 &toListener);

/// @brief Answer one PlaySound.
void RequestPlay(Runtime::AudioEmitter &emitter, std::shared_ptr<const Audio::PcmClip> clip,
                 Audio::SoundOutput &output);

/// @brief Answer one StopEmitter.
void StopAll(Runtime::AudioEmitter &emitter, Audio::SoundOutput &output);

/// @brief Bring every playing sound in line with the emitter's pause flags. One
///        that keeps to a movie is replaced rather than resumed, at the next
///        AdvanceEmitter, since the picture went on without it.
void ApplyPause(Runtime::AudioEmitter &emitter, Audio::SoundOutput &output);

/// @brief Once a frame: forget finished sounds, hold the rest and set their
///        volume and placement, and start queued requests while there is room.
void AdvanceEmitter(Runtime::AudioEmitter &emitter, std::shared_ptr<const Audio::PcmClip> clip,
                    Audio::SoundOutput &output);

} // namespace Assisi::App
