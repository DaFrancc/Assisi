/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file StartupScreens.hpp
/// @brief What a player sees from starting a game until its level is up: the
/// launch screens, the splash screens and the loading screen, in that order.
///
/// Every one is a Mondrian screen, a picture or a movie being a screen made of
/// it. The launch screens are drawn by a UI of their own in a window of their
/// own, since they are up before the game has either.

#include <Assisi/App/LevelLoadStatus.hpp>
#include <Assisi/App/SplashConfig.hpp>
#include <Assisi/App/StartupProgress.hpp>

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

namespace Assisi::Audio
{
class SoundOutput;
} // namespace Assisi::Audio

namespace Assisi::Core
{
class AssetProvider;
} // namespace Assisi::Core

namespace Assisi::Mondrian
{
class DrawList;
class Ui;
} // namespace Assisi::Mondrian

namespace Assisi::Window
{
class WindowContext;
} // namespace Assisi::Window

namespace Assisi::App
{

class UiMovies;

/// @brief The steps of starting that a start-up screen can name.
enum class StartupStage : std::uint8_t
{
    Starting,
    Graphics,
    Level,
    Count_
};

/// @brief What the game does next, as StartupScreens::Update answers.
enum class StartupStep : std::uint8_t
{
    Wait,       ///< something is still being shown
    EnterLevel, ///< put the level on screen now; answered once
    Over,       ///< the level has been drawn, so these can go
    Count_
};

/// @brief Plays the start-up screens a game lists. Main thread only.
class StartupScreens
{
public:
    /// @brief Opens the launch window for @p config, called @p title, when it
    /// lists a launch screen and this machine can show one. Needs the content
    /// to be readable and nothing else. @p content is what movies are loaded
    /// through; without it a screen made of one is passed over.
    StartupScreens(SplashConfig config, const std::string &title, const Core::AssetProvider *content);
    ~StartupScreens();

    StartupScreens(const StartupScreens &) = delete;
    StartupScreens &operator=(const StartupScreens &) = delete;
    StartupScreens(StartupScreens &&) = delete;
    StartupScreens &operator=(StartupScreens &&) = delete;

    /// @brief Names what the game is doing, for the screens that show it.
    void SetStage(StartupStage stage);

    /// @brief Keeps how far the graphics and the level have got, for the same
    /// screens.
    void NoteGraphics(GraphicsWork work, const Core::TaskGroup::Progress &tasks);
    void NoteLevel(const LevelLoadStatus &level);

    /// @brief Answers the desktop for the launch window and draws what changed
    /// in it. To be called often while the game's frames are not running yet.
    void KeepAlive();

    /// @brief Has the movies of the launch screens heard on @p sounds, joining in
    /// where the picture is. Null is silence.
    void UseSounds(Audio::SoundOutput *sounds);

    /// @brief Loads the screens shown in the game's own window, @p window, which
    /// must not have been shown yet, and in its UI, whose movies are @p movies.
    /// All must outlive this.
    void UseGameWindow(Window::WindowContext &window, Mondrian::Ui &ui, UiMovies &movies);

    /// @brief Whether the last launch screen should grow into the game's window,
    /// if the desktop can show through that.
    [[nodiscard]] bool WantsToGrow() const;

    /// @brief Has it grow, when WantsToGrow. Once, after UseGameWindow.
    void GrowIntoWindow();

    /// @brief Whether it is growing, or what covered the window is still fading.
    /// The rest is to be asked only while it is.
    [[nodiscard]] bool IsGrowing() const { return _growth != nullptr; }
    /// @brief Whether it covers the window, so the desktop no longer shows.
    [[nodiscard]] bool CoversWindow() const;
    /// @brief What is behind the UI, and what is over it.
    [[nodiscard]] const Mondrian::DrawList &BehindUi() const;
    [[nodiscard]] const Mondrian::DrawList &OverUi() const;

    /// @brief Moves on by a frame of @p seconds, @p levelReady saying whether
    /// the level can be drawn whole. To be called once a frame, before it is
    /// drawn, after UseGameWindow.
    [[nodiscard]] StartupStep Update(double seconds, bool levelReady);

    /// @brief Whether the launch window is up, so the game's own should wait.
    [[nodiscard]] bool HasLaunchWindow() const { return _launch != nullptr; }

    /// @brief Whether the player closed the launch window.
    [[nodiscard]] bool CloseRequested() const;

private:
    class Growth;
    class LaunchScreens;
    class GameScreens;
    class LastLogLine;

    /// Whether the game's window can open: the launch screens have had their
    /// time and there is something to show in it.
    [[nodiscard]] bool WindowIsDue(bool levelReady) const;
    void RefreshLog();
    /// Brings the status up to date, as often as a screen can show it moving.
    void RefreshStatus();
    /// Puts the game's window on screen, with what is to be seen in it first.
    void OpenWindow();
    /// Moves the growth on, opening the splash screens once it covers the window.
    void Grow(double seconds);

    SplashConfig _config;
    StartupStatus _status;
    StartupProgress _progress;
    std::chrono::steady_clock::time_point _statusTime = std::chrono::steady_clock::now();
    std::shared_ptr<LastLogLine> _log;
    /// Null when there is none, and once the game's window has taken over.
    std::unique_ptr<LaunchScreens> _launch;
    std::unique_ptr<GameScreens> _screens;
    /// Null when nothing grows, and once it has.
    std::unique_ptr<Growth> _growth;
    /// The game's, from UseGameWindow on.
    Window::WindowContext *_window = nullptr;
    Mondrian::Ui *_ui = nullptr;
    UiMovies *_movies = nullptr;
    /// Whether EnterLevel has been answered.
    bool _entered = false;
};

} // namespace Assisi::App
