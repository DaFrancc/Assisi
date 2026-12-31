/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/App/AudioSystems.hpp>

#include <Assisi/App/SceneCamera.hpp>
#include <Assisi/App/SimulatedSounds.hpp>
#include <Assisi/App/SoundShadows.hpp>
#include <Assisi/App/SystemRegistry.hpp>
#include <Assisi/App/UiMovies.hpp>
#include <Assisi/App/World.hpp>
#include <Assisi/Audio/AudioError.hpp>
#include <Assisi/Audio/Mixer.hpp>
#include <Assisi/Core/AssetStore.hpp>
#include <Assisi/Core/Logger.hpp>
#include <Assisi/ECS/Hierarchy.hpp>
#include <Assisi/ECS/Scene.hpp>
#include <Assisi/ECS/WorldMatrix.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Math/Matrix.hpp>
#include <Assisi/Runtime/AudioListener.hpp>
#include <Assisi/Runtime/Camera.hpp>

#include <algorithm>
#include <cstdint>
#include <expected>
#include <string_view>
#include <utility>

namespace Assisi::App
{

namespace
{

/// The fewest sounds an emitter plays at once, whatever its field says: an
/// emitter that could play none would only ever drop or queue.
constexpr std::uint32_t kMinConcurrentSounds = 1;

/// The fastest anything counts as moving (m/s). What covers more ground in a frame
/// was put somewhere else, and heard as motion would squeal for that frame.
constexpr float kFastestMotion = Audio::kSpeedOfSound;

std::uint32_t Capacity(const Runtime::AudioEmitter &emitter)
{
    return std::max(emitter.maxConcurrentSounds, kMinConcurrentSounds);
}

/// Whether an emitter's sounds are heard from where its entity is.
bool IsPlaced(Runtime::EmitterSpace space)
{
    switch (space)
    {
    case Runtime::EmitterSpace::InWorld:
    case Runtime::EmitterSpace::Simulated:
        return true;
    case Runtime::EmitterSpace::InEar:
    case Runtime::EmitterSpace::Count_:
        break;
    }
    return false;
}

bool HasDoppler(const Runtime::AudioEmitter &emitter)
{
    return emitter.space == Runtime::EmitterSpace::Simulated || emitter.options.Has(Runtime::EmitterOption::Doppler);
}

Runtime::Falloff FalloffOf(const Runtime::AudioEmitter &emitter)
{
    return emitter.space == Runtime::EmitterSpace::Simulated ? Runtime::Falloff::Natural : emitter.falloff;
}

/// Logs why @p emitter cannot play, the first time only.
void WarnOnce(Runtime::AudioEmitter &emitter, std::string_view why)
{
    if (!emitter.state.Has(Runtime::EmitterState::Warned))
    {
        emitter.state.Set(Runtime::EmitterState::Warned);
        Core::Log::Warn("AudioEmitter: cannot play a sound on bus '{}' ({}).", emitter.bus.View(), why);
    }
}

/// Starts @p clip on @p emitter, set up as the emitter says. False when it could not.
bool StartSound(Runtime::AudioEmitter &emitter, std::shared_ptr<const Audio::PcmClip> clip, Audio::SoundOutput &output)
{
    const std::optional<Audio::BusId> bus = output.FindBus(emitter.bus.View());
    if (!bus)
    {
        WarnOnce(emitter, "the mixer has no bus by that name");
        return false;
    }
    const std::expected<Audio::SoundHandle, Audio::AudioError> claimed = output.Claim(std::move(clip), *bus);
    if (!claimed)
    {
        WarnOnce(emitter, Audio::ToString(claimed.error()));
        return false;
    }
    const Audio::SoundHandle sound = *claimed;
    output.SetVolume(sound, emitter.volume);
    // A movie starts over when it ends, and its sound with it.
    output.SetLooping(sound, emitter.options.Has(Runtime::EmitterOption::Looping) || !emitter.movie.IsNil());
    output.SetStart(sound, emitter.startAt);
    output.SetPlacement(sound, emitter.placement);
    if (IsPaused(emitter))
    {
        output.Pause(sound);
    }
    output.Play(sound);
    emitter.playing.push_back(sound);
    return true;
}

/// Waits for a slot, unless the queue is full.
void Enqueue(Runtime::AudioEmitter &emitter)
{
    if (emitter.queued < emitter.maxQueuedRequests)
    {
        ++emitter.queued;
    }
}

/// The target's emitter, or null, logged, when the event names no entity or one
/// with no emitter. @p event names the event for the log.
Runtime::AudioEmitter *EmitterOf(World &world, ECS::Entity target, std::string_view event)
{
    if (!target)
    {
        Core::Log::Warn("{}: names no entity, so no emitter answers it.", event);
        return nullptr;
    }
    Runtime::AudioEmitter *emitter =
        world.scene.IsAlive(target) ? world.scene.Get<Runtime::AudioEmitter>(target) : nullptr;
    if (emitter == nullptr)
    {
        Core::Log::Warn("{}: entity [{}:{}] has no AudioEmitter.", event, target.index, target.generation);
    }
    return emitter;
}

std::shared_ptr<const Audio::PcmClip> ClipOf(const Runtime::AudioEmitter &emitter, Core::AssetStore *assets)
{
    return assets != nullptr ? assets->Resolve<Audio::PcmClip>(emitter.clip) : nullptr;
}

/// The entity a world is heard from, and where it stands and faces.
struct Listener
{
    ECS::WorldMatrix world;
    ECS::Entity entity;
};

/// What a world keeps of its listener from one frame to the next.
struct ListenerMemory
{
    /// Where it was last frame. Empty when nothing was placed then.
    std::optional<glm::dvec3> position;
    ECS::Entity entity = ECS::NullEntity;
    bool warnedOfSeveral = false;
};

/// The first active AudioListener, or the active camera when there is none.
std::optional<Listener> FindListener(ECS::Scene &scene, ListenerMemory &memory)
{
    std::optional<Listener> found;
    for (auto [entity, listener] : scene.Query<Runtime::AudioListener>())
    {
        const std::optional<ECS::WorldMatrix> world = listener.isActive ? ViewpointOf(scene, entity) : std::nullopt;
        if (!world)
        {
            continue;
        }
        if (!found)
        {
            found = Listener{.world = *world, .entity = entity};
        }
        else if (!memory.warnedOfSeveral)
        {
            memory.warnedOfSeveral = true;
            Core::Log::Warn("AudioListener: more than one is active; hearing from the first one found. Clear "
                            "isActive on the others.");
        }
    }
    if (found)
    {
        return found;
    }
    if (const std::optional<SceneView> view = ActiveSceneCamera(scene))
    {
        return Listener{.world = view->world, .entity = view->entity};
    }
    return std::nullopt;
}

/// How fast something now at @p now moves (m/s), having been at @p last a frame
/// of @p dt ago. Still when it was nowhere last frame, or jumped here from there.
glm::vec3 VelocitySince(const std::optional<glm::dvec3> &last, const glm::dvec3 &now, float dt)
{
    if (!last || dt <= 0.f)
    {
        return glm::vec3{0.f};
    }
    const glm::vec3 velocity = glm::vec3(now - *last) / dt;
    return glm::length(velocity) <= kFastestMotion ? velocity : glm::vec3{0.f};
}

/// Works out where every emitter's sounds are heard from this frame.
/// @return where the listener is, or nothing when there is none or no emitter needs one.
std::optional<glm::dvec3> PlaceEmitters(const SystemContext &ctx)
{
    ECS::Scene &scene = ctx.world.scene;
    ListenerMemory &memory = ctx.world.resources.Get<ListenerMemory>();

    bool anyPlaced = false;
    for (auto [entity, emitter] : scene.Query<Mut<Runtime::AudioEmitter>>())
    {
        emitter.placement.reset();
        if (IsPlaced(emitter.space) && scene.Has<ECS::WorldMatrix>(entity))
        {
            anyPlaced = true;
        }
        else
        {
            emitter.lastPosition.reset();
        }
    }
    if (!anyPlaced)
    {
        memory.position.reset();
        return std::nullopt;
    }

    // What the Ui systems made or moved has not been placed since; an emitter
    // just made would be heard from the world's origin.
    ctx.world.propagationTick = ECS::PropagateTransforms(scene, ctx.world.propagationTick);

    const std::optional<Listener> listener = FindListener(scene, memory);
    glm::dvec3 origin{0.0};
    glm::vec3 listenerVelocity{0.f};
    glm::mat3 toListener{1.f};
    if (listener)
    {
        origin = ECS::WorldPositionOf(listener->world);
        // A change of listener is a cut, not motion.
        if (listener->entity == memory.entity)
        {
            listenerVelocity = VelocitySince(memory.position, origin, ctx.dt);
        }
        toListener = glm::mat3(Runtime::ViewMatrix(ECS::MatrixFrom(listener->world, origin)));
        memory.position = origin;
        memory.entity = listener->entity;
    }
    else
    {
        memory.position.reset();
    }

    for (auto [entity, emitter] : scene.Query<Mut<Runtime::AudioEmitter>>())
    {
        const ECS::WorldMatrix *world = scene.Get<ECS::WorldMatrix>(entity);
        if (!IsPlaced(emitter.space) || world == nullptr)
        {
            continue;
        }
        const glm::dvec3 position = ECS::WorldPositionOf(*world);
        const glm::vec3 velocity = VelocitySince(emitter.lastPosition, position, ctx.dt) - listenerVelocity;
        emitter.lastPosition = position;
        if (listener)
        {
            // Subtracted as doubles: a float holds the difference, not the positions.
            const glm::vec3 offset{position - origin};
            const glm::vec3 facing = -Math::ColumnOf(world->inCell, Math::MatrixColumn::Back);
            const float gain = DistanceGain(emitter, glm::length(offset)) * FacingGain(emitter, facing, -offset);
            emitter.placement =
                Audio::SoundPlacement{.position = toListener * offset,
                                      .velocity = HasDoppler(emitter) ? toListener * velocity : glm::vec3{0.f},
                                      .gain = gain};
        }
    }
    return memory.position;
}

/// Asks @p entity's emitter to play or stop, as an event does.
void Ask(const SystemContext &ctx, ECS::Entity entity, Runtime::AudioEmitter &emitter, SoundRequest request)
{
    if (emitter.space == Runtime::EmitterSpace::Simulated)
    {
        SendRequest(ctx, entity, emitter, request);
    }
    else if (request == SoundRequest::Stop)
    {
        StopAll(emitter, *ctx.mixer);
    }
    else
    {
        RequestPlay(emitter, ClipOf(emitter, ctx.assets), *ctx.mixer);
    }
}

/// How long what @p emitter plays takes to reach the listener (s).
double DelayOf(const Runtime::AudioEmitter &emitter)
{
    return emitter.space == Runtime::EmitterSpace::Simulated && emitter.placement
               ? static_cast<double>(glm::length(emitter.placement->position) / Audio::kSpeedOfSound)
               : 0.0;
}

/// Starts and stops the emitters whose clips are movies with their pictures, and
/// says where in them a sound started this frame begins.
void KeepToMovies(const SystemContext &ctx)
{
    if (ctx.movies == nullptr)
    {
        return;
    }
    // Collected first: asking a Simulated emitter can add a component to it,
    // which can move what a query walks.
    std::vector<ECS::Entity> changed;
    for (auto [entity, emitter] : ctx.world.scene.Query<Mut<Runtime::AudioEmitter>>())
    {
        const std::shared_ptr<const Audio::PcmClip> clip = ClipOf(emitter, ctx.assets);
        ctx.movies->NoteEmitter(emitter.clip, clip);
        const std::optional<double> position = ctx.movies->PositionOf(emitter.clip, Movie::MoviePlayer::Clock::now());
        // What reaches the listener now left the emitter a while ago.
        emitter.startAt = position ? *position - DelayOf(emitter) : 0.0;
        const Core::AssetId movie = position && clip != nullptr ? emitter.clip : Core::AssetId{};
        if (movie != emitter.movie)
        {
            emitter.movie = movie;
            changed.push_back(entity);
        }
    }
    for (const ECS::Entity entity : changed)
    {
        Runtime::AudioEmitter &emitter = *ctx.world.scene.GetMut<Runtime::AudioEmitter>(entity);
        Ask(ctx, entity, emitter, SoundRequest::Stop);
        if (!emitter.movie.IsNil())
        {
            Ask(ctx, entity, emitter, SoundRequest::Play);
        }
    }
}

} // namespace

bool IsPlaying(const Runtime::AudioEmitter &emitter)
{
    return !emitter.playing.empty();
}

bool IsPaused(const Runtime::AudioEmitter &emitter)
{
    return emitter.state.Has(Runtime::EmitterState::PausedByRequest) ||
           emitter.state.Has(Runtime::EmitterState::PausedByWorld);
}

std::optional<ECS::Entity> FindDefaultEmitter(World &world)
{
    std::optional<ECS::Entity> found;
    std::uint32_t count = 0;
    for (auto [entity, tag] : world.scene.Query<Runtime::DefaultEmitter>())
    {
        (void)tag;
        found = entity;
        ++count;
    }
    if (count == 0)
    {
        Core::Log::Warn("FindDefaultEmitter: no entity in world '{}' carries DefaultEmitter.", world.name);
        return std::nullopt;
    }
    if (count > 1)
    {
        Core::Log::Warn("FindDefaultEmitter: {} entities in world '{}' carry DefaultEmitter; one is expected.", count,
                        world.name);
        return std::nullopt;
    }
    if (!world.scene.Has<Runtime::AudioEmitter>(*found))
    {
        Core::Log::Warn("FindDefaultEmitter: the DefaultEmitter in world '{}' has no AudioEmitter to play from.",
                        world.name);
        return std::nullopt;
    }
    return found;
}

float DistanceGain(const Runtime::AudioEmitter &emitter, float distance)
{
    const float fullUntil = std::max(emitter.minDistance, 0.f);
    if (distance <= fullUntil)
    {
        return 1.f;
    }
    if (distance >= emitter.maxDistance)
    {
        return 0.f;
    }
    switch (FalloffOf(emitter))
    {
    case Runtime::Falloff::Linear:
        return (emitter.maxDistance - distance) / (emitter.maxDistance - fullUntil);
    case Runtime::Falloff::Natural:
    case Runtime::Falloff::Count_:
        break;
    }
    // Loudness over distance never reaches silence, so what is left of it at
    // maxDistance is taken off everywhere.
    const float leftover = fullUntil / emitter.maxDistance;
    return (fullUntil / distance - leftover) / (1.f - leftover);
}

float FacingGain(const Runtime::AudioEmitter &emitter, const glm::vec3 &facing, const glm::vec3 &toListener)
{
    const float distance = glm::length(toListener);
    const float lengths = glm::length(facing) * distance;
    // A listener inside the emitter is on no side of it, and an entity scaled to
    // nothing faces nowhere.
    if (lengths <= 0.f)
    {
        return 1.f;
    }
    const float ahead = std::clamp(glm::dot(facing, toListener) / lengths, -1.f, 1.f);
    const float rear = std::clamp(emitter.rearVolume, 0.f, 1.f);
    const float directed = glm::mix(rear, 1.f, 0.5f * (1.f + ahead));
    return glm::mix(1.f, directed, std::min(distance / Audio::kCentringDistance, 1.f));
}

void RequestPlay(Runtime::AudioEmitter &emitter, std::shared_ptr<const Audio::PcmClip> clip, Audio::SoundOutput &output)
{
    if (clip == nullptr)
    {
        // Still loading: wait for it as for a slot.
        Enqueue(emitter);
        return;
    }
    if (emitter.playing.size() < Capacity(emitter))
    {
        (void)StartSound(emitter, std::move(clip), output);
        return;
    }

    switch (emitter.whenFull)
    {
    case Runtime::WhenFull::Queue:
        Enqueue(emitter);
        return;
    case Runtime::WhenFull::ReplaceOldest:
        output.Stop(emitter.playing.front());
        emitter.playing.erase(emitter.playing.begin());
        (void)StartSound(emitter, std::move(clip), output);
        return;
    case Runtime::WhenFull::ReplaceNewest:
        output.Stop(emitter.playing.back());
        emitter.playing.pop_back();
        (void)StartSound(emitter, std::move(clip), output);
        return;
    case Runtime::WhenFull::Drop:
    case Runtime::WhenFull::Count_:
        return;
    }
}

void StopAll(Runtime::AudioEmitter &emitter, Audio::SoundOutput &output)
{
    for (const Audio::SoundHandle sound : emitter.playing)
    {
        output.Stop(sound);
    }
    emitter.playing.clear();
    emitter.queued = 0;
}

void ApplyPause(Runtime::AudioEmitter &emitter, Audio::SoundOutput &output)
{
    const bool paused = IsPaused(emitter);
    if (!paused && !emitter.movie.IsNil())
    {
        const std::uint32_t replaced = static_cast<std::uint32_t>(emitter.playing.size());
        StopAll(emitter, output);
        emitter.queued = replaced;
        return;
    }
    for (const Audio::SoundHandle sound : emitter.playing)
    {
        if (paused)
        {
            output.Pause(sound);
        }
        else
        {
            output.Resume(sound);
        }
    }
}

void AdvanceEmitter(Runtime::AudioEmitter &emitter, std::shared_ptr<const Audio::PcmClip> clip,
                    Audio::SoundOutput &output)
{
    std::erase_if(emitter.playing, [&output](const Audio::SoundHandle sound) { return output.IsFinished(sound); });
    for (const Audio::SoundHandle sound : emitter.playing)
    {
        output.Hold(sound);
        // A volume changed in the inspector reaches what is already playing.
        output.SetVolume(sound, emitter.volume);
        output.SetPlacement(sound, emitter.placement);
    }
    while (clip != nullptr && emitter.queued > 0 && emitter.playing.size() < Capacity(emitter))
    {
        --emitter.queued;
        if (!StartSound(emitter, clip, output))
        {
            // What kept this one from starting keeps the rest from starting too.
            emitter.queued = 0;
        }
    }
}

void PlayWorldSounds(const SystemContext &ctx)
{
    if (ctx.mixer == nullptr)
    {
        return;
    }
    Audio::SoundOutput &output = *ctx.mixer;
    ECS::Scene &scene = ctx.world.scene;

    // Before anything starts, so a sound's first buffer is already placed.
    const std::optional<glm::dvec3> listener = PlaceEmitters(ctx);
    SimulateSounds(ctx);
    KeepToMovies(ctx);

    // The world's pause first, so a sound started below starts paused if it should.
    for (auto [entity, emitter] : scene.Query<Mut<Runtime::AudioEmitter>>())
    {
        const bool ignores = emitter.options.Has(Runtime::EmitterOption::IgnoresWorldPause) ||
                             scene.Has<Runtime::DefaultEmitter>(entity);
        const bool pausedByWorld = ctx.world.paused && !ignores;
        if (pausedByWorld != emitter.state.Has(Runtime::EmitterState::PausedByWorld))
        {
            emitter.state.Set(Runtime::EmitterState::PausedByWorld, pausedByWorld);
            ApplyPause(emitter, output);
        }
    }

    for (const StopEmitter &event : ctx.events.Read<StopEmitter>())
    {
        if (Runtime::AudioEmitter *emitter = EmitterOf(ctx.world, event.target, "StopEmitter"))
        {
            Ask(ctx, event.target, *emitter, SoundRequest::Stop);
        }
    }
    for (const PauseEmitter &event : ctx.events.Read<PauseEmitter>())
    {
        if (Runtime::AudioEmitter *emitter = EmitterOf(ctx.world, event.target, "PauseEmitter"))
        {
            emitter->state.Set(Runtime::EmitterState::PausedByRequest);
            ApplyPause(*emitter, output);
        }
    }
    for (const ResumeEmitter &event : ctx.events.Read<ResumeEmitter>())
    {
        Runtime::AudioEmitter *emitter = EmitterOf(ctx.world, event.target, "ResumeEmitter");
        if (emitter != nullptr && emitter->state.Has(Runtime::EmitterState::PausedByRequest))
        {
            emitter->state.Reset(Runtime::EmitterState::PausedByRequest);
            ApplyPause(*emitter, output);
        }
    }
    for (const PlaySound &event : ctx.events.Read<PlaySound>())
    {
        if (Runtime::AudioEmitter *emitter = EmitterOf(ctx.world, event.target, "PlaySound"))
        {
            Ask(ctx, event.target, *emitter, SoundRequest::Play);
        }
    }
    // After every request is in and before any is answered, so a sound's first
    // buffer is already muffled.
    ShadowSounds(ctx, listener);
    DeliverRequests(ctx, listener);

    // Every emitter, every frame: asking for the clip starts its load as soon as
    // the emitter is placed, and holding its sounds keeps them playing.
    for (auto [entity, emitter] : scene.Query<Mut<Runtime::AudioEmitter>>())
    {
        (void)entity;
        AdvanceEmitter(emitter, ClipOf(emitter, ctx.assets), output);
    }
}

} // namespace Assisi::App
