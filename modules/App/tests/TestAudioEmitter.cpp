/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestAudioEmitter.cpp
/// @brief What an emitter does with requests when it is full, how it pauses and
/// stops, what playing a world's sounds does with events, a paused world, a
/// destroyed emitter and the default emitter, where an emitter in the world is
/// heard from, how a simulated one's sounds get to the listener, and how one
/// whose clip is a movie keeps to its picture.
///
/// The mixer is a recording stand-in, so each test reads what the emitter asked
/// of it rather than listening for it, but for the one that renders the move of
/// a sound from ear to ear.

#include <Assisi/App/AudioSystems.hpp>
#include <Assisi/App/SimulatedSounds.hpp>
#include <Assisi/App/SoundShadows.hpp>
#include <Assisi/App/SystemRegistry.hpp>
#include <Assisi/App/UiMovies.hpp>
#include <Assisi/App/World.hpp>
#include <Assisi/App/WorldFrame.hpp>
#include <Assisi/Audio/BusLayout.hpp>
#include <Assisi/Audio/Clip.hpp>
#include <Assisi/Audio/Mixer.hpp>
#include <Assisi/Audio/SoundAsset.hpp>
#include <Assisi/Audio/SoundOutput.hpp>
#include <Assisi/Core/AssetId.hpp>
#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Core/AssetProvider.hpp>
#include <Assisi/Core/AssetStore.hpp>
#include <Assisi/Core/EventQueue.hpp>
#include <Assisi/Core/JobSystem.hpp>
#include <Assisi/ECS/Hierarchy.hpp>
#include <Assisi/ECS/Transform.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Movie/Movie.hpp>
#include <Assisi/Movie/MovieReader.hpp>
#include <Assisi/Physics/PhysicsComponents.hpp>
#include <Assisi/Runtime/AudioEmitter.hpp>
#include <Assisi/Runtime/AudioListener.hpp>
#include <Assisi/Runtime/Components.hpp>

#include <doctest/doctest.h>

#include "LogCapture.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace Assisi;
using Runtime::AudioEmitter;
using Runtime::EmitterOption;
using Runtime::EmitterState;
using Runtime::WhenFull;

namespace
{

/// Enough workers that a clip really loads off the main thread.
constexpr std::uint32_t kWorkers = 2;

constexpr std::size_t kClipSamples = 64;

/// Records every call, in order, so a test can read what an emitter asked for.
class RecordingOutput final : public Audio::SoundOutput
{
  public:
    [[nodiscard]] std::optional<Audio::BusId> FindBus(std::string_view name) const override
    {
        if (name == "SFX" || name == "UI")
        {
            return Audio::ToBusId(Audio::DefaultBus::Sfx);
        }
        return std::nullopt;
    }

    [[nodiscard]] std::expected<Audio::SoundHandle, Audio::AudioError> Claim(std::shared_ptr<const Audio::PcmClip>,
                                                                             Audio::BusId) override
    {
        const Audio::SoundHandle sound{.index = _next++, .generation = 0};
        calls.push_back("claim " + std::to_string(sound.index));
        return sound;
    }

    void Play(Audio::SoundHandle sound) override
    {
        played.push_back(sound.index);
        calls.push_back("play " + std::to_string(sound.index));
        startedAt[sound.index] = placements[sound.index];
    }

    void SetVolume(Audio::SoundHandle sound, float volume) override { volumes[sound.index] = volume; }
    void SetLooping(Audio::SoundHandle sound, bool looping) override { loops[sound.index] = looping; }

    void SetStart(Audio::SoundHandle sound, double seconds) override { starts[sound.index] = seconds; }

    void SetPlacement(Audio::SoundHandle sound, const std::optional<Audio::SoundPlacement> &placement) override
    {
        placements[sound.index] = placement;
    }

    void Pause(Audio::SoundHandle sound) override
    {
        paused.insert(sound.index);
        calls.push_back("pause " + std::to_string(sound.index));
    }

    void Resume(Audio::SoundHandle sound) override { paused.erase(sound.index); }
    void Hold(Audio::SoundHandle sound) override { held.insert(sound.index); }
    void Stop(Audio::SoundHandle sound) override { stopped.push_back(sound.index); }

    [[nodiscard]] bool IsFinished(Audio::SoundHandle sound) const override
    {
        return finished.contains(sound.index) || std::ranges::find(stopped, sound.index) != stopped.end();
    }

    std::vector<std::string> calls;
    std::vector<std::uint32_t> played;
    std::vector<std::uint32_t> stopped;
    std::set<std::uint32_t> paused;
    std::set<std::uint32_t> held;
    std::set<std::uint32_t> finished;
    std::unordered_map<std::uint32_t, float> volumes;
    std::unordered_map<std::uint32_t, bool> loops;
    std::unordered_map<std::uint32_t, double> starts;
    std::unordered_map<std::uint32_t, std::optional<Audio::SoundPlacement>> placements;
    /// Each sound's placement as it began to play.
    std::unordered_map<std::uint32_t, std::optional<Audio::SoundPlacement>> startedAt;

  private:
    std::uint32_t _next = 0;
};

std::shared_ptr<const Audio::PcmClip> AnyClip()
{
    std::shared_ptr<Audio::PcmClip> clip = std::make_shared<Audio::PcmClip>();
    clip->samples.assign(kClipSamples, 0.0f);
    return clip;
}

/// An emitter that already plays @p count sounds, the first started first.
AudioEmitter FullEmitter(WhenFull whenFull, std::uint32_t count, RecordingOutput &output)
{
    AudioEmitter emitter;
    emitter.whenFull = whenFull;
    emitter.maxConcurrentSounds = count;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        App::RequestPlay(emitter, AnyClip(), output);
    }
    REQUIRE(emitter.playing.size() == count);
    return emitter;
}

std::vector<std::uint32_t> Indices(const AudioEmitter &emitter)
{
    std::vector<std::uint32_t> indices;
    for (const Audio::SoundHandle &sound : emitter.playing)
    {
        indices.push_back(sound.index);
    }
    return indices;
}

/// Cooked sound blobs by id, held in memory: a package without the files.
class MemoryPackage final : public Core::AssetProvider
{
  public:
    void Add(Core::AssetId id, std::vector<std::byte> bytes) { _files[id] = std::move(bytes); }

    [[nodiscard]] std::expected<std::vector<std::byte>, Core::AssetError> Open(Core::AssetId id) const override
    {
        const std::unordered_map<Core::AssetId, std::vector<std::byte>>::const_iterator found = _files.find(id);
        if (found == _files.end())
        {
            return std::unexpected(Core::AssetErrorCode::UnknownAssetId);
        }
        return found->second;
    }

    [[nodiscard]] std::expected<Core::AssetId, Core::AssetError> Resolve(std::string_view) const override
    {
        return std::unexpected(Core::AssetErrorCode::UnknownAssetId);
    }

  private:
    std::unordered_map<Core::AssetId, std::vector<std::byte>> _files;
};

