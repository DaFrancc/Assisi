/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Geometry/HeightmapImport.hpp>

#include <Assisi/Image/Decode.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace Assisi::Geometry
{

namespace
{

/// The largest image read: twice the largest heightmap, which shrinks to it.
constexpr uint32_t kMaxImageSize = 2u * (kMaxHeightmapSize - 1u) + 1u;

constexpr std::size_t kCubicTaps = 4u;

/// Which four heights along a line one new height is read from, the first
/// possibly one before the line's start, and how much of each.
struct CubicTap
{
    std::array<float, kCubicTaps> weights{};
    int64_t first = 0;
};

/// The Catmull-Rom weights @p t of the way from the second height to the third.
std::array<float, kCubicTaps> CubicWeights(float t)
{
    const float t2 = t * t;
    const float t3 = t2 * t;
    return {0.5f * (-t3 + 2.0f * t2 - t), 0.5f * (3.0f * t3 - 5.0f * t2 + 2.0f), 0.5f * (-3.0f * t3 + 4.0f * t2 + t),
            0.5f * (t3 - t2)};
}

std::vector<CubicTap> CubicTapsFor(uint32_t from, uint32_t to)
{
    std::vector<CubicTap> taps(to);
    for (uint32_t index = 0; index < to; ++index)
    {
        const double place = static_cast<double>(index) * static_cast<double>(from - 1u) / static_cast<double>(to - 1u);
        const double below = std::min(std::floor(place), static_cast<double>(from - 2u));
        taps[index] = CubicTap{.weights = CubicWeights(static_cast<float>(place - below)),
                               .first = static_cast<int64_t>(below) - 1};
    }
    return taps;
}

/// A row or a column of heights.
struct Line
{
    const float *first = nullptr;
    std::size_t stride = 1u;
    int64_t count = 0;

    [[nodiscard]] float Within(int64_t index) const { return first[static_cast<std::size_t>(index) * stride]; }

    /// Past either end the slope there carries on, so a hillside running off
    /// the map does not level out at its edge.
    [[nodiscard]] float At(int64_t index) const
    {
        if (index < 0)
        {
            return 2.0f * Within(0) - Within(1);
        }
        if (index >= count)
        {
            return 2.0f * Within(count - 1) - Within(count - 2);
        }
        return Within(index);
    }
};

float ReadAt(const Line &line, const CubicTap &tap)
{
    float height = 0.0f;
    for (std::size_t k = 0; k < kCubicTaps; ++k)
    {
        height += tap.weights[k] * line.At(tap.first + static_cast<int64_t>(k));
    }
    return height;
}

} // namespace

uint32_t HeightmapSizeFor(uint32_t imageSize)
{
    const double doublings = std::round(std::log2(static_cast<double>(std::max(imageSize, 2u) - 1u)));
    const double quads = std::exp2(doublings);
    return std::clamp(static_cast<uint32_t>(quads) + 1u, kMinHeightmapSize, kMaxHeightmapSize);
}

std::vector<uint16_t> ResampleHeights(std::span<const uint16_t> heights, uint32_t from, uint32_t to)
{
    if (from == to)
    {
        return std::vector<uint16_t>(heights.begin(), heights.end());
    }
    const std::vector<CubicTap> taps = CubicTapsFor(from, to);
    const std::vector<float> source(heights.begin(), heights.end());

    // Each source row to its new width, then each new column to its new height.
    std::vector<float> widened(static_cast<std::size_t>(from) * to);
    for (uint32_t z = 0; z < from; ++z)
    {
        const Line row{.first = source.data() + static_cast<std::size_t>(z) * from, .stride = 1u, .count = from};
        for (uint32_t x = 0; x < to; ++x)
        {
            widened[static_cast<std::size_t>(z) * to + x] = ReadAt(row, taps[x]);
        }
    }
    std::vector<uint16_t> resampled(static_cast<std::size_t>(to) * to);
    for (uint32_t z = 0; z < to; ++z)
    {
        for (uint32_t x = 0; x < to; ++x)
        {
            const Line column{.first = widened.data() + x, .stride = to, .count = from};
            const float height = std::clamp(ReadAt(column, taps[z]), 0.0f, kHeightmapMaxHeight);
            resampled[static_cast<std::size_t>(z) * to + x] = static_cast<uint16_t>(std::lround(height));
        }
    }
    return resampled;
}

std::expected<Heightmap, Core::AssetError> ImportHeightmap(std::span<const std::byte> file)
{
    std::expected<Image::Grey16Image, Core::AssetError> image =
        Image::DecodeGrey16(file, Image::ImageExtent{.width = kMaxImageSize, .height = kMaxImageSize});
    if (!image)
    {
        return std::unexpected(image.error());
    }
    if (image->width != image->height || image->width < 2u)
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::UnsupportedEncoding, "a heightmap's image must be square"});
    }
    const uint32_t size = HeightmapSizeFor(image->width);
    return MakeHeightmap(ResampleHeights(image->texels, image->width, size), size);
}

} // namespace Assisi::Geometry
