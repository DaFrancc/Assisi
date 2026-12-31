/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file WindowContext.hpp
/// @brief Owns a single GLFW window, created with no client API (GLFW_NO_API) —
/// Vulkan owns the swapchain/presentation via VulkanContext, not GLFW.
///
/// `WindowContext` wraps window creation and event polling into one RAII
/// object.  It holds a shared reference to `GlfwLibrary` so GLFW cannot be
/// terminated while any window is still alive.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <Assisi/Core/CursorShape.hpp>
#include <Assisi/Window/GlfwLibrary.hpp>
#include <Assisi/Window/InputEvent.hpp>

struct GLFWwindow;
struct GLFWcursor;

namespace Assisi::Window
{
using NativeWindowHandle = GLFWwindow;
using NativeCursorHandle = GLFWcursor;

/// @brief Width and height of a window or framebuffer, in pixels.
struct WindowSize
{
    int32_t Width = 0;  ///< Pixel width.
    int32_t Height = 0; ///< Pixel height.

    bool operator==(const WindowSize &) const = default;
};

/// @brief Parameters passed to the WindowContext constructor.
struct WindowConfiguration
{
    int32_t Width = 1280;             ///< Initial window width in pixels.
    int32_t Height = 720;             ///< Initial window height in pixels.
    const char *Title = "Assisi"; ///< Window title bar text.

    /// @brief Create without a title bar or borders.
    ///
    /// For measurement runs, where the framebuffer must be exactly the
    /// requested size. A decorated window asking for its display's full
    /// resolution gets shrunk to leave room for the decorations, so a capture
    /// labelled 1440p would in fact have rendered something slightly smaller —
    /// and comparing that against a real 1440p number is comparing two
    /// different workloads.
    bool Undecorated = false;

    /// @brief Create without showing it. Show() puts it on screen.
    ///
    /// For a window with nothing to draw yet. Nothing may be presented to it
    /// before it is shown: Wayland closes the connection of a program that does.
    bool Hidden = false;

    /// @brief Create so that the desktop can show through what is drawn in it,
    /// for ShowBare(). Not every desktop can: see IsSeeThrough().
    bool SeeThrough = false;
};

/// @brief RAII owner of a GLFW window and the single source of truth for its
/// GLFW callbacks.
///
/// WindowContext owns the window's GLFW user pointer and installs the process's
/// GLFW callbacks itself, then fans each event out to any number of subscribers
/// registered via On*(). This avoids the classic footgun of multiple systems
/// (input, ImGui, the app) each calling glfwSet*Callback and clobbering one
/// another. Dear ImGui's backend is initialised *after* this window with
/// install_callbacks=true, so it saves these callbacks and chains to them —
/// meaning ImGui and the engine's subscribers both receive input.
///
/// @warning Subscribers must outlive the WindowContext (or at least outlive any
/// event pumping): callbacks fire only during PollEvents(), so it is safe for a
/// subscriber to be destroyed after the run loop stops, but not to be polled
/// after it dies. There is no unsubscribe — the expected lifetimes are strictly
/// nested (Application owns the window and everything that subscribes to it).
///
/// Move semantics transfer window ownership; copying is disabled.
class WindowContext
{
  public:
    /// @brief Creates the GLFW window and installs its GLFW callbacks.
    ///
    /// On failure (GLFW not initialised, or window creation error) the object
    /// is left in an invalid state — check IsValid() before use.
    ///
    /// @param configuration    Window dimensions and title.
    explicit WindowContext(const WindowConfiguration &configuration);

    /// @brief Destroys the underlying GLFW window.
    ~WindowContext();

    WindowContext(const WindowContext &) = delete;
    WindowContext &operator=(const WindowContext &) = delete;

    /// @brief Transfers window ownership; the moved-from object becomes invalid.
    WindowContext(WindowContext &&other) noexcept;

    /// @brief Transfers window ownership, destroying the current window first.
    WindowContext &operator=(WindowContext &&other) noexcept;

    /// @brief Returns true if the window and context were created successfully.
    [[nodiscard]] bool IsValid() const;

    /// @brief Returns the underlying GLFWwindow pointer.
    [[nodiscard]] NativeWindowHandle *NativeHandle() const;

    /// @brief Processes pending OS events.
    static void PollEvents();

    /// @brief Returns true if the user or OS has requested the window to close.
    [[nodiscard]] bool ShouldClose() const;

    /// @brief Whether the window currently has OS input focus. False for a
    /// destroyed window.
    [[nodiscard]] bool IsFocused() const;

    /// @brief Puts a window created Hidden on screen. Does nothing to one that
    /// already is.
    void Show();

    /// @brief Puts a window created Hidden on screen maximized and without a
    /// title bar, which GiveFrame() adds. A desktop that places windows itself
    /// puts one only where this says when it is maximized.
    void ShowBare();
    void GiveFrame();

    /// @brief Whether the desktop shows through where the window's picture lets
    /// it. Never for a window created without asking for it.
    [[nodiscard]] bool IsSeeThrough() const;

    /// @brief How many pixels of the display one of an unscaled desktop is.
    [[nodiscard]] float ContentScale() const;

    /// @brief Whether the window is on screen, or behind others or minimized,
    /// rather than created Hidden and not shown yet.
    [[nodiscard]] bool IsShown() const { return _shown; }

    /// @brief Flags the window for closure; ShouldClose() will return true afterward.
    void RequestClose() const;

    /// @brief Updates the window title bar text.
    void SetTitle(const std::string &title) const;

