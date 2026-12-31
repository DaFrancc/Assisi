/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/Audio/Mixer.hpp>

#include <Assisi/Math/Float.hpp>

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <numbers>
#include <span>
#include <vector>

namespace Assisi::Audio
{

namespace
{

/// @brief A level the game thread sets and the audio thread moves to in a
///        straight line, so a change never clicks.
///
/// The game thread writes `target`, or calls Reset while nothing renders the
/// node; everything else belongs to the audio thread.
struct Ramp
{
    std::atomic<float> target{1.0f};
    float level = 1.0f;
    float goal = 1.0f;
    float step = 0.0f;
    std::uint32_t framesLeft = 0;

    /// Be at @p value at once. Only while nothing is rendering the node.
    void Reset(float value)
    {
        target.store(value, std::memory_order_relaxed);
        level = value;
        goal = value;
        step = 0.0f;
        framesLeft = 0;
    }

    /// Once per buffer: start a ramp over @p length frames if the target moved.
    void Begin(std::uint32_t length)
    {
        const float wanted = target.load(std::memory_order_relaxed);
        if (wanted != goal)
        {
            goal = wanted;
            framesLeft = length;
            step = (wanted - level) / static_cast<float>(length);
        }
    }

    /// Once per frame: the level for this frame.
    float Next()
    {
        if (framesLeft > 0)
        {
            --framesLeft;
            // The last step lands exactly on the goal, whatever rounding the steps gathered.
            level = framesLeft == 0 ? goal : level + step;
        }
        return level;
    }

