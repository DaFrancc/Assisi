/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file SplashConfig.hpp
/// @brief What a game shows while it starts: a `config/splash.json` document,
/// and the text its screens can show.

#include <Assisi/Core/AssetPath.hpp>
#include <Assisi/Core/InternedString.hpp>
#include <Assisi/Core/Reflect/Annotations.hpp>
#include <Assisi/Core/TrivialString.hpp>
#include <Assisi/Math/Color.hpp>

#include <string_view>
#include <vector>

namespace Assisi::App
{

/// @brief Where a game's start-up screens are listed.
inline constexpr std::string_view kSplashConfigPath = "config/splash.json";

/// @brief One thing shown while the game starts.
ASTRUCT()
struct SplashEntry
{
    /// A picture, or a `.amdn` screen for anything more.
    AFIELD() Assisi::Core::AssetPath file;

    /// How long it is shown, in seconds: at least, for the last one, which
    /// stays until what comes after it is ready.
    AFIELD() float seconds = 2.f;
};

/// @brief What StartupStatus::message says at each step of starting.
ASTRUCT()
struct StartupMessages
{
    AFIELD() Assisi::Core::TrivialString<64> starting { "Starting" };
    /// While the graphics driver compiles the game's shaders, which takes many
    /// seconds the first time a game runs on a computer and none after that.
    AFIELD() Assisi::Core::TrivialString<64> graphics { "Preparing graphics" };
    AFIELD() Assisi::Core::TrivialString<64> level { "Loading" };
};

/// @brief The screens a game shows while it starts, each list in order. A game
/// without the document shows none.
AASSET()
struct SplashConfig
{
    /// On the desktop in a window of their own, before the game's window opens.
    AFIELD() std::vector<SplashEntry> launchScreens;

    /// In the game's window, while the level loads behind them.
    AFIELD() std::vector<SplashEntry> splashScreens;

    AFIELD() StartupMessages messages;

    /// What a splash screen is drawn over.
    AFIELD() Assisi::Math::Color4<Assisi::Math::ColorSpace::Srgb> background { 0.f, 0.f, 0.f, 1.f };

    /// How long the last launch screen takes to grow into the game's window,
    /// which then opens maximized. Zero opens the window at its own size with
    /// nothing in between, as a desktop that cannot blend windows always does.
    AFIELD() float growSeconds = 1.8f;

    /// The colour of the petals' edges as it grows. The petals are `background`.
    AFIELD() Assisi::Math::Color4<Assisi::Math::ColorSpace::Srgb> growEdge { 0.83f, 0.69f, 0.42f, 1.f };

    /// The `.amdn` screen shown when the splash screens are over and the level is
    /// not loaded yet. Empty goes straight to the level.
    AFIELD() Assisi::Core::AssetPath loadingScreen;

    /// @brief The game's own, or one that lists nothing when it has none.
    [[nodiscard]] static SplashConfig Load();

    /// @brief Whether it names anything to show.
    [[nodiscard]] bool ShowsAnything() const
    {
        return !launchScreens.empty() || !splashScreens.empty() || !loadingScreen.View().empty();
    }
};

/// @brief What the game is doing while it starts: a source every start-up screen
/// can bind to, as `{StartupStatus.message}`.
ASTRUCT()
struct StartupStatus
{
    /// One of StartupMessages.
    AFIELD() Assisi::Core::InternedString message;

    /// The latest line written to the log.
    AFIELD() Assisi::Core::InternedString log;
};

} // namespace Assisi::App
