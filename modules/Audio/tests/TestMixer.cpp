/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/Audio/AudioFormat.hpp>
#include <Assisi/Audio/BusConfig.hpp>
#include <Assisi/Audio/BusLayout.hpp>
#include <Assisi/Audio/Clip.hpp>
#include <Assisi/Audio/Mixer.hpp>
#include <Assisi/Audio/Speakers.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <numbers>
#include <optional>
#include <vector>

using namespace Assisi::Audio;

namespace
{

/// @brief Float arithmetic through gains and a sum stays well inside this.
constexpr float kLevelTolerance = 1e-4f;

/// @brief A clip long enough that no test here reaches its end by accident.
constexpr std::uint64_t kLongClipFrames = kSampleRate * 2;

std::shared_ptr<const PcmClip> ConstantClip(float level, std::uint64_t frames)
{
    std::shared_ptr<PcmClip> clip = std::make_shared<PcmClip>();
    clip->samples.assign(static_cast<std::size_t>(frames) * kChannelCount, level);
    return clip;
}

/// @brief A clip that holds one level on the left and another on the right.
std::shared_ptr<const PcmClip> StereoClip(float left, float right, std::uint64_t frames)
{
    std::shared_ptr<PcmClip> clip = std::make_shared<PcmClip>();
    for (std::uint64_t frame = 0; frame < frames; ++frame)
    {
        clip->samples.push_back(left);
        clip->samples.push_back(right);
    }
    return clip;
}

/// @brief A sound claimed at @p position and played through @p layout: its first
/// frame, one sample a speaker.
std::vector<float> FirstFrameFrom(const glm::vec3 &position, const std::shared_ptr<const PcmClip> &clip,
                                  SpeakerLayout layout = SpeakerLayout::Stereo)
{
    std::expected<std::unique_ptr<Mixer>, AudioError> mixer = Mixer::Create(BusLayout::Defaults());
    REQUIRE(mixer.has_value());
    std::vector<float> out(ChannelsOf(layout));
    // A device renders from when the game starts, so the mixer knows its layout
    // before any sound is placed.
    (*mixer)->Render(out, layout);
    const std::expected<SoundHandle, AudioError> sound = (*mixer)->Claim(clip, ToBusId(DefaultBus::Sfx));
    REQUIRE(sound.has_value());
    (*mixer)->SetPlacement(*sound, SoundPlacement{.position = position});
    (*mixer)->Play(*sound);
    (*mixer)->Render(out, layout);
    return out;
}

float At(const std::vector<float> &frame, Speaker speaker)
{
    return frame[static_cast<std::size_t>(speaker)];
}

/// @brief Five metres away, @p degrees clockwise from straight ahead.
glm::vec3 Around(float degrees)
{
    constexpr float kDistance = 5.0f;
    const float angle = glm::radians(degrees);
    return {std::sin(angle) * kDistance, 0.0f, -std::cos(angle) * kDistance};
}

float PowerOf(const std::vector<float> &frame)
{
    float power = 0.0f;
    for (const float sample : frame)
    {
        power += sample * sample;
    }
    return power;
}

std::unique_ptr<Mixer> MakeMixer(const BusLayout &layout)
{
    std::expected<std::unique_ptr<Mixer>, AudioError> mixer = Mixer::Create(layout);
    REQUIRE(mixer.has_value());
    return std::move(*mixer);
}

/// @brief @p frames of the mixer's output, rendered in one call.
std::vector<float> Render(Mixer &mixer, std::uint64_t frames)
{
    std::vector<float> out(static_cast<std::size_t>(frames) * kChannelCount, -1.0f);
    mixer.Render(out, SpeakerLayout::Stereo);
    return out;
}

/// @brief Render past every volume ramp, so levels read afterwards are settled.
void Settle(Mixer &mixer)
{
    (void)Render(mixer, kVolumeRampFrames * 2);
}

/// @brief A sine of @p cycles whole cycles over a second, so it loops without a seam.
std::shared_ptr<const PcmClip> ToneClip(std::uint32_t cycles)
{
    std::shared_ptr<PcmClip> clip = std::make_shared<PcmClip>();
    for (std::uint32_t frame = 0; frame < kSampleRate; ++frame)
    {
        const double turns = static_cast<double>(cycles) * frame / kSampleRate;
        const float level = static_cast<float>(std::sin(2.0 * std::numbers::pi * turns));
        clip->samples.insert(clip->samples.end(), {level, level});
    }
    return clip;
}

/// @brief How many cycles @p ear hears in @p out: the times its level rises through zero.
std::uint32_t CyclesIn(const std::vector<float> &out, std::size_t ear)
{
    std::uint32_t cycles = 0;
    for (std::size_t i = ear + kChannelCount; i < out.size(); i += kChannelCount)
    {
        cycles += out[i - kChannelCount] < 0.0f && out[i] >= 0.0f ? 1u : 0u;
    }
    return cycles;
}

/// @brief Straight ahead, moving away at @p speed metres a second.
SoundPlacement LeavingAt(float speed)
{
    return {.position = {0.0f, 0.0f, -10.0f}, .velocity = {0.0f, 0.0f, -speed}};
}

} // namespace

TEST_CASE("Sounds on different buses are scaled by every bus above them and summed")
{
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    mixer->SetBusVolume(ToBusId(DefaultBus::Sfx), 0.5f);
    mixer->SetBusVolume(ToBusId(DefaultBus::Music), 1.0f);
    mixer->SetBusVolume(ToBusId(DefaultBus::Master), 0.5f);

    REQUIRE(mixer->Attach(ConstantClip(0.25f, kLongClipFrames), ToBusId(DefaultBus::Sfx)).has_value());
    REQUIRE(mixer->Attach(ConstantClip(0.25f, kLongClipFrames), ToBusId(DefaultBus::Music)).has_value());
    Settle(*mixer);

    const float expected = 0.25f * 0.5f * 0.5f + 0.25f * 1.0f * 0.5f;
    for (const float sample : Render(*mixer, kVolumeRampFrames))
    {
        CHECK(std::fabs(sample - expected) <= kLevelTolerance);
    }
}

