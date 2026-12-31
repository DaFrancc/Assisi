/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file WindowFrame.hpp
/// @brief Taking the title bar and borders off a window that is on screen.

struct GLFWwindow;

namespace Assisi::Window
{

/// @brief Takes the frame off @p window, which must be on screen, and gives the
/// desktop a moment to say it is gone.
void RemoveFrame(GLFWwindow *window);

} // namespace Assisi::Window
