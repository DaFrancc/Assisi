/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <doctest/doctest.h>

#include <Assisi/Geometry/MaterialData.hpp>
#include <Assisi/Image/Image.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/Impostor.hpp>
#include <Assisi/Render/ImpostorSettings.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace Geometry = Assisi::Geometry;
namespace Image = Assisi::Image;
namespace Render = Assisi::Render;

namespace
{

constexpr uint32_t kChannels = 4u;
constexpr uint32_t kAlpha = 3u;
constexpr uint32_t kPhotoSize = Render::kMinImpostorPhotoSize;
constexpr uint32_t kTextureSize = Render::kImpostorViewsAcross * kPhotoSize;

using Texels = std::vector<unsigned char>;

Texels NoTexels()
{
    return Texels(static_cast<size_t>(kTextureSize) * kTextureSize * kChannels, 0u);
}

size_t At(glm::uvec2 texel)
{
    return (static_cast<size_t>(texel.y) * kTextureSize + texel.x) * kChannels;
}

void Paint(Texels &texels, glm::uvec2 low, glm::uvec2 high, const std::array<unsigned char, kChannels> &value)
{
    for (uint32_t y = low.y; y < high.y; ++y)
    {
        for (uint32_t x = low.x; x < high.x; ++x)
        {
            for (uint32_t channel = 0u; channel < kChannels; ++channel)
            {
                texels[At({x, y}) + channel] = value[channel];
            }
        }
    }
}

} // namespace

TEST_CASE("Photos are taken from all around and above, and from nowhere below")
{
    const uint32_t last = Render::kImpostorViewsAcross - 1u;
    float nearestUp = -1.f;
    for (uint32_t row = 0u; row <= last; ++row)
    {
        for (uint32_t column = 0u; column <= last; ++column)
        {
            const glm::vec3 toward = Render::ImpostorViewDirection({column, row});
            CHECK(glm::length(toward) == doctest::Approx(1.f));
            CHECK(toward.y > -1e-6f);
            nearestUp = std::max(nearestUp, toward.y);
            const bool rim = row == 0u || column == 0u || row == last || column == last;
            CHECK((std::abs(toward.y) < 1e-6f) == rim);
        }
    }
    CHECK(nearestUp > 0.9f);
    // The square's corners are the four sides of the model.
    CHECK(Render::ImpostorViewDirection({last, last}).x == doctest::Approx(1.f));
    CHECK(Render::ImpostorViewDirection({last, 0u}).z == doctest::Approx(1.f));
}

TEST_CASE("A photo is upright, and its frame turns the way the model does")
{
    for (const glm::vec3 toward : {glm::normalize(glm::vec3(1.f, 0.f, 0.f)), glm::normalize(glm::vec3(1.f, 2.f, -3.f)),
                                   glm::vec3(0.f, 1.f, 0.f)})
    {
        const Render::ImpostorViewFrame frame = Render::FrameImpostorView(toward);
        CHECK(glm::length(glm::cross(frame.right, frame.up) - toward) < 1e-5f);
        CHECK(frame.right.y == doctest::Approx(0.f));
        CHECK(frame.up.y >= -1e-6f);
    }
}

TEST_CASE("What a photo does not show of the model takes the nearest it does, within the photo")
{
    Texels color = NoTexels();
    Texels shape = NoTexels();
    const uint32_t size = kPhotoSize;
    // A red model in the first photo, and a green one in the photo beside it.
    Paint(color, {40u, 20u}, {80u, 100u}, {200u, 0u, 0u, 255u});
    Paint(shape, {40u, 20u}, {80u, 100u}, {10u, 20u, 30u, 40u});
    Paint(color, {size + 60u, 60u}, {size + 70u, 70u}, {0u, 200u, 0u, 255u});

    const std::optional<Render::ImpostorPhotos> photos =
        Render::FinishImpostorPhotos(color, shape, kPhotoSize, Image::PixelFormat::Rgba8);
    REQUIRE(photos.has_value());
    const Texels &shown = photos->color.mips[0];
    CHECK(shown[At({0u, 0u})] == 200u);
    CHECK(shown[At({size - 1u, 64u})] == 200u);
    CHECK(shown[At({size - 1u, 64u}) + 1u] == 0u);
    CHECK(shown[At({size, 64u})] == 0u);
    CHECK(shown[At({size, 64u}) + 1u] == 200u);
    // It is still not there.
    CHECK(shown[At({0u, 0u}) + kAlpha] == 0u);
    CHECK(shown[At({50u, 50u}) + kAlpha] == 255u);
    const Texels &surface = photos->shape.mips[0];
    CHECK(surface[At({0u, 0u})] == 10u);
    CHECK(surface[At({0u, 0u}) + kAlpha] == 40u);

    // Small enough for a texel to be a whole photo, and no smaller.
    CHECK(photos->color.mips.size() == Image::MipLevelCount(size, size));
    CHECK(photos->shape.mips.size() == photos->color.mips.size());
}