TEST_CASE("A bus the game declares is scaled by its own volume and its parent's")
{
    BusConfig config;
    config.buses.push_back(BusDeclaration{.name = Assisi::Core::InternedString{"Footsteps"},
                                          .parent = Assisi::Core::InternedString{"SFX"},
                                          .volume = 0.5f});
    const std::expected<BusLayout, AudioError> layout = BusLayout::FromConfig(config);
    REQUIRE(layout.has_value());
    const std::optional<BusId> footsteps = layout->FindBus("Footsteps");
    REQUIRE(footsteps.has_value());

    std::unique_ptr<Mixer> mixer = MakeMixer(*layout);
    CHECK(mixer->BusVolume(*footsteps) == doctest::Approx(0.5f));
    mixer->SetBusVolume(ToBusId(DefaultBus::Sfx), 0.5f);
    REQUIRE(mixer->Attach(ConstantClip(1.0f, kLongClipFrames), *footsteps).has_value());
    Settle(*mixer);

    for (const float sample : Render(*mixer, kVolumeRampFrames))
    {
        CHECK(std::fabs(sample - 0.25f) <= kLevelTolerance);
    }
}

TEST_CASE("A bus volume change ramps to its new level instead of jumping")
{
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    REQUIRE(mixer->Attach(ConstantClip(1.0f, kLongClipFrames), ToBusId(DefaultBus::Master)).has_value());
    Settle(*mixer);

    mixer->SetBusVolume(ToBusId(DefaultBus::Master), 0.0f);
    const std::vector<float> ramp = Render(*mixer, kVolumeRampFrames * 2);

    // A linear ramp moves one step of 1/kVolumeRampFrames per frame; a jump is the whole way at once.
    const float largestStep = 1.0f / static_cast<float>(kVolumeRampFrames) + kLevelTolerance;
    // The first frame is a step from the settled level, which rendered as 1.0 before the change.
    CHECK(std::fabs(ramp.front() - 1.0f) <= largestStep);
    for (std::size_t i = kChannelCount; i < ramp.size(); ++i)
    {
        INFO("sample " << i << ": " << ramp[i - kChannelCount] << " -> " << ramp[i]);
        CHECK(std::fabs(ramp[i] - ramp[i - kChannelCount]) <= largestStep);
    }
    CHECK(std::fabs(ramp.back()) <= kLevelTolerance);
}

TEST_CASE("Bus volumes are clamped to the range a slider offers")
{
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    mixer->SetBusVolume(ToBusId(DefaultBus::Music), 3.0f);
    CHECK(mixer->BusVolume(ToBusId(DefaultBus::Music)) == doctest::Approx(kMaxVolume));
    mixer->SetBusVolume(ToBusId(DefaultBus::Music), -1.0f);
    CHECK(mixer->BusVolume(ToBusId(DefaultBus::Music)) == doctest::Approx(kMinVolume));
}

TEST_CASE("A sound finishes when its clip runs out")
{
    constexpr std::uint64_t kClipFrames = 100;
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> sound =
        mixer->Attach(ConstantClip(0.5f, kClipFrames), ToBusId(DefaultBus::Sfx));
    REQUIRE(sound.has_value());

    (void)Render(*mixer, kClipFrames / 2);
    mixer->Update();
    CHECK_FALSE(mixer->IsFinished(*sound));

    (void)Render(*mixer, kClipFrames);
    mixer->Update();
    CHECK(mixer->IsFinished(*sound));
}

TEST_CASE("A stopped sound fades to silence and then finishes")
{
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> sound =
        mixer->Attach(ConstantClip(1.0f, kLongClipFrames), ToBusId(DefaultBus::Master));
    REQUIRE(sound.has_value());
    Settle(*mixer);

    mixer->Stop(*sound);
    const std::vector<float> fade = Render(*mixer, kSoundFadeFrames * 2);
    for (std::size_t i = kChannelCount; i < fade.size(); ++i)
    {
        CHECK(fade[i] <= fade[i - kChannelCount] + kLevelTolerance);
    }
    CHECK(fade.front() > 0.5f);
    CHECK(std::fabs(fade.back()) <= kLevelTolerance);

    mixer->Update();
    CHECK(mixer->IsFinished(*sound));
}

TEST_CASE("A full mixer refuses a sound until a slot is freed, and a reused slot's old handle stays finished")
{
    constexpr std::uint64_t kClipFrames = 16;
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());

    std::vector<SoundHandle> sounds;
    for (std::size_t i = 0; i < kMaxSounds; ++i)
    {
        const std::expected<SoundHandle, AudioError> sound =
            mixer->Attach(ConstantClip(0.0f, kClipFrames), ToBusId(DefaultBus::Sfx));
        REQUIRE(sound.has_value());
        sounds.push_back(*sound);
    }
    const std::expected<SoundHandle, AudioError> overflow =
        mixer->Attach(ConstantClip(0.0f, kClipFrames), ToBusId(DefaultBus::Sfx));
    REQUIRE_FALSE(overflow.has_value());
    CHECK(overflow.error() == AudioError::TooManySounds);

    (void)Render(*mixer, kClipFrames * 2);
    mixer->Update();

    const std::expected<SoundHandle, AudioError> reused =
        mixer->Attach(ConstantClip(0.5f, kLongClipFrames), ToBusId(DefaultBus::Sfx));
    REQUIRE(reused.has_value());
    CHECK_FALSE(mixer->IsFinished(*reused));
    for (const SoundHandle &old : sounds)
    {
        CHECK(mixer->IsFinished(old));
    }
}

