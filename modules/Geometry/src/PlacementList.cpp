/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Geometry/PlacementList.hpp>

#include <Assisi/Math/Float.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <tuple>
#include <type_traits>
#include <utility>

namespace Assisi::Geometry
{
namespace
{

/// The payload is the counts, the kinds' names and then the placements as the
/// machine holds them in memory, in the order of their numbers.
static_assert(std::endian::native == std::endian::little, "Cooked placement lists are stored little-endian.");

/// The furthest a placement may stand from the origin along any axis, in metres:
/// past it a float no longer tells centimetres apart.
constexpr float kFurthestPlacement = 65536.f;

/// The longest name a kind may have.
constexpr std::uint32_t kLongestKindName = 256u;

/// The shortest a rotation may be before it is made unit length: anything less
/// points nowhere in particular.
constexpr float kShortestRotation = 1e-3f;

/// A placement as the payload holds it: its number is its place there.
struct StoredPlacement
{
    std::array<float, 3> position{};
    /// x, y, z, w.
    std::array<float, 4> rotation{};
    float size = 0.f;
    std::uint32_t kind = 0u;
};
static_assert(sizeof(StoredPlacement) == 36 && std::is_trivially_copyable_v<StoredPlacement>);

Core::AssetError Corrupt(std::string_view what)
{
    return Core::AssetError{Core::AssetErrorCode::CorruptAsset, what};
}

bool IsNear(float metres)
{
    return Math::IsFinite(metres) && std::abs(metres) <= kFurthestPlacement;
}

bool IsUsable(const Placement &placement, std::size_t kinds)
{
    const glm::quat &rotation = placement.rotation;
    return placement.kind < kinds && IsNear(placement.position.x) && IsNear(placement.position.y) &&
           IsNear(placement.position.z) && Math::IsFinite(rotation.x) && Math::IsFinite(rotation.y) &&
           Math::IsFinite(rotation.z) && Math::IsFinite(rotation.w) && glm::length(rotation) >= kShortestRotation &&
           Math::IsFinite(placement.size) && placement.size > 0.f;
}

/// The column or row of squares @p metres is in.
std::int32_t SquareOf(float metres)
{
    return static_cast<std::int32_t>(std::floor(metres / kPlacementSquareSize));
}

/// Rows of squares first, then squares, then kinds; the number last, so the
/// same file always sorts the same way.
bool StandsBefore(const Placement &left, const Placement &right)
{
    using Key = std::tuple<std::int32_t, std::int32_t, std::uint32_t, std::uint32_t>;
    const Key leftKey(SquareOf(left.position.z), SquareOf(left.position.x), left.kind, left.number);
    const Key rightKey(SquareOf(right.position.z), SquareOf(right.position.x), right.kind, right.number);
    return leftKey < rightKey;
}

template <typename T> void Append(std::vector<std::byte> &payload, std::span<const T> values)
{
    static_assert(std::is_trivially_copyable_v<T>);
    const std::span<const std::byte> bytes = std::as_bytes(values);
    payload.insert(payload.end(), bytes.begin(), bytes.end());
}

/// Takes one T off the front of @p payload; false when it is too short.
template <typename T> bool Take(std::span<const std::byte> &payload, T &value)
{
    static_assert(std::is_trivially_copyable_v<T>);
    if (payload.size() < sizeof(T))
    {
        return false;
    }
    std::memcpy(&value, payload.data(), sizeof(T));
    payload = payload.subspan(sizeof(T));
    return true;
}

bool TakeName(std::span<const std::byte> &payload, std::string &name)
{
    std::uint32_t length = 0u;
    if (!Take(payload, length) || length > kLongestKindName || payload.size() < length)
    {
        return false;
    }
    name.resize(length);
    std::memcpy(name.data(), payload.data(), length);
    payload = payload.subspan(length);
    return true;
}

} // namespace

std::expected<PlacementList, Core::AssetError> MakePlacementList(std::vector<std::string> kinds,
                                                                 std::vector<Placement> placements)
{
    if (kinds.size() > kMaxPlacementKinds)
    {
        return std::unexpected(Corrupt("the list names more kinds than one may"));
    }
    if (std::ranges::any_of(kinds, [](const std::string &name) { return name.size() > kLongestKindName; }))
    {
        return std::unexpected(Corrupt("a kind's name is too long"));
    }
    for (std::size_t index = 0; index < placements.size(); ++index)
    {
        if (!IsUsable(placements[index], kinds.size()))
        {
            return std::unexpected(Corrupt("a placement's kind, position, rotation or size is not one it can have"));
        }
        placements[index].rotation = glm::normalize(placements[index].rotation);
        placements[index].number = static_cast<std::uint32_t>(index);
    }
    std::ranges::sort(placements, StandsBefore);

    PlacementList list{.kinds = std::move(kinds), .placements = std::move(placements), .squares = {}, .places = {}};
    list.places.resize(list.placements.size());
    glm::ivec2 lastSquare(0);
    for (std::uint32_t place = 0; place < list.placements.size(); ++place)
    {
        const Placement &placement = list.placements[place];
        list.places[placement.number] = place;
        const glm::ivec2 square(SquareOf(placement.position.x), SquareOf(placement.position.z));
        if (list.squares.empty() || square != lastSquare)
        {
            list.squares.push_back(PlacementSquare{
                .corner = glm::vec2(square) * kPlacementSquareSize, .firstPlacement = place, .placementCount = 0u});
            lastSquare = square;
        }
        ++list.squares.back().placementCount;
    }
    return list;
}

std::vector<std::byte> WritePlacementList(const PlacementList &list)
{
    std::vector<std::byte> payload;
    const std::uint32_t counts[] = {static_cast<std::uint32_t>(list.kinds.size()),
                                    static_cast<std::uint32_t>(list.placements.size())};
    Append(payload, std::span<const std::uint32_t>(counts));
    for (const std::string &name : list.kinds)
    {
        const std::uint32_t length = static_cast<std::uint32_t>(name.size());
        Append(payload, std::span<const std::uint32_t>(&length, 1u));
        Append(payload, std::span<const char>(name));
    }
    std::vector<StoredPlacement> stored;
    stored.reserve(list.placements.size());
    for (const std::uint32_t place : list.places)
    {
        const Placement &placement = list.placements[place];
        const glm::vec3 &position = placement.position;
        const glm::quat &rotation = placement.rotation;
        stored.push_back(StoredPlacement{.position = {position.x, position.y, position.z},
                                         .rotation = {rotation.x, rotation.y, rotation.z, rotation.w},
                                         .size = placement.size,
                                         .kind = placement.kind});
    }
    Append(payload, std::span<const StoredPlacement>(stored));
    return payload;
}

std::expected<PlacementList, Core::AssetError> ReadPlacementList(std::span<const std::byte> payload)
{
    std::uint32_t kindCount = 0u;
    std::uint32_t placementCount = 0u;
    if (!Take(payload, kindCount) || !Take(payload, placementCount) || kindCount > kMaxPlacementKinds)
    {
        return std::unexpected(Corrupt("the placement list is cut short"));
    }
    std::vector<std::string> kinds(kindCount);
    for (std::string &name : kinds)
    {
        if (!TakeName(payload, name))
        {
            return std::unexpected(Corrupt("a kind's name in the placement list is damaged"));
        }
    }
    // Checked before allocating: a damaged count could ask for gigabytes.
    if (payload.size() != static_cast<std::size_t>(placementCount) * sizeof(StoredPlacement))
    {
        return std::unexpected(Corrupt("the placement list's count and its placements disagree"));
    }
    std::vector<Placement> placements;
    placements.reserve(placementCount);
    StoredPlacement stored;
    while (Take(payload, stored))
    {
        placements.push_back(Placement{
            .rotation = glm::quat(stored.rotation[3], stored.rotation[0], stored.rotation[1], stored.rotation[2]),
            .position = glm::vec3(stored.position[0], stored.position[1], stored.position[2]),
            .size = stored.size,
            .kind = stored.kind});
    }
    return MakePlacementList(std::move(kinds), std::move(placements));
}

} // namespace Assisi::Geometry