TEST_CASE("A smaller copy of the normals holds only normals the model has")
{
    Texels color = NoTexels();
    Texels shape = NoTexels();
    const uint32_t size = kPhotoSize;
    Paint(color, {0u, 0u}, {size, size}, {100u, 100u, 100u, 255u});
    // Columns of leaves turned one way and the other.
    for (uint32_t x = 0u; x < size; ++x)
    {
        const unsigned char lean = x % 2u == 0u ? 10u : 250u;
        Paint(shape, {x, 0u}, {x + 1u, size}, {lean, 0u, 0u, 0u});
    }
    const std::optional<Render::ImpostorPhotos> photos =
        Render::FinishImpostorPhotos(color, shape, kPhotoSize, Image::PixelFormat::Rgba8);
    REQUIRE(photos.has_value());
    const Texels &half = photos->shape.mips[1];
    const uint32_t across = kTextureSize / 2u;
    uint32_t oneWay = 0u;
    uint32_t neither = 0u;
    for (uint32_t y = 0u; y < size / 2u; ++y)
    {
        for (uint32_t x = 0u; x < size / 2u; ++x)
        {
            const unsigned char lean = half[(static_cast<size_t>(y) * across + x) * kChannels];
            oneWay += lean == 10u ? 1u : 0u;
            neither += lean != 10u && lean != 250u ? 1u : 0u;
        }
    }
    CHECK(neither == 0u);
    // Half of each, near enough.
    const uint32_t all = size / 2u * (size / 2u);
    CHECK(oneWay > all * 2u / 5u);
    CHECK(oneWay < all * 3u / 5u);
}

TEST_CASE("The card is as wide as the widest photo shows the model")
{
    Texels color = NoTexels();
    const uint32_t size = kPhotoSize;
    Paint(color, {size / 2u - 10u, 0u}, {size / 2u + 10u, size}, {1u, 1u, 1u, 255u});
    // Off to one side in the last photo: as far as this from the middle.
    const uint32_t corner = kTextureSize - size;
    Paint(color, {corner + size / 2u, corner}, {corner + size / 2u + 32u, corner + 10u}, {1u, 1u, 1u, 255u});

    const std::optional<Render::ImpostorPhotos> photos =
        Render::FinishImpostorPhotos(color, NoTexels(), kPhotoSize, Image::PixelFormat::Rgba8);
    REQUIRE(photos.has_value());
    CHECK(photos->reach >= 0.5f);
    CHECK(photos->reach < 0.52f);

    // Farther still, to the other side.
    Paint(color, {size / 2u - 48u, 0u}, {size / 2u, 10u}, {1u, 1u, 1u, 255u});
    const std::optional<Render::ImpostorPhotos> wider =
        Render::FinishImpostorPhotos(color, NoTexels(), kPhotoSize, Image::PixelFormat::Rgba8);
    REQUIRE(wider.has_value());
    CHECK(wider->reach >= 0.75f);
    CHECK(wider->reach < 0.78f);

    CHECK_FALSE(
        Render::FinishImpostorPhotos(NoTexels(), NoTexels(), kPhotoSize, Image::PixelFormat::Rgba8).has_value());
    CHECK_FALSE(Render::FinishImpostorPhotos({}, {}, kPhotoSize, Image::PixelFormat::Rgba8).has_value());
}

TEST_CASE("The colour is compressed when asked, and never the normals")
{
    Texels color = NoTexels();
    Paint(color, {40u, 20u}, {80u, 100u}, {200u, 0u, 0u, 255u});
    const std::optional<Render::ImpostorPhotos> photos =
        Render::FinishImpostorPhotos(color, NoTexels(), kPhotoSize, Image::PixelFormat::Bc7);
    REQUIRE(photos.has_value());
    CHECK(photos->color.format == Image::PixelFormat::Bc7);
    CHECK(photos->color.colorSpace == Image::ColorSpace::Srgb);
    CHECK(photos->shape.format == Image::PixelFormat::Rgba8);
    CHECK(photos->shape.colorSpace == Image::ColorSpace::Linear);
    CHECK(Image::ValidateMipChain(photos->color));
}