TEST_CASE("A claimed sound is silent until played, then starts at the volume it was given")
{
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> sound =
        mixer->Claim(ConstantClip(1.0f, kLongClipFrames), ToBusId(DefaultBus::Master));
    REQUIRE(sound.has_value());
    mixer->SetVolume(*sound, 0.5f);

    for (const float sample : Render(*mixer, kVolumeRampFrames))
    {
        CHECK(sample == 0.0f);
    }

    mixer->Play(*sound);
    // The very first buffer: a volume set before playing is where the sound starts, not a ramp from full.
    for (const float sample : Render(*mixer, kVolumeRampFrames))
    {
        CHECK(std::fabs(sample - 0.5f) <= kLevelTolerance);
    }
}

TEST_CASE("A playing sound's volume ramps to a new level instead of jumping")
{
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> sound =
        mixer->Attach(ConstantClip(1.0f, kLongClipFrames), ToBusId(DefaultBus::Master));
    REQUIRE(sound.has_value());
    Settle(*mixer);

    mixer->SetVolume(*sound, 0.25f);
    const std::vector<float> ramp = Render(*mixer, kVolumeRampFrames * 2);
    const float largestStep = 1.0f / static_cast<float>(kVolumeRampFrames) + kLevelTolerance;
    CHECK(ramp.front() > 0.25f + largestStep);
    for (std::size_t i = kChannelCount; i < ramp.size(); ++i)
    {
        CHECK(std::fabs(ramp[i] - ramp[i - kChannelCount]) <= largestStep);
    }
    CHECK(std::fabs(ramp.back() - 0.25f) <= kLevelTolerance);
}

TEST_CASE("A looping sound plays on past its clip's end, and a one-shot does not")
{
    constexpr std::uint64_t kClipFrames = 100;
    constexpr std::uint64_t kRenderedFrames = kClipFrames * 5 / 2;
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());

    const std::expected<SoundHandle, AudioError> loop =
        mixer->Claim(ConstantClip(0.5f, kClipFrames), ToBusId(DefaultBus::Master));
    REQUIRE(loop.has_value());
    mixer->SetLooping(*loop, true);
    mixer->Play(*loop);
    for (const float sample : Render(*mixer, kRenderedFrames))
    {
        CHECK(std::fabs(sample - 0.5f) <= kLevelTolerance);
    }
    mixer->Hold(*loop);
    mixer->Update();
    CHECK_FALSE(mixer->IsFinished(*loop));

    mixer->Stop(*loop);
    (void)Render(*mixer, kSoundFadeFrames * 2);
    mixer->Update();
    REQUIRE(mixer->IsFinished(*loop));

    const std::expected<SoundHandle, AudioError> once =
        mixer->Attach(ConstantClip(0.5f, kClipFrames), ToBusId(DefaultBus::Master));
    REQUIRE(once.has_value());
    const std::vector<float> rendered = Render(*mixer, kRenderedFrames);
    CHECK(std::fabs(rendered.back()) <= kLevelTolerance);
    mixer->Hold(*once);
    mixer->Update();
    CHECK(mixer->IsFinished(*once));
}

TEST_CASE("A sound started part way into its clip fades in from there, past the end wraps, and at zero starts whole")
{
    constexpr std::uint64_t kClipFrames = kSampleRate;
    // Louder all the way through, so its level says where in it the mixer is.
    std::shared_ptr<PcmClip> rising = std::make_shared<PcmClip>();
    for (std::uint64_t frame = 0; frame < kClipFrames; ++frame)
    {
        const float level = 0.5f + 0.5f * static_cast<float>(frame) / static_cast<float>(kClipFrames);
        rising->samples.insert(rising->samples.end(), kChannelCount, level);
    }
    constexpr float kFaded = static_cast<float>(kSoundFadeFrames * 2) / static_cast<float>(kClipFrames);
    for (const double seconds : {0.25, 1.25, -1.0, 0.0})
    {
        CAPTURE(seconds);
        std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
        const std::expected<SoundHandle, AudioError> sound = mixer->Claim(rising, ToBusId(DefaultBus::Master));
        REQUIRE(sound.has_value());
        mixer->SetStart(*sound, seconds);
        mixer->Play(*sound);
        const std::vector<float> start = Render(*mixer, kSoundFadeFrames * 2);
        const float into = seconds > 0.0 ? 0.25f : 0.0f;
        CHECK(start.back() == doctest::Approx(0.5f + 0.5f * (into + kFaded)).epsilon(0.001));
        CHECK((start.front() < 0.1f) == (seconds > 0.0));
    }
}

TEST_CASE("A sound claimed part way into its clip and paused stays silent until it is resumed")
{
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> sound =
        mixer->Claim(ConstantClip(1.0f, kLongClipFrames), ToBusId(DefaultBus::Master));
    REQUIRE(sound.has_value());
    mixer->Pause(*sound);
    mixer->SetStart(*sound, 0.5);
    mixer->Play(*sound);
    for (const float sample : Render(*mixer, kSoundFadeFrames * 2))
    {
        CHECK(sample == 0.0f);
    }
}

TEST_CASE("A sound nobody holds between two updates fades out, and a held one plays on")
{
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> held =
        mixer->Attach(ConstantClip(0.5f, kLongClipFrames), ToBusId(DefaultBus::Master));
    const std::expected<SoundHandle, AudioError> dropped =
        mixer->Attach(ConstantClip(0.5f, kLongClipFrames), ToBusId(DefaultBus::Master));
    REQUIRE(held.has_value());
    REQUIRE(dropped.has_value());

    // Starting a sound holds it until the next update; after that it must be held again.
    mixer->Update();
    mixer->Hold(*held);
    mixer->Update();
    mixer->Hold(*held);
    const std::vector<float> fade = Render(*mixer, kSoundFadeFrames * 2);
    CHECK(std::fabs(fade.back() - 0.5f) <= kLevelTolerance);

    mixer->Update();
    CHECK_FALSE(mixer->IsFinished(*held));
    CHECK(mixer->IsFinished(*dropped));
}

