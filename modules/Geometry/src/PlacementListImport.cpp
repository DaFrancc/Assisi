/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Geometry/PlacementListImport.hpp>

#include <Assisi/Core/Format.hpp>

#include <array>
#include <charconv>
#include <cstdint>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Assisi::Geometry
{
namespace
{

enum class Column : std::uint8_t
{
    Kind,
    X,
    Y,
    Z,
    Yaw,
    Size,
    Pitch,
    Roll,
    Count_,
};

constexpr std::size_t kColumnCount = static_cast<std::size_t>(Column::Count_);

/// The columns' names in the file, in Column's order.
constexpr std::array<std::string_view, kColumnCount> kColumnNames = {"kind",    "x",     "y",         "z",
                                                                     "yaw_rad", "scale", "pitch_rad", "roll_rad"};

/// The columns from this one on may be left out of a file, and are then zero.
constexpr std::size_t kFirstOptionalColumn = static_cast<std::size_t>(Column::Pitch);

/// Where a column the file leaves out is.
constexpr std::size_t kNowhere = static_cast<std::size_t>(-1);

/// Text some tools put at the start of a file to say it is UTF-8.
constexpr std::string_view kByteOrderMark = "\xEF\xBB\xBF";

constexpr std::string_view kBlank = " \t\r";

std::string_view Trimmed(std::string_view text)
{
    const std::size_t first = text.find_first_not_of(kBlank);
    if (first == std::string_view::npos)
    {
        return {};
    }
    return text.substr(first, text.find_last_not_of(kBlank) - first + 1u);
}

/// Takes the text up to the next @p separator off the front of @p rest.
std::string_view TakeUntil(std::string_view &rest, char separator)
{
    const std::size_t end = rest.find(separator);
    const std::string_view taken = rest.substr(0u, end);
    rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1u);
    return taken;
}

std::vector<std::string_view> Cells(std::string_view line)
{
    std::vector<std::string_view> cells;
    // A comma at the very end still has an empty cell after it.
    bool more = true;
    while (more)
    {
        more = line.find(',') != std::string_view::npos;
        cells.push_back(Trimmed(TakeUntil(line, ',')));
    }
    return cells;
}

bool ReadNumber(std::string_view text, float &value)
{
    const std::from_chars_result result = std::from_chars(text.data(), text.data() + text.size(), value);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

/// Finds where each Column is in the file's lines. False, with why in
/// @p problem, when one it needs is missing.
bool FindColumns(std::string_view header, std::array<std::size_t, kColumnCount> &places, std::string &problem)
{
    const std::vector<std::string_view> names = Cells(header);
    for (std::size_t column = 0; column < kColumnCount; ++column)
    {
        std::size_t place = 0;
        while (place < names.size() && names[place] != kColumnNames[column])
        {
            ++place;
        }
        if (place == names.size() && column >= kFirstOptionalColumn)
        {
            place = kNowhere;
        }
        else if (place == names.size())
        {
            problem = Core::Format("The first line of a placement list names its columns, and '{}' is not among them.",
                                  kColumnNames[column]);
            return false;
        }
        places[column] = place;
    }
    return true;
}

/// Reads the numbers of @p cells into @p placement, or says in @p problem which
/// cell is not one.
bool ReadPlacement(std::span<const std::string_view> cells, const std::array<std::size_t, kColumnCount> &places,
                   Placement &placement, std::string &problem)
{
    std::array<float, kColumnCount> numbers{};
    for (std::size_t column = static_cast<std::size_t>(Column::X); column < kColumnCount; ++column)
    {
        if (places[column] == kNowhere)
        {
            continue;
        }
        if (places[column] >= cells.size() || !ReadNumber(cells[places[column]], numbers[column]))
        {
            problem = Core::Format("its '{}' is not a number", kColumnNames[column]);
            return false;
        }
    }
    const auto numberIn = [&numbers](Column column) { return numbers[static_cast<std::size_t>(column)]; };
    placement.position = glm::vec3(numberIn(Column::X), numberIn(Column::Y), numberIn(Column::Z));
    placement.rotation = glm::angleAxis(numberIn(Column::Yaw), glm::vec3(0.f, 1.f, 0.f)) *
                         glm::angleAxis(numberIn(Column::Pitch), glm::vec3(1.f, 0.f, 0.f)) *
                         glm::angleAxis(numberIn(Column::Roll), glm::vec3(0.f, 0.f, 1.f));
    placement.size = numberIn(Column::Size);
    if (!(placement.size > 0.f))
    {
        problem = "its 'scale' is not above zero";
        return false;
    }
    return true;
}

} // namespace

std::expected<PlacementList, Core::AssetError> ImportPlacementList(std::span<const std::byte> file,
                                                                   std::string &problem)
{
    const Core::AssetError refused{Core::AssetErrorCode::CorruptAsset, "the placement list cannot be read"};
    std::string_view rest(reinterpret_cast<const char *>(file.data()), file.size());
    if (rest.starts_with(kByteOrderMark))
    {
        rest.remove_prefix(kByteOrderMark.size());
    }

    std::array<std::size_t, kColumnCount> places{};
    if (!FindColumns(TakeUntil(rest, '\n'), places, problem))
    {
        return std::unexpected(refused);
    }

    std::vector<std::string> kinds;
    std::unordered_map<std::string_view, std::uint32_t> kindIndices;
    std::vector<Placement> placements;
    // The header is line 1.
    for (std::uint32_t lineNumber = 2u; !rest.empty(); ++lineNumber)
    {
        const std::string_view line = Trimmed(TakeUntil(rest, '\n'));
        if (line.empty())
        {
            continue;
        }
        const std::vector<std::string_view> cells = Cells(line);
        const std::size_t kindPlace = places[static_cast<std::size_t>(Column::Kind)];
        if (kindPlace >= cells.size() || cells[kindPlace].empty())
        {
            problem = Core::Format("Line {} of the placement list names no kind.", lineNumber);
            return std::unexpected(refused);
        }
        Placement placement;
        std::string wrong;
        if (!ReadPlacement(cells, places, placement, wrong))
        {
            problem = Core::Format("Line {} of the placement list cannot be read: {}.", lineNumber, wrong);
            return std::unexpected(refused);
        }
        const auto [found, isNew] = kindIndices.try_emplace(cells[kindPlace], static_cast<std::uint32_t>(kinds.size()));
        if (isNew)
        {
            kinds.emplace_back(cells[kindPlace]);
        }
        placement.kind = found->second;
        placements.push_back(placement);
    }

    std::expected<PlacementList, Core::AssetError> list = MakePlacementList(std::move(kinds), std::move(placements));
    if (!list)
    {
        problem = Core::Format("The placement list cannot be used: {}.", list.error().detail);
    }
    return list;
}

} // namespace Assisi::Geometry