std::vector<std::byte> ReadFixture(std::string_view name)
{
    std::ifstream file(std::filesystem::path{ASSISI_AUDIO_FIXTURE_DIR} / name, std::ios::binary);
    const std::vector<char> chars{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    const std::byte *first = reinterpret_cast<const std::byte *>(chars.data());
    return std::vector<std::byte>{first, first + chars.size()};
}

/// A world, a recording mixer and a sound already loaded in the asset store:
/// what playing a world's sounds needs to run a frame.
struct Stage
{
    Core::JobSystem jobs{kWorkers};
    MemoryPackage package;
    Core::AssetStore store;
    Core::EventQueue universal{Core::EventScope::Universal};
    RecordingOutput output;
    App::WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    App::World &world = worlds.Create("Audio");
    const Core::AssetId clip = Core::DerivedAssetId("sounds/tone.ogg");

    Stage()
    {
        const Core::AssetKind *kind = Core::AssetKindRegistry::Instance().Find(Audio::kSoundKind);
        REQUIRE(kind != nullptr);
        std::expected<std::vector<std::byte>, Core::AssetError> blob =
            Core::CookAssetBytes(*kind, ReadFixture("tone.ogg"));
        REQUIRE(blob.has_value());
        package.Add(clip, std::move(*blob));
        store.Initialize(jobs, package);
        (void)store.Resolve<Audio::PcmClip>(clip);
        jobs.HelpUntil([this] { return !store.HasPendingLoads(); }, true);
        REQUIRE(store.Resolve<Audio::PcmClip>(clip) != nullptr);
    }

    ECS::Entity Emitter() { return Emitter(world); }

    ECS::Entity Emitter(App::World &in)
    {
        const ECS::Entity entity = in.scene.Create();
        AudioEmitter emitter;
        emitter.clip = clip;
        (void)in.scene.Add<AudioEmitter>(entity, emitter);
        return entity;
    }

    /// What @p in's sounds are played under.
    App::SystemContext Context(App::World &in)
    {
        return {.world = in,
                .dt = 0.f,
                .simTick = 0,
                .input = nullptr,
                .actions = nullptr,
                .universalEvents = universal,
                .isActiveWorld = true,
                .worldManager = &worlds,
                .mixer = &output,
                .assets = &store};
    }

    /// An entity standing at @p position, turned by @p rotation, under @p parent if given.
    ECS::Entity Stand(const glm::dvec3 &position, const glm::quat &rotation = glm::quat{1.f, 0.f, 0.f, 0.f},
                      ECS::Entity parent = ECS::NullEntity)
    {
        const ECS::Entity entity = world.scene.Create();
        ECS::Transform *transform = world.scene.Add<ECS::Transform>(entity);
        REQUIRE(transform != nullptr);
        transform->position = position;
        transform->rotation = rotation;
        if (parent)
        {
            (void)world.scene.Add<ECS::Parent>(entity, ECS::Parent{parent});
        }
        return entity;
    }

    /// Gives @p entity an InWorld emitter that is asked to play.
    void Sound(ECS::Entity entity)
    {
        AudioEmitter emitter;
        emitter.clip = clip;
        emitter.space = Runtime::EmitterSpace::InWorld;
        emitter.options.Set(EmitterOption::Looping);
        (void)world.scene.Add<AudioEmitter>(entity, emitter);
        world.events.Push(App::PlaySound{.target = entity});
    }

    /// Where the mixer was last told @p entity's one sound is.
    std::optional<Audio::SoundPlacement> PlacementOf(ECS::Entity entity)
    {
        const AudioEmitter *emitter = world.scene.Get<AudioEmitter>(entity);
        REQUIRE(emitter->playing.size() == 1);
        return output.placements.at(emitter->playing.front().index);
    }

    /// One frame, @p dt long: the mixer's update first, as the application runs it, then the sounds.
    void RunFrame(float dt = 0.f)
    {
        output.held.clear();
        App::SystemContext ctx = Context(world);
        ctx.dt = dt;
        App::PlayWorldSounds(ctx);
        world.events.Flush();
    }
};

/// Positions a few metres from the listener, through a few turns of a matrix.
constexpr float kPlacementTolerance = 1e-4f;

bool Near(const glm::vec3 &a, const glm::vec3 &b)
{
    return glm::length(a - b) <= kPlacementTolerance;
}

/// Turned right from facing -Z to face +X, so its right is +Z.
const glm::quat kFacingEast = glm::angleAxis(glm::radians(-90.f), glm::vec3{0.f, 1.f, 0.f});

/// The left and right levels of the next @p frames of @p mixer: the root mean square of each.
glm::vec2 EarLevels(Audio::Mixer &mixer, std::size_t frames)
{
    std::vector<float> out(frames * Audio::kChannelCount);
    mixer.Render(out, Audio::SpeakerLayout::Stereo);
    glm::vec2 sum{0.f};
    for (std::size_t frame = 0; frame < frames; ++frame)
    {
        const glm::vec2 sample{out[frame * Audio::kChannelCount], out[frame * Audio::kChannelCount + 1]};
        sum += sample * sample;
    }
    return glm::sqrt(sum / static_cast<float>(frames));
}

} // namespace

TEST_CASE("A full emitter set to Drop starts nothing and queues nothing")
{
    RecordingOutput output;
    AudioEmitter emitter = FullEmitter(WhenFull::Drop, 1, output);
    App::RequestPlay(emitter, AnyClip(), output);
    CHECK(output.played.size() == 1);
    CHECK(output.stopped.empty());
    CHECK(emitter.queued == 0);
}

TEST_CASE("A full emitter set to Queue waits up to its limit, and starts one per freed slot")
{
    RecordingOutput output;
    AudioEmitter emitter = FullEmitter(WhenFull::Queue, 1, output);
    emitter.maxQueuedRequests = 2;
    for (std::uint32_t i = 0; i < 3; ++i)
    {
        App::RequestPlay(emitter, AnyClip(), output);
    }
    CHECK(emitter.queued == 2);
    CHECK(output.played.size() == 1);

    output.finished.insert(emitter.playing.front().index);
    App::AdvanceEmitter(emitter, AnyClip(), output);
    CHECK(output.played.size() == 2);
    CHECK(emitter.queued == 1);
    CHECK(emitter.playing.size() == 1);
}

TEST_CASE("A full emitter set to ReplaceOldest stops the sound started first")
{
    RecordingOutput output;
    AudioEmitter emitter = FullEmitter(WhenFull::ReplaceOldest, 2, output);
    const std::vector<std::uint32_t> before = Indices(emitter);

    App::RequestPlay(emitter, AnyClip(), output);
    REQUIRE(output.stopped.size() == 1);
    CHECK(output.stopped.front() == before.front());
    CHECK(Indices(emitter) == std::vector<std::uint32_t>{before.back(), output.played.back()});
}

TEST_CASE("A full emitter set to ReplaceNewest stops the sound started last")
{
    RecordingOutput output;
    AudioEmitter emitter = FullEmitter(WhenFull::ReplaceNewest, 2, output);
    const std::vector<std::uint32_t> before = Indices(emitter);

    App::RequestPlay(emitter, AnyClip(), output);
    REQUIRE(output.stopped.size() == 1);
    CHECK(output.stopped.front() == before.back());
    CHECK(Indices(emitter) == std::vector<std::uint32_t>{before.front(), output.played.back()});
}

TEST_CASE("Replacing on an emitter of one sound restarts it")
{
    RecordingOutput output;
    AudioEmitter emitter = FullEmitter(WhenFull::ReplaceOldest, 1, output);
    const std::uint32_t first = emitter.playing.front().index;

    App::RequestPlay(emitter, AnyClip(), output);
    CHECK(output.stopped == std::vector<std::uint32_t>{first});
    CHECK(emitter.playing.size() == 1);
    CHECK(emitter.playing.front().index != first);
}

TEST_CASE("A sound starts with the emitter's volume and looping, and paused if the emitter is")
{
    RecordingOutput output;
    AudioEmitter emitter;
    emitter.volume = 0.25f;
    emitter.options.Set(EmitterOption::Looping);
    emitter.state.Set(EmitterState::PausedByRequest);
    App::RequestPlay(emitter, AnyClip(), output);

    REQUIRE(emitter.playing.size() == 1);
    const std::uint32_t sound = emitter.playing.front().index;
    CHECK(output.volumes.at(sound) == doctest::Approx(0.25f));
    CHECK(output.loops.at(sound));
    // Paused before it is played, so it never makes a sound while its emitter is paused.
    CHECK(output.calls == std::vector<std::string>{"claim 0", "pause 0", "play 0"});
}

TEST_CASE("A request that arrives before the clip has loaded waits like a queued one")
{
    RecordingOutput output;
    AudioEmitter emitter;
    emitter.whenFull = WhenFull::Drop;
    App::RequestPlay(emitter, nullptr, output);
    CHECK(output.played.empty());
    CHECK(emitter.queued == 1);

    App::AdvanceEmitter(emitter, AnyClip(), output);
    CHECK(output.played.size() == 1);
    CHECK(emitter.queued == 0);
}

TEST_CASE("Stopping an emitter stops every sound and forgets its queue")
{
    RecordingOutput output;
    AudioEmitter emitter = FullEmitter(WhenFull::Queue, 2, output);
    App::RequestPlay(emitter, AnyClip(), output);
    REQUIRE(emitter.queued == 1);
    const std::vector<std::uint32_t> before = Indices(emitter);

    App::StopAll(emitter, output);
    CHECK(output.stopped == before);
    CHECK(emitter.playing.empty());
    CHECK(emitter.queued == 0);

    App::AdvanceEmitter(emitter, AnyClip(), output);
    CHECK(output.played.size() == 2);
}

TEST_CASE("An emitter resumes only once neither its own pause nor its world's holds it")
{
    RecordingOutput output;
    AudioEmitter emitter = FullEmitter(WhenFull::Drop, 1, output);
    const std::uint32_t sound = emitter.playing.front().index;

    emitter.state.Set(EmitterState::PausedByRequest);
    emitter.state.Set(EmitterState::PausedByWorld);
    App::ApplyPause(emitter, output);
    CHECK(output.paused.contains(sound));

    emitter.state.Reset(EmitterState::PausedByRequest);
    App::ApplyPause(emitter, output);
    CHECK(output.paused.contains(sound));

    emitter.state.Reset(EmitterState::PausedByWorld);
    App::ApplyPause(emitter, output);
    CHECK_FALSE(output.paused.contains(sound));
}

TEST_CASE("Each frame an emitter holds what still plays and forgets what finished")
{
    RecordingOutput output;
    AudioEmitter emitter = FullEmitter(WhenFull::Drop, 2, output);
    const std::vector<std::uint32_t> before = Indices(emitter);
    output.finished.insert(before.front());

    App::AdvanceEmitter(emitter, AnyClip(), output);
    CHECK(Indices(emitter) == std::vector<std::uint32_t>{before.back()});
    CHECK(output.held == std::set<std::uint32_t>{before.back()});
}

TEST_CASE("An emitter on a bus the mixer does not have plays nothing")
{
    RecordingOutput output;
    AudioEmitter emitter;
    emitter.bus = Core::InternedString{"Nowhere"};
    App::RequestPlay(emitter, AnyClip(), output);
    CHECK(output.played.empty());
    CHECK(emitter.state.Has(EmitterState::Warned));
}