TEST_CASE("A claimed sound that is never played or held gives its slot back")
{
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> sound =
        mixer->Claim(ConstantClip(0.5f, kLongClipFrames), ToBusId(DefaultBus::Master));
    REQUIRE(sound.has_value());

    mixer->Update();
    CHECK_FALSE(mixer->IsFinished(*sound));
    mixer->Update();
    CHECK(mixer->IsFinished(*sound));
}

TEST_CASE("A paused sound falls silent where it is and resumes from there")
{
    constexpr std::uint64_t kClipFrames = kSoundFadeFrames * 8;
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> sound =
        mixer->Attach(ConstantClip(1.0f, kClipFrames), ToBusId(DefaultBus::Master));
    REQUIRE(sound.has_value());
    (void)Render(*mixer, kSoundFadeFrames);

    mixer->Pause(*sound);
    const std::vector<float> fade = Render(*mixer, kSoundFadeFrames * 2);
    CHECK(fade.front() > 0.5f);
    CHECK(std::fabs(fade.back()) <= kLevelTolerance);

    // Far longer than what is left of the clip: a sound that kept going while paused would be over.
    for (const float sample : Render(*mixer, kClipFrames * 2))
    {
        CHECK(sample == 0.0f);
    }
    mixer->Hold(*sound);
    mixer->Update();
    CHECK_FALSE(mixer->IsFinished(*sound));

    mixer->Resume(*sound);
    const std::vector<float> resumed = Render(*mixer, kSoundFadeFrames * 2);
    CHECK(std::fabs(resumed.back() - 1.0f) <= kLevelTolerance);
}

TEST_CASE("A sound paused before it is played starts silent")
{
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> sound =
        mixer->Claim(ConstantClip(1.0f, kLongClipFrames), ToBusId(DefaultBus::Master));
    REQUIRE(sound.has_value());
    mixer->Pause(*sound);
    mixer->Play(*sound);

    for (const float sample : Render(*mixer, kVolumeRampFrames))
    {
        CHECK(sample == 0.0f);
    }
    mixer->Resume(*sound);
    const std::vector<float> resumed = Render(*mixer, kSoundFadeFrames * 2);
    CHECK(std::fabs(resumed.back() - 1.0f) <= kLevelTolerance);
}

TEST_CASE("A mixer with nothing attached renders silence")
{
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    for (const float sample : Render(*mixer, kVolumeRampFrames))
    {
        CHECK(sample == 0.0f);
    }
}

TEST_CASE("A placed sound is louder in the ear it is nearer, and as loud in all whichever way it lies")
{
    constexpr float kLevel = 0.5f;
    const std::shared_ptr<const PcmClip> clip = ConstantClip(kLevel, kLongClipFrames);

    const std::vector<float> left = FirstFrameFrom({-5.0f, 0.0f, 0.0f}, clip);
    CHECK(left[0] == doctest::Approx(kLevel));
    CHECK(std::fabs(left[1]) <= kLevelTolerance);

    const std::vector<float> right = FirstFrameFrom({5.0f, 0.0f, 0.0f}, clip);
    CHECK(std::fabs(right[0]) <= kLevelTolerance);
    CHECK(right[1] == doctest::Approx(kLevel));

    for (const glm::vec3 &centred : {glm::vec3{0.0f, 0.0f, -5.0f}, glm::vec3{0.0f, 0.0f, 5.0f}, glm::vec3{0.0f}})
    {
        const std::vector<float> ears = FirstFrameFrom(centred, clip);
        CHECK(ears[0] == doctest::Approx(ears[1]));
        CHECK(ears[0] * ears[0] + ears[1] * ears[1] == doctest::Approx(kLevel * kLevel));
    }

    const std::vector<float> between = FirstFrameFrom({3.0f, 0.0f, -4.0f}, clip);
    CHECK(between[1] > between[0]);
    CHECK(between[0] > kLevelTolerance);
    CHECK(between[0] * between[0] + between[1] * between[1] == doctest::Approx(kLevel * kLevel));
}

TEST_CASE("A sound passing close to the listener crosses between the ears without jumping")
{
    constexpr float kStep = 0.01f;
    const std::shared_ptr<const PcmClip> clip = ConstantClip(1.0f, kLongClipFrames);
    const std::vector<float> justLeft = FirstFrameFrom({-kStep, 0.0f, 0.0f}, clip);
    const std::vector<float> justRight = FirstFrameFrom({kStep, 0.0f, 0.0f}, clip);
    CHECK(justRight[1] > justLeft[1]);
    CHECK(justRight[1] - justLeft[1] < 2.0f * kStep);
}

TEST_CASE("A placed clip's two channels are heard as one, and an unplaced clip's exactly as written")
{
    constexpr float kLeft = 0.3f;
    constexpr float kRight = 0.7f;
    const std::shared_ptr<const PcmClip> clip = StereoClip(kLeft, kRight, kLongClipFrames);
    const std::vector<float> placed = FirstFrameFrom({5.0f, 0.0f, 0.0f}, clip);
    CHECK(placed[1] == doctest::Approx(0.5f * (kLeft + kRight)));

    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> sound = mixer->Attach(clip, ToBusId(DefaultBus::Sfx));
    REQUIRE(sound.has_value());
    const std::vector<float> asWritten = Render(*mixer, 1);
    CHECK(asWritten[0] == kLeft);
    CHECK(asWritten[1] == kRight);

    // Placed and taken back out of the world while it plays.
    mixer->SetPlacement(*sound, SoundPlacement{.position = {5.0f, 0.0f, 0.0f}});
    Settle(*mixer);
    CHECK(std::fabs(Render(*mixer, 1)[0]) <= kLevelTolerance);
    mixer->SetPlacement(*sound, std::nullopt);
    Settle(*mixer);
    const std::vector<float> again = Render(*mixer, 1);
    CHECK(again[0] == kLeft);
    CHECK(again[1] == kRight);
}

