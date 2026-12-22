/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/App/SimulatedSounds.hpp>

#include <Assisi/App/AudioSystems.hpp>
#include <Assisi/App/SystemRegistry.hpp>
#include <Assisi/App/World.hpp>
#include <Assisi/Audio/Clip.hpp>
#include <Assisi/Audio/Mixer.hpp>
#include <Assisi/Core/AssetStore.hpp>
#include <Assisi/ECS/Scene.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>

namespace Assisi::App
{

namespace
{

/// Air takes half of a sound at kAirCutoff (Hz) over kAirDistance (m), and from
/// lower down the further it goes, by this power of the distance. Fitted to what
/// air absorbs at 20 degrees and 50% humidity, from 50 m to 1600 m.
constexpr float kAirCutoff = 6500.f;
constexpr float kAirDistance = 100.f;
constexpr float kAirPower = 0.7f;

/// Answers @p request as an emitter that is not Simulated does at once.
void Answer(const SystemContext &ctx, Runtime::AudioEmitter &emitter, SoundRequest request)
{
    switch (request)
    {
    case SoundRequest::Play:
        RequestPlay(emitter, ctx.assets != nullptr ? ctx.assets->Resolve<Audio::PcmClip>(emitter.clip) : nullptr,
                    *ctx.mixer);
        return;
    case SoundRequest::Stop:
        StopAll(emitter, *ctx.mixer);
        return;
    case SoundRequest::Count_:
        return;
    }
}

/// Whether @p sound gets to @p listener before the next frame, taken to be as
/// long as this one of @p dt. Early by less than a frame rather than late by
/// one, so a sound close by is not held back.
bool Arrives(const TravellingRequest &sound, const glm::dvec3 &listener, float dt)
{
    const float distance = static_cast<float>(glm::length(listener - sound.from));
    return (sound.age + dt) * Audio::kSpeedOfSound >= distance;
}

} // namespace

float AirCutoff(float distance)
{
    return kAirCutoff * std::pow(kAirDistance / std::max(distance, Audio::kCentringDistance), kAirPower);
}

void SimulateSounds(const SystemContext &ctx)
{
    ECS::Scene &scene = ctx.world.scene;
    for (auto [entity, emitter] : scene.Query<Mut<Runtime::AudioEmitter>>())
    {
        (void)entity;
        if (emitter.space == Runtime::EmitterSpace::Simulated && emitter.placement)
        {
            emitter.placement->cutoff = AirCutoff(glm::length(emitter.placement->position));
        }
    }

    // Collected first: removing a component while a query walks it can move what
    // it is walking.
    std::vector<ECS::Entity> settled;
    for (auto [entity, travelling, emitter] : scene.Query<TravellingSounds, Mut<Runtime::AudioEmitter>>())
    {
        if (emitter.space == Runtime::EmitterSpace::Simulated)
        {
            continue;
        }
        for (const TravellingRequest &sound : travelling.requests)
        {
            Answer(ctx, emitter, sound.request);
        }
        settled.push_back(entity);
    }
    for (const ECS::Entity entity : settled)
    {
        (void)scene.Remove<TravellingSounds>(entity);
    }
}

void SendRequest(const SystemContext &ctx, ECS::Entity entity, const Runtime::AudioEmitter &emitter,
                 SoundRequest request)
{
    ECS::Scene &scene = ctx.world.scene;
    TravellingSounds *travelling = scene.Get<TravellingSounds>(entity);
    if (travelling == nullptr)
    {
        travelling = scene.Add<TravellingSounds>(entity);
    }
    travelling->requests.push_back({.from = emitter.lastPosition.value_or(glm::dvec3{0.0}), .request = request});
}

void DeliverRequests(const SystemContext &ctx, const std::optional<glm::dvec3> &listener)
{
    for (auto [entity, travelling, emitter] :
         ctx.world.scene.Query<Mut<TravellingSounds>, Mut<Runtime::AudioEmitter>>())
    {
        (void)entity;
        if (IsPaused(emitter))
        {
            continue;
        }
        const bool travels = listener && emitter.placement;
        // Only ever the first: a stop that overtook its play would leave the
        // sound playing for good.
        std::size_t arrived = 0;
        while (arrived < travelling.requests.size() &&
               (!travels || Arrives(travelling.requests[arrived], *listener, ctx.dt)))
        {
            Answer(ctx, emitter, travelling.requests[arrived].request);
            ++arrived;
        }
        travelling.requests.erase(travelling.requests.begin(),
                                  travelling.requests.begin() + static_cast<std::ptrdiff_t>(arrived));
        for (TravellingRequest &sound : travelling.requests)
        {
            sound.age += ctx.dt;
        }
    }
}

} // namespace Assisi::App