TEST_CASE("PlaySound plays its target's emitter, and one naming no entity plays nothing")
{
    Stage stage;
    const ECS::Entity emitter = stage.Emitter();

    stage.world.events.Push(App::PlaySound{});
    stage.RunFrame();
    CHECK(stage.output.played.empty());

    stage.world.events.Push(App::PlaySound{.target = emitter});
    stage.RunFrame();
    CHECK(stage.output.played.size() == 1);
}

TEST_CASE("A sound a Ui system asks for plays the same frame")
{
    // A button's click sound is asked for by whatever answers the click, which
    // is last in the frame's logic; it is heard with the frame that shows it.
    Stage stage;
    const ECS::Entity speaker = stage.Emitter();
    stage.world.systems.Register(App::SystemPhase::Ui, "Click", [speaker](App::SystemContext &ctx)
                                 { ctx.events.Push(App::PlaySound{.target = speaker}); });

    App::PresentWorld(stage.Context(stage.world));

    CHECK(stage.output.played.size() == 1);
}

TEST_CASE("A PlaySound in one world plays that world's emitter, not one with the same id in another")
{
    // Two worlds' first entities share an id, so the event alone cannot say
    // which one it means: the world it was pushed in has to.
    Stage stage;
    App::World &other = stage.worlds.Create("Other");
    const ECS::Entity here = stage.Emitter();
    const ECS::Entity there = stage.Emitter(other);
    REQUIRE(here == there);

    // One frame of both worlds, each system run before anything is flushed, as
    // the application runs them.
    App::SystemContext inHere = stage.Context(stage.world);
    App::SystemContext inThere = stage.Context(other);
    inHere.events.Push(App::PlaySound{.target = here});
    App::PlayWorldSounds(inHere);
    App::PlayWorldSounds(inThere);

    CHECK(stage.world.scene.Get<AudioEmitter>(here)->playing.size() == 1);
    CHECK(other.scene.Get<AudioEmitter>(there)->playing.empty());
    CHECK(stage.output.played.size() == 1);
}

TEST_CASE("A paused world pauses its emitters, except the default one and those that ignore it")
{
    Stage stage;
    const ECS::Entity plain = stage.Emitter();
    const ECS::Entity ignoring = stage.Emitter();
    stage.world.scene.Get<AudioEmitter>(ignoring)->options.Set(EmitterOption::IgnoresWorldPause);
    const ECS::Entity speaker = stage.Emitter();
    (void)stage.world.scene.Add<Runtime::DefaultEmitter>(speaker);
    for (const ECS::Entity entity : {plain, ignoring, speaker})
    {
        stage.world.events.Push(App::PlaySound{.target = entity});
    }
    stage.RunFrame();
    REQUIRE(stage.output.played.size() == 3);

    stage.world.paused = true;
    stage.RunFrame();
    const Audio::SoundHandle plainSound = stage.world.scene.Get<AudioEmitter>(plain)->playing.front();
    CHECK(stage.output.paused == std::set<std::uint32_t>{plainSound.index});

    stage.world.paused = false;
    stage.RunFrame();
    CHECK(stage.output.paused.empty());
}

TEST_CASE("A destroyed emitter's sounds are no longer held, and its queue never plays")
{
    Stage stage;
    const ECS::Entity entity = stage.Emitter();
    AudioEmitter *emitter = stage.world.scene.Get<AudioEmitter>(entity);
    emitter->whenFull = WhenFull::Queue;
    emitter->maxQueuedRequests = 2;
    for (std::uint32_t i = 0; i < 3; ++i)
    {
        stage.world.events.Push(App::PlaySound{.target = entity});
    }
    stage.RunFrame();
    REQUIRE(stage.output.played.size() == 1);
    REQUIRE(stage.output.held.size() == 1);

    stage.world.scene.Destroy(entity);
    stage.world.scene.FlushDestroyed();
    stage.output.finished.insert(stage.output.played.front());
    stage.RunFrame();
    CHECK(stage.output.held.empty());
    CHECK(stage.output.played.size() == 1);
}

TEST_CASE("The default emitter is found only when exactly one entity carries it with an emitter")
{
    Stage stage;
    CHECK_FALSE(App::FindDefaultEmitter(stage.world).has_value());

    const ECS::Entity bare = stage.world.scene.Create();
    (void)stage.world.scene.Add<Runtime::DefaultEmitter>(bare);
    CHECK_FALSE(App::FindDefaultEmitter(stage.world).has_value());

    (void)stage.world.scene.Add<AudioEmitter>(bare);
    const std::optional<ECS::Entity> found = App::FindDefaultEmitter(stage.world);
    REQUIRE(found.has_value());
    CHECK(*found == bare);

    const ECS::Entity second = stage.Emitter();
    (void)stage.world.scene.Add<Runtime::DefaultEmitter>(second);
    CHECK_FALSE(App::FindDefaultEmitter(stage.world).has_value());
}

TEST_CASE("A parented emitter is heard from where it stands in the world, along the listener's own axes")
{
    Stage stage;
    const ECS::Entity ears = stage.Stand({10.0, 0.0, 0.0}, kFacingEast);
    (void)stage.world.scene.Add<Runtime::AudioListener>(ears);
    // Turned left, so its child's +X is the world's -Z.
    const ECS::Entity cart =
        stage.Stand({13.0, 0.0, 4.0}, glm::angleAxis(glm::radians(90.f), glm::vec3{0.f, 1.f, 0.f}));
    const ECS::Entity horn = stage.Stand({1.0, 2.0, 0.0}, glm::quat{1.f, 0.f, 0.f, 0.f}, cart);
    stage.Sound(horn);

    stage.RunFrame();
    // The horn is at (13, 2, 3): three ahead of the listener, three to its right, two up.
    const std::optional<Audio::SoundPlacement> placement = stage.PlacementOf(horn);
    REQUIRE(placement.has_value());
    CHECK(Near(placement->position, {3.f, 2.f, -3.f}));

    // The first buffer is heard from there too, not from inside the listener's head.
    const std::optional<Audio::SoundPlacement> &started = stage.output.startedAt.at(stage.output.played.front());
    REQUIRE(started.has_value());
    CHECK(Near(started->position, {3.f, 2.f, -3.f}));

    // Only the parent moves.
    stage.world.scene.GetMut<ECS::Transform>(cart)->position = {15.0, 0.0, 4.0};
    stage.RunFrame();
    CHECK(Near(stage.PlacementOf(horn)->position, {3.f, 2.f, -5.f}));
}

TEST_CASE("An emitter with doppler has a velocity, how far it and the listener moved since the last frame")
{
    constexpr float kFrame = 0.5f;
    Stage stage;
    const ECS::Entity ears = stage.Stand({0.0, 0.0, 0.0}, kFacingEast);
    (void)stage.world.scene.Add<Runtime::AudioListener>(ears);
    const ECS::Entity cart = stage.Stand({5.0, 0.0, 0.0});
    const ECS::Entity horn = stage.Stand({0.0, 1.0, 0.0}, glm::quat{1.f, 0.f, 0.f, 0.f}, cart);
    stage.Sound(horn);
    stage.world.scene.Get<AudioEmitter>(horn)->options.Set(EmitterOption::Doppler);

    // Nowhere before its first frame, so it did not move to get here.
    stage.RunFrame(kFrame);
    CHECK(Near(stage.PlacementOf(horn)->velocity, glm::vec3{0.f}));

    // Two metres further ahead in half a second.
    stage.world.scene.GetMut<ECS::Transform>(cart)->position.x += 2.0;
    stage.RunFrame(kFrame);
    CHECK(Near(stage.PlacementOf(horn)->velocity, {0.f, 0.f, -4.f}));

    // The listener keeping up with it leaves nothing between them.
    stage.world.scene.GetMut<ECS::Transform>(cart)->position.x += 2.0;
    stage.world.scene.GetMut<ECS::Transform>(ears)->position.x += 2.0;
    stage.RunFrame(kFrame);
    CHECK(Near(stage.PlacementOf(horn)->velocity, glm::vec3{0.f}));

    // Turning on the spot moves nothing nearer or further.
    stage.world.scene.GetMut<ECS::Transform>(ears)->rotation = glm::quat{1.f, 0.f, 0.f, 0.f};
    stage.RunFrame(kFrame);
    CHECK(Near(stage.PlacementOf(horn)->velocity, glm::vec3{0.f}));

    // Hearing from somewhere else is a cut, not a dash across the level.
    stage.world.scene.Get<Runtime::AudioListener>(ears)->isActive = false;
    (void)stage.world.scene.Add<Runtime::AudioListener>(stage.Stand({900.0, 0.0, 0.0}));
    stage.RunFrame(kFrame);
    CHECK(Near(stage.PlacementOf(horn)->velocity, glm::vec3{0.f}));
}