TEST_CASE("A playing sound that moves ramps between the ears instead of jumping")
{
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> sound =
        mixer->Claim(ConstantClip(1.0f, kLongClipFrames), ToBusId(DefaultBus::Sfx));
    REQUIRE(sound.has_value());
    mixer->SetPlacement(*sound, SoundPlacement{.position = {-5.0f, 0.0f, 0.0f}});
    mixer->Play(*sound);
    Settle(*mixer);

    mixer->SetPlacement(*sound, SoundPlacement{.position = {5.0f, 0.0f, 0.0f}});
    const std::vector<float> ramp = Render(*mixer, kVolumeRampFrames * 2);
    const float largestStep = 1.0f / static_cast<float>(kVolumeRampFrames) + kLevelTolerance;
    CHECK(ramp[0] >= 1.0f - largestStep);
    for (std::size_t i = kChannelCount; i < ramp.size(); ++i)
    {
        CHECK(std::fabs(ramp[i] - ramp[i - kChannelCount]) <= largestStep);
    }
    CHECK(std::fabs(ramp[ramp.size() - 2]) <= kLevelTolerance);
    CHECK(ramp.back() == doctest::Approx(1.0f));
}

TEST_CASE("In surround a sound in a speaker's direction is heard from that speaker alone")
{
    struct Standing
    {
        float degrees;
        Speaker speaker;
    };
    const std::vector<Standing> five{{0.0f, Speaker::Centre},
                                     {30.0f, Speaker::FrontRight},
                                     {110.0f, Speaker::BackRight},
                                     {-110.0f, Speaker::BackLeft},
                                     {-30.0f, Speaker::FrontLeft}};
    const std::vector<Standing> seven{
        {0.0f, Speaker::Centre},     {30.0f, Speaker::FrontRight},  {90.0f, Speaker::SideRight},
        {150.0f, Speaker::BackRight}, {-150.0f, Speaker::BackLeft}, {-90.0f, Speaker::SideLeft},
        {-30.0f, Speaker::FrontLeft}};
    const std::shared_ptr<const PcmClip> clip = ConstantClip(1.0f, kLongClipFrames);

    for (const SpeakerLayout layout : {SpeakerLayout::Surround51, SpeakerLayout::Surround71})
    {
        for (const Standing &standing : layout == SpeakerLayout::Surround51 ? five : seven)
        {
            INFO(ToString(layout) << " at " << standing.degrees);
            const std::vector<float> frame = FirstFrameFrom(Around(standing.degrees), clip, layout);
            // Power, since a trace of it is a far larger level.
            CHECK(At(frame, standing.speaker) == doctest::Approx(1.0f));
            CHECK(PowerOf(frame) == doctest::Approx(1.0f));
        }
    }
}

TEST_CASE("In surround a sound circling the listener keeps its loudness and never jumps between speakers")
{
    const std::shared_ptr<const PcmClip> clip = ConstantClip(1.0f, kLongClipFrames);
    for (const SpeakerLayout layout : {SpeakerLayout::Surround51, SpeakerLayout::Surround71})
    {
        std::vector<float> last = FirstFrameFrom(Around(-1.0f), clip, layout);
        for (std::int32_t degrees = 0; degrees <= 360; ++degrees)
        {
            INFO(ToString(layout) << " at " << degrees);
            const std::vector<float> frame = FirstFrameFrom(Around(static_cast<float>(degrees)), clip, layout);
            CHECK(PowerOf(frame) == doctest::Approx(1.0f));
            CHECK(At(frame, Speaker::Subwoofer) == 0.0f);
            for (std::size_t speaker = 0; speaker < frame.size(); ++speaker)
            {
                // A quarter turn of the cosine over the closest pair, 30 degrees apart.
                constexpr float kLargestStep = 0.5f * std::numbers::pi_v<float> / 30.0f;
                CHECK(std::fabs(frame[speaker] - last[speaker]) <= kLargestStep + kLevelTolerance);
            }
            last = frame;
        }
    }
}

TEST_CASE("In surround a sound overhead or at the listener comes from every speaker but the subwoofer")
{
    const std::shared_ptr<const PcmClip> clip = ConstantClip(1.0f, kLongClipFrames);
    for (const glm::vec3 &position : {glm::vec3{0.0f, 5.0f, 0.0f}, glm::vec3{0.0f}})
    {
        const std::vector<float> frame = FirstFrameFrom(position, clip, SpeakerLayout::Surround51);
        for (const Speaker speaker : {Speaker::FrontLeft, Speaker::FrontRight, Speaker::Centre, Speaker::BackLeft,
                                      Speaker::BackRight})
        {
            CHECK(At(frame, speaker) == doctest::Approx(std::sqrt(1.0f / 5.0f)));
        }
        CHECK(At(frame, Speaker::Subwoofer) == 0.0f);
    }
}

TEST_CASE("In surround a sound that is not placed plays as written from the front pair")
{
    constexpr float kLeft = 0.3f;
    constexpr float kRight = 0.7f;
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    REQUIRE(mixer->Attach(StereoClip(kLeft, kRight, kLongClipFrames), ToBusId(DefaultBus::Music)).has_value());
    std::vector<float> frame(ChannelsOf(SpeakerLayout::Surround71));
    mixer->Render(frame, SpeakerLayout::Surround71);
    CHECK(frame == std::vector<float>{kLeft, kRight, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f});
}