TEST_CASE("The card carries the model's measurements from the middle of its photos")
{
    const Geometry::BoundingSphere bounds{glm::vec3(1.f, 5.f, 0.f), 5.f};
    const Geometry::Aabb box{glm::vec3(-1.f, 0.f, -2.f), glm::vec3(2.f, 10.f, 2.f)};
    const Geometry::MeshData card = Render::MakeImpostorCard(bounds, box, 0.5f);
    REQUIRE(card.Vertices.size() == 4u);
    REQUIRE(card.Indices.size() == 6u);
    const float radius = Render::ImpostorPhotoRadius(bounds);
    CHECK(radius > bounds.radius);
    for (const Geometry::Vertex &vertex : card.Vertices)
    {
        CHECK(std::abs(vertex.Position.x) == 1.f);
        CHECK(vertex.Position.z == radius);
        CHECK(vertex.Normal == bounds.center);
        CHECK(vertex.TextureCoordinates.x == doctest::Approx(0.5f * radius));
        // The farther side of the box, where the middle is not the sphere's.
        CHECK(glm::vec3(vertex.Tangent) == glm::vec3(2.f, 5.f, 2.f));
    }
    // Both triangles face whoever the card is turned to.
    for (size_t first = 0u; first < card.Indices.size(); first += 3u)
    {
        const glm::vec2 a(card.Vertices[card.Indices[first]].Position);
        const glm::vec2 b(card.Vertices[card.Indices[first + 1u]].Position);
        const glm::vec2 c(card.Vertices[card.Indices[first + 2u]].Position);
        CHECK((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x) > 0.f);
    }
}

TEST_CASE("A model that glows keeps its mesh, and so does one with next to no triangles")
{
    Render::Material plain;
    plain.Create(nullptr, 1u, Geometry::MaterialData{}, Render::MaterialTextures{});
    Geometry::MaterialData lit;
    lit.EmissiveFactor = glm::vec3(1.f, 0.5f, 0.f);
    Render::Material glowing;
    glowing.Create(nullptr, 2u, lit, Render::MaterialTextures{});
    CHECK(Render::CanBeImpostor(150u, std::array<const Render::Material *, 2>{&plain, nullptr}));
    CHECK_FALSE(Render::CanBeImpostor(150u, std::array<const Render::Material *, 2>{&plain, &glowing}));
    // A box.
    CHECK_FALSE(Render::CanBeImpostor(12u, std::array<const Render::Material *, 1>{&plain}));
}

TEST_CASE("The level photographed is the one the impostor takes over from")
{
    // Default sizes, an eighth of the screen's height and half of that at each
    // level after, double for a model with an impostor.
    const std::array<Geometry::LodRange, 3> defaults{};
    CHECK(Render::PlacedLevelSize(defaults[0], 0u, true) == doctest::Approx(0.25f));
    CHECK(Render::PlacedLevelSize(defaults[0], 0u, false) == doctest::Approx(0.125f));
    CHECK(Render::LevelBeforeImpostor(defaults) == 1u);

    // Levels that hold on longer than the impostor waits: the finest is drawn
    // down to it.
    std::array<Geometry::LodRange, 2> late{};
    late[0].ScreenSizeThreshold = 0.01f;
    CHECK(Render::LevelBeforeImpostor(late) == 0u);

    // All of the levels are used up before it.
    std::array<Geometry::LodRange, 2> early{};
    early[0].ScreenSizeThreshold = 0.5f;
    early[1].ScreenSizeThreshold = 0.3f;
    CHECK(Render::LevelBeforeImpostor(early) == 1u);
    CHECK(Render::LevelBeforeImpostor({}) == 0u);
}

TEST_CASE("Photos come in two sizes")
{
    CHECK(Render::ImpostorSettings{}.photoSize == 128u);
    CHECK(Render::Sanitized(Render::ImpostorSettings{.photoSize = 0u}).photoSize == 128u);
    CHECK(Render::Sanitized(Render::ImpostorSettings{.photoSize = 200u}).photoSize == 128u);
    CHECK(Render::Sanitized(Render::ImpostorSettings{.photoSize = 5000u}).photoSize == 256u);

    const uint32_t across = Render::kImpostorViewsAcross * Render::kMaxImpostorPhotoSize;
    const Texels covered(static_cast<size_t>(across) * across * kChannels, 255u);
    const std::optional<Render::ImpostorPhotos> photos =
        Render::FinishImpostorPhotos(covered, covered, Render::kMaxImpostorPhotoSize, Image::PixelFormat::Rgba8);
    REQUIRE(photos.has_value());
    CHECK(photos->color.width == across);
    CHECK(photos->shape.mips.size() == 9u);
}
