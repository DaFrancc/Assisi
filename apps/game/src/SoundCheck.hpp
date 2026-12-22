/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file SoundCheck.hpp
/// @brief Plays sounds by the number keys, so the ways an emitter can be heard
///        can be compared by ear.

#include <Assisi/App/SystemRegistry.hpp>
#include <Assisi/Core/Reflect/Annotations.hpp>

#include <cstdint>

namespace Game
{

/// @brief Plays its entity's AudioEmitter when a number key is pressed. Pressing
///        it again stops one that loops.
ACOMP()
struct SoundKey
{
    /// The number on the key, from 1 to 9. Several emitters can share one.
    AFIELD(min = 1, max = 9) int32_t number = 1;
};

/// `activeWorldOnly`, and it null-checks input: a headless host has no keyboard.
ASYSTEM(Update, name = "PlaySoundKeys", activeWorldOnly)
void PlaySoundKeysSystem(Assisi::App::SystemContext &ctx);

} // namespace Game