TEST_CASE("In mono both ears hear the same, and a sound is as loud whichever way it lies")
{
    constexpr float kLeft = 0.2f;
    constexpr float kRight = 0.6f;
    const std::shared_ptr<const PcmClip> clip = StereoClip(kLeft, kRight, kLongClipFrames);

    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    REQUIRE(mixer->Attach(clip, ToBusId(DefaultBus::Music)).has_value());
    std::vector<float> music(ChannelsOf(SpeakerLayout::Mono));
    mixer->Render(music, SpeakerLayout::Mono);
    CHECK(music[0] == doctest::Approx(0.5f * (kLeft + kRight)));
    CHECK(music[1] == music[0]);

    const std::vector<float> ahead = FirstFrameFrom(Around(0.0f), clip, SpeakerLayout::Mono);
    CHECK(ahead[0] > 0.0f);
    for (const float degrees : {90.0f, 180.0f, 270.0f})
    {
        const std::vector<float> turned = FirstFrameFrom(Around(degrees), clip, SpeakerLayout::Mono);
        CHECK(turned[0] == doctest::Approx(ahead[0]));
        CHECK(turned[1] == turned[0]);
    }
}

TEST_CASE("A sound still playing when the speakers change is placed on the new ones")
{
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    std::vector<float> surround(static_cast<std::size_t>(kVolumeRampFrames) * 2 * ChannelsOf(SpeakerLayout::Surround51));
    mixer->Render(surround, SpeakerLayout::Surround51);
    const std::expected<SoundHandle, AudioError> sound =
        mixer->Claim(ConstantClip(1.0f, kLongClipFrames), ToBusId(DefaultBus::Sfx));
    REQUIRE(sound.has_value());
    const SoundPlacement behindRight{.position = Around(110.0f)};
    mixer->SetPlacement(*sound, behindRight);
    mixer->Play(*sound);

    // To headphones, where nothing plays the surrounds any more, and back.
    (void)Render(*mixer, 1);
    mixer->SetPlacement(*sound, behindRight);
    Settle(*mixer);
    const std::vector<float> ears = Render(*mixer, 1);
    CHECK(ears[1] > 0.9f);
    CHECK(PowerOf(ears) == doctest::Approx(1.0f));

    mixer->Render(surround, SpeakerLayout::Surround51);
    mixer->SetPlacement(*sound, behindRight);
    mixer->Render(surround, SpeakerLayout::Surround51);
    const std::vector<float> last(surround.end() - ChannelsOf(SpeakerLayout::Surround51), surround.end());
    CHECK(At(last, Speaker::BackRight) == doctest::Approx(1.0f));
    CHECK(PowerOf(last) == doctest::Approx(1.0f));
}

TEST_CASE("A long buffer plays a clip straight through, in every layout")
{
    // Longer than any piece the mixer works in, and no multiple of one.
    constexpr std::uint64_t kFrames = 3001;
    std::shared_ptr<PcmClip> clip = std::make_shared<PcmClip>();
    for (std::uint64_t frame = 0; frame < kFrames; ++frame)
    {
        const float level = static_cast<float>(frame + 1) / static_cast<float>(kFrames);
        clip->samples.insert(clip->samples.end(), {level, level});
    }
    for (const SpeakerLayout layout : {SpeakerLayout::Mono, SpeakerLayout::Stereo, SpeakerLayout::Surround51,
                                       SpeakerLayout::Surround71})
    {
        std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
        REQUIRE(mixer->Attach(clip, ToBusId(DefaultBus::Sfx)).has_value());
        const std::size_t channels = ChannelsOf(layout);
        std::vector<float> out(static_cast<std::size_t>(kFrames) * channels, -1.0f);
        mixer->Render(out, layout);
        std::size_t wrong = 0;
        for (std::size_t frame = 0; frame < kFrames; ++frame)
        {
            wrong += out[frame * channels] == clip->samples[frame * kChannelCount] ? 0u : 1u;
            wrong += out[frame * channels + 1] == clip->samples[frame * kChannelCount + 1] ? 0u : 1u;
        }
        CHECK(wrong == 0);
    }
}

TEST_CASE("A placed sound's gain scales it in every layout, and ramps while it plays")
{
    constexpr float kGain = 0.25f;
    const std::shared_ptr<const PcmClip> clip = ConstantClip(1.0f, kLongClipFrames);
    for (const SpeakerLayout layout : {SpeakerLayout::Mono, SpeakerLayout::Stereo, SpeakerLayout::Surround51,
                                       SpeakerLayout::Surround71})
    {
        INFO(ToString(layout));
        std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
        std::vector<float> frame(ChannelsOf(layout));
        mixer->Render(frame, layout);
        const std::expected<SoundHandle, AudioError> sound = mixer->Claim(clip, ToBusId(DefaultBus::Sfx));
        REQUIRE(sound.has_value());
        mixer->SetPlacement(*sound, SoundPlacement{.position = Around(40.0f), .gain = kGain});
        mixer->Play(*sound);
        mixer->Render(frame, layout);

        const float full = PowerOf(FirstFrameFrom(Around(40.0f), clip, layout));
        CHECK(PowerOf(frame) == doctest::Approx(full * kGain * kGain));
    }

    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> sound = mixer->Claim(clip, ToBusId(DefaultBus::Sfx));
    REQUIRE(sound.has_value());
    mixer->SetPlacement(*sound, SoundPlacement{.position = {5.0f, 0.0f, 0.0f}});
    mixer->Play(*sound);
    Settle(*mixer);
    mixer->SetPlacement(*sound, SoundPlacement{.position = {5.0f, 0.0f, 0.0f}, .gain = 0.0f});
    const std::vector<float> fade = Render(*mixer, kVolumeRampFrames * 2);
    CHECK(fade[1] >= 1.0f - 1.0f / static_cast<float>(kVolumeRampFrames) - kLevelTolerance);
    CHECK(std::fabs(fade.back()) <= kLevelTolerance);
}

