/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file Impostor.hpp
/// @brief A model far off as one flat card, showing a photo of it taken from
/// nearest the direction it is seen from.
///
/// The photos hold the surface before any light falls on it, so a card is lit
/// and shaded where it stands like the model it is of. ImpostorMaker takes them;
/// nothing here touches the graphics card.

#include <Assisi/Geometry/Bounds.hpp>
#include <Assisi/Geometry/MeshData.hpp>
#include <Assisi/Image/Image.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/Material.hpp>
#include <Assisi/Render/MeshBuffer.hpp>
#include <Assisi/Render/Texture.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace Assisi::Render
{

/// @brief Photos along each side of the square they are kept in. Must match
/// impostor/views.glsl's kViewsAcross and impostor/photo.glsl's kPhotosAcross.
inline constexpr uint32_t kImpostorViewsAcross = 8u;

/// @brief The share of the screen's height below which a copy is drawn as its
/// impostor.
inline constexpr float kImpostorScreenSize = 1.f / 8.f;

/// @brief How many times larger a copy that will become an impostor is when
/// each of its detail levels hands over. At the sizes a model without one uses,
/// the impostor would take over from the finest level and the rest never draw.
inline constexpr float kImpostorLevelsSooner = 2.f;

/// @brief The share of the screen's height placed copies are drawn at @p level
/// down to.
[[nodiscard]] float PlacedLevelSize(const Geometry::LodRange &lod, uint32_t level, bool impostor);

/// @brief The level of @p lods a copy is drawn at when its impostor takes over,
/// which is the one to photograph: another level's leaves are in other places,
/// and the change would show.
[[nodiscard]] uint32_t LevelBeforeImpostor(std::span<const Geometry::LodRange> lods);

/// @brief How much of a texel the model must cover for the card to be there.
/// A little under half, or twigs one texel wide would be lost.
inline constexpr float kImpostorCutoff = 0.45f;

/// @brief How a photo is framed, in the model's own space.
struct ImpostorViewFrame
{
    glm::vec3 right{1.f, 0.f, 0.f};
    glm::vec3 up{0.f, 1.f, 0.f};
    glm::vec3 toward{0.f, 0.f, 1.f}; ///< From the model to the camera.
};

/// @brief The direction photo @p view, by column and row, is taken from. They
/// cover everything above the model's horizon. Must match impostor/views.glsl's
/// ViewDirection.
[[nodiscard]] glm::vec3 ImpostorViewDirection(glm::uvec2 view);

/// @brief The frame of a photo taken from @p toward. Must match
/// impostor/views.glsl's FrameToward.
[[nodiscard]] ImpostorViewFrame FrameImpostorView(const glm::vec3 &toward);

/// @brief The radius the photos of a model inside @p bounds show: a little more
/// than its own, so nothing touches a photo's edge.
[[nodiscard]] float ImpostorPhotoRadius(const Geometry::BoundingSphere &bounds);

/// @brief A model's photos, ready for the graphics card.
struct ImpostorPhotos
{
    /// The colour, and in alpha how much of the texel the model covers.
    Image::DecodedImage color;
    /// The normal, the depth and the gloss; impostor/texels.glsl packs them.
    Image::DecodedImage shape;
    /// How far the model reaches from the upright line through its middle, as a
    /// share of the radius the photos show.
    float reach = 0.f;
};

/// @brief Turns what was photographed into textures: fills what the model does
/// not cover from what it does, so no smaller copy mixes the background in,
/// makes the smaller copies, and compresses the colour to @p format. The shape
/// stays as it is: neighbouring leaves have nothing in common for a block of
/// texels to be stored by, and forcing them to would even out their normals.
///
/// @param color,shape RGBA8, every photo in one square, kImpostorViewsAcross of
///        them each way.
/// @param photoSize Texels across one photo, a power of two.
/// @return nothing when the photos are empty or could not be compressed.
[[nodiscard]] std::optional<ImpostorPhotos> FinishImpostorPhotos(std::vector<unsigned char> color,
                                                                 std::vector<unsigned char> shape, uint32_t photoSize,
                                                                 Image::PixelFormat format);

/// @brief The card's mesh, which carries what impostor.vert has to know of the
/// model. @p reach is ImpostorPhotos' own.
[[nodiscard]] Geometry::MeshData MakeImpostorCard(const Geometry::BoundingSphere &bounds, const Geometry::Aabb &box,
                                                  float reach);

/// @brief The fewest triangles far off that a photo saves anything on. A box has
/// twelve: it draws as fast as its card, and keeps its corners.
inline constexpr uint32_t kFewestImpostorTriangles = 16u;

/// @brief Whether a photo should stand for a model of @p materials, a null one
/// being a slot nothing is drawn with.
///
/// Not for one that glows: the photos do not hold its light, and it would go dark
/// far off.
/// @param triangles In the model's coarsest level.
[[nodiscard]] bool CanBeImpostor(uint32_t triangles, std::span<const Material *const> materials);

/// @brief What an impostor is of.
struct ImpostorSubject
{
    std::vector<uint32_t> materials; ///< Material ids, by slot.
    uint32_t mesh = 0u;              ///< MeshBuffer::Id.

    friend bool operator==(const ImpostorSubject &, const ImpostorSubject &) = default;
};

/// @brief A model's impostor, ready to draw. The AssetCache keeps them.
struct Impostor
{
    ImpostorSubject subject;
    MeshBuffer card;
    Material material;
    Texture color;
    Texture shape;
    /// The materials' constants when the photos were taken.
    std::vector<MaterialConstants> taken;
    /// Texels across one of its photos.
    uint32_t photoSize = 0u;
};

} // namespace Assisi::Render
