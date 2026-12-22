/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include "SoundCheck.hpp"

#include <Assisi/App/AudioSystems.hpp>
#include <Assisi/App/World.hpp>
#include <Assisi/ECS/Scene.hpp>
#include <Assisi/Runtime/AudioEmitter.hpp>
#include <Assisi/Window/InputContext.hpp>
#include <Assisi/Window/Key.hpp>

#include <array>
#include <cstddef>

namespace Game
{

namespace
{

/// The key each number is on, from 1.
constexpr std::array<Assisi::Window::Key, 9> kNumberKeys{
    Assisi::Window::Key::Num1, Assisi::Window::Key::Num2, Assisi::Window::Key::Num3,
    Assisi::Window::Key::Num4, Assisi::Window::Key::Num5, Assisi::Window::Key::Num6,
    Assisi::Window::Key::Num7, Assisi::Window::Key::Num8, Assisi::Window::Key::Num9};

} // namespace

void PlaySoundKeysSystem(Assisi::App::SystemContext &ctx)
{
    if (ctx.input == nullptr)
    {
        return;
    }
    for (std::size_t i = 0; i < kNumberKeys.size(); ++i)
    {
        if (!ctx.input->IsKeyPressed(kNumberKeys[i]))
        {
            continue;
        }
        for (auto [entity, key, emitter] :
             ctx.world.scene.Query<SoundKey, Assisi::Runtime::AudioEmitter>())
        {
            if (key.number != static_cast<int32_t>(i) + 1)
            {
                continue;
            }
            if (emitter.options.Has(Assisi::Runtime::EmitterOption::Looping) && Assisi::App::IsPlaying(emitter))
            {
                ctx.events.Push(Assisi::App::StopEmitter{.target = entity});
            }
            else
            {
                ctx.events.Push(Assisi::App::PlaySound{.target = entity});
            }
        }
    }
}

} // namespace Game
