/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include "WindowFrame.hpp"

#include <GLFW/glfw3.h>

#include <Assisi/Core/Logger.hpp>
#include <Assisi/Window/LaunchWindow.hpp>

#include <cmath>

namespace Assisi::Window
{
namespace
{

/// The size it is created at, before ShowAt says what it should be. OpenGL
/// needs a window to exist, and one of no size cannot.
constexpr int32_t kUnplacedSize = 16;

/// Has @p window cover the screen, but for the desktop's panels, and leaves the
/// mouse to whatever is behind it.
void CoverScreen(GLFWwindow *window)
{
    // One that may not change size is not maximized either.
    glfwSetWindowAttrib(window, GLFW_RESIZABLE, GLFW_TRUE);
    glfwMaximizeWindow(window);
    glfwShowWindow(window);
    RemoveFrame(window);
    glfwSetWindowAttrib(window, GLFW_MOUSE_PASSTHROUGH, GLFW_TRUE);
}

/// Puts @p window in the middle of the primary display, clear of its panels.
void Centre(GLFWwindow *window, int32_t width, int32_t height)
{
    GLFWmonitor *const monitor = glfwGetPrimaryMonitor();
    if (monitor == nullptr)
    {
        return;
    }
    int32_t left = 0;
    int32_t top = 0;
    int32_t areaWidth = 0;
    int32_t areaHeight = 0;
    glfwGetMonitorWorkarea(monitor, &left, &top, &areaWidth, &areaHeight);
    glfwSetWindowPos(window, left + ((areaWidth - width) / 2), top + ((areaHeight - height) / 2));
}

} // namespace

LaunchWindow::LaunchWindow(const char *title, int32_t major, int32_t minor) : _library(GlfwLibrary::Acquire())
{
    if (!_library || !_library->IsValid())
    {
        return;
    }

    // Hints outlive the window they were set for.
    glfwDefaultWindowHints();
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_DECORATED, GLFW_FALSE);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
    glfwWindowHint(GLFW_TRANSPARENT_FRAMEBUFFER, GLFW_TRUE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, major);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, minor);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    _window = glfwCreateWindow(kUnplacedSize, kUnplacedSize, title, nullptr, nullptr);
    if (_window == nullptr)
    {
        return;
    }
    glfwMakeContextCurrent(_window);
    // Swapping would otherwise wait for a display that shows nothing of a
    // window that is covered, and hold up the game that is starting.
    glfwSwapInterval(0);
    if (glfwGetWindowAttrib(_window, GLFW_TRANSPARENT_FRAMEBUFFER) == GLFW_FALSE)
    {
        Core::Log::Info("Window: this desktop does not blend windows, so the launch screen has a black background.");
    }
}

LaunchWindow::~LaunchWindow()
{
    if (_window != nullptr)
    {
        glfwDestroyWindow(_window);
    }
}

void LaunchWindow::ShowAt(int32_t width, int32_t height)
{
    if (_window == nullptr)
    {
        return;
    }
    const bool scalesItself = glfwGetPlatform() == GLFW_PLATFORM_WAYLAND;
    // One the desktop does not show through would black out the screen.
    if (scalesItself && glfwGetWindowAttrib(_window, GLFW_TRANSPARENT_FRAMEBUFFER) != GLFW_FALSE)
    {
        if (glfwGetWindowAttrib(_window, GLFW_VISIBLE) == GLFW_FALSE)
        {
            CoverScreen(_window);
        }
        return;
    }

    // Hidden first when it is already up: a desktop that places windows itself
    // does it only as one appears, so a change of size would leave it off centre.
    glfwHideWindow(_window);

    // Wayland takes a size before scaling and scales it itself.
    const float scale = scalesItself ? 1.f : ContentScale();
    const int32_t scaledWidth  = static_cast<int32_t>(std::lround(static_cast<float>(width) * scale));
    const int32_t scaledHeight = static_cast<int32_t>(std::lround(static_cast<float>(height) * scale));
    glfwSetWindowSize(_window, scaledWidth, scaledHeight);
    if (!scalesItself)
    {
        Centre(_window, scaledWidth, scaledHeight);
    }
    glfwShowWindow(_window);
    if (scalesItself)
    {
        RemoveFrame(_window);
    }
}

WindowSize LaunchWindow::FramebufferSize() const
{
    WindowSize size;
    if (_window != nullptr)
    {
        glfwGetFramebufferSize(_window, &size.Width, &size.Height);
    }
    return size;
}

float LaunchWindow::ContentScale() const
{
    float scale = 1.f;
    if (_window != nullptr)
    {
        float scaleDown = 1.f;
        glfwGetWindowContentScale(_window, &scale, &scaleDown);
    }
    return scale;
}

void LaunchWindow::Swap() const
{
    if (_window != nullptr)
    {
        glfwSwapBuffers(_window);
    }
}

bool LaunchWindow::ShouldClose() const
{
    return _window != nullptr && glfwWindowShouldClose(_window) != GLFW_FALSE;
}

LaunchWindow::Procedure LaunchWindow::FindProcedure(const char *name)
{
    return glfwGetProcAddress(name);
}

} // namespace Assisi::Window
