/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file Grey16Png.hpp
/// @brief A greyscale PNG written in memory, for tests of what reads one:
///        stored uncompressed, so it needs no library.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace Assisi::Testing
{

/// @brief How many bits a pixel has.
enum class GreyDepth : std::uint8_t
{
    Eight = 8,
    Sixteen = 16,
};

namespace PngDetail
{

/// The largest stored block deflate allows.
inline constexpr std::size_t kMaxStoredBlock = 65535;

inline void PutBigEndian(std::vector<std::uint8_t> &out, std::uint32_t value)
{
    for (const std::uint32_t shift : {24u, 16u, 8u, 0u})
    {
        out.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

inline std::uint32_t Crc32(std::span<const std::uint8_t> bytes)
{
    constexpr std::uint32_t kPolynomial = 0xEDB88320u;
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const std::uint8_t byte : bytes)
    {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit)
        {
            crc = (crc & 1u) != 0u ? (crc >> 1u) ^ kPolynomial : crc >> 1u;
        }
    }
    return ~crc;
}

inline std::uint32_t Adler32(std::span<const std::uint8_t> bytes)
{
    constexpr std::uint32_t kModulus = 65521u;
    std::uint32_t low = 1u;
    std::uint32_t high = 0u;
    for (const std::uint8_t byte : bytes)
    {
        low = (low + byte) % kModulus;
        high = (high + low) % kModulus;
    }
    return (high << 16u) | low;
}

inline void PutChunk(std::vector<std::uint8_t> &out, std::string_view type, std::span<const std::uint8_t> data)
{
    PutBigEndian(out, static_cast<std::uint32_t>(data.size()));
    std::vector<std::uint8_t> checked(type.begin(), type.end());
    checked.insert(checked.end(), data.begin(), data.end());
    out.insert(out.end(), checked.begin(), checked.end());
    PutBigEndian(out, Crc32(checked));
}

} // namespace PngDetail

/// @brief @p texels, in rows of @p width from the top, as a PNG of @p depth;
///        an 8-bit one keeps each value's high byte.
inline std::vector<std::byte> MakeGreyPng(std::span<const std::uint16_t> texels, std::uint32_t width,
                                          GreyDepth depth = GreyDepth::Sixteen)
{
    std::vector<std::uint8_t> rows;
    for (std::size_t index = 0; index < texels.size(); ++index)
    {
        if (index % width == 0)
        {
            rows.push_back(0u); // this row is unfiltered
        }
        rows.push_back(static_cast<std::uint8_t>(texels[index] >> 8u));
        if (depth == GreyDepth::Sixteen)
        {
            rows.push_back(static_cast<std::uint8_t>(texels[index] & 0xFFu));
        }
    }

    std::vector<std::uint8_t> stream{0x78u, 0x01u}; // zlib, no preset dictionary
    for (std::size_t at = 0; at < rows.size(); at += PngDetail::kMaxStoredBlock)
    {
        const std::size_t length = std::min(PngDetail::kMaxStoredBlock, rows.size() - at);
        stream.push_back(at + length == rows.size() ? 1u : 0u);
        for (const std::size_t field : {length, ~length})
        {
            stream.push_back(static_cast<std::uint8_t>(field & 0xFFu));
            stream.push_back(static_cast<std::uint8_t>((field >> 8u) & 0xFFu));
        }
        stream.insert(stream.end(), rows.begin() + static_cast<std::ptrdiff_t>(at),
                      rows.begin() + static_cast<std::ptrdiff_t>(at + length));
    }
    PngDetail::PutBigEndian(stream, PngDetail::Adler32(rows));

    std::vector<std::uint8_t> header;
    PngDetail::PutBigEndian(header, width);
    PngDetail::PutBigEndian(header, static_cast<std::uint32_t>(texels.size() / width));
    header.insert(header.end(), {static_cast<std::uint8_t>(depth), 0u, 0u, 0u, 0u}); // greyscale, not interlaced

    std::vector<std::uint8_t> file{0x89u, 'P', 'N', 'G', '\r', '\n', 0x1Au, '\n'};
    PngDetail::PutChunk(file, "IHDR", header);
    PngDetail::PutChunk(file, "IDAT", stream);
    PngDetail::PutChunk(file, "IEND", {});
    const std::span<const std::byte> bytes = std::as_bytes(std::span(file));
    return {bytes.begin(), bytes.end()};
}

} // namespace Assisi::Testing
