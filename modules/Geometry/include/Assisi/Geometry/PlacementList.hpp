/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file PlacementList.hpp
/// @brief Where many copies of a few models stand: the placement list asset kind.
///
/// A placement is one copy: a tree, a rock, a fence post. The list says what
/// kind each is by name, and leaves the model to whoever draws it.
///
/// Registered by PlacementListKind.cpp and cooked by PlacementListCook.cpp,
/// which both build as OBJECT libraries so the linker cannot drop them.

#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Core/Errors.hpp>
#include <Assisi/Math/GLM.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Assisi::Geometry
{

inline constexpr std::string_view kPlacementListKindName = "placement list";
/// @brief The id cooked blobs of this kind carry.
inline constexpr Core::AssetKindId kPlacementListKind{kPlacementListKindName};

/// @brief Metres along each side of the squares a list is sorted into. A square
/// out of view is skipped whole: smaller ones skip more placements, and there are
/// more of them to test.
inline constexpr float kPlacementSquareSize = 64.f;

/// @brief The most kinds one list may name.
inline constexpr std::uint32_t kMaxPlacementKinds = 1024u;

/// @brief One copy of a model.
struct Placement
{
    glm::quat rotation{1.f, 0.f, 0.f, 0.f};
    /// Metres from the list's origin.
    glm::vec3 position{0.f};
    /// How large it is; 1 is the size of its model.
    float size = 1.f;
    /// Which of the list's kinds it is.
    std::uint32_t kind = 0u;
    /// Its row in the source file, from 0: what names it to a game, since
    /// sorting moves it.
    std::uint32_t number = 0u;
};

/// @brief The placements of one square, which are next to each other in the list.
struct PlacementSquare
{
    /// The square's corner with the smallest x and z, in metres from the
    /// list's origin.
    glm::vec2 corner{0.f};
    std::uint32_t firstPlacement = 0u;
    std::uint32_t placementCount = 0u;
};

/// @brief Every placement, sorted by square and within one by kind.
struct PlacementList
{
    std::vector<std::string> kinds;
    std::vector<Placement> placements;
    std::vector<PlacementSquare> squares;
    /// Where each placement is in `placements`, by its number.
    std::vector<std::uint32_t> places;
};

/// @brief The list of @p placements, numbered from 0 in the order given.
///
/// @return the list; CorruptAsset when a placement is of no kind in @p kinds, or
///         its position, rotation or size is not a usable number.
[[nodiscard]] std::expected<PlacementList, Core::AssetError> MakePlacementList(std::vector<std::string> kinds,
                                                                               std::vector<Placement> placements);

/// @brief @p list as a cooked payload.
[[nodiscard]] std::vector<std::byte> WritePlacementList(const PlacementList &list);

/// @brief The list WritePlacementList stored in @p payload.
[[nodiscard]] std::expected<PlacementList, Core::AssetError> ReadPlacementList(std::span<const std::byte> payload);

} // namespace Assisi::Geometry