TEST_CASE("An emitter without doppler has no velocity, however it moves")
{
    constexpr float kFrame = 0.5f;
    Stage stage;
    (void)stage.world.scene.Add<Runtime::AudioListener>(stage.Stand({0.0, 0.0, 0.0}));
    const ECS::Entity horn = stage.Stand({5.0, 0.0, 0.0});
    stage.Sound(horn);
    stage.RunFrame(kFrame);

    stage.world.scene.GetMut<ECS::Transform>(horn)->position.x += 2.0;
    stage.RunFrame(kFrame);
    CHECK(stage.PlacementOf(horn)->velocity == glm::vec3{0.f});

    // Turned on as it moves, it has where it was already.
    stage.world.scene.Get<AudioEmitter>(horn)->options.Set(EmitterOption::Doppler);
    stage.world.scene.GetMut<ECS::Transform>(horn)->position.x += 2.0;
    stage.RunFrame(kFrame);
    CHECK(Near(stage.PlacementOf(horn)->velocity, {4.f, 0.f, 0.f}));
}

TEST_CASE("A teleport, of the emitter or of the listener, is not heard as motion")
{
    constexpr float kFrame = 1.f / 60.f;
    // A sixtieth of a second at 60 metres a second.
    constexpr double kStride = 1.0;
    constexpr double kTeleport = 20.0;
    Stage stage;
    const ECS::Entity ears = stage.Stand({0.0, 0.0, 0.0});
    (void)stage.world.scene.Add<Runtime::AudioListener>(ears);
    const ECS::Entity horn = stage.Stand({5.0, 0.0, 0.0});
    stage.Sound(horn);
    stage.world.scene.Get<AudioEmitter>(horn)->options.Set(EmitterOption::Doppler);
    stage.RunFrame(kFrame);

    for (const ECS::Entity jumper : {horn, ears})
    {
        stage.world.scene.GetMut<ECS::Transform>(jumper)->position.x += kTeleport;
        stage.RunFrame(kFrame);
        CHECK(stage.PlacementOf(horn)->velocity == glm::vec3{0.f});

        // It moves on from where it landed.
        stage.world.scene.GetMut<ECS::Transform>(horn)->position.x += kStride;
        stage.RunFrame(kFrame);
        CHECK(stage.PlacementOf(horn)->velocity.x == doctest::Approx(60.f));
    }
}

TEST_CASE("A sound is full up to its emitter's minDistance, silent from its maxDistance, and only fades between")
{
    constexpr std::int32_t kSteps = 200;
    AudioEmitter emitter;
    emitter.minDistance = 2.f;
    emitter.maxDistance = 10.f;
    for (const Runtime::Falloff falloff : {Runtime::Falloff::Natural, Runtime::Falloff::Linear})
    {
        INFO("falloff " << static_cast<std::int32_t>(falloff));
        emitter.falloff = falloff;
        CHECK(App::DistanceGain(emitter, 0.f) == 1.f);
        CHECK(App::DistanceGain(emitter, 2.f) == 1.f);
        CHECK(App::DistanceGain(emitter, 10.f) == 0.f);
        CHECK(App::DistanceGain(emitter, 1e6f) == 0.f);

        float last = 1.f;
        for (std::int32_t step = 1; step <= kSteps; ++step)
        {
            const float gain = App::DistanceGain(emitter, 2.f + 8.f * static_cast<float>(step) / kSteps);
            CHECK(gain < last);
            // Neither end is a jump.
            CHECK(last - gain < 0.05f);
            last = gain;
        }
    }
}

TEST_CASE("Natural falloff halves as the distance doubles, and Linear falls evenly")
{
    AudioEmitter emitter;
    emitter.minDistance = 1.f;
    // So far off that reaching silence there takes next to nothing from the rest.
    emitter.maxDistance = 1e6f;
    emitter.falloff = Runtime::Falloff::Natural;
    CHECK(App::DistanceGain(emitter, 2.f) == doctest::Approx(0.5f));
    CHECK(App::DistanceGain(emitter, 4.f) == doctest::Approx(0.25f));

    emitter.maxDistance = 9.f;
    emitter.falloff = Runtime::Falloff::Linear;
    CHECK(App::DistanceGain(emitter, 5.f) == doctest::Approx(0.5f));
    CHECK(App::DistanceGain(emitter, 7.f) == doctest::Approx(0.25f));
}

TEST_CASE("Distances no emitter should have still give a loudness from 0 to 1")
{
    AudioEmitter emitter;
    for (const Runtime::Falloff falloff : {Runtime::Falloff::Natural, Runtime::Falloff::Linear})
    {
        emitter.falloff = falloff;
        for (const glm::vec2 &range : {glm::vec2{0.f, 10.f}, glm::vec2{-5.f, 10.f}, glm::vec2{10.f, 10.f},
                                       glm::vec2{20.f, 10.f}, glm::vec2{0.f, 0.f}, glm::vec2{-5.f, -1.f}})
        {
            emitter.minDistance = range.x;
            emitter.maxDistance = range.y;
            for (const float distance : {0.f, 0.5f, 5.f, 10.f, 15.f, 25.f})
            {
                INFO("from " << range.x << " to " << range.y << " at " << distance);
                const float gain = App::DistanceGain(emitter, distance);
                CHECK(gain >= 0.f);
                CHECK(gain <= 1.f);
            }
        }
    }
}

TEST_CASE("A sound fades with its emitter's distance from the listener, from its first frame")
{
    Stage stage;
    // Not at the origin, so the distance is to the listener and not from there.
    (void)stage.world.scene.Add<Runtime::AudioListener>(stage.Stand({100.0, 0.0, 0.0}));
    const ECS::Entity horn = stage.Stand({100.0, 3.0, 4.0});
    stage.Sound(horn);
    AudioEmitter *emitter = stage.world.scene.Get<AudioEmitter>(horn);
    emitter->falloff = Runtime::Falloff::Linear;
    emitter->minDistance = 1.f;
    emitter->maxDistance = 9.f;

    stage.RunFrame();
    CHECK(stage.output.startedAt.at(stage.output.played.front())->gain == doctest::Approx(0.5f));

    stage.world.scene.GetMut<ECS::Transform>(horn)->position = {107.0, 0.0, 0.0};
    stage.RunFrame();
    CHECK(stage.PlacementOf(horn)->gain == doctest::Approx(0.25f));

    // Changed in the inspector while it plays.
    stage.world.scene.Get<AudioEmitter>(horn)->maxDistance = 5.f;
    stage.RunFrame();
    CHECK(stage.PlacementOf(horn)->gain == 0.f);
}

TEST_CASE("An emitter is loudest ahead, its rearVolume behind, and only fades from one to the other")
{
    constexpr std::int32_t kSteps = 180;
    // Neither of unit length: a scaled entity, and a listener some way off.
    const glm::vec3 facing{0.f, 0.f, -3.f};
    constexpr float kAway = 5.f;
    AudioEmitter emitter;
    CHECK(App::FacingGain(emitter, facing, {0.f, 0.f, kAway}) == doctest::Approx(1.f));

    emitter.rearVolume = 0.4f;
    CHECK(App::FacingGain(emitter, facing, {0.f, 0.f, -kAway}) == doctest::Approx(1.f));
    CHECK(App::FacingGain(emitter, facing, {0.f, 0.f, kAway}) == doctest::Approx(0.4f));
    // Every side is alike, above and below included.
    for (const glm::vec3 &side : {glm::vec3{1.f, 0.f, 0.f}, glm::vec3{-1.f, 0.f, 0.f}, glm::vec3{0.f, 1.f, 0.f},
                                  glm::vec3{0.f, -1.f, 0.f}})
    {
        CHECK(App::FacingGain(emitter, facing, side * kAway) == doctest::Approx(0.7f));
    }

    float last = 1.f;
    for (std::int32_t step = 1; step <= kSteps; ++step)
    {
        const float angle = glm::radians(180.f * static_cast<float>(step) / kSteps);
        const float gain =
            App::FacingGain(emitter, facing, glm::vec3{std::sin(angle), 0.f, -std::cos(angle)} * kAway);
        CHECK(gain < last);
        CHECK(last - gain < 0.01f);
        last = gain;
    }
}

TEST_CASE("Passing through an emitter does not jump from its front to its back")
{
    constexpr float kStep = 0.01f;
    const glm::vec3 facing{0.f, 0.f, -1.f};
    AudioEmitter emitter;
    emitter.rearVolume = 0.f;
    CHECK(App::FacingGain(emitter, facing, glm::vec3{0.f}) == 1.f);

    float last = App::FacingGain(emitter, facing, {0.f, 0.f, -2.f});
    for (float z = -2.f; z <= 2.f; z += kStep)
    {
        const float gain = App::FacingGain(emitter, facing, {0.f, 0.f, z});
        CHECK(std::abs(gain - last) < 0.02f);
        last = gain;
        if (z < 0.f)
        {
            // Stepping up to its front never makes it quieter.
            CHECK(gain == doctest::Approx(1.f));
        }
    }
    CHECK(last == doctest::Approx(0.f));
}

