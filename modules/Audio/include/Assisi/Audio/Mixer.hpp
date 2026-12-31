/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file Mixer.hpp
/// @brief Sums every playing sound through a tree of buses, each with its own volume.

#include <Assisi/Audio/AudioError.hpp>
#include <Assisi/Audio/AudioFormat.hpp>
#include <Assisi/Audio/AudioRenderer.hpp>
#include <Assisi/Audio/BusLayout.hpp>
#include <Assisi/Audio/Clip.hpp>
#include <Assisi/Audio/SoundOutput.hpp>
#include <Assisi/Audio/Speakers.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

namespace Assisi::Audio
{

inline constexpr float kMinVolume = 0.0f;
inline constexpr float kMaxVolume = 1.0f;

/// @brief How long a bus or a sound takes to reach a new volume, and a sound to
/// move between speakers, to a new pitch or to a new cutoff: long enough not to
/// click, short enough that a slider feels immediate.
inline constexpr std::uint32_t kVolumeRampFrames = kSampleRate / 50;

/// @brief How long a stopped or paused sound takes to fade to silence rather
/// than cut off, and a resumed one to fade back in.
inline constexpr std::uint32_t kSoundFadeFrames = kSampleRate / 100;

/// @brief How near its listener a placed sound starts to come from every speaker
/// alike (m). Without it a sound passing through the listener would jump from one
/// side to the other.
inline constexpr float kCentringDistance = 1.0f;

/// @brief In air at 20 degrees (m/s).
inline constexpr float kSpeedOfSound = 343.0f;

/// @brief The furthest doppler takes a sound from the pitch it was made at, as
/// how many times as fast it plays: an octave either way. The true pitch has no
/// limit as a sound nears the speed of its own waves.
inline constexpr float kMinDopplerPitch = 0.5f;
inline constexpr float kMaxDopplerPitch = 2.0f;

/// @brief Sounds that can play at once. Every slot is built up front, so
/// attaching a sound never allocates.
inline constexpr std::size_t kMaxSounds = 256;

/// @brief How many times as fast a sound at @p placement plays for its motion:
/// above 1 while it nears the listener, below 1 while it leaves, and 1 when it
/// does neither. Held to kMinDopplerPitch..kMaxDopplerPitch.
[[nodiscard]] float DopplerPitch(const SoundPlacement &placement);

/// @brief Mixes clips through buses into what an AudioDevice plays.
///
/// Threading: Render runs on the audio thread; every other method is called
/// from the game thread. Volume changes reach the audio thread through one
/// atomic per bus and ramp there; attaching and stopping sounds edit the
/// backend's graph, which is built to be edited while it plays.
///
/// Neither copied nor moved, so a device playing it can hold it by reference.
///
/// Systems see it only as a SoundOutput; bus volumes are set through the
/// player's settings, which hold the whole mixer.
class Mixer final : public AudioRenderer, public SoundOutput
{
  public:
    struct Impl;

    [[nodiscard]] static std::expected<std::unique_ptr<Mixer>, AudioError> Create(const BusLayout &layout);

    Mixer(const Mixer &) = delete;
    Mixer &operator=(const Mixer &) = delete;
    Mixer(Mixer &&) = delete;
    Mixer &operator=(Mixer &&) = delete;
    ~Mixer() override;

    /// @brief Ramp @p bus to @p volume, clamped to kMinVolume..kMaxVolume.
    void SetBusVolume(BusId bus, float volume);
    [[nodiscard]] float BusVolume(BusId bus) const;
    [[nodiscard]] const BusLayout &Layout() const noexcept;

    [[nodiscard]] std::optional<BusId> FindBus(std::string_view name) const override;

    [[nodiscard]] std::expected<SoundHandle, AudioError> Claim(std::shared_ptr<const PcmClip> clip, BusId bus) override;
    void Play(SoundHandle sound) override;
    void SetVolume(SoundHandle sound, float volume) override;
    void SetLooping(SoundHandle sound, bool looping) override;
    void SetStart(SoundHandle sound, double seconds) override;

    /// @brief Shares @p sound between the speakers of the layout last rendered by
    ///        the direction it lies in: in stereo by how far to the side it is, in
    ///        surround between the two speakers either side of it. A placed clip's
    ///        two channels are heard as one, equally loud in all whichever way it
    ///        lies. Its gain scales it, and it plays at its DopplerPitch.
    void SetPlacement(SoundHandle sound, const std::optional<SoundPlacement> &placement) override;
    void Pause(SoundHandle sound) override;
    void Resume(SoundHandle sound) override;
    void Hold(SoundHandle sound) override;
    void Stop(SoundHandle sound) override;
    [[nodiscard]] bool IsFinished(SoundHandle sound) const override;

    /// @brief Claim and play @p clip at full volume, once.
    [[nodiscard]] std::expected<SoundHandle, AudioError> Attach(std::shared_ptr<const PcmClip> clip, BusId bus);

    /// @brief Fade out every sound nobody held since the last Update, and release
    ///        every finished sound's slot and clip. Call once per frame.
    void Update();

    void Render(std::span<float> interleaved, SpeakerLayout layout) noexcept override;

  private:
    explicit Mixer(std::unique_ptr<Impl> impl) noexcept;

    std::unique_ptr<Impl> _impl;
};

} // namespace Assisi::Audio