TEST_CASE("Doppler raises a sound that nears the listener, lowers one that leaves, and is held to an octave")
{
    constexpr float kTenth = kSpeedOfSound / 10.0f;
    CHECK(DopplerPitch(LeavingAt(0.0f)) == doctest::Approx(1.0f));
    CHECK(DopplerPitch(LeavingAt(kTenth)) == doctest::Approx(1.0f / 1.1f));
    CHECK(DopplerPitch(LeavingAt(-kTenth)) == doctest::Approx(1.0f / 0.9f));

    // Moving across it brings it no nearer.
    CHECK(DopplerPitch({.position = {0.0f, 0.0f, -10.0f}, .velocity = {kTenth, 0.0f, 0.0f}}) == doctest::Approx(1.0f));

    // At the speed of sound, where the true pitch has no limit, and past it.
    for (const float speed : {kSpeedOfSound, 3.0f * kSpeedOfSound})
    {
        CHECK(DopplerPitch(LeavingAt(-speed)) == doctest::Approx(kMaxDopplerPitch));
        CHECK(DopplerPitch(LeavingAt(speed)) == doctest::Approx(kMinDopplerPitch));
    }
}

TEST_CASE("A sound passing through the listener changes pitch without jumping")
{
    constexpr float kStep = 0.01f;
    const glm::vec3 velocity{kSpeedOfSound / 10.0f, 0.0f, 0.0f};
    const float nearing = DopplerPitch({.position = {-kStep, 0.0f, 0.0f}, .velocity = velocity});
    const float leaving = DopplerPitch({.position = {kStep, 0.0f, 0.0f}, .velocity = velocity});
    CHECK(nearing > leaving);
    CHECK(nearing - leaving < kStep);
}

TEST_CASE("A moving sound is heard at its doppler pitch, smoothly, and at its own once it stops")
{
    constexpr std::uint32_t kTone = 440;
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> sound = mixer->Claim(ToneClip(kTone), ToBusId(DefaultBus::Sfx));
    REQUIRE(sound.has_value());
    mixer->SetLooping(*sound, true);
    mixer->SetPlacement(*sound, LeavingAt(0.0f));
    mixer->Play(*sound);

    // The steepest a sine at the highest pitch gets, in the ear's share of it.
    const float steepest = 2.0f * std::numbers::pi_v<float> * static_cast<float>(kTone) * kMaxDopplerPitch /
                           static_cast<float>(kSampleRate);
    float last = Render(*mixer, 1).front();
    for (const float speed : {0.0f, -kSpeedOfSound / 10.0f, kSpeedOfSound / 10.0f, -kSpeedOfSound, 0.0f})
    {
        INFO("leaving at " << speed);
        const SoundPlacement placement = LeavingAt(speed);
        mixer->SetPlacement(*sound, placement);
        // A second and a bit of each, so every one goes round the loop.
        const std::vector<float> change = Render(*mixer, kVolumeRampFrames * 2);
        const std::vector<float> settled = Render(*mixer, kSampleRate);

        const float expected = static_cast<float>(kTone) * DopplerPitch(placement);
        CHECK(std::fabs(static_cast<float>(CyclesIn(settled, 0)) - expected) <= 1.0f);

        float largestStep = 0.0f;
        for (const std::vector<float> *heard : {&change, &settled})
        {
            for (std::size_t i = 0; i < heard->size(); i += kChannelCount)
            {
                largestStep = std::max(largestStep, std::fabs((*heard)[i] - last));
                last = (*heard)[i];
            }
        }
        CHECK(largestStep <= steepest);
    }
}

TEST_CASE("At half its pitch a clip is heard halfway between its frames too, and round the seam of a loop")
{
    const std::vector<float> levels{0.0f, 0.4f, 0.8f, 0.2f};
    std::shared_ptr<PcmClip> clip = std::make_shared<PcmClip>();
    for (const float level : levels)
    {
        clip->samples.insert(clip->samples.end(), {level, level});
    }
    for (const bool looping : {false, true})
    {
        INFO("looping " << looping);
        std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
        const std::expected<SoundHandle, AudioError> sound = mixer->Claim(clip, ToBusId(DefaultBus::Sfx));
        REQUIRE(sound.has_value());
        mixer->SetLooping(*sound, looping);
        // Off to the right, so the right ear has all of it.
        mixer->SetPlacement(
            *sound, SoundPlacement{.position = {5.0f, 0.0f, 0.0f}, .velocity = {kSpeedOfSound, 0.0f, 0.0f}});
        mixer->Play(*sound);

        // The first frame follows the last in a loop; played once, the last is held.
        const float seam = looping ? 0.1f : 0.2f;
        const std::vector<float> expected{0.0f, 0.2f, 0.4f, 0.6f, 0.8f, 0.5f, 0.2f, seam, 0.0f, looping ? 0.2f : 0.0f};
        const std::vector<float> out = Render(*mixer, expected.size());
        for (std::size_t frame = 0; frame < expected.size(); ++frame)
        {
            INFO("frame " << frame);
            CHECK(std::fabs(out[frame * kChannelCount + 1] - expected[frame]) <= kLevelTolerance);
        }
    }
}

TEST_CASE("A clip played at twice its pitch once ends in half the time")
{
    constexpr std::uint64_t kClipFrames = 1001;
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> sound =
        mixer->Claim(ConstantClip(1.0f, kClipFrames), ToBusId(DefaultBus::Sfx));
    REQUIRE(sound.has_value());
    mixer->SetPlacement(*sound, LeavingAt(-kSpeedOfSound));
    mixer->Play(*sound);

    const std::vector<float> out = Render(*mixer, kClipFrames);
    // Its last frame is held for the half step past it rather than faded.
    constexpr std::size_t kLastHeard = (kClipFrames / 2) * kChannelCount;
    CHECK(out[kLastHeard] == doctest::Approx(out[0]));
    CHECK(out[0] > 0.5f);
    CHECK(out[kLastHeard + kChannelCount] == 0.0f);
    CHECK(mixer->IsFinished(*sound));
}