    /// After Begin: whether every frame of this buffer is at @p value.
    [[nodiscard]] bool StaysAt(float value) const { return framesLeft == 0 && Math::Identical(level, value); }
};

/// @brief How a sound's clip reaches the speakers.
struct SpeakerMix
{
    /// How much of the clip's two channels, averaged, each speaker plays.
    std::array<float, kMaxSpeakers> placed{};
    /// How much of the clip's own left and right the front pair plays.
    float asWritten = 0.0f;
};

constexpr SpeakerMix kAsWritten{.asWritten = 1.0f};

/// @brief A speaker and the direction it stands in, clockwise from straight ahead.
struct RingSpeaker
{
    float degrees = 0.0f;
    Speaker speaker = Speaker::Centre;
};

/// The speakers that stand round the listener, in order, from the one straight
/// ahead, at the angles a player is told to set each layout up with. The
/// subwoofer has no direction, so no placed sound plays from it.
constexpr std::array<RingSpeaker, 5> kRing51{{{0.0f, Speaker::Centre},
                                              {30.0f, Speaker::FrontRight},
                                              {110.0f, Speaker::BackRight},
                                              {250.0f, Speaker::BackLeft},
                                              {330.0f, Speaker::FrontLeft}}};
constexpr std::array<RingSpeaker, 7> kRing71{{{0.0f, Speaker::Centre},
                                              {30.0f, Speaker::FrontRight},
                                              {90.0f, Speaker::SideRight},
                                              {150.0f, Speaker::BackRight},
                                              {210.0f, Speaker::BackLeft},
                                              {270.0f, Speaker::SideLeft},
                                              {330.0f, Speaker::FrontLeft}}};
constexpr float kFullTurnDegrees = 360.0f;

/// The angle that shares a sound equally between two speakers; at twice it the
/// second has it all.
constexpr float kCentreAngle = 0.25f * std::numbers::pi_v<float>;

std::size_t ChannelOf(Speaker speaker)
{
    return static_cast<std::size_t>(speaker);
}

/// @p side is from -1, fully left, to 1, fully right. The two levels are the
/// cosine and sine of one angle, so their power sums to the same at any side.
SpeakerMix FrontPairMix(float side)
{
    const float angle = (side + 1.0f) * kCentreAngle;
    SpeakerMix mix;
    mix.placed[ChannelOf(Speaker::FrontLeft)] = std::cos(angle);
    mix.placed[ChannelOf(Speaker::FrontRight)] = std::sin(angle);
    return mix;
}

/// Shares a sound between the two speakers of @p ring either side of it, and,
/// as far as it is above, below or at the listener rather than around them,
/// between all of them. The power sums to the same everywhere.
SpeakerMix RingMix(const glm::vec3 &position, std::span<const RingSpeaker> ring)
{
    const float distance = std::max(glm::length(position), kCentringDistance);
    // 1 for a sound level with the listener, 0 for one overhead.
    const float around = std::hypot(position.x, position.z) / distance;
    float degrees = glm::degrees(std::atan2(position.x, -position.z));
    if (degrees < 0.0f)
    {
        degrees += kFullTurnDegrees;
    }

    // The ring starts at 0, so there is always one at or before the sound.
    std::size_t before = ring.size() - 1;
    while (ring[before].degrees > degrees)
    {
        --before;
    }
    const std::size_t after = (before + 1) % ring.size();
    const float end = after == 0 ? kFullTurnDegrees : ring[after].degrees;
    const float share = (degrees - ring[before].degrees) / (end - ring[before].degrees);
    const float angle = share * 2.0f * kCentreAngle;

    std::array<float, kMaxSpeakers> power{};
    power[ChannelOf(ring[before].speaker)] = std::cos(angle) * std::cos(angle);
    power[ChannelOf(ring[after].speaker)] = std::sin(angle) * std::sin(angle);

    SpeakerMix mix;
    const float everywhere = (1.0f - around) / static_cast<float>(ring.size());
    for (const RingSpeaker &standing : ring)
    {
        const std::size_t channel = ChannelOf(standing.speaker);
        mix.placed[channel] = std::sqrt(std::max(0.0f, power[channel] * around + everywhere));
    }
    return mix;
}

/// How each speaker of @p layout shares a sound at @p placement, before its gain.
SpeakerMix ShareFor(const SoundPlacement &placement, SpeakerLayout layout)
{
    switch (layout)
    {
    case SpeakerLayout::Surround51:
        return RingMix(placement.position, kRing51);
    case SpeakerLayout::Surround71:
        return RingMix(placement.position, kRing71);
    case SpeakerLayout::Mono:
        // Straight ahead, or a sound would change loudness as it moved to a side
        // once the two are averaged.
        return FrontPairMix(0.0f);
    case SpeakerLayout::Stereo:
    case SpeakerLayout::Count_:
        break;
    }
    return FrontPairMix(placement.position.x / std::max(glm::length(placement.position), kCentringDistance));
}

SpeakerMix MixFor(const SoundPlacement &placement, SpeakerLayout layout)
{
    SpeakerMix mix = ShareFor(placement, layout);
    const float gain = std::clamp(placement.gain, kMinVolume, kMaxVolume);
    for (float &level : mix.placed)
    {
        level *= gain;
    }
    return mix;
}

/// @brief A bus: sums everything attached to its input and scales it by its volume.
///
/// miniaudio's own gainer is not used: its vectorised path advances the gain
/// half as fast as it should and then jumps to catch up, which clicks.
struct BusNode
{
    /// First, so a pointer to this is a pointer to the backend's node.
    ma_node_base base{};
    Ramp gain;
    bool initialised = false;
};

/// @brief How many times over a dulled sound is filtered. Two follow what air
/// takes from a sound's highs; one leaves far more of them.
constexpr std::size_t kLowPassStages = 2;

/// @brief One claimed clip: copies its samples out at its own volume and
///        placement, loops, pauses and fades out when stopped.
///
/// `clip`, `samples`, `frames` and `bus` are written by the game thread only
/// while the node is detached; attaching it publishes them to the audio thread,
/// and detaching waits until the audio thread has let go. The audio thread owns
/// `cursor`, `between`, `fadeLevel`, `dulled` and the ramps' levels while attached. `claimed`,
/// `attached` and `held` are the game thread's alone.
struct SoundNode
{
    /// First, so a pointer to this is a pointer to the backend's node.
    ma_node_base base{};
    std::shared_ptr<const PcmClip> clip;
    const float *samples = nullptr;
    std::uint64_t frames = 0;
    std::uint64_t cursor = 0;
    Ramp volume;
    /// 1 while playing, 0 while paused.
    Ramp presence;
    /// A SpeakerMix, ramped.
    std::array<Ramp, kMaxSpeakers> placed;
    Ramp asWritten;
    /// How many of the clip's frames go by in each frame played.
    Ramp pitch;
    /// How far each low-pass stage moves towards what it is given every frame:
    /// all the way when the sound keeps its highs.
    Ramp openness;
    /// The mixer's, read by the audio thread for which speakers there are.
    const std::atomic<SpeakerLayout> *layout = nullptr;
    /// How far past `cursor` it plays, towards the next frame: 0 to 1.
    float between = 0.0f;
    float fadeLevel = 1.0f;
    /// What each low-pass stage last put out.
    std::array<float, kLowPassStages> dulled{};
    std::uint32_t generation = 0;
    std::uint16_t bus = 0;
    std::atomic<bool> looping{false};
    std::atomic<bool> stopping{false};
    std::atomic<bool> finished{false};
    bool claimed = false;
    bool attached = false;
    bool held = false;
    bool initialised = false;