TEST_CASE("A rearVolume or a facing no emitter should have still gives a loudness from 0 to 1")
{
    AudioEmitter emitter;
    for (const float rear : {-1.f, 0.f, 1.f, 5.f})
    {
        emitter.rearVolume = rear;
        for (const glm::vec3 &facing : {glm::vec3{0.f}, glm::vec3{0.f, 0.f, -1.f}, glm::vec3{0.f, 0.f, 1.f}})
        {
            INFO("rearVolume " << rear << " facing " << facing.z);
            const float gain = App::FacingGain(emitter, facing, {0.f, 0.f, 3.f});
            CHECK(gain >= 0.f);
            CHECK(gain <= 1.f);
        }
    }
}

TEST_CASE("A sound is quieter when its emitter faces away from the listener, on top of its distance")
{
    Stage stage;
    // Not at the origin, and turned, so that only the emitter's own facing counts.
    (void)stage.world.scene.Add<Runtime::AudioListener>(stage.Stand({100.0, 0.0, 0.0}, kFacingEast));
    const ECS::Entity body = stage.Stand({95.0, 0.0, 0.0}, kFacingEast);
    const ECS::Entity mouth = stage.Stand({0.0, 0.0, 0.0}, glm::quat{1.f, 0.f, 0.f, 0.f}, body);
    stage.Sound(mouth);
    AudioEmitter *emitter = stage.world.scene.Get<AudioEmitter>(mouth);
    emitter->falloff = Runtime::Falloff::Linear;
    emitter->minDistance = 1.f;
    emitter->maxDistance = 9.f;
    emitter->rearVolume = 0.2f;

    // Facing the listener, five metres off.
    stage.RunFrame();
    CHECK(stage.output.startedAt.at(stage.output.played.front())->gain == doctest::Approx(0.5f));

    // Turned side on, then away, by the parent it is on.
    stage.world.scene.GetMut<ECS::Transform>(body)->rotation = glm::quat{1.f, 0.f, 0.f, 0.f};
    stage.RunFrame();
    CHECK(stage.PlacementOf(mouth)->gain == doctest::Approx(0.3f));
    stage.world.scene.GetMut<ECS::Transform>(body)->rotation = glm::inverse(kFacingEast);
    stage.RunFrame();
    CHECK(stage.PlacementOf(mouth)->gain == doctest::Approx(0.1f));
}

TEST_CASE("An emitter 500 km from the origin is placed as exactly as one beside it")
{
    // A float is good to about 3 cm out here, so subtracting floats loses this offset.
    constexpr double kFar = 500'000.0;
    Stage stage;
    const ECS::Entity ears = stage.Stand({kFar + 0.01, 0.0, kFar});
    (void)stage.world.scene.Add<Runtime::AudioListener>(ears);
    const ECS::Entity cart = stage.Stand({kFar, 0.0, kFar});
    const ECS::Entity horn = stage.Stand({0.023, 0.0, -0.007}, glm::quat{1.f, 0.f, 0.f, 0.f}, cart);
    stage.Sound(horn);

    stage.RunFrame();
    CHECK(Near(stage.PlacementOf(horn)->position, {0.013f, 0.f, -0.007f}));
}

TEST_CASE("A world with no listener is heard from its active camera, as it is drawn")
{
    Stage stage;
    const ECS::Entity eye = stage.Stand({0.0, 0.0, 10.0});
    (void)stage.world.scene.Add<Runtime::Camera>(eye, Runtime::Camera{.isActive = true});
    const ECS::Entity horn = stage.Stand({0.0, 0.0, 7.0});
    stage.Sound(horn);

    stage.RunFrame();
    CHECK(Near(stage.PlacementOf(horn)->position, {0.f, 0.f, -3.f}));

    // Looked to the right between steps: what was ahead is now to the left.
    (void)stage.world.scene.Add<Runtime::CameraDrawPose>(eye, Runtime::CameraDrawPose{.rotation = kFacingEast});
    stage.RunFrame();
    CHECK(Near(stage.PlacementOf(horn)->position, {-3.f, 0.f, 0.f}));

    // A listener is heard from instead of the camera.
    const ECS::Entity ears = stage.Stand({0.0, 0.0, 8.0});
    (void)stage.world.scene.Add<Runtime::AudioListener>(ears);
    stage.RunFrame();
    CHECK(Near(stage.PlacementOf(horn)->position, {0.f, 0.f, -1.f}));

    // An inactive one is not.
    stage.world.scene.Get<Runtime::AudioListener>(ears)->isActive = false;
    stage.RunFrame();
    CHECK(Near(stage.PlacementOf(horn)->position, {-3.f, 0.f, 0.f}));
}

TEST_CASE("With two active listeners the first is heard from, and it is said once")
{
    const Tests::LogCapture log;
    Stage stage;
    (void)stage.world.scene.Add<Runtime::AudioListener>(stage.Stand({0.0, 0.0, 1.0}));
    (void)stage.world.scene.Add<Runtime::AudioListener>(stage.Stand({0.0, 0.0, 50.0}));
    const ECS::Entity horn = stage.Stand({0.0, 0.0, 0.0});
    stage.Sound(horn);

    stage.RunFrame();
    stage.RunFrame();
    CHECK(Near(stage.PlacementOf(horn)->position, {0.f, 0.f, -1.f}));
    CHECK(log.Count("AudioListener: more than one is active") == 1);
}

TEST_CASE("A sound is played as it is when it is in the ear, stands nowhere, or nothing hears it")
{
    Stage stage;
    const ECS::Entity horn = stage.Stand({0.0, 0.0, -2.0});
    stage.Sound(horn);
    stage.RunFrame();
    CHECK_FALSE(stage.PlacementOf(horn).has_value());

    (void)stage.world.scene.Add<Runtime::AudioListener>(stage.Stand({0.0, 0.0, 0.0}));
    const ECS::Entity nowhere = stage.world.scene.Create();
    stage.Sound(nowhere);
    stage.RunFrame();
    CHECK(stage.PlacementOf(horn).has_value());
    CHECK_FALSE(stage.PlacementOf(nowhere).has_value());

    // Changed in the inspector while it plays.
    stage.world.scene.Get<AudioEmitter>(horn)->space = Runtime::EmitterSpace::InEar;
    stage.RunFrame();
    CHECK_FALSE(stage.PlacementOf(horn).has_value());
}

TEST_CASE("An emitter a Ui system makes is heard from where it stands the same frame")
{
    Stage stage;
    (void)stage.world.scene.Add<Runtime::AudioListener>(stage.Stand({0.0, 0.0, 0.0}));
    ECS::Entity made = ECS::NullEntity;
    stage.world.systems.Register(App::SystemPhase::Ui, "Make",
                                 [&stage, &made](App::SystemContext &)
                                 {
                                     made = stage.Stand({4.0, 0.0, 0.0});
                                     stage.Sound(made);
                                 });

    const App::SystemContext ctx = stage.Context(stage.world);
    App::PoseWorld(stage.world);
    App::PresentWorld(ctx);
    CHECK(Near(stage.PlacementOf(made)->position, {4.f, 0.f, 0.f}));
}

TEST_CASE("An emitter carried past the listener is heard to move from one ear to the other")
{
    constexpr std::size_t kListenFrames = Audio::kSampleRate / 10;
    Stage stage;
    std::expected<std::unique_ptr<Audio::Mixer>, Audio::AudioError> mixer =
        Audio::Mixer::Create(Audio::BusLayout::Defaults());
    REQUIRE(mixer.has_value());
    (void)stage.world.scene.Add<Runtime::AudioListener>(stage.Stand({0.0, 0.0, 0.0}));
    const ECS::Entity cart = stage.Stand({-20.0, 0.0, 0.0});
    const ECS::Entity horn = stage.Stand({0.0, 0.0, -1.0}, glm::quat{1.f, 0.f, 0.f, 0.f}, cart);
    stage.Sound(horn);

    App::SystemContext ctx = stage.Context(stage.world);
    ctx.mixer = mixer->get();
    App::PlayWorldSounds(ctx);
    stage.world.events.Flush();
    const glm::vec2 before = EarLevels(**mixer, kListenFrames);
    REQUIRE(before.x > 0.f);
    CHECK(before.x > before.y * 10.f);

    stage.world.scene.GetMut<ECS::Transform>(cart)->position.x = 20.0;
    (*mixer)->Update();
    App::PlayWorldSounds(ctx);
    (void)EarLevels(**mixer, Audio::kVolumeRampFrames);
    const glm::vec2 after = EarLevels(**mixer, kListenFrames);
    CHECK(after.y > after.x * 10.f);
}

namespace
{

/// A frame a sound covers 34.3 metres in.
constexpr float kTenth = 0.1f;

/// A stage with a listener at the origin and a Simulated emitter so many metres
/// to its right, which nothing has asked to play yet.
struct SimulatedStage : Stage
{
    explicit SimulatedStage(double metres) : ears(Stand({0.0, 0.0, 0.0})), horn(Stand({metres, 0.0, 0.0}))
    {
        (void)world.scene.Add<Runtime::AudioListener>(ears);
        AudioEmitter emitter;
        emitter.clip = clip;
        emitter.space = Runtime::EmitterSpace::Simulated;
        emitter.maxDistance = 5000.f;
        (void)world.scene.Add<AudioEmitter>(horn, emitter);
    }

    AudioEmitter &Horn() { return *world.scene.Get<AudioEmitter>(horn); }