namespace
{

/// @brief How much of a tone of @p cyclesPerSecond is left in a sound dulled from @p cutoff.
float LeftOfTone(std::uint32_t cyclesPerSecond, float cutoff)
{
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> sound =
        mixer->Claim(ToneClip(cyclesPerSecond), ToBusId(DefaultBus::Sfx));
    REQUIRE(sound.has_value());
    // Off to the right, so the right ear has all of it.
    mixer->SetPlacement(*sound, SoundPlacement{.position = {5.0f, 0.0f, 0.0f}, .cutoff = cutoff});
    mixer->Play(*sound);
    Settle(*mixer);
    // By its power, since a high tone's frames may all miss its peaks.
    float power = 0.0f;
    constexpr std::size_t kFrames = kSampleRate / 4;
    const std::vector<float> out = Render(*mixer, kFrames);
    for (std::size_t i = 1; i < out.size(); i += kChannelCount)
    {
        power += out[i] * out[i];
    }
    return std::sqrt(2.0f * power / static_cast<float>(kFrames));
}

} // namespace

TEST_CASE("A cutoff halves a sound there, takes more from above it and leaves what is well below")
{
    constexpr float kCutoff = 1000.0f;
    CHECK(LeftOfTone(50, kCutoff) > 0.98f);
    CHECK(std::fabs(LeftOfTone(1000, kCutoff) - 0.5f) <= 0.05f);
    // Two octaves up a single stage would leave a quarter.
    CHECK(LeftOfTone(4000, kCutoff) < 0.1f);
    CHECK(LeftOfTone(8000, kCutoff) < LeftOfTone(4000, kCutoff));

    CHECK(LeftOfTone(8000, kNoCutoff) > 0.98f);
    // Nothing gets past a cutoff of nothing, and one no sound should have is as that.
    CHECK(LeftOfTone(1000, 0.0f) == 0.0f);
    CHECK(LeftOfTone(1000, -5.0f) == 0.0f);
}

TEST_CASE("A sound with no cutoff is heard sample for sample as its clip")
{
    const std::shared_ptr<const PcmClip> tone = ToneClip(3000);
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> sound = mixer->Claim(tone, ToBusId(DefaultBus::Sfx));
    REQUIRE(sound.has_value());
    mixer->SetPlacement(*sound, SoundPlacement{.position = {5.0f, 0.0f, 0.0f}});
    mixer->Play(*sound);
    const std::vector<float> out = Render(*mixer, 1000);
    std::size_t wrong = 0;
    for (std::size_t i = 1; i < out.size(); i += kChannelCount)
    {
        wrong += out[i] == tone->samples[i] ? 0u : 1u;
    }
    CHECK(wrong == 0);
}

TEST_CASE("A sound dulled and cleared while it plays never jumps")
{
    constexpr std::uint32_t kTone = 200;
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> sound = mixer->Claim(ToneClip(kTone), ToBusId(DefaultBus::Sfx));
    REQUIRE(sound.has_value());
    mixer->SetLooping(*sound, true);
    mixer->SetPlacement(*sound, SoundPlacement{.position = {5.0f, 0.0f, 0.0f}});
    mixer->Play(*sound);

    // The steepest the tone gets, and half as much again: a dulled tone lags, and
    // hurries to catch up as it clears.
    const float steepest =
        1.5f * 2.0f * std::numbers::pi_v<float> * static_cast<float>(kTone) / static_cast<float>(kSampleRate);
    // A quarter of a cycle in, where the tone is loudest and a filter starting from nothing would drop out.
    float last = Render(*mixer, kSampleRate / kTone / 4).back();
    REQUIRE(last > 0.9f);
    for (const float cutoff : {300.0f, kNoCutoff, 5000.0f, 300.0f, kNoCutoff})
    {
        INFO("cutoff " << cutoff);
        mixer->SetPlacement(*sound, SoundPlacement{.position = {5.0f, 0.0f, 0.0f}, .cutoff = cutoff});
        const std::vector<float> out = Render(*mixer, kVolumeRampFrames * 2);
        float largestStep = 0.0f;
        for (std::size_t i = 1; i < out.size(); i += kChannelCount)
        {
            largestStep = std::max(largestStep, std::fabs(out[i] - last));
            last = out[i];
        }
        CHECK(largestStep <= steepest);
    }
}

TEST_CASE("A reused slot plays the next sound from its start at its own pitch")
{
    constexpr std::uint64_t kClipFrames = 64;
    std::unique_ptr<Mixer> mixer = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> first =
        mixer->Claim(ConstantClip(1.0f, kClipFrames), ToBusId(DefaultBus::Sfx));
    REQUIRE(first.has_value());
    SoundPlacement dulled = LeavingAt(kSpeedOfSound / 10.0f);
    dulled.cutoff = 500.0f;
    mixer->SetPlacement(*first, dulled);
    mixer->Play(*first);
    (void)Render(*mixer, kClipFrames * 2);
    mixer->Update();

    const std::shared_ptr<const PcmClip> tone = ToneClip(100);
    const std::expected<SoundHandle, AudioError> second = mixer->Attach(tone, ToBusId(DefaultBus::Sfx));
    REQUIRE(second.has_value());
    REQUIRE(second->index == first->index);
    const std::vector<float> out = Render(*mixer, kClipFrames);
    CHECK(std::equal(out.begin(), out.end(), tone->samples.begin()));

    // Placed only once it plays, it is not dulled as the one before it was.
    std::unique_ptr<Mixer> fresh = MakeMixer(BusLayout::Defaults());
    const std::expected<SoundHandle, AudioError> same = fresh->Attach(tone, ToBusId(DefaultBus::Sfx));
    REQUIRE(same.has_value());
    (void)Render(*fresh, kClipFrames);
    const SoundPlacement right{.position = {5.0f, 0.0f, 0.0f}};
    mixer->SetPlacement(*second, right);
    fresh->SetPlacement(*same, right);
    CHECK(Render(*mixer, kVolumeRampFrames) == Render(*fresh, kVolumeRampFrames));
}
