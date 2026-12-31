/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include "WindowFrame.hpp"

#include <GLFW/glfw3.h>

namespace Assisi::Window
{
namespace
{

/// The longest a desktop is waited for to say the frame is gone. One that has
/// nothing to say about it costs the start this much.
constexpr double kFrameAnswerSeconds = 0.05;

} // namespace

void RemoveFrame(GLFWwindow *window)
{
    // A Wayland desktop that draws frames itself gives one to every window it is
    // first shown, whatever the window was made with, and drops it only when
    // asked after that. GLFW asks only on a change, so it is told of one.
    glfwSetWindowAttrib(window, GLFW_DECORATED, GLFW_TRUE);
    glfwSetWindowAttrib(window, GLFW_DECORATED, GLFW_FALSE);
    // Answered before anything is drawn, or the first picture has the frame.
    glfwWaitEventsTimeout(kFrameAnswerSeconds);
}

} // namespace Assisi::Window
