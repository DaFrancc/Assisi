/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Geometry/GroundMask.hpp>

#include <bit>
#include <cstring>
#include <utility>

namespace Assisi::Geometry
{

namespace
{

/// The payload is the size, as the machine holds it, and then the greys.
static_assert(std::endian::native == std::endian::little, "Cooked ground masks are stored little-endian.");

bool Fits(uint32_t size, std::size_t greys)
{
    return size > 0u && size <= kMaxGroundMaskSize && greys == static_cast<std::size_t>(size) * size;
}

} // namespace

std::expected<GroundMask, Core::AssetError> MakeGroundMask(std::vector<uint8_t> greys, uint32_t size)
{
    if (!Fits(size, greys.size()))
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::CorruptAsset, "the greys are not a square a ground mask can have"});
    }
    return GroundMask{.greys = std::move(greys), .size = size};
}

std::vector<std::byte> WriteGroundMask(const GroundMask &mask)
{
    std::vector<std::byte> payload(sizeof(mask.size) + mask.greys.size());
    std::memcpy(payload.data(), &mask.size, sizeof(mask.size));
    std::memcpy(payload.data() + sizeof(mask.size), mask.greys.data(), mask.greys.size());
    return payload;
}

std::expected<GroundMask, Core::AssetError> ReadGroundMask(std::span<const std::byte> payload)
{
    uint32_t size = 0u;
    if (payload.size() < sizeof(size))
    {
        return std::unexpected(Core::AssetError{Core::AssetErrorCode::CorruptAsset, "the ground mask is cut short"});
    }
    std::memcpy(&size, payload.data(), sizeof(size));
    const std::span<const std::byte> stored = payload.subspan(sizeof(size));
    // Checked before allocating: a damaged size could ask for gigabytes.
    if (!Fits(size, stored.size()))
    {
        return std::unexpected(
            Core::AssetError{Core::AssetErrorCode::CorruptAsset, "the ground mask's size and its greys disagree"});
    }
    GroundMask mask{.greys = std::vector<uint8_t>(stored.size()), .size = size};
    std::memcpy(mask.greys.data(), stored.data(), stored.size());
    return mask;
}

} // namespace Assisi::Geometry
