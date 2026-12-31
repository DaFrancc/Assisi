/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file LaunchWindow.hpp
/// @brief A window with no frame and a see-through background, drawn in with
/// OpenGL: what a game shows on the desktop while it starts.

#include <Assisi/Window/GlfwLibrary.hpp>
#include <Assisi/Window/WindowContext.hpp>

#include <cstdint>
#include <memory>

namespace Assisi::Window
{

/// @brief RAII owner of the window and its OpenGL context, which is current from
/// construction on.
///
/// Where the desktop cannot blend windows, what should be see-through is black.
class LaunchWindow
{
public:
    /// @brief Creates it hidden, with an OpenGL @p major.@p minor core context.
    /// Check IsValid(): a machine without that OpenGL has no such window.
    LaunchWindow(const char *title, int32_t major, int32_t minor);
    ~LaunchWindow();

    LaunchWindow(const LaunchWindow &) = delete;
    LaunchWindow &operator=(const LaunchWindow &) = delete;
    LaunchWindow(LaunchWindow &&) = delete;
    LaunchWindow &operator=(LaunchWindow &&) = delete;

    [[nodiscard]] bool IsValid() const { return _window != nullptr; }

    /// @brief Shows it with room in its middle for a picture @p width by
    /// @p height, in pixels of a display that is not scaled up, that middle being
    /// the screen's.
    ///
    /// It is that large, except where the desktop places windows itself, as
    /// Wayland's do, and might put it anywhere. There it covers the whole screen,
    /// and clicks go through all of it to what is behind.
    void ShowAt(int32_t width, int32_t height);

    /// @brief How many real pixels it has, which on a scaled-up display is more
    /// than it was asked to be.
    [[nodiscard]] WindowSize FramebufferSize() const;

    /// @brief How many of them one pixel of a display that is not scaled up is.
    [[nodiscard]] float ContentScale() const;

    /// @brief Puts what was drawn on screen, without waiting for the display.
    void Swap() const;

    /// @brief Whether the player asked to close it.
    [[nodiscard]] bool ShouldClose() const;

    using Procedure = void (*)();
    /// @brief The OpenGL function called @p name, or null.
    [[nodiscard]] static Procedure FindProcedure(const char *name);

private:
    std::shared_ptr<GlfwLibrary> _library;
    NativeWindowHandle *_window = nullptr;
};

} // namespace Assisi::Window