    /// @brief Returns the current window size in screen coordinates.
    ///
    /// On high-DPI displays this may differ from GetFramebufferSize().
    [[nodiscard]] WindowSize GetWindowSize() const;

    /// @brief Returns the framebuffer size in pixels.
    ///
    /// Use this for viewport and projection calculations rather than
    /// GetWindowSize(), as they differ on HiDPI / Retina screens.
    [[nodiscard]] WindowSize GetFramebufferSize() const;

    /// @brief The refresh rate of the display the window is on, in whole Hz, or
    /// 0 when it is not known.
    ///
    /// A windowed window is on the display that holds its centre, or the
    /// primary one where the platform does not report window positions.
    /// Asks the display server each call, so not one to call every frame.
    [[nodiscard]] int32_t RefreshRateHz() const;

    // -------------------------------------------------------------------------
    // Event subscription — see the class @warning about subscriber lifetimes.
    // Subscribers are invoked in registration order.
    // -------------------------------------------------------------------------

    /// @brief Subscribe to framebuffer-resize events (new size in pixels).
    void OnFramebufferSize(std::function<void(int32_t width, int32_t height)> callback);

    /// @brief Subscribe to scroll-wheel events (x/y offsets, y is the vertical wheel).
    void OnScroll(std::function<void(double xOffset, double yOffset)> callback);

    /// @brief Subscribe to window-refresh events (the OS requests a redraw, e.g.
    /// during a live resize/move where the main loop is otherwise blocked).
    void OnWindowRefresh(std::function<void()> callback);

    /// @brief Subscribe to key presses, releases and repeats. Keys the engine
    /// has no Key for are not delivered.
    void OnKey(std::function<void(const KeyEvent &event)> callback);

    /// @brief Subscribe to typed text, one Unicode codepoint at a time, as the
    /// platform's keyboard layout and input method produce it.
    void OnCharacter(std::function<void(char32_t codepoint)> callback);

    /// @brief Subscribe to mouse button presses and releases.
    void OnMouseButton(std::function<void(const MouseButtonEvent &event)> callback);

    /// @brief Subscribe to cursor movement, in window coordinates.
    void OnCursorPosition(std::function<void(double x, double y)> callback);

    // -------------------------------------------------------------------------
    // Clipboard
    // -------------------------------------------------------------------------

    /// @brief The system clipboard's text as UTF-8; empty when it holds none.
    [[nodiscard]] std::string GetClipboardText() const;

    /// @brief Puts @p text, UTF-8, on the system clipboard.
    void SetClipboardText(std::string_view text) const;

    // -------------------------------------------------------------------------
    // Cursor
    // -------------------------------------------------------------------------

    /// @brief What the pointer looks like over this window.
    ///
    /// Arrow gives the window back to the platform's own cursor rather than
    /// installing one, which is also what a captured pointer needs: a window
    /// that owns a cursor object has it painted back over a locked pointer
    /// under some compositors. Shapes are made once, the first time each is
    /// asked for, and a shape the platform lacks leaves the cursor as it was.
    void SetCursorShape(Core::CursorShape shape);

  private:
    /// @brief Points the window's GLFW user pointer at this object and installs
    /// the GLFW callbacks that fan out to subscribers. Called on construction
    /// only, before anything else can install callbacks, and never again: ImGui
    /// chains to what is installed when it starts, so a callback installed
    /// later would cut it off. A move only re-seats the user pointer.
    void InstallCallbacks();

    /// @brief Frees every cursor made so far. The window's own cursor is the
    /// platform's again after this.
    void DestroyCursors();

    // GLFW C-callback trampolines: recover the WindowContext from the user
    // pointer and dispatch to the subscriber lists.
    static void FramebufferSizeTrampoline(GLFWwindow *window, int32_t width, int32_t height);
    static void ScrollTrampoline(GLFWwindow *window, double xOffset, double yOffset);
    static void WindowRefreshTrampoline(GLFWwindow *window);
    static void KeyTrampoline(GLFWwindow *window, int32_t key, int32_t scancode, int32_t action, int32_t mods);
    static void CharacterTrampoline(GLFWwindow *window, uint32_t codepoint);
    static void MouseButtonTrampoline(GLFWwindow *window, int32_t button, int32_t action, int32_t mods);
    static void CursorPositionTrampoline(GLFWwindow *window, double x, double y);

    /// @brief Keeps GLFW alive for at least as long as this window.
    std::shared_ptr<GlfwLibrary> _glfwLibrary;

    /// @brief The underlying GLFW window handle.  Null when invalid or moved-from.
    NativeWindowHandle *_nativeWindowHandle = nullptr;

    /// @brief True after successful window creation.
    bool _isValid = false;

    /// @brief False from a Hidden creation until Show().
    bool _shown = false;

    std::vector<std::function<void(int32_t, int32_t)>> _framebufferSizeCallbacks;
    std::vector<std::function<void(double, double)>> _scrollCallbacks;
    std::vector<std::function<void()>> _windowRefreshCallbacks;
    std::vector<std::function<void(const KeyEvent &)>> _keyCallbacks;
    std::vector<std::function<void(char32_t)>> _characterCallbacks;
    std::vector<std::function<void(const MouseButtonEvent &)>> _mouseButtonCallbacks;
    std::vector<std::function<void(double, double)>> _cursorPositionCallbacks;

    /// The cursor objects made so far, by shape, and which one is installed.
    /// Made on demand because most games ask for one or two of them, and each
    /// costs a platform handle.
    std::array<NativeCursorHandle *, Core::kCursorShapeCount> _cursors{};
    Core::CursorShape _cursorShape = Core::CursorShape::Arrow;
};
} /* namespace Assisi::Window */
