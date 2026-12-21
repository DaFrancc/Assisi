/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestFrameCapture.cpp
/// @brief A captured picture is written as the same PNG file, byte for byte,
/// every time, and a write that cannot happen says so.

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>
#include <vector>

#include <Assisi/Render/FrameCapture.hpp>

using namespace Assisi;

namespace
{
constexpr std::uint32_t kWidth = 5;
constexpr std::uint32_t kHeight = 3;

/// The PNG file GradientImage is written as.
constexpr std::array<std::uint8_t, 85> kGradientPng{
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00,
    0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x03, 0x08, 0x06, 0x00, 0x00, 0x00, 0x5b, 0x36, 0xc5, 0xf8, 0x00,
    0x00, 0x00, 0x1c, 0x49, 0x44, 0x41, 0x54, 0x78, 0x5e, 0x63, 0x64, 0x60, 0x60, 0xf8, 0x6f, 0xc4, 0x20,
    0xc7, 0x80, 0x8c, 0x59, 0x18, 0x52, 0xe4, 0x80, 0xe2, 0xa8, 0x18, 0xab, 0x20, 0x00, 0xab, 0x61, 0x04,
    0x3d, 0xb6, 0xca, 0xb0, 0x29, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

/// Red grows across, green down, blue along the diagonal; opaque throughout.
Render::CapturedImage GradientImage()
{
    constexpr std::uint32_t kRedStep = 50;
    constexpr std::uint32_t kGreenStep = 100;
    constexpr std::uint32_t kBlueStep = 30;
    constexpr std::uint8_t kOpaque = 255;

    Render::CapturedImage image{.rgba = {}, .width = kWidth, .height = kHeight};
    for (std::uint32_t y = 0; y < kHeight; ++y)
    {
        for (std::uint32_t x = 0; x < kWidth; ++x)
        {
            image.rgba.push_back(static_cast<std::uint8_t>(x * kRedStep));
            image.rgba.push_back(static_cast<std::uint8_t>(y * kGreenStep));
            image.rgba.push_back(static_cast<std::uint8_t>((x + y) * kBlueStep));
            image.rgba.push_back(kOpaque);
        }
    }
    return image;
}
} // namespace

TEST_CASE("A captured picture is written as exactly the PNG it always was")
{
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "assisi-frame-capture.png";
    REQUIRE(Render::FrameCapture::WritePng(GradientImage(), path.string()));

    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.is_open());
    const std::vector<char> written{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    file.close();
    std::error_code ignored;
    std::filesystem::remove(path, ignored);

    REQUIRE(written.size() == kGradientPng.size());
    for (std::size_t i = 0; i < kGradientPng.size(); ++i)
    {
        CAPTURE(i);
        CHECK(static_cast<std::uint8_t>(written[i]) == kGradientPng[i]);
    }
}

TEST_CASE("Writing a captured picture into a folder that does not exist fails")
{
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "assisi-frame-capture-no-such-folder" / "picture.png";
    CHECK_FALSE(Render::FrameCapture::WritePng(GradientImage(), path.string()));
}
