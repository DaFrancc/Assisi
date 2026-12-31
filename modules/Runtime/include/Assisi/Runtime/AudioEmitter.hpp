/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file AudioEmitter.hpp
/// @brief The only source of sound: an entity with an AudioEmitter plays its
///        clip when an event asks it to.
///
/// The fields say what the emitter plays and how; App's PlayWorldSounds, which
/// the engine runs each frame, answers the events that make it play, stop,
/// pause and resume. What the
/// emitter is playing is kept on the component itself, so it goes when the
/// entity does, and so do its sounds: nothing holds them any more, and the
/// mixer fades out whatever nobody holds.

#include <Assisi/Audio/SoundOutput.hpp>
#include <Assisi/Core/AssetId.hpp>
#include <Assisi/Core/Bitmask.hpp>
#include <Assisi/Core/InternedString.hpp>
#include <Assisi/Core/Reflect/Annotations.hpp>
#include <Assisi/Math/GLM.hpp>

#include <cstdint>
#include <optional>
#include <vector>

namespace Assisi::Runtime
{

/// @brief What an emitter does with a request to play when it already plays as
///        many sounds as it may.
AENUM()
enum class WhenFull : std::uint8_t
{
    /// The request is dropped.
    Drop,

    /// The request waits for a sound to end, up to the emitter's queue limit;
    /// past it, it is dropped.
    Queue,

    /// The sound that started first fades out and the new one starts.
    ReplaceOldest,

    /// The sound that started last fades out and the new one starts.
    ReplaceNewest,

    Count_
};

/// @brief Where an emitter's sounds are heard from.
AENUM()
enum class EmitterSpace : std::uint8_t
{
    /// Played as it is, with no distance or direction: UI, music, narration.
    InEar,

    /// Heard from where the entity is, relative to the world's AudioListener or,
    /// with none, its active camera. The same as InEar when the world has
    /// neither, or the entity has no Transform.
    InWorld,

    /// As InWorld, and as sound carries through air: it arrives late, by how long
    /// it takes to cover the distance, duller the further it came, and muffled by
    /// ground and walls in its way. Its falloff is always Natural and its doppler
    /// always on.
    Simulated,

    Count_
};

/// @brief How an InWorld emitter's sounds fade between its `minDistance` and its
///        `maxDistance`. A Simulated one's are always Natural.
AENUM()
enum class Falloff : std::uint8_t
{
    /// As sounds fade in air: quickly at first, about half as loud for every
    /// doubling of the distance, then slowly to silence.
    Natural,

    /// By the same amount every metre.
    Linear,

    Count_
};

/// @brief Something an emitter does only when the game turns it on.
AENUM()
enum class EmitterOption : std::uint8_t
{
    Looping,           ///< Its sounds start again from the beginning when they end.
    IgnoresWorldPause, ///< It plays on while its world is paused. A default emitter always does.
    Doppler,           ///< Higher as it and the listener near, lower as they part. Simulated always has it, InEar never.
    Count_,
};

/// @brief What PlayWorldSounds remembers of an emitter from one frame to the next.
enum class EmitterState : std::uint8_t
{
    PausedByRequest, ///< By a PauseEmitter event.
    PausedByWorld,   ///< By its world being paused.
    Warned,          ///< It has already said why it could not play.
    Count_,
};

/// @brief Plays a sound clip when a PlaySound event names its entity.
ACOMP()
struct AudioEmitter
{
    // The unreflected members are what the emitter is doing, for
    // PlayWorldSounds alone: none of it means anything outside this run.

    /// Every sound the emitter has playing, the first started at the front.
    std::vector<Assisi::Audio::SoundHandle> playing;

    /// Where an emitter in the world was last frame, which its velocity is worked
    /// out from. Empty before its first, and for one that is InEar.
    std::optional<glm::dvec3> lastPosition;

    AFIELD() Assisi::Core::AssetId clip;

    /// The movie whose picture its sounds keep to: its clip, while a screen shows
    /// that. Nil the rest of the time.
    Assisi::Core::AssetId movie;

    /// The bus the emitter plays on, by name: "SFX", "Music", "UI", or one the
    /// game declares.
    AFIELD() Assisi::Core::InternedString bus { "SFX" };

    /// How far into its clip a sound it starts this frame begins (s): where the
    /// picture is for one that keeps to a movie, and 0 for any other.
    double startAt = 0.0;

    /// Where its sounds are heard from this frame. Empty when they are played as
    /// they are.
    std::optional<Assisi::Audio::SoundPlacement> placement;

    /// On top of the bus's volume, from 0 to 1.
    AFIELD(min = 0.0, max = 1.0) float volume = 1.0f;

    /// How near the listener an emitter in the world is as loud as it gets (m).
    /// Falloff::Natural is measured from here, so 0 would leave it silent.
    AFIELD(min = 0.1, radioListen = {source = space, value = {InWorld, Simulated}, behavior = vanish})
    float minDistance = 1.0f;

    /// How far from the listener it is silent (m).
    AFIELD(min = 0.1, radioListen = {source = space, value = {InWorld, Simulated}, behavior = vanish})
    float maxDistance = 100.0f;

    /// How much of its loudness an emitter in the world keeps directly behind it,
    /// from 0 to 1. It is loudest along its entity's -Z axis and changes smoothly in
    /// between. 1 is as loud all round.
    AFIELD(min = 0.0, max = 1.0, radioListen = {source = space, value = {InWorld, Simulated}, behavior = vanish})
    float rearVolume = 1.0f;

    /// Sounds the emitter plays at once. 0 reads as 1.
    AFIELD() uint32_t maxConcurrentSounds = 1;

    /// Requests that wait for a free slot when `whenFull` is Queue.
    AFIELD() uint32_t maxQueuedRequests = 1;

    /// Requests waiting for a slot. A count, since every request is the same.
    std::uint32_t queued = 0;

    AFIELD() WhenFull whenFull = WhenFull::Drop;
    AFIELD(radioBroadcast) EmitterSpace space = EmitterSpace::InEar;
    AFIELD(radioListen = {source = space, value = InWorld, behavior = vanish}) Falloff falloff = Falloff::Natural;
    AFIELD() Assisi::Core::Bitmask<EmitterOption, std::uint8_t> options;
    Assisi::Core::Bitmask<EmitterState, std::uint8_t> state;
};

/// @brief Marks the scene's general-purpose speaker: the entity that plays sounds
///        which belong to no place, such as the UI's.
///
/// Its entity also needs an AudioEmitter; App's FindDefaultEmitter finds it and
/// warns when there is none, more than one, or one with no emitter. A default
/// emitter plays on while its world is paused.
ACOMP()
struct DefaultEmitter
{
};

} // namespace Assisi::Runtime