    /// Play from @p mix at once. Only while nothing is rendering the node.
    void Place(const SpeakerMix &mix)
    {
        asWritten.Reset(mix.asWritten);
        for (std::size_t speaker = 0; speaker < placed.size(); ++speaker)
        {
            placed[speaker].Reset(mix.placed[speaker]);
        }
    }
};

/// @brief How far a stopped sound's level falls each frame.
constexpr float kFadeStep = 1.0f / static_cast<float>(kSoundFadeFrames);

/// @brief A sound's presence while it plays and while it is paused.
constexpr float kPresent = 1.0f;
constexpr float kAbsent = 0.0f;

/// @brief The pitch of a clip played as it was made.
constexpr float kOwnPitch = 1.0f;

/// @brief The openness of a sound that keeps its highs.
constexpr float kOpen = 1.0f;

/// The openness that halves a sound at @p cutoff Hz, over every stage.
float OpennessFor(float cutoff)
{
    const float turns = std::max(cutoff, 0.0f) / static_cast<float>(kSampleRate);
    return kOpen - std::exp(-2.0f * std::numbers::pi_v<float> * turns);
}

/// @p sample with its highs taken off, by as much as @p openness is short of kOpen.
/// Openness ramps down from kOpen, so what the stages held before then is gone at once.
float LowPass(SoundNode &sound, float sample, float openness)
{
    for (float &stage : sound.dulled)
    {
        stage += (sample - stage) * openness;
        sample = stage;
    }
    return sample;
}

/// @brief What a sound that is not advancing plays.
constexpr std::array<float, kChannelCount> kSilentFrame{};

// A clip's channels are the front pair's, which ProcessSound relies on.
static_assert(kChannelCount == 2 && static_cast<std::uint32_t>(Speaker::FrontRight) == 1);

/// @brief Frames mixed at once on their way to the device's own layout.
constexpr std::uint32_t kRenderChunkFrames = 256;

void ProcessBus(ma_node *node, const float **framesIn, ma_uint32 * /*frameCountIn*/, float **framesOut,
                ma_uint32 *frameCountOut)
{
    BusNode *bus = static_cast<BusNode *>(node);
    bus->gain.Begin(kVolumeRampFrames);

    const float *in = framesIn[0];
    float *out = framesOut[0];
    const ma_uint32 frames = *frameCountOut;
    for (ma_uint32 frame = 0; frame < frames; ++frame)
    {
        const float gain = bus->gain.Next();
        for (std::uint32_t channel = 0; channel < kMaxSpeakers; ++channel)
        {
            out[frame * kMaxSpeakers + channel] = in[frame * kMaxSpeakers + channel] * gain;
        }
    }
}

/// The frame after the one @p sound is at: the first again at the end of a loop,
/// and the last held at the end of a clip played once.
const float *FrameAfter(const SoundNode &sound, bool looping)
{
    std::uint64_t next = sound.cursor + 1;
    if (next >= sound.frames)
    {
        next = looping ? 0 : sound.cursor;
    }
    return &sound.samples[next * kChannelCount];
}

void ProcessSound(ma_node *node, const float ** /*framesIn*/, ma_uint32 * /*frameCountIn*/, float **framesOut,
                  ma_uint32 *frameCountOut)
{
    SoundNode *sound = static_cast<SoundNode *>(node);
    float *out = framesOut[0];
    const ma_uint32 frames = *frameCountOut;
    const bool looping = sound->looping.load(std::memory_order_relaxed);
    const bool stopping = sound->stopping.load(std::memory_order_relaxed);
    sound->volume.Begin(kVolumeRampFrames);
    sound->presence.Begin(kSoundFadeFrames);
    sound->asWritten.Begin(kVolumeRampFrames);
    sound->pitch.Begin(kVolumeRampFrames);
    sound->openness.Begin(kVolumeRampFrames);
    const bool dulls = !sound->openness.StaysAt(kOpen);
    // What nearly every sound does, so it does not pay for what doppler needs.
    const bool frameByFrame = sound->between <= 0.0f && sound->pitch.StaysAt(kOwnPitch);
    // The rest are left alone: a stereo player does not pay for eight speakers.
    const std::uint32_t speakers = ChannelsOf(sound->layout->load(std::memory_order_relaxed));
    for (std::uint32_t speaker = 0; speaker < speakers; ++speaker)
    {
        sound->placed[speaker].Begin(kVolumeRampFrames);
    }
    std::fill_n(out, static_cast<std::size_t>(frames) * kMaxSpeakers, 0.0f);
    for (ma_uint32 frame = 0; frame < frames; ++frame)
    {
        const float volume = sound->volume.Next();
        const float presence = sound->presence.Next();
        const float asWritten = sound->asWritten.Next();
        if (stopping)
        {
            sound->fadeLevel = std::max(0.0f, sound->fadeLevel - kFadeStep);
        }
        const float gain = volume * presence * sound->fadeLevel;

        // A paused sound that has faded all the way out holds its place.
        const bool advancing = presence > kAbsent && sound->cursor < sound->frames;
        const float *in = advancing ? &sound->samples[sound->cursor * kChannelCount] : kSilentFrame.data();
        float left = in[0];
        float right = in[1];
        if (advancing && !frameByFrame)
        {
            const float *next = FrameAfter(*sound, looping);
            left += (next[0] - in[0]) * sound->between;
            right += (next[1] - in[1]) * sound->between;
        }
        float middle = 0.5f * (left + right);
        if (dulls)
        {
            middle = LowPass(*sound, middle, sound->openness.Next());
        }
        float *const speaking = &out[frame * kMaxSpeakers];
        for (std::uint32_t speaker = 0; speaker < speakers; ++speaker)
        {
            speaking[speaker] = middle * sound->placed[speaker].Next() * gain;
        }
        speaking[0] += left * asWritten * gain;
        speaking[1] += right * asWritten * gain;
        const float pitch = frameByFrame ? kOwnPitch : sound->pitch.Next();
        if (advancing)
        {
            if (frameByFrame)
            {
                ++sound->cursor;
            }
            else
            {
                sound->between += pitch;
                const std::uint32_t passed = static_cast<std::uint32_t>(sound->between);
                sound->between -= static_cast<float>(passed);
                sound->cursor += passed;
            }
            if (looping && sound->cursor >= sound->frames)
            {
                sound->cursor %= sound->frames;
            }
        }
    }

    const bool ranOut = sound->cursor >= sound->frames && (!looping || sound->frames == 0);
    if (ranOut || sound->fadeLevel <= 0.0f)
    {
        sound->finished.store(true, std::memory_order_release);
    }
}

const ma_node_vtable kBusVtable{
    .onProcess = ProcessBus,
    .onGetRequiredInputFrameCount = nullptr,
    .inputBusCount = 1,
    .outputBusCount = 1,
    // Processed with nothing attached too, so a quiet bus's ramp still advances.
    .flags = MA_NODE_FLAG_CONTINUOUS_PROCESSING,
};

const ma_node_vtable kSoundVtable{
    .onProcess = ProcessSound,
    .onGetRequiredInputFrameCount = nullptr,
    .inputBusCount = 0,
    .outputBusCount = 1,
    .flags = 0,
};

/// Every node carries all the speakers there can be, so the graph stays as it is
/// when the device changes to one with others.
constexpr std::array<ma_uint32, 1> kEverySpeaker{kMaxSpeakers};

} // namespace

float DopplerPitch(const SoundPlacement &placement)
{
    // Eased near the listener, or a sound passing through it would drop from its
    // highest pitch to its lowest at once.
    const float distance = std::max(glm::length(placement.position), kCentringDistance);
    const float leaving = glm::dot(placement.position, placement.velocity) / distance;
    return kSpeedOfSound /
           std::clamp(kSpeedOfSound + leaving, kSpeedOfSound / kMaxDopplerPitch, kSpeedOfSound / kMinDopplerPitch);
}

struct Mixer::Impl
{
    /// Never moved once initialised: every node holds its address.
    ma_node_graph graph{};
    BusLayout layout;
    /// Sized once, before any node is initialised, and never resized: the
    /// backend holds every node's address.
    std::vector<BusNode> buses;
    std::array<SoundNode, kMaxSounds> sounds{};
    /// The audio thread's: a chunk on its way to the device's own layout.
    std::array<float, kRenderChunkFrames * kMaxSpeakers> mixed{};
    /// What was last rendered for. Written by the audio thread.
    std::atomic<SpeakerLayout> speakers{SpeakerLayout::Stereo};
    bool graphInitialised = false;

