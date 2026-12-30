/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/Impostor.hpp>

#include <Assisi/Image/Compress.hpp>
#include <Assisi/Image/Mips.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <expected>
#include <utility>

namespace Assisi::Render
{
namespace
{

constexpr uint32_t kChannels = 4u;
constexpr uint32_t kAlpha = 3u;

/// Above this a direction is too near straight up to take "right" from.
constexpr float kStraightUp = 0.9999f;

/// How much larger than the model a photo shows.
constexpr float kPhotoMargin = 1.02f;

/// How much farther than seen in any photo the model is taken to reach: between
/// two of them it may stick out more than in either.
constexpr float kReachMargin = 1.02f;

/// One photo's place among the others.
struct PhotoPlace
{
    glm::uvec2 corner{0u};
    uint32_t size = 0u;

    /// Where its texel @p x, @p y starts.
    [[nodiscard]] size_t At(uint32_t x, uint32_t y) const
    {
        return (static_cast<size_t>(corner.y + y) * kImpostorViewsAcross * size + corner.x + x) * kChannels;
    }
};

/// One photo of the two textures, for spreading what the model covers over the
/// rest of it.
struct PhotoTexels
{
    std::vector<unsigned char> &color;
    std::vector<unsigned char> &shape;
    PhotoPlace place;
};

/// Gives texel @p to the surface of texel @p from, but none of its coverage.
void CopySurface(PhotoTexels &photo, size_t from, size_t to)
{
    std::copy_n(photo.color.begin() + static_cast<std::ptrdiff_t>(from), kAlpha,
                photo.color.begin() + static_cast<std::ptrdiff_t>(to));
    std::copy_n(photo.shape.begin() + static_cast<std::ptrdiff_t>(from), kChannels,
                photo.shape.begin() + static_cast<std::ptrdiff_t>(to));
}

/// Every texel the model does not cover takes the surface of the nearest it
/// does, spreading outward one texel at a time.
void FillAround(PhotoTexels photo)
{
    std::vector<glm::uvec2> edge;
    const uint32_t size = photo.place.size;
    std::vector<bool> filled(static_cast<size_t>(size) * size, false);
    const auto index = [size](glm::uvec2 at) { return static_cast<size_t>(at.y) * size + at.x; };
    for (uint32_t y = 0u; y < size; ++y)
    {
        for (uint32_t x = 0u; x < size; ++x)
        {
            if (photo.color[photo.place.At(x, y) + kAlpha] != 0u)
            {
                filled[index({x, y})] = true;
                edge.push_back({x, y});
            }
        }
    }
    constexpr std::array<glm::ivec2, 4> kBeside{glm::ivec2(1, 0), glm::ivec2(-1, 0), glm::ivec2(0, 1),
                                                glm::ivec2(0, -1)};
    for (size_t next = 0u; next < edge.size(); ++next)
    {
        const glm::uvec2 from = edge[next];
        for (const glm::ivec2 &step : kBeside)
        {
            // One off the near side wraps to a number past the far one.
            const glm::uvec2 to(glm::ivec2(from) + step);
            if (to.x >= size || to.y >= size || filled[index(to)])
            {
                continue;
            }
            CopySurface(photo, photo.place.At(from.x, from.y), photo.place.At(to.x, to.y));
            filled[index(to)] = true;
            edge.push_back(to);
        }
    }
}

/// How far from its middle column the photo at @p place shows the model, as a
/// share of half the photo; zero for an empty one.
float ReachIn(const std::vector<unsigned char> &color, const PhotoPlace &place)
{
    const float half = 0.5f * static_cast<float>(place.size);
    float reach = 0.f;
    for (uint32_t y = 0u; y < place.size; ++y)
    {
        for (uint32_t x = 0u; x < place.size; ++x)
        {
            if (color[place.At(x, y) + kAlpha] != 0u)
            {
                const float left = half - static_cast<float>(x);
                const float right = static_cast<float>(x + 1u) - half;
                reach = std::max({reach, left / half, right / half});
            }
        }
    }
    return reach;
}

/// Copies of a photo, each half the size of the last, down to one texel. Smaller
/// still, and one texel would be several photos.
uint32_t CopiesOf(uint32_t photoSize)
{
    return static_cast<uint32_t>(std::bit_width(photoSize));
}

/// Averaged, as colour is.
Image::DecodedImage WithAveragedCopies(const std::vector<unsigned char> &texels, uint32_t photoSize)
{
    Image::DecodedImage image;
    image.width = kImpostorViewsAcross * photoSize;
    image.height = image.width;
    image.colorSpace = Image::ColorSpace::Srgb;
    Image::BuildMipChain(image, texels.data(), true);
    image.mips.resize(std::min<size_t>(image.mips.size(), CopiesOf(photoSize)));
    return image;
}

/// Which of four texels, two by two, stands for them at @p x, @p y of the next
/// smaller copy. Scattered, or a tree's rows of leaves would show as stripes.
glm::uvec2 OneOfFour(uint32_t x, uint32_t y)
{
    // Any two large odd numbers, and a shift that brings their high bits down.
    constexpr uint32_t kMixX = 0x9E3779B1u;
    constexpr uint32_t kMixY = 0x85EBCA77u;
    constexpr uint32_t kHighBits = 15u;
    uint32_t mixed = x * kMixX + y * kMixY;
    mixed = (mixed ^ (mixed >> kHighBits)) * kMixY;
    mixed ^= mixed >> kHighBits;
    return glm::uvec2(mixed & 1u, (mixed >> 1u) & 1u);
}

/// Each texel one of the four it stands for. Averaged, leaves turned every way
/// would become one smooth surface, which catches more light than they do.
Image::DecodedImage WithPickedCopies(std::vector<unsigned char> texels, uint32_t photoSize)
{
    Image::DecodedImage image;
    image.width = kImpostorViewsAcross * photoSize;
    image.height = image.width;
    image.colorSpace = Image::ColorSpace::Linear;
    image.mips.push_back(std::move(texels));
    for (uint32_t copy = 1u; copy < CopiesOf(photoSize); ++copy)
    {
        const std::vector<unsigned char> &larger = image.mips.back();
        const uint32_t across = image.width >> copy;
        std::vector<unsigned char> smaller;
        smaller.reserve(static_cast<size_t>(across) * across * kChannels);
        for (uint32_t y = 0u; y < across; ++y)
        {
            for (uint32_t x = 0u; x < across; ++x)
            {
                const glm::uvec2 from = glm::uvec2(x, y) * 2u + OneOfFour(x, y);
                const size_t at = (static_cast<size_t>(from.y) * across * 2u + from.x) * kChannels;
                smaller.insert(smaller.end(), larger.begin() + static_cast<std::ptrdiff_t>(at),
                               larger.begin() + static_cast<std::ptrdiff_t>(at + kChannels));
            }
        }
        image.mips.push_back(std::move(smaller));
    }
    return image;
}

} // namespace

glm::vec3 ImpostorViewDirection(glm::uvec2 view)
{
    constexpr float kLastView = static_cast<float>(kImpostorViewsAcross - 1u);
    const glm::vec2 square = glm::vec2(view) / kLastView * 2.f - 1.f;
    const float x = 0.5f * (square.x + square.y);
    const float z = 0.5f * (square.x - square.y);
    return glm::normalize(glm::vec3(x, 1.f - std::abs(x) - std::abs(z), z));
}

float PlacedLevelSize(const Geometry::LodRange &lod, uint32_t level, bool impostor)
{
    const float size = Geometry::LodScreenSizeThreshold(lod, level);
    // No copy measures more than the whole screen, so past that the level would
    // never be drawn.
    return impostor ? std::min(size * kImpostorLevelsSooner, 1.f) : size;
}

uint32_t LevelBeforeImpostor(std::span<const Geometry::LodRange> lods)
{
    uint32_t level = 0u;
    while (level + 1u < lods.size() && PlacedLevelSize(lods[level], level, true) > kImpostorScreenSize)
    {
        ++level;
    }
    return level;
}

ImpostorViewFrame FrameImpostorView(const glm::vec3 &toward)
{
    const glm::vec3 right = toward.y > kStraightUp ? glm::vec3(1.f, 0.f, 0.f)
                                                   : glm::normalize(glm::cross(glm::vec3(0.f, 1.f, 0.f), toward));
    return ImpostorViewFrame{.right = right, .up = glm::cross(toward, right), .toward = toward};
}

float ImpostorPhotoRadius(const Geometry::BoundingSphere &bounds)
{
    return bounds.radius * kPhotoMargin;
}

std::optional<ImpostorPhotos> FinishImpostorPhotos(std::vector<unsigned char> color, std::vector<unsigned char> shape,
                                                   uint32_t photoSize, Image::PixelFormat format)
{
    const size_t across = static_cast<size_t>(kImpostorViewsAcross) * photoSize;
    const size_t bytes = across * across * kChannels;
    if (color.size() != bytes || shape.size() != bytes)
    {
        return std::nullopt;
    }
    ImpostorPhotos photos;
    for (uint32_t row = 0u; row < kImpostorViewsAcross; ++row)
    {
        for (uint32_t column = 0u; column < kImpostorViewsAcross; ++column)
        {
            const PhotoPlace place{.corner = glm::uvec2(column, row) * photoSize, .size = photoSize};
            photos.reach = std::max(photos.reach, ReachIn(color, place));
            FillAround(PhotoTexels{.color = color, .shape = shape, .place = place});
        }
    }
    if (photos.reach == 0.f)
    {
        return std::nullopt;
    }
    photos.reach = std::min(photos.reach * kReachMargin, 1.f);
    photos.color = WithAveragedCopies(color, photoSize);
    Image::PreserveAlphaCoverage(photos.color, kImpostorCutoff);
    photos.shape = WithPickedCopies(std::move(shape), photoSize);
    if (format == Image::PixelFormat::Rgba8)
    {
        return photos;
    }
    std::expected<Image::DecodedImage, Core::AssetError> compressed =
        Image::Compress(photos.color, format, Image::CompressQuality::Fast);
    if (!compressed)
    {
        return std::nullopt;
    }
    photos.color = std::move(*compressed);
    return photos;
}

Geometry::MeshData MakeImpostorCard(const Geometry::BoundingSphere &bounds, const Geometry::Aabb &box, float reach)
{
    const float radius = ImpostorPhotoRadius(bounds);
    const glm::vec3 extent = glm::max(glm::abs(box.min - bounds.center), glm::abs(box.max - bounds.center));
    Geometry::MeshData card;
    constexpr std::array<glm::vec2, 4> kCorners{glm::vec2(-1.f, -1.f), glm::vec2(1.f, -1.f), glm::vec2(1.f, 1.f),
                                                glm::vec2(-1.f, 1.f)};
    for (const glm::vec2 &corner : kCorners)
    {
        card.Vertices.push_back(Geometry::Vertex{.Position = glm::vec3(corner, radius),
                                                 .Normal = bounds.center,
                                                 .TextureCoordinates = glm::vec2(reach * radius, 0.f),
                                                 .Tangent = glm::vec4(extent, 0.f)});
    }
    card.Indices = {0u, 1u, 2u, 0u, 2u, 3u};
    return card;
}

bool CanBeImpostor(uint32_t triangles, std::span<const Material *const> materials)
{
    return triangles >= kFewestImpostorTriangles &&
           std::ranges::none_of(
               materials, [](const Material *material)
               { return material != nullptr && (material->Constants().flags.x & kMaterialFlagHasEmissive) != 0u; });
}

} // namespace Assisi::Render