    void Play() { world.events.Push(App::PlaySound{.target = horn}); }
    void Stop() { world.events.Push(App::StopEmitter{.target = horn}); }

    /// Runs @p count frames of a tenth of a second.
    void RunTenths(std::int32_t count)
    {
        for (std::int32_t i = 0; i < count; ++i)
        {
            RunFrame(kTenth);
        }
    }

    ECS::Entity ears;
    ECS::Entity horn;
};

} // namespace

TEST_CASE("A simulated sound arrives once it has covered the distance, and an InWorld one at once")
{
    // Ten frames' travel, and a little.
    SimulatedStage stage{350.0};
    const ECS::Entity near = stage.Stand({350.0, 0.0, 0.0});
    stage.Sound(near);
    stage.Play();
    stage.RunFrame(kTenth);
    CHECK(stage.output.played.size() == 1);
    CHECK_FALSE(App::IsPlaying(stage.Horn()));

    stage.RunTenths(9);
    CHECK_FALSE(App::IsPlaying(stage.Horn()));
    stage.RunFrame(kTenth);
    CHECK(App::IsPlaying(stage.Horn()));

    // Once only.
    stage.output.finished.insert(stage.Horn().playing.front().index);
    stage.RunTenths(20);
    CHECK(stage.output.played.size() == 2);
}

TEST_CASE("A simulated sound a few metres away plays the frame it is asked for")
{
    SimulatedStage stage{5.0};
    stage.Play();
    stage.RunFrame(1.f / 60.f);
    CHECK(App::IsPlaying(stage.Horn()));
}

TEST_CASE("A simulated sound reaches a listener that comes to meet it sooner, from where it set out")
{
    SimulatedStage stage{350.0};
    stage.Play();
    stage.RunTenths(4);
    // The emitter leaving takes nothing with it.
    stage.world.scene.GetMut<ECS::Transform>(stage.horn)->position.x = 3000.0;
    stage.RunFrame(kTenth);
    CHECK_FALSE(App::IsPlaying(stage.Horn()));
    stage.world.scene.GetMut<ECS::Transform>(stage.ears)->position.x = 200.0;
    stage.RunFrame(kTenth);
    CHECK(App::IsPlaying(stage.Horn()));
}

TEST_CASE("Simulated sounds on their way count towards no limit, and each is answered as it arrives")
{
    for (const WhenFull whenFull : {WhenFull::ReplaceOldest, WhenFull::Drop})
    {
        INFO("whenFull " << static_cast<std::int32_t>(whenFull));
        SimulatedStage stage{350.0};
        stage.Horn().whenFull = whenFull;
        for (std::int32_t shot = 0; shot < 5; ++shot)
        {
            stage.Play();
            stage.RunFrame(kTenth);
        }
        CHECK(stage.output.calls.empty());
        CHECK(stage.output.stopped.empty());

        stage.RunTenths(20);
        // One plays at a time, as it would close by: the rest replace it, or are dropped.
        const bool replaces = whenFull == WhenFull::ReplaceOldest;
        CHECK(stage.output.played.size() == (replaces ? 5u : 1u));
        CHECK(stage.output.stopped.size() == (replaces ? 4u : 0u));
    }
}

TEST_CASE("A stop follows a simulated sound to the listener, so a short burst is heard whole")
{
    SimulatedStage stage{350.0};
    stage.Play();
    stage.RunTenths(3);
    stage.Stop();
    stage.RunTenths(8);
    CHECK(App::IsPlaying(stage.Horn()));
    CHECK(stage.output.stopped.empty());
    // As long after it as it was asked for.
    stage.RunTenths(2);
    CHECK(App::IsPlaying(stage.Horn()));
    stage.RunFrame(kTenth);
    CHECK_FALSE(App::IsPlaying(stage.Horn()));
    CHECK(stage.output.stopped.size() == 1);
}

TEST_CASE("A stop asked for nearer than its play does not overtake it")
{
    SimulatedStage stage{350.0};
    stage.Play();
    stage.RunFrame(kTenth);
    stage.world.scene.GetMut<ECS::Transform>(stage.horn)->position.x = 1.0;
    stage.Stop();
    stage.RunTenths(20);
    CHECK(stage.output.played.size() == 1);
    CHECK_FALSE(App::IsPlaying(stage.Horn()));
}

TEST_CASE("A paused simulated emitter's sounds wait where they are")
{
    SimulatedStage stage{350.0};
    stage.Play();
    stage.RunTenths(5);
    stage.world.paused = true;
    stage.RunTenths(30);
    CHECK(stage.output.played.empty());
    stage.world.paused = false;
    stage.RunTenths(5);
    CHECK(stage.output.played.empty());
    stage.RunFrame(kTenth);
    CHECK(stage.output.played.size() == 1);
}

TEST_CASE("Simulated sounds are not held back when nobody is there to hear them, or their emitter is nowhere")
{
    SimulatedStage unheard{350.0};
    unheard.world.scene.Get<Runtime::AudioListener>(unheard.ears)->isActive = false;
    unheard.Play();
    unheard.RunFrame(kTenth);
    CHECK(App::IsPlaying(unheard.Horn()));

    SimulatedStage nowhere{350.0};
    const ECS::Entity bare = nowhere.Emitter();
    nowhere.world.scene.Get<AudioEmitter>(bare)->space = Runtime::EmitterSpace::Simulated;
    nowhere.world.events.Push(App::PlaySound{.target = bare});
    nowhere.RunFrame(kTenth);
    CHECK(App::IsPlaying(*nowhere.world.scene.Get<AudioEmitter>(bare)));
}

TEST_CASE("An emitter that is no longer Simulated is answered at once, and keeps nothing of it")
{
    SimulatedStage stage{350.0};
    stage.Play();
    stage.RunFrame(kTenth);
    REQUIRE(stage.world.scene.Has<App::TravellingSounds>(stage.horn));

    stage.Horn().space = Runtime::EmitterSpace::InWorld;
    stage.RunFrame(kTenth);
    CHECK(App::IsPlaying(stage.Horn()));
    CHECK_FALSE(stage.world.scene.Has<App::TravellingSounds>(stage.horn));
    CHECK(stage.PlacementOf(stage.horn)->cutoff == Audio::kNoCutoff);
}

TEST_CASE("A destroyed emitter's sound is never heard, though it was on its way")
{
    SimulatedStage stage{350.0};
    stage.Play();
    stage.RunFrame(kTenth);
    stage.world.scene.Destroy(stage.horn);
    stage.world.scene.FlushDestroyed();
    stage.RunTenths(20);
    CHECK(stage.output.played.empty());
}

TEST_CASE("Only a simulated sound is dulled, from its first buffer and by how far away it is")
{
    SimulatedStage stage{50.0};
    const ECS::Entity plain = stage.Stand({50.0, 0.0, 0.0});
    stage.Sound(plain);
    const ECS::Entity inEar = stage.Emitter();
    stage.world.events.Push(App::PlaySound{.target = inEar});
    stage.Play();
    stage.RunTenths(2);

    CHECK(stage.PlacementOf(plain)->cutoff == Audio::kNoCutoff);
    CHECK_FALSE(stage.PlacementOf(inEar).has_value());
    const std::uint32_t sound = stage.Horn().playing.front().index;
    CHECK(stage.output.startedAt.at(sound)->cutoff == doctest::Approx(App::AirCutoff(50.f)));

    stage.world.scene.GetMut<ECS::Transform>(stage.horn)->position.x = 800.0;
    stage.RunFrame(kTenth);
    CHECK(stage.PlacementOf(stage.horn)->cutoff == doctest::Approx(App::AirCutoff(800.f)));
}