    explicit Impl(BusLayout busLayout) : layout(std::move(busLayout)), buses(layout.Count()) {}
    Impl(const Impl &) = delete;
    Impl &operator=(const Impl &) = delete;

    ~Impl()
    {
        // Children before parents, so nothing is ever attached to a node already gone.
        for (SoundNode &sound : sounds)
        {
            if (sound.initialised)
            {
                ma_node_uninit(&sound, nullptr);
            }
        }
        for (std::size_t i = buses.size(); i-- > 0;)
        {
            if (buses[i].initialised)
            {
                ma_node_uninit(&buses[i], nullptr);
            }
        }
        if (graphInitialised)
        {
            ma_node_graph_uninit(&graph, nullptr);
        }
    }

    [[nodiscard]] bool Build();
    [[nodiscard]] bool IsLive(SoundHandle sound) const
    {
        return sound.index < sounds.size() && sounds[sound.index].claimed &&
               sounds[sound.index].generation == sound.generation;
    }

    /// Give @p sound's slot back. Detaching returns only once the audio thread
    /// is done with the node, so its fields and clip are the game thread's again.
    static void Release(SoundNode &sound)
    {
        if (sound.attached)
        {
            ma_node_detach_output_bus(&sound, 0);
        }
        sound.attached = false;
        sound.claimed = false;
        sound.clip.reset();
        sound.samples = nullptr;
        ++sound.generation;
    }
};

bool Mixer::Impl::Build()
{
    const ma_node_graph_config graphConfig = ma_node_graph_config_init(kMaxSpeakers);
    if (ma_node_graph_init(&graphConfig, nullptr, &graph) != MA_SUCCESS)
    {
        return false;
    }
    graphInitialised = true;

    ma_node_config busConfig = ma_node_config_init();
    busConfig.vtable = &kBusVtable;
    busConfig.pInputChannels = kEverySpeaker.data();
    busConfig.pOutputChannels = kEverySpeaker.data();

    // A layout lists parents before children, so each bus's parent is built first.
    for (std::size_t i = 0; i < buses.size(); ++i)
    {
        BusNode &bus = buses[i];
        if (ma_node_init(&graph, &busConfig, nullptr, &bus) != MA_SUCCESS)
        {
            return false;
        }
        bus.initialised = true;

        // Starts at its volume rather than ramping there, since nothing has played yet.
        const BusId id{static_cast<std::uint16_t>(i)};
        const float volume = std::clamp(layout.DefaultVolume(id), kMinVolume, kMaxVolume);
        bus.gain.Reset(volume);

        const std::optional<BusId> parent = layout.Parent(id);
        ma_node *into =
            parent.has_value() ? static_cast<ma_node *>(&buses[parent->index]) : ma_node_graph_get_endpoint(&graph);
        if (ma_node_attach_output_bus(&bus, 0, into, 0) != MA_SUCCESS)
        {
            return false;
        }
    }

    ma_node_config soundConfig = ma_node_config_init();
    soundConfig.vtable = &kSoundVtable;
    soundConfig.pOutputChannels = kEverySpeaker.data();
    for (SoundNode &sound : sounds)
    {
        if (ma_node_init(&graph, &soundConfig, nullptr, &sound) != MA_SUCCESS)
        {
            return false;
        }
        sound.initialised = true;
        sound.layout = &speakers;
    }
    return true;
}

Mixer::Mixer(std::unique_ptr<Impl> impl) noexcept : _impl(std::move(impl))
{
}
Mixer::~Mixer() = default;

std::expected<std::unique_ptr<Mixer>, AudioError> Mixer::Create(const BusLayout &layout)
{
    std::unique_ptr<Impl> impl = std::make_unique<Impl>(layout);
    if (!impl->Build())
    {
        return std::unexpected(AudioError::MixerInitFailed);
    }
    return std::unique_ptr<Mixer>(new Mixer(std::move(impl)));
}

void Mixer::SetBusVolume(BusId bus, float volume)
{
    if (bus.index >= _impl->buses.size())
    {
        return;
    }
    _impl->buses[bus.index].gain.target.store(std::clamp(volume, kMinVolume, kMaxVolume), std::memory_order_relaxed);
}

float Mixer::BusVolume(BusId bus) const
{
    if (bus.index >= _impl->buses.size())
    {
        return kMinVolume;
    }
    return _impl->buses[bus.index].gain.target.load(std::memory_order_relaxed);
}

const BusLayout &Mixer::Layout() const noexcept
{
    return _impl->layout;
}

std::optional<BusId> Mixer::FindBus(std::string_view name) const
{
    return _impl->layout.FindBus(name);
}

std::expected<SoundHandle, AudioError> Mixer::Claim(std::shared_ptr<const PcmClip> clip, BusId bus)
{
    if (bus.index >= _impl->buses.size())
    {
        return std::unexpected(AudioError::UnknownBus);
    }
    if (clip == nullptr)
    {
        return std::unexpected(AudioError::NoClip);
    }

    for (std::size_t i = 0; i < _impl->sounds.size(); ++i)
    {
        SoundNode &sound = _impl->sounds[i];
        if (sound.claimed)
        {
            continue;
        }

        sound.samples = clip->samples.data();
        sound.frames = clip->Frames();
        sound.clip = std::move(clip);
        sound.cursor = 0;
        sound.between = 0.0f;
        sound.fadeLevel = 1.0f;
        sound.dulled.fill(0.0f);
        sound.bus = bus.index;
        sound.volume.Reset(kMaxVolume);
        sound.presence.Reset(kPresent);
        sound.Place(kAsWritten);
        sound.pitch.Reset(kOwnPitch);
        sound.openness.Reset(kOpen);
        sound.looping.store(false, std::memory_order_relaxed);
        sound.stopping.store(false, std::memory_order_relaxed);
        sound.finished.store(false, std::memory_order_relaxed);
        sound.claimed = true;
        sound.held = true;
        return SoundHandle{.index = static_cast<std::uint32_t>(i), .generation = sound.generation};
    }
    return std::unexpected(AudioError::TooManySounds);
}

void Mixer::Play(SoundHandle sound)
{
    if (!_impl->IsLive(sound))
    {
        return;
    }
    SoundNode &node = _impl->sounds[sound.index];
    if (node.attached)
    {
        return;
    }
    if (ma_node_attach_output_bus(&node, 0, &_impl->buses[node.bus], 0) != MA_SUCCESS)
    {
        // Reads as finished from here on; nothing else would ever release it.
        Impl::Release(node);
        return;
    }
    node.attached = true;
}

void Mixer::SetVolume(SoundHandle sound, float volume)
{
    if (!_impl->IsLive(sound))
    {
        return;
    }
    SoundNode &node = _impl->sounds[sound.index];
    const float clamped = std::clamp(volume, kMinVolume, kMaxVolume);
    if (node.attached)
    {
        node.volume.target.store(clamped, std::memory_order_relaxed);
    }
    else
    {
        node.volume.Reset(clamped);
    }
}

void Mixer::SetLooping(SoundHandle sound, bool looping)
{
    if (_impl->IsLive(sound))
    {
        _impl->sounds[sound.index].looping.store(looping, std::memory_order_relaxed);
    }
}

void Mixer::SetStart(SoundHandle sound, double seconds)
{
    if (!_impl->IsLive(sound))
    {
        return;
    }
    SoundNode &node = _impl->sounds[sound.index];
    if (node.attached || node.frames == 0 || seconds <= 0.0)
    {
        return;
    }
    node.cursor = static_cast<std::uint64_t>(seconds * static_cast<double>(kSampleRate)) % node.frames;
    // Only the level it is at now: its target stays what Pause and Resume make it.
    node.presence.level = kAbsent;
    node.presence.goal = kAbsent;
}

void Mixer::SetPlacement(SoundHandle sound, const std::optional<SoundPlacement> &placement)
{
    if (!_impl->IsLive(sound))
    {
        return;
    }
    SoundNode &node = _impl->sounds[sound.index];
    const SpeakerMix mix =
        placement ? MixFor(*placement, _impl->speakers.load(std::memory_order_relaxed)) : kAsWritten;
    const float pitch = placement ? DopplerPitch(*placement) : kOwnPitch;
    const float openness = placement ? OpennessFor(placement->cutoff) : kOpen;
    if (!node.attached)
    {
        node.Place(mix);
        node.pitch.Reset(pitch);
        node.openness.Reset(openness);
        return;
    }
    node.pitch.target.store(pitch, std::memory_order_relaxed);
    node.openness.target.store(openness, std::memory_order_relaxed);
    node.asWritten.target.store(mix.asWritten, std::memory_order_relaxed);
    for (std::size_t speaker = 0; speaker < mix.placed.size(); ++speaker)
    {
        node.placed[speaker].target.store(mix.placed[speaker], std::memory_order_relaxed);
    }
}

void Mixer::Pause(SoundHandle sound)
{
    if (!_impl->IsLive(sound))
    {
        return;
    }
    SoundNode &node = _impl->sounds[sound.index];
    if (node.attached)
    {
        node.presence.target.store(kAbsent, std::memory_order_relaxed);
    }
    else
    {
        node.presence.Reset(kAbsent);
    }
}

void Mixer::Resume(SoundHandle sound)
{
    if (!_impl->IsLive(sound))
    {
        return;
    }
    SoundNode &node = _impl->sounds[sound.index];
    if (node.attached)
    {
        node.presence.target.store(kPresent, std::memory_order_relaxed);
    }
    else
    {
        node.presence.Reset(kPresent);
    }
}

void Mixer::Hold(SoundHandle sound)
{
    if (_impl->IsLive(sound))
    {
        _impl->sounds[sound.index].held = true;
    }
}

void Mixer::Stop(SoundHandle sound)
{
    if (!_impl->IsLive(sound))
    {
        return;
    }
    SoundNode &node = _impl->sounds[sound.index];
    if (node.attached)
    {
        node.stopping.store(true, std::memory_order_relaxed);
    }
    else
    {
        // Never heard, so there is nothing to fade.
        Impl::Release(node);
    }
}

bool Mixer::IsFinished(SoundHandle sound) const
{
    return !_impl->IsLive(sound) || _impl->sounds[sound.index].finished.load(std::memory_order_acquire);
}

std::expected<SoundHandle, AudioError> Mixer::Attach(std::shared_ptr<const PcmClip> clip, BusId bus)
{
    const std::expected<SoundHandle, AudioError> sound = Claim(std::move(clip), bus);
    if (sound)
    {
        Play(*sound);
    }
    return sound;
}

void Mixer::Update()
{
    for (SoundNode &sound : _impl->sounds)
    {
        if (!sound.claimed)
        {
            continue;
        }
        if (!sound.held)
        {
            if (!sound.attached)
            {
                Impl::Release(sound);
                continue;
            }
            sound.stopping.store(true, std::memory_order_relaxed);
        }
        sound.held = false;
        if (sound.attached && sound.finished.load(std::memory_order_acquire))
        {
            Impl::Release(sound);
        }
    }
}

void Mixer::Render(std::span<float> interleaved, SpeakerLayout layout) noexcept
{
    _impl->speakers.store(layout, std::memory_order_relaxed);
    const std::size_t channels = ChannelsOf(layout);
    const std::size_t frames = interleaved.size() / channels;
    for (std::size_t done = 0; done < frames; done += kRenderChunkFrames)
    {
        const std::size_t wanted = std::min<std::size_t>(kRenderChunkFrames, frames - done);
        ma_uint64 read = 0;
        ma_node_graph_read_pcm_frames(&_impl->graph, _impl->mixed.data(), wanted, &read);
        std::fill(_impl->mixed.begin() + static_cast<std::ptrdiff_t>(read * kMaxSpeakers), _impl->mixed.end(), 0.0f);

        for (std::size_t frame = 0; frame < wanted; ++frame)
        {
            const float *in = &_impl->mixed[frame * kMaxSpeakers];
            float *out = &interleaved[(done + frame) * channels];
            if (layout == SpeakerLayout::Mono)
            {
                std::fill_n(out, channels, 0.5f * (in[0] + in[1]));
            }
            else
            {
                std::copy_n(in, channels, out);
            }
        }
    }
}

} // namespace Assisi::Audio
