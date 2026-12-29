/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Geometry/Heightmap.hpp>

#include <algorithm>
#include <bit>
#include <cstring>
#include <utility>

namespace Assisi::Geometry
{

namespace
{

/// The payload is the size and then the heights, both as the machine holds
/// them in memory, so loading one is a copy.
static_assert(std::endian::native == std::endian::little, "Cooked heightmaps are stored little-endian.");

/// The bounds of the heights in one of the smallest blocks, its far edges
/// included: they are its neighbours' near edges too.
HeightBounds BlockBounds(const Heightmap &heightmap, uint32_t blockX, uint32_t blockZ)
{
    const uint32_t firstX = blockX * kHeightmapBlockQuads;
    const uint32_t firstZ = blockZ * kHeightmapBlockQuads;
    HeightBounds bounds{.low = heightmap.At(firstX, firstZ), .high = heightmap.At(firstX, firstZ)};
    for (uint32_t z = firstZ; z <= firstZ + kHeightmapBlockQuads; ++z)
    {
        for (uint32_t x = firstX; x <= firstX + kHeightmapBlockQuads; ++x)
        {
            const uint16_t height = heightmap.At(x, z);
            bounds.low = std::min(bounds.low, height);
            bounds.high = std::max(bounds.high, height);
        }
    }
    return bounds;
}

/// The bounds of blocks twice as wide as those of @p finer, which are
/// @p across a side.
std::vector<HeightBounds> CoarserBounds(const std::vector<HeightBounds> &finer, uint32_t across)
{
    const uint32_t half = across / 2u;
    std::vector<HeightBounds> coarser;
    coarser.reserve(static_cast<std::size_t>(half) * half);
    for (uint32_t z = 0; z < half; ++z)
    {
        for (uint32_t x = 0; x < half; ++x)
        {
            const std::size_t north = static_cast<std::size_t>(z) * 2u * across + static_cast<std::size_t>(x) * 2u;
            const std::size_t south = north + across;
            coarser.push_back(
                HeightBounds{.low = std::min({finer[north].low, finer[north + 1u].low, finer[south].low,
                                              finer[south + 1u].low}),
                             .high = std::max({finer[north].high, finer[north + 1u].high, finer[south].high,
                                               finer[south + 1u].high})});
        }
    }
    return coarser;
}

} // namespace

bool IsHeightmapSize(uint32_t size)
{
    return size >= kMinHeightmapSize && size <= kMaxHeightmapSize && std::has_single_bit(size - 1u);
}

std::expected<Heightmap, Core::AssetError> MakeHeightmap(std::vector<uint16_t> heights, uint32_t size)
{
    if (!IsHeightmapSize(size) || heights.size() != static_cast<std::size_t>(size) * size)
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::CorruptAsset, "the heights are not a square a heightmap can have"});
    }
    Heightmap heightmap{.heights = std::move(heights), .bounds = {}, .size = size};
    uint32_t across = (size - 1u) / kHeightmapBlockQuads;
    std::vector<HeightBounds> &smallest = heightmap.bounds.emplace_back();
    smallest.reserve(static_cast<std::size_t>(across) * across);
    for (uint32_t z = 0; z < across; ++z)
    {
        for (uint32_t x = 0; x < across; ++x)
        {
            smallest.push_back(BlockBounds(heightmap, x, z));
        }
    }
    for (; across > 1u; across /= 2u)
    {
        heightmap.bounds.push_back(CoarserBounds(heightmap.bounds.back(), across));
    }
    return heightmap;
}

std::vector<std::byte> WriteHeightmap(const Heightmap &heightmap)
{
    const std::size_t heightBytes = heightmap.heights.size() * sizeof(uint16_t);
    std::vector<std::byte> payload(sizeof(heightmap.size) + heightBytes);
    std::memcpy(payload.data(), &heightmap.size, sizeof(heightmap.size));
    std::memcpy(payload.data() + sizeof(heightmap.size), heightmap.heights.data(), heightBytes);
    return payload;
}

std::expected<Heightmap, Core::AssetError> ReadHeightmap(std::span<const std::byte> payload)
{
    uint32_t size = 0u;
    if (payload.size() < sizeof(size))
    {
        return std::unexpected(Core::AssetError{Core::AssetErrorCode::CorruptAsset, "the heightmap is cut short"});
    }
    std::memcpy(&size, payload.data(), sizeof(size));
    const std::span<const std::byte> stored = payload.subspan(sizeof(size));
    // Checked before allocating: a damaged size could ask for gigabytes.
    if (!IsHeightmapSize(size) || stored.size() != static_cast<std::size_t>(size) * size * sizeof(uint16_t))
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::CorruptAsset, "the heightmap's size and its heights disagree"});
    }
    std::vector<uint16_t> heights(static_cast<std::size_t>(size) * size);
    std::memcpy(heights.data(), stored.data(), stored.size());
    return MakeHeightmap(std::move(heights), size);
}

} // namespace Assisi::Geometry