TEST_CASE("Air dulls a sound from lower down the further it comes, and one at the listener not at all")
{
    // The highest pitch anybody hears (Hz).
    constexpr float kHighest = 20'000.f;
    CHECK(App::AirCutoff(0.f) > kHighest);
    CHECK(App::AirCutoff(5.f) > kHighest);
    CHECK(App::AirCutoff(50.f) == doctest::Approx(10'559.f).epsilon(0.01));
    CHECK(App::AirCutoff(800.f) == doctest::Approx(1'516.f).epsilon(0.01));
    CHECK(App::AirCutoff(1e6f) > 0.f);
}

TEST_CASE("A simulated emitter always has doppler and Natural falloff, whatever it says")
{
    SimulatedStage stage{50.0};
    stage.Horn().falloff = Runtime::Falloff::Linear;
    stage.Horn().minDistance = 5.f;
    stage.Play();
    stage.RunTenths(2);
    stage.world.scene.GetMut<ECS::Transform>(stage.horn)->position.x += 2.0;
    stage.RunFrame(kTenth);
    const std::optional<Audio::SoundPlacement> placement = stage.PlacementOf(stage.horn);
    CHECK(placement->velocity.x == doctest::Approx(20.f));

    AudioEmitter natural;
    natural.minDistance = 5.f;
    natural.maxDistance = stage.Horn().maxDistance;
    CHECK(placement->gain == doctest::Approx(App::DistanceGain(natural, 52.f)));
}

namespace
{

/// A sixtieth of a second.
constexpr float kFrame = 1.f / 60.f;

/// The biggest change in loudness between two frames that still sounds smooth (dB).
constexpr float kSmoothStep = 0.75f;

/// A wall @p height metres high, @p x metres to the listener's right.
void AddWall(SimulatedStage &stage, double x, double height)
{
    const ECS::Entity wall = stage.Stand({x, 0.5 * height, 0.0});
    Physics::Collider *collider = stage.world.scene.Add<Physics::Collider>(wall);
    collider->halfExtents = {0.1f, static_cast<float>(0.5 * height), 50.f};
    stage.world.physics.Reconcile();
}

} // namespace

TEST_CASE("A simulated sound behind a wall is muffled from its first buffer, and an InWorld one is not")
{
    SimulatedStage stage{50.0};
    AddWall(stage, 25.0, 40.0);
    const ECS::Entity plain = stage.Stand({50.0, 0.0, 0.0});
    stage.Sound(plain);
    stage.Play();
    stage.RunTenths(2);

    AudioEmitter natural;
    natural.maxDistance = stage.Horn().maxDistance;
    const App::ShadowLoss loss = App::LossOf(1.f);
    const std::uint32_t sound = stage.Horn().playing.front().index;
    const std::optional<Audio::SoundPlacement> &start = stage.output.startedAt.at(sound);
    CHECK(start->gain == doctest::Approx(App::DistanceGain(natural, 50.f) * loss.gain));
    // Duller than either the air or the wall leaves it alone.
    CHECK(start->cutoff < std::min(App::AirCutoff(50.f), loss.cutoff));
    CHECK(start->cutoff > 0.5f * std::min(App::AirCutoff(50.f), loss.cutoff));

    AudioEmitter near;
    CHECK(stage.PlacementOf(plain)->gain == doctest::Approx(App::DistanceGain(near, 50.f)));
    CHECK(stage.PlacementOf(plain)->cutoff == Audio::kNoCutoff);
}

TEST_CASE("Walking into a wall's shadow and out again changes a simulated sound smoothly")
{
    SimulatedStage stage{40.0};
    AddWall(stage, 20.0, 6.0);
    stage.Horn().options.Set(EmitterOption::Looping);
    stage.world.scene.GetMut<ECS::Transform>(stage.ears)->position.y = 12.0;
    stage.Play();
    stage.RunTenths(2);
    REQUIRE(stage.world.scene.Get<App::SoundShadow>(stage.horn)->heard == 0.f);

    // Down five metres a second to well below the top of it, then back up.
    constexpr std::int32_t kFramesDown = 144;
    float last = stage.PlacementOf(stage.horn)->gain;
    float quietest = last;
    for (std::int32_t frame = 0; frame < 2 * kFramesDown; ++frame)
    {
        stage.world.scene.GetMut<ECS::Transform>(stage.ears)->position.y += (frame < kFramesDown ? -5.0 : 5.0) / 60.0;
        stage.RunFrame(kFrame);
        const float gain = stage.PlacementOf(stage.horn)->gain;
        INFO("frame " << frame);
        CHECK(std::abs(20.f * std::log10(gain / last)) < kSmoothStep);
        quietest = std::min(quietest, gain);
        last = gain;
    }
    CHECK(quietest < 0.5f * last);
}

TEST_CASE("Walking round the end of a tall wall changes a simulated sound smoothly, over a few metres")
{
    SimulatedStage stage{40.0};
    AddWall(stage, 20.0, 80.0);
    stage.Horn().options.Set(EmitterOption::Looping);
    // The wall ends 50 metres along, and the sound is on a line with its end.
    stage.world.scene.GetMut<ECS::Transform>(stage.horn)->position.z = 50.0;
    stage.world.scene.GetMut<ECS::Transform>(stage.ears)->position.z = 55.0;
    stage.Play();
    stage.RunTenths(2);
    REQUIRE(stage.world.scene.Get<App::SoundShadow>(stage.horn)->heard == 0.f);

    // Five metres a second, for ten metres.
    constexpr std::int32_t kWalkFrames = 120;
    // A metre and a half of it past the end, where it is still well short of its quietest.
    constexpr std::int32_t kFramesToEdge = 78;
    const float open = stage.PlacementOf(stage.horn)->gain;
    float last = open;
    for (std::int32_t frame = 0; frame < kWalkFrames; ++frame)
    {
        stage.world.scene.GetMut<ECS::Transform>(stage.ears)->position.z -= 5.0 / 60.0;
        stage.RunFrame(kFrame);
        const float gain = stage.PlacementOf(stage.horn)->gain;
        INFO("frame " << frame);
        CHECK(std::abs(20.f * std::log10(gain / last)) < kSmoothStep);
        if (frame == kFramesToEdge)
        {
            CHECK(gain > 0.7f * open);
        }
        last = gain;
    }
    CHECK(last < 0.7f * open);
}

TEST_CASE("A sound that starts after its emitter went behind a wall starts muffled")
{
    SimulatedStage stage{30.0};
    AddWall(stage, 50.0, 40.0);
    stage.Play();
    stage.RunTenths(2);
    stage.output.finished.insert(stage.Horn().playing.front().index);
    stage.RunTenths(2);
    REQUIRE(stage.Horn().playing.empty());

    stage.world.scene.GetMut<ECS::Transform>(stage.horn)->position.x = 60.0;
    stage.Play();
    stage.RunTenths(1);
    CHECK(stage.world.scene.Get<App::SoundShadow>(stage.horn)->heard == 1.f);
}

TEST_CASE("Many simulated sounds at once are all muffled at once, and share the rays of later frames")
{
    // More than there are rays to measure whole in one frame.
    constexpr std::int32_t kSounds = 64;
    SimulatedStage stage{30.0};
    AddWall(stage, 20.0, 3.0);
    std::vector<ECS::Entity> horns;
    for (std::int32_t i = 0; i < kSounds; ++i)
    {
        const ECS::Entity horn = stage.Stand({30.0, 0.0, static_cast<double>(i - kSounds / 2)});
        (void)stage.world.scene.Add<AudioEmitter>(horn, stage.Horn());
        stage.world.events.Push(App::PlaySound{.target = horn});
        horns.push_back(horn);
    }
    stage.RunFrame(kFrame);
    for (const ECS::Entity horn : horns)
    {
        const App::SoundShadow *shadow = stage.world.scene.Get<App::SoundShadow>(horn);
        REQUIRE(shadow != nullptr);
        REQUIRE(shadow->heard.has_value());
        CHECK(*shadow->heard > 0.f);
    }

    // Those guessed at first are measured in the frames that follow, ahead of any
    // that already were.
    constexpr std::int32_t kCatchUpFrames = 14;
    for (std::int32_t frame = 0; frame < kCatchUpFrames; ++frame)
    {
        stage.RunFrame(kFrame);
    }
    for (const ECS::Entity horn : horns)
    {
        CHECK(stage.world.scene.Get<App::SoundShadow>(horn)->measured < 1.f);
    }

    stage.RunTenths(40);
    for (const ECS::Entity horn : horns)
    {
        const App::SoundShadow *shadow = stage.world.scene.Get<App::SoundShadow>(horn);
        CHECK(*shadow->heard == doctest::Approx(shadow->measured).epsilon(0.01));
    }
}

TEST_CASE("When every sound is due at once a new one goes first, then the one that has waited longest")
{
    constexpr std::int32_t kSounds = 32;
    // Longer than a sound goes between measurements, so every frame all are due.
    constexpr float kLongFrame = 0.3f;
    // Enough of them for each sound to have had a turn, and half as many again.
    constexpr std::int32_t kFrames = 12;
    SimulatedStage stage{30.0};
    AddWall(stage, 20.0, 3.0);
    stage.Horn().options.Set(EmitterOption::Looping);
    std::vector<ECS::Entity> horns;
    for (std::int32_t i = 0; i < kSounds; ++i)
    {
        horns.push_back(stage.Stand({30.0, 0.0, static_cast<double>(i - kSounds / 2)}));
        (void)stage.world.scene.Add<AudioEmitter>(horns.back(), stage.Horn());
        stage.world.events.Push(App::PlaySound{.target = horns.back()});
    }
    for (std::int32_t frame = 0; frame < kFrames; ++frame)
    {
        stage.RunFrame(kLongFrame);
    }
    for (const ECS::Entity horn : horns)
    {
        CHECK(stage.world.scene.Get<App::SoundShadow>(horn)->age < 0.75f * kLongFrame * static_cast<float>(kFrames));
    }

    const ECS::Entity late = stage.Stand({30.0, 0.0, 0.0});
    (void)stage.world.scene.Add<AudioEmitter>(late, stage.Horn());
    stage.world.events.Push(App::PlaySound{.target = late});
    stage.RunFrame(kLongFrame);
    CHECK(stage.world.scene.Get<App::SoundShadow>(late)->heard.has_value());
}

TEST_CASE("A silent simulated emitter casts nothing, and one that is no longer Simulated is not muffled")
{
    SimulatedStage stage{30.0};
    AddWall(stage, 20.0, 40.0);
    stage.RunTenths(3);
    CHECK_FALSE(stage.world.scene.Has<App::SoundShadow>(stage.horn));

    stage.Horn().options.Set(EmitterOption::Looping);
    stage.Play();
    stage.RunTenths(2);
    REQUIRE(stage.world.scene.Has<App::SoundShadow>(stage.horn));
    stage.Horn().space = Runtime::EmitterSpace::InWorld;
    stage.RunTenths(1);
    CHECK_FALSE(stage.world.scene.Has<App::SoundShadow>(stage.horn));
    CHECK(stage.PlacementOf(stage.horn)->gain == doctest::Approx(App::DistanceGain(stage.Horn(), 30.f)));
}

namespace
{

using MovieClock = Movie::MoviePlayer::Clock;

constexpr Mondrian::TextureId kScreen{7};

/// How long the decoding thread is given before a test fails. Far more than it
/// takes, for a machine running every other test at once.
constexpr std::chrono::seconds kPatience{20};

/// How far into a movie a sound may start from where it should (s): these tests
/// read the real clock, on a machine running every other test at once.
constexpr double kStartTolerance = 1.0;

/// How long ago the movie's first picture was up. Far longer than a test takes.
constexpr std::chrono::seconds kShownFor{100};

/// A simulated stage with a movie, whose sound is loaded, and the entity at the
/// horn's place has it for its clip.
struct MovieStage : SimulatedStage
{
    explicit MovieStage(double metres = 1.0) : SimulatedStage(metres)
    {
        std::ifstream file(std::filesystem::path{ASSISI_MOVIE_FIXTURE_DIR} / "tone.mpg", std::ios::binary);
        const std::vector<char> chars{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
        std::expected<Movie::MovieFile, Core::AssetError> read = Movie::ReadMovie(std::as_bytes(std::span{chars}));
        REQUIRE(read.has_value());
        store.Provide<Audio::PcmClip>(film, std::make_shared<const Audio::PcmClip>(Movie::DecodeSound(*read).value()));
        movies.Add(kScreen, film, std::make_shared<const Movie::MovieFile>(std::move(*read)));
        Horn().clip = film;
        Horn().space = Runtime::EmitterSpace::InWorld;
    }

    /// One frame of the whole application: the world's sounds, then the UI's movies.
    void Frame(float dt = 0.f)
    {
        output.held.clear();
        App::SystemContext ctx = Context(world);
        ctx.dt = dt;
        ctx.movies = &movies;
        App::PlayWorldSounds(ctx);
        world.events.Flush();
        if (shown)
        {
            Mondrian::DrawList list;
            list.Quad(Mondrian::Rect{.x = 0.f, .y = 0.f, .width = 1.f, .height = 1.f})
                .Texture(kScreen, Mondrian::Rect{.x = 0.f, .y = 0.f, .width = 1.f, .height = 1.f});
            list.Finalize();
            movies.NoteDrawn(list);
        }
        movies.Update(startedAt, &output);
    }

    /// Shows the movie on a screen, as if its first picture had been up for kShownFor.
    void Show()
    {
        shown = true;
        startedAt = MovieClock::now() - kShownFor;
        const MovieClock::time_point giveUp = MovieClock::now() + kPatience;
        while (!movies.PositionOf(film, startedAt) && MovieClock::now() < giveUp)
        {
            Frame();
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        REQUIRE(movies.PositionOf(film, startedAt).has_value());
    }

    /// The one sound @p emitter plays, started where the picture is.
    std::uint32_t InTime(const AudioEmitter &emitter)
    {
        REQUIRE(emitter.playing.size() == 1);
        const std::uint32_t sound = emitter.playing.front().index;
        CHECK(std::abs(output.starts.at(sound) - static_cast<double>(kShownFor.count())) < kStartTolerance);
        CHECK(output.loops.at(sound));
        return sound;
    }

    const Core::AssetId film = Core::DerivedAssetId("ui/film.mpg");
    App::UiMovies movies{[](Mondrian::TextureId, const Image::DecodedImage &) {}};
    MovieClock::time_point startedAt;
    bool shown = false;
};

} // namespace

TEST_CASE("An emitter whose clip is a movie plays it from where the picture is, for as long as a screen shows it")
{
    MovieStage stage;
    stage.Frame();
    CHECK(stage.output.played.empty());

    stage.Show();
    stage.Frame();
    const std::uint32_t sound = stage.InTime(stage.Horn());
    CHECK(stage.PlacementOf(stage.horn)->position.x == doctest::Approx(1.f));
    // Nothing on the Music bus, which would be a second sound.
    stage.Frame();
    CHECK(stage.output.played == std::vector<std::uint32_t>{sound});

    stage.shown = false;
    stage.Frame();
    stage.Frame();
    CHECK(stage.output.stopped == std::vector<std::uint32_t>{sound});
    CHECK_FALSE(App::IsPlaying(stage.Horn()));
}

TEST_CASE("Two emitters play one movie, and one that comes late starts where the picture is")
{
    MovieStage stage;
    stage.Show();
    stage.Frame();
    const ECS::Entity late = stage.Emitter();
    stage.world.scene.GetMut<AudioEmitter>(late)->clip = stage.film;
    stage.Frame();
    CHECK(stage.InTime(stage.Horn()) != stage.InTime(*stage.world.scene.Get<AudioEmitter>(late)));
}

TEST_CASE("A movie's sound goes to the music bus when its last emitter does, and leaves it for a new one")
{
    MovieStage stage;
    stage.Show();
    stage.Frame();
    stage.Horn().clip = {};
    stage.Frame();
    CHECK_FALSE(App::IsPlaying(stage.Horn()));
    CHECK(stage.output.played.size() == 2);

    stage.Horn().clip = stage.film;
    stage.Frame();
    CHECK(stage.output.stopped.size() == 2);
    (void)stage.InTime(stage.Horn());
}

TEST_CASE("An emitter playing a movie answers its events, and starts again where the picture is")
{
    MovieStage stage;
    stage.Show();
    stage.Frame();
    const std::uint32_t first = stage.InTime(stage.Horn());

    stage.Stop();
    stage.Frame();
    stage.Frame();
    CHECK_FALSE(App::IsPlaying(stage.Horn()));
    // Stopped for good, and not handed to the Music bus.
    CHECK(stage.output.played.size() == 1);
    stage.world.events.Push(App::PauseEmitter{.target = stage.horn});
    stage.Frame();
    stage.world.events.Push(App::ResumeEmitter{.target = stage.horn});
    stage.Frame();
    CHECK_FALSE(App::IsPlaying(stage.Horn()));

    stage.Play();
    stage.Frame();
    const std::uint32_t second = stage.InTime(stage.Horn());
    CHECK(second != first);

    stage.world.events.Push(App::PauseEmitter{.target = stage.horn});
    stage.Frame();
    CHECK(stage.output.paused.contains(second));
    stage.world.events.Push(App::ResumeEmitter{.target = stage.horn});
    stage.Frame();
    const std::uint32_t third = stage.InTime(stage.Horn());
    CHECK(third != second);
    CHECK_FALSE(stage.output.paused.contains(third));

    // One that is not paused is not started again.
    stage.world.events.Push(App::ResumeEmitter{.target = stage.horn});
    stage.Frame();
    CHECK(stage.InTime(stage.Horn()) == third);
}

TEST_CASE("A movie no screen shows plays on an emitter as any clip does, and restarts with the picture")
{
    MovieStage stage;
    stage.Play();
    stage.Frame();
    REQUIRE(stage.Horn().playing.size() == 1);
    const std::uint32_t alone = stage.Horn().playing.front().index;
    CHECK(stage.output.starts.at(alone) == 0.0);
    CHECK_FALSE(stage.output.loops.at(alone));

    stage.Show();
    stage.Frame();
    CHECK(stage.InTime(stage.Horn()) != alone);
    CHECK(stage.output.stopped == std::vector<std::uint32_t>{alone});
}

TEST_CASE("A movie whose sound loads after its picture is up is joined then, even by an emitter that queues nothing")
{
    MovieStage stage;
    const std::shared_ptr<const Audio::PcmClip> sound = stage.store.Resolve<Audio::PcmClip>(stage.film);
    stage.store.Forget(stage.film);
    stage.Horn().maxQueuedRequests = 0;
    stage.Show();
    stage.Frame();
    CHECK(stage.output.played.empty());

    stage.store.Provide<Audio::PcmClip>(stage.film, sound);
    stage.Frame();
    (void)stage.InTime(stage.Horn());
}

TEST_CASE("A simulated emitter's movie is as far behind its picture as its sound takes to arrive")
{
    // Three seconds away.
    MovieStage stage{3.0 * static_cast<double>(Audio::kSpeedOfSound)};
    stage.Horn().space = Runtime::EmitterSpace::Simulated;
    stage.Show();
    for (std::int32_t i = 0; i < 29; ++i)
    {
        stage.Frame(kTenth);
    }
    CHECK(stage.output.played.empty());
    stage.Frame(kTenth);
    stage.Frame(kTenth);
    REQUIRE(stage.Horn().playing.size() == 1);
    const double start = stage.output.starts.at(stage.Horn().playing.front().index);
    CHECK(std::abs(start - static_cast<double>(kShownFor.count() - 3)) < kStartTolerance);
}
