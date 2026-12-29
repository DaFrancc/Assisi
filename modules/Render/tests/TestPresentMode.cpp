/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestPresentMode.cpp
/// @brief Turning vsync off uses whichever way of not waiting a display has.

#include <doctest/doctest.h>

#include <array>

#include <Assisi/Render/Vulkan/VulkanContext.hpp>

using Assisi::Render::Vulkan::PresentModeFor;

TEST_CASE("Without vsync, the present mode is one that does not wait, where the display has one")
{
    constexpr std::array kAll{VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR};
    constexpr std::array kWholeFramesOnly{VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_MAILBOX_KHR};
    constexpr std::array kWaitsAlways{VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_FIFO_RELAXED_KHR};

    CHECK(PresentModeFor(false, kAll) == VK_PRESENT_MODE_IMMEDIATE_KHR);
    CHECK(PresentModeFor(false, kWholeFramesOnly) == VK_PRESENT_MODE_MAILBOX_KHR);
    CHECK(PresentModeFor(false, kWaitsAlways) == VK_PRESENT_MODE_FIFO_KHR);
    CHECK(PresentModeFor(true, kAll) == VK_PRESENT_MODE_FIFO_KHR);
}
