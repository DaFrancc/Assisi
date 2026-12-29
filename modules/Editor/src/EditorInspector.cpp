/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file EditorInspector.cpp
/// @brief The Inspector panel: reflected component fields, the per-entity
/// replication policy, blueprint-instance placement, and Add Component.
///
/// Undo capture here is record-before-write. The widgets write component memory
/// in place, so a gesture is opened with EditHistory::RecordBefore *before* they
/// run. Structural edits (add/remove a component) commit their own gesture;
/// field edits leave it open and EditorApp's end-of-frame sweep closes it, which
/// is what coalesces a whole drag into one transaction. No field-edit path in
/// this file may close a gesture itself — an early return would then skip the
/// close on exactly the frame it mattered.

#include "ImGuiQueries.hpp"
#include <Assisi/Editor/EditorApp.hpp>

#include <Assisi/App/World.hpp>
#include <Assisi/Core/AssetId.hpp>
#include <Assisi/Core/AssetPath.hpp>
#include <Assisi/Core/DisplayedString.hpp>
#include <Assisi/Core/Format.hpp>
#include <Assisi/Core/InternedString.hpp>
#include <Assisi/Core/Logger.hpp>
#include <Assisi/Core/Reflect/ComponentRegistry.hpp>
#include <Assisi/Core/Reflect/ContainerOps.hpp>
#include <Assisi/Core/Reflect/EnumLabels.hpp>
#include <Assisi/Core/ShortString.hpp>
#include <Assisi/Core/StringPool.hpp>
#include <Assisi/ECS/BlueprintMember.hpp>
#include <Assisi/Editor/InspectorFieldChrome.hpp>
#include <Assisi/Editor/ListEdit.hpp>
#include <Assisi/Editor/SplineFields.hpp>
#include <Assisi/Editor/TerrainFields.hpp>
#include <Assisi/Runtime/Blueprint.hpp>
#include <Assisi/NetSync/NetComponents.hpp>
#include <Assisi/ECS/Hierarchy.hpp>
#include <Assisi/Physics/ColliderRole.hpp>
#include <Assisi/Physics/PhysicsComponents.hpp>
#include <Assisi/Runtime/Components.hpp>
#include <Assisi/Runtime/LightComponents.hpp>
#include <Assisi/Runtime/NameComponent.hpp>
#include <Assisi/Runtime/Naming.hpp>
#include <Assisi/Runtime/SceneRenderer.hpp>
#include <Assisi/Runtime/SkyComponents.hpp>
#include <Assisi/Runtime/TerrainRules.hpp>
#include <Assisi/Runtime/TimeOfDay.hpp>
#include <Assisi/Runtime/WaterComponents.hpp>

#include <imgui.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Assisi::Editor
{
namespace
{
constexpr ImVec4 kWarnColor{0.9f, 0.8f, 0.3f, 1.f};
constexpr ImVec4 kWireColor{0.45f, 0.8f, 0.95f, 1.f};
/// The same glyph, dimmed: reads as "off" at a glance while staying visible,
/// because its *absence* already means something else — the entity does not
/// replicate at all.
constexpr ImVec4 kWireOffColor{0.42f, 0.42f, 0.46f, 1.f};
/// A plug, from the editor's Nerd Font. Small and wordless, so it does not
/// compete with the component name beside it.
constexpr const char *kWireGlyph = "\xef\x87\xa6"; // U+F1E6
} // namespace

namespace
{

using Assisi::Core::Reflect::IsComponent;
using Assisi::Editor::RadioVisibility;
using Assisi::Editor::ScopedFieldChrome;

/// What an enum or bitmask field's widget offers: the enum's own enumerators,
/// then the values the program named for it in EnumLabels, in order of value.
/// A value nobody named is not offered.
std::vector<Assisi::Core::Reflect::EnumConstant> OfferedConstants(const Assisi::Core::Reflect::FieldMeta &field)
{
    std::vector<Assisi::Core::Reflect::EnumConstant> offered = field.enumConstants;
    for (const Assisi::Core::Reflect::EnumConstant &label : Assisi::Core::Reflect::EnumLabelsOf(field.enumType))
    {
        const bool named = std::any_of(offered.begin(), offered.end(),
                                       [&label](const Assisi::Core::Reflect::EnumConstant &constant)
                                       { return constant.value == label.value; });
        if (!named)
        {
            offered.push_back(label);
        }
    }
    return offered;
}

const Assisi::Core::Reflect::FieldMeta *FindField(std::span<const Assisi::Core::Reflect::FieldMeta> fields,
                                                  const std::string &name)
{
    for (const Assisi::Core::Reflect::FieldMeta &candidate : fields)
    {
        if (candidate.name == name)
        {
            return &candidate;
        }
    }
    return nullptr;
}

/// @brief Read a reflected enum from @p fp at its true underlying width.
///
/// The underlying type may be 1, 2, 4 or 8 bytes, and must be read at exactly
/// that width: treating an 8/16-bit enum as a 4-byte int reads neighbouring
/// bytes, and the matching write would clobber them. @p signed_ sign-extends.
std::int64_t ReadEnumValue(const void *fp, std::uint8_t size, bool signed_)
{
    switch (size)
    {
    case 1:
        return signed_ ? std::int64_t(*static_cast<const std::int8_t *>(fp))
                       : std::int64_t(*static_cast<const std::uint8_t *>(fp));
    case 2:
        return signed_ ? std::int64_t(*static_cast<const std::int16_t *>(fp))
                       : std::int64_t(*static_cast<const std::uint16_t *>(fp));
    case 4:
        return signed_ ? std::int64_t(*static_cast<const std::int32_t *>(fp))
                       : std::int64_t(*static_cast<const std::uint32_t *>(fp));
    case 8:
        return *static_cast<const std::int64_t *>(fp);
    default:
        return 0;
    }
}

/// How many bits a Core::Bitmask stored as @p type has, or 0 for a type no
/// bitmask is stored as.
std::uint32_t MaskWidth(Assisi::Core::Reflect::FieldType type)
{
    using Assisi::Core::Reflect::FieldType;
    switch (type)
    {
    case FieldType::UInt8:  return 8;
    case FieldType::UInt16: return 16;
    case FieldType::UInt32: return 32;
    case FieldType::UInt64: return 64;
    default:                return 0;
    }
}

/// A Core::Bitmask's bits, read from @p fp at exactly the width it is stored
/// at, as ReadEnumValue reads an enum.
std::uint64_t ReadMaskBits(const void *fp, std::uint32_t width)
{
    switch (width)
    {
    case 8:  return *static_cast<const std::uint8_t *>(fp);
    case 16: return *static_cast<const std::uint16_t *>(fp);
    case 32: return *static_cast<const std::uint32_t *>(fp);
    case 64: return *static_cast<const std::uint64_t *>(fp);
    default: return 0;
    }
}

/// Writes @p bits into the Core::Bitmask at @p fp, at its own width.
void WriteMaskBits(void *fp, std::uint32_t width, std::uint64_t bits)
{
    switch (width)
    {
    case 8:  *static_cast<std::uint8_t *>(fp) = static_cast<std::uint8_t>(bits); break;
    case 16: *static_cast<std::uint16_t *>(fp) = static_cast<std::uint16_t>(bits); break;
    case 32: *static_cast<std::uint32_t *>(fp) = static_cast<std::uint32_t>(bits); break;
    case 64: *static_cast<std::uint64_t *>(fp) = bits; break;
    default: break;
    }
}

/// @brief A checkbox per offered enumerator of the Core::Bitmask at @p fp.
/// @return whether a box was toggled.
bool EditBitmask(void *fp, const Assisi::Core::Reflect::FieldMeta &field)
{
    const std::uint32_t width = MaskWidth(field.type);
    if (width == 0)
    {
        ImGui::TextDisabled("%s: [unsupported type]", field.name.c_str());
        return false;
    }

    // A label may name a value past the mask's width; it has no bit to show.
    std::vector<Assisi::Core::Reflect::EnumConstant> offered = OfferedConstants(field);
    std::erase_if(offered, [width](const Assisi::Core::Reflect::EnumConstant &constant)
                  { return constant.value < 0 || constant.value >= static_cast<std::int64_t>(width); });

    std::uint64_t mask = ReadMaskBits(fp, width);

    // Bits with no checkbox are left as they are. Said so when some are set and
    // some are not, which no checkbox could have done; all set is the default
    // mask and all clear is nothing worth mentioning.
    std::uint64_t hidden = width == 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << width) - 1u;
    for (const Assisi::Core::Reflect::EnumConstant &constant : offered)
    {
        hidden &= ~(std::uint64_t{1} << static_cast<std::uint32_t>(constant.value));
    }
    const int32_t hiddenSet = std::popcount(mask & hidden);
    const bool mixed = hiddenSet != 0 && hiddenSet != std::popcount(hidden);
    const std::string label =
        mixed ? field.name + " (+" + std::to_string(hiddenSet) + " unnamed)###" + field.name : field.name;

    bool edited = false;
    if (ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
    {
        for (const Assisi::Core::Reflect::EnumConstant &constant : offered)
        {
            const std::uint64_t bit = std::uint64_t{1} << static_cast<std::uint32_t>(constant.value);
            bool set = (mask & bit) != 0u;
            if (ImGui::Checkbox(constant.name.c_str(), &set))
            {
                mask = set ? (mask | bit) : (mask & ~bit);
                edited = true;
            }
        }
        ImGui::TreePop();
    }
    if (edited)
    {
        WriteMaskBits(fp, width, mask);
    }
    return edited;
}

/// Grows @p data's std::string as ImGui types past its capacity. The return type
/// is ImGui's callback signature.
int ResizeString(ImGuiInputTextCallbackData *data)
{
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize)
    {
        std::string *text = static_cast<std::string *>(data->UserData);
        text->resize(static_cast<std::size_t>(data->BufTextLen));
        data->Buf = text->data();
    }
    return 0;
}

/// @brief A text box over a std::string of any length, for the string types
/// that have no fixed capacity to size a buffer by.
bool InputString(const char *label, std::string &text)
{
    // capacity() + 1: a std::string always has room for its terminator past its
    // capacity, which is the buffer size ImGui is told.
    return ImGui::InputText(label, text.data(), text.capacity() + 1, ImGuiInputTextFlags_CallbackResize, &ResizeString,
                            &text);
}

/// @brief The one StringPool among @p fields of the object at @p object, or
/// null when it holds none. reflectgen allows at most one per struct.
Assisi::Core::StringPool *FindStringPool(void *object, std::span<const Assisi::Core::Reflect::FieldMeta> fields)
{
    for (const Assisi::Core::Reflect::FieldMeta &field : fields)
    {
        if (field.type == Assisi::Core::Reflect::FieldType::StringPool)
        {
            return reinterpret_cast<Assisi::Core::StringPool *>(static_cast<std::byte *>(object) + field.offset);
        }
    }
    return nullptr;
}

/// @brief Write @p value into a reflected enum at @p fp at its underlying width.
/// Truncation gives the same bit pattern signed or unsigned, so no sign flag.
void WriteEnumValue(void *fp, std::uint8_t size, std::int64_t value)
{
    switch (size)
    {
    case 1:
        *static_cast<std::int8_t *>(fp) = static_cast<std::int8_t>(value);
        break;
    case 2:
        *static_cast<std::int16_t *>(fp) = static_cast<std::int16_t>(value);
        break;
    case 4:
        *static_cast<std::int32_t *>(fp) = static_cast<std::int32_t>(value);
        break;
    case 8:
        *static_cast<std::int64_t *>(fp) = value;
        break;
    default:
        break;
    }
}

/// @brief Resolve a field's AFIELD(radio) visibility against a live component.
///
/// A listener (radioSource set) follows a sibling broadcaster enum, and that
/// sibling may itself be a listener — so this walks the source chain to the root
/// broadcaster and folds back down. While any source above is inactive the field
/// is Hidden outright; once they are all active, the field is Active if its own
/// source currently holds one of radioValues, and otherwise takes its own
/// radioBehavior. Non-listeners are always Active.
///
/// reflectgen already validates that the chain exists and is acyclic, so the
/// bound on the walk and the lookup misses handled below are defensive only.
RadioVisibility EvaluateRadio(const void *component, std::span<const Assisi::Core::Reflect::FieldMeta> fields,
                              const Assisi::Core::Reflect::FieldMeta &field)
{
    using Assisi::Core::Reflect::FieldMeta;
    using Assisi::Core::Reflect::RadioBehavior;

    if (field.radioSource.empty())
    {
        return RadioVisibility::Active;
    }

    // field, its source, its source's source, ... up to the root broadcaster (a
    // field with no radioSource). Bounded by the field count.
    std::vector<const FieldMeta *> chain;
    for (const FieldMeta *cur = &field; cur != nullptr && chain.size() <= fields.size();)
    {
        chain.push_back(cur);
        if (cur->radioSource.empty())
        {
            break;
        }
        cur = FindField(fields, cur->radioSource);
    }

    // A broadcaster is an enum or a bool, and a bool is read as the 0 or 1 the
    // parser recorded for `false` and `true`. It cannot go through
    // ReadEnumValue: a bool field carries no enumSize, so that would read a
    // zero-width integer rather than the byte.
    const auto readSource = [component](const FieldMeta *fm) -> std::int64_t
                            {
                                const void *fp = static_cast<const char *>(component) + fm->offset;
                                if (fm->type == Assisi::Core::Reflect::FieldType::Bool)
                                {
                                    return *static_cast<const bool *>(fp) ? 1 : 0;
                                }
                                return ReadEnumValue(fp, fm->enumSize, fm->enumSigned);
                            };

    // Fold from the root down toward `field` (chain front). `state` holds the
    // resolved visibility of the source one level up.
    RadioVisibility state = RadioVisibility::Active; // the root broadcaster
    for (std::size_t i = chain.size(); i-- > 1;)
    {
        const FieldMeta *listener = chain[i - 1];
        const FieldMeta *source = chain[i];
        if (state != RadioVisibility::Active)
        {
            state = RadioVisibility::Hidden; // an inactive source hides its listeners
            continue;
        }
        const std::int64_t current = readSource(source);
        bool match = false;
        for (const std::int64_t value : listener->radioValues)
        {
            if (current == value)
            {
                match = true;
                break;
            }
        }
        state = match ? RadioVisibility::Active
                      : (listener->radioBehavior == RadioBehavior::Vanish ? RadioVisibility::Hidden
                                                                          : RadioVisibility::Greyed);
    }
    return state;
}

} // namespace

bool EditorApp::EditFieldValue(void *fp, const Assisi::Core::Reflect::FieldMeta &field,
                               const Assisi::Core::Reflect::FieldBounds &bounds)
{
    using namespace Assisi::Core::Reflect;

    // An unsigned field carrying enumerators is a Core::Bitmask — a set of them,
    // one bit per enumerator at its own value — rather than a number anyone
    // would want to type. An enum field holding exactly one of them is told
    // apart by its non-zero enumSize.
    if (!field.enumConstants.empty() && field.enumSize == 0)
    {
        return EditBitmask(fp, field);
    }

    bool edited = false;
    switch (field.type)
    {
    case FieldType::Float:
    {
        // AFIELD(min=/max=) hints, already resolved — a bound naming a sibling
        // field is that sibling's current value. DragFloat reads min==max==0 as
        // "no clamp", so an open side substitutes ±FLT_MAX; AlwaysClamp is what
        // makes the bounds hold for Ctrl+click text entry too.
        const float minBound = bounds.hasMin ? static_cast<float>(bounds.minValue) : -FLT_MAX;
        const float maxBound = bounds.hasMax ? static_cast<float>(bounds.maxValue) : FLT_MAX;
        edited = ImGui::DragFloat(field.name.c_str(), static_cast<float *>(fp), 0.01f, minBound, maxBound, "%.3f",
                                  ImGuiSliderFlags_AlwaysClamp);
        break;
    }
    case FieldType::Double:
    {
        edited = ImGui::InputDouble(field.name.c_str(), static_cast<double *>(fp));
        // InputDouble cannot clamp, so the bounds are applied after the edit.
        if (edited)
        {
            double &value = *static_cast<double *>(fp);
            if (bounds.hasMin)
            {
                value = std::max(value, bounds.minValue);
            }
            if (bounds.hasMax)
            {
                value = std::min(value, bounds.maxValue);
            }
        }
        break;
    }
    case FieldType::Int32:
    {
        // reflectgen guarantees an integer field's bounds are integral and in
        // range, so these casts are exact.
        const int32_t minBound = bounds.hasMin ? static_cast<int32_t>(bounds.minValue) : INT32_MIN;
        const int32_t maxBound = bounds.hasMax ? static_cast<int32_t>(bounds.maxValue) : INT32_MAX;
        edited = ImGui::DragScalar(field.name.c_str(), ImGuiDataType_S32, fp, 1.f, &minBound, &maxBound, nullptr,
                                   ImGuiSliderFlags_AlwaysClamp);
        break;
    }
    case FieldType::Int8:
    {
        const int8_t minBound = bounds.hasMin ? static_cast<int8_t>(bounds.minValue) : INT8_MIN;
        const int8_t maxBound = bounds.hasMax ? static_cast<int8_t>(bounds.maxValue) : INT8_MAX;
        edited = ImGui::DragScalar(field.name.c_str(), ImGuiDataType_S8, fp, 1.f, &minBound, &maxBound, nullptr,
                                   ImGuiSliderFlags_AlwaysClamp);
        break;
    }
    case FieldType::UInt8:
    {
        const uint8_t minBound = bounds.hasMin ? static_cast<uint8_t>(bounds.minValue) : 0u;
        const uint8_t maxBound = bounds.hasMax ? static_cast<uint8_t>(bounds.maxValue) : UINT8_MAX;
        edited = ImGui::DragScalar(field.name.c_str(), ImGuiDataType_U8, fp, 1.f, &minBound, &maxBound, nullptr,
                                   ImGuiSliderFlags_AlwaysClamp);
        break;
    }
    case FieldType::Int16:
    {
        const int16_t minBound = bounds.hasMin ? static_cast<int16_t>(bounds.minValue) : INT16_MIN;
        const int16_t maxBound = bounds.hasMax ? static_cast<int16_t>(bounds.maxValue) : INT16_MAX;
        edited = ImGui::DragScalar(field.name.c_str(), ImGuiDataType_S16, fp, 1.f, &minBound, &maxBound, nullptr,
                                   ImGuiSliderFlags_AlwaysClamp);
        break;
    }
    case FieldType::UInt16:
    {
        const uint16_t minBound = bounds.hasMin ? static_cast<uint16_t>(bounds.minValue) : 0u;
        const uint16_t maxBound = bounds.hasMax ? static_cast<uint16_t>(bounds.maxValue) : UINT16_MAX;
        edited = ImGui::DragScalar(field.name.c_str(), ImGuiDataType_U16, fp, 1.f, &minBound, &maxBound, nullptr,
                                   ImGuiSliderFlags_AlwaysClamp);
        break;
    }
    case FieldType::UInt32:
    {
        const uint32_t minBound = bounds.hasMin ? static_cast<uint32_t>(bounds.minValue) : 0u;
        const uint32_t maxBound = bounds.hasMax ? static_cast<uint32_t>(bounds.maxValue) : UINT32_MAX;
        edited = ImGui::DragScalar(field.name.c_str(), ImGuiDataType_U32, fp, 1.f, &minBound, &maxBound, nullptr,
                                   ImGuiSliderFlags_AlwaysClamp);
        break;
    }
    case FieldType::Int64:
    {
        // Bounds arrive as double, exact only to 2^53. Past that a bound would
        // silently round, so the open range stops at what is representable
        // rather than pretending to honour it.
        constexpr int64_t kExact = 1LL << 53;
        const int64_t minBound = bounds.hasMin ? static_cast<int64_t>(bounds.minValue) : -kExact;
        const int64_t maxBound = bounds.hasMax ? static_cast<int64_t>(bounds.maxValue) : kExact;
        edited = ImGui::DragScalar(field.name.c_str(), ImGuiDataType_S64, fp, 1.f, &minBound, &maxBound, nullptr,
                                   ImGuiSliderFlags_AlwaysClamp);
        break;
    }
    case FieldType::UInt64:
    {
        constexpr uint64_t kExact = 1ULL << 53;
        const uint64_t minBound = bounds.hasMin ? static_cast<uint64_t>(bounds.minValue) : 0u;
        const uint64_t maxBound = bounds.hasMax ? static_cast<uint64_t>(bounds.maxValue) : kExact;
        edited = ImGui::DragScalar(field.name.c_str(), ImGuiDataType_U64, fp, 1.f, &minBound, &maxBound, nullptr,
                                   ImGuiSliderFlags_AlwaysClamp);
        break;
    }
    case FieldType::Bool:
        edited = ImGui::Checkbox(field.name.c_str(), static_cast<bool *>(fp));
        break;
    case FieldType::Enum:
    {
        // Stored as the underlying integer, whose width varies per AENUM —
        // hence the read/write at field.enumSize rather than a plain int.
        const std::int64_t value = ReadEnumValue(fp, field.enumSize, field.enumSigned);
        const std::vector<Assisi::Core::Reflect::EnumConstant> offered = OfferedConstants(field);
        const char *preview = "(unknown)";
        for (const auto &constant : offered)
        {
            if (constant.value == value)
            {
                preview = constant.name.c_str();
                break;
            }
        }
        if (ImGui::BeginCombo(field.name.c_str(), preview))
        {
            for (const auto &constant : offered)
            {
                const bool selected = (constant.value == value);
                if (ImGui::Selectable(constant.name.c_str(), selected))
                {
                    WriteEnumValue(fp, field.enumSize, constant.value);
                    edited = true;
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        break;
    }
    case FieldType::String:
    {
        // Core::ShortString is the only String type today.
        auto *str = static_cast<Assisi::Core::ShortString *>(fp);
        char buf[Assisi::Core::kShortStringMax + 1];
        str->ToCStr(buf, sizeof(buf));
        if (ImGui::InputText(field.name.c_str(), buf, sizeof(buf)))
        {
            str->Assign(buf);
            edited = true;
        }
        break;
    }
    case FieldType::EntityName:
    {
        // The String box over the wider buffer. Not the entity's own Name —
        // that one has to stay unique, so the rename box above owns it.
        auto *name = static_cast<Assisi::Core::EntityName *>(fp);
        char buf[Assisi::Core::kEntityNameMax + 1];
        name->ToCStr(buf, sizeof(buf));
        if (ImGui::InputText(field.name.c_str(), buf, sizeof(buf)))
        {
            name->Assign(buf);
            edited = true;
        }
        break;
    }
    case FieldType::InternedString:
    {
        // Every edit interns the text typed so far. The table only grows, but
        // what a person types into one box is a handful of names.
        Assisi::Core::InternedString *name = static_cast<Assisi::Core::InternedString *>(fp);
        std::string text{name->View()};
        if (InputString(field.name.c_str(), text))
        {
            *name = Assisi::Core::InternedString{text};
            edited = true;
        }
        break;
    }
    case FieldType::DisplayedString:
    {
        // Edited in its written form, `#table:key` or literal text, with the
        // words a player would see beneath a key.
        Assisi::Core::DisplayedString *words = static_cast<Assisi::Core::DisplayedString *>(fp);
        std::string source = words->Source();
        if (InputString(field.name.c_str(), source))
        {
            *words = Assisi::Core::DisplayedString::FromSource(source);
            edited = true;
        }
        if (words->Key().has_value())
        {
            ImGui::TextDisabled("%s", words->Resolve().c_str());
        }
        break;
    }
    case FieldType::PooledString:
    {
        // Reached only without the owning component, so without its pool: the
        // handle is all there is to show.
        const Assisi::Core::PooledString *handle = static_cast<const Assisi::Core::PooledString *>(fp);
        ImGui::LabelText(field.name.c_str(), "offset %u, length %u", handle->offset, handle->length);
        break;
    }
    case FieldType::StringPool:
    {
        // Edited through the PooledStrings that index it, never as raw bytes.
        const Assisi::Core::StringPool *pool = static_cast<const Assisi::Core::StringPool *>(fp);
        ImGui::LabelText(field.name.c_str(), "%zu bytes", pool->Size());
        break;
    }
    case FieldType::Vec2:
        edited = ImGui::DragFloat2(field.name.c_str(), static_cast<float *>(fp), 0.01f);
        break;
    case FieldType::Vec3:
        edited = ImGui::DragFloat3(field.name.c_str(), static_cast<float *>(fp), 0.01f);
        break;
    // Dragged and typed as doubles, so a position far from the origin keeps the
    // precision the field holds it at.
    case FieldType::DVec3:
        edited = ImGui::DragScalarN(field.name.c_str(), ImGuiDataType_Double, fp, 3, 0.01f, nullptr, nullptr, "%.3f");
        break;
    case FieldType::Vec4:
        edited = ImGui::DragFloat4(field.name.c_str(), static_cast<float *>(fp), 0.01f);
        break;
    // Colours are linear and may exceed 1 (an emissive factor is a radiance
    // multiplier, not a display colour), so the picker runs in float/HDR mode
    // — the default 8-bit mode would quantize the value and clamp the range.
    case FieldType::LinearColor3:
        edited = ImGui::ColorEdit3(field.name.c_str(), static_cast<float *>(fp),
                                   ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
        break;
    case FieldType::LinearColor4:
        edited = ImGui::ColorEdit4(field.name.c_str(), static_cast<float *>(fp),
                                   ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR |
                                   ImGuiColorEditFlags_AlphaPreviewHalf);
        break;
    // sRGB colours are display values, which the picker's own 0-1 range is.
    case FieldType::SrgbColor3:
        edited = ImGui::ColorEdit3(field.name.c_str(), static_cast<float *>(fp), ImGuiColorEditFlags_Float);
        break;
    case FieldType::SrgbColor4:
        edited = ImGui::ColorEdit4(field.name.c_str(), static_cast<float *>(fp),
                                   ImGuiColorEditFlags_Float | ImGuiColorEditFlags_AlphaPreviewHalf);
        break;
    case FieldType::Quat:
    {
        auto *quat = static_cast<glm::quat *>(fp);
        glm::vec3 euler = glm::degrees(glm::eulerAngles(*quat));
        if (ImGui::DragFloat3(field.name.c_str(), &euler.x, 0.5f))
        {
            *quat = glm::normalize(glm::quat(glm::radians(euler)));
            edited = true;
        }
        break;
    }
    // Shown, not editable: a map, and a list drawn by a caller with no
    // EditListField of its own to reach for. A field that simply vanished
    // would read as a bug, so it reads as what it holds.
    case FieldType::Vector:
    case FieldType::Map:
    case FieldType::Array:
        ImGui::LabelText(field.name.c_str(), "%s", Assisi::Core::Reflect::DescribeContainer(field, fp).c_str());
        break;
    default:
        // Either a type only an owning component can draw (the caller handles
        // those before delegating here) or one nothing draws yet.
        ImGui::TextDisabled("%s: [unsupported type]", field.name.c_str());
        break;
    }
    return edited;
}

namespace
{

/// @brief Whether @p baseline is the one for this field's current edit: the same
/// field of the same object, a component or a struct inside one.
bool BoundBaselineMatches(const BoundBaseline &baseline, std::span<const Assisi::Core::Reflect::FieldMeta> fields,
                          const void *object, std::size_t editedField)
{
    return baseline.active && baseline.owner == object && baseline.fields == fields.data() &&
           baseline.editedField == editedField;
}

/// @brief Remember every field a bound-settle could move, before this edit's
/// first intermediate value reaches them.
///
/// Only fields whose bound *names* a sibling: a literal bound is not something
/// another field's edit can push against, so there is nothing to restore.
void CaptureBoundBaseline(BoundBaseline &baseline, std::span<const Assisi::Core::Reflect::FieldMeta> fields,
                          const void *object, std::size_t editedField)
{
    baseline.values.clear();
    baseline.owner = object;
    baseline.fields = fields.data();
    baseline.editedField = editedField;
    baseline.active = true;

    for (std::size_t i = 0; i < fields.size(); ++i)
    {
        const Assisi::Core::Reflect::FieldMeta &field = fields[i];
        if (field.minField.empty() && field.maxField.empty())
        {
            continue;
        }
        double value = 0.0;
        if (Assisi::Core::Reflect::ReadNumericField(field, object, value))
        {
            baseline.values.emplace_back(i, value);
        }
    }
}

/// @brief Put the remembered values back, so the settle that follows measures
/// against what the fields were rather than what the last keystroke left them.
///
/// The field being edited is skipped — restoring it would write over what is
/// being typed. A baseline belonging to another object is ignored rather than
/// applied, since its indices mean nothing here.
/// @return Whether any field's value actually changed, which the caller owes the
/// scene as a change notification.
bool RestoreBoundBaseline(const BoundBaseline &baseline, std::span<const Assisi::Core::Reflect::FieldMeta> fields,
                          void *object, std::size_t editedField)
{
    if (!BoundBaselineMatches(baseline, fields, object, editedField))
    {
        return false;
    }

    bool moved = false;
    for (const auto &[index, value] : baseline.values)
    {
        if (index == editedField || index >= fields.size())
        {
            continue;
        }
        const Assisi::Core::Reflect::FieldMeta &field = fields[index];
        double current = 0.0;
        if (Assisi::Core::Reflect::ReadNumericField(field, object, current) && current != value &&
            Assisi::Core::Reflect::WriteNumericField(field, object, value))
        {
            moved = true;
        }
    }
    return moved;
}

/// @brief Keeps a field that caps another consistent with it after an edit.
///
/// Run on every frame a field is edited and on the frame its widget lets go,
/// whether or not it reported an edit: Escape reverts a text field's own value
/// silently, and without a settle there the capped field keeps the half-typed
/// number.
/// @return Whether a settle moved another field, which the caller owes the
/// scene as a change notification.
bool SettleAfterEdit(BoundBaseline &baseline, std::span<const Assisi::Core::Reflect::FieldMeta> fields, void *object,
                     std::size_t editedField)
{
    // Captured on this field's *first* edit of the gesture, not on ImGui's
    // activation edge. Ctrl+clicking a drag box turns it into a text box, which
    // deactivates and reactivates mid-gesture — a baseline keyed to that edge is
    // dropped exactly when the typing starts, which is the one case it exists
    // for. Here the capped fields are still pristine, since no settle has run
    // for this gesture yet, so it is the same snapshot the activation edge would
    // have taken.
    if (!BoundBaselineMatches(baseline, fields, object, editedField))
    {
        CaptureBoundBaseline(baseline, fields, object, editedField);
    }

    // A field that caps another has just moved, so the capped one may be out
    // of range — and its own widget will not run again until the next frame,
    // by which point the drag has moved on. Settling here keeps the pair
    // consistent every frame of the drag, and inside the same gesture, so one
    // undo puts both back.
    const bool restored = RestoreBoundBaseline(baseline, fields, object, editedField);
    return Assisi::Core::Reflect::SettleDependentBounds(fields, object) || restored;
}

/// @brief @p component's preset as its raw value if it is one of the components
/// with presets, read before an edit so SettlePresetFields can tell whether it
/// moved.
std::optional<std::uint8_t> PresetBeforeEdit(const void *component, Assisi::Core::Reflect::ComponentId id)
{
    using Assisi::Core::Reflect::ComponentIdOf;
    if (id == ComponentIdOf<Assisi::Physics::CharacterLocomotion>())
    {
        return static_cast<std::uint8_t>(static_cast<const Assisi::Physics::CharacterLocomotion *>(component)->preset);
    }
    if (id == ComponentIdOf<Assisi::Runtime::Lake>())
    {
        return static_cast<std::uint8_t>(static_cast<const Assisi::Runtime::Lake *>(component)->preset);
    }
    if (id == ComponentIdOf<Assisi::Runtime::Skybox>())
    {
        return static_cast<std::uint8_t>(static_cast<const Assisi::Runtime::Skybox *>(component)->preset);
    }
    if (id == ComponentIdOf<Assisi::Runtime::Clouds>())
    {
        return static_cast<std::uint8_t>(static_cast<const Assisi::Runtime::Clouds *>(component)->preset);
    }
    return std::nullopt;
}

/// @brief Fills a component's greyed fields from its preset if an edit moved
/// the preset off @p before, in the edit's own gesture so one undo takes back
/// both.
void SettlePresetFields(void *component, Assisi::Core::Reflect::ComponentId id, std::uint8_t before)
{
    using Assisi::Core::Reflect::ComponentIdOf;
    if (id == ComponentIdOf<Assisi::Physics::CharacterLocomotion>())
    {
        Assisi::Physics::SettleLocomotionPreset(*static_cast<Assisi::Physics::CharacterLocomotion *>(component),
                                                static_cast<Assisi::Physics::LocomotionPreset>(before));
    }
    else if (id == ComponentIdOf<Assisi::Runtime::Lake>())
    {
        Assisi::Runtime::SettleLakePreset(*static_cast<Assisi::Runtime::Lake *>(component),
                                          static_cast<Assisi::Runtime::LakePreset>(before));
    }
    else if (id == ComponentIdOf<Assisi::Runtime::Skybox>())
    {
        Assisi::Runtime::SettleSkyPreset(*static_cast<Assisi::Runtime::Skybox *>(component),
                                         static_cast<Assisi::Runtime::SkyPreset>(before));
    }
    else if (id == ComponentIdOf<Assisi::Runtime::Clouds>())
    {
        Assisi::Runtime::SettleCloudPreset(*static_cast<Assisi::Runtime::Clouds *>(component),
                                           static_cast<Assisi::Runtime::CloudPreset>(before));
    }
}

/// How the Inspector shows each of a Terrain's numbers.
struct TerrainNumberRow
{
    const char *label;
    float most;
    Assisi::ECS::TerrainValue what;
};

constexpr float kMostTerrainEdge = 1000.f;
constexpr float kTerrainNumberDrag = 0.1f;

constexpr std::array<TerrainNumberRow, static_cast<std::size_t>(Assisi::ECS::TerrainValue::Count_)> kTerrainNumbers{{
    {"steep from (degrees)", Assisi::ECS::kSteepestTerrain, Assisi::ECS::TerrainValue::SteepFrom},
    {"steep fade (degrees)", Assisi::ECS::kSteepestTerrain, Assisi::ECS::TerrainValue::SteepFade},
    {"edge width (metres)", kMostTerrainEdge, Assisi::ECS::TerrainValue::EdgeWidth},
    {"edge wander (metres)", kMostTerrainEdge, Assisi::ECS::TerrainValue::EdgeWander},
}};

/// @brief Draws one of a Terrain's numbers: grey while it follows the picks, and
/// with a button to follow them again once it is set by hand.
bool EditTerrainNumber(const Assisi::Editor::TerrainNumbers &numbers, const TerrainNumberRow &row)
{
    const bool changed = Assisi::Editor::IsTerrainValueChanged(*numbers.changes, row.what);
    float value = Assisi::Runtime::TerrainValueOf(row.what, numbers.edge, *numbers.changes);
    if (!changed)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    }
    bool edited =
        ImGui::DragFloat(row.label, &value, kTerrainNumberDrag, 0.f, row.most, "%.1f", ImGuiSliderFlags_AlwaysClamp);
    if (!changed)
    {
        ImGui::PopStyleColor();
    }
    if (edited)
    {
        Assisi::Editor::ChangeTerrainValue(*numbers.changes, row.what, value);
    }
    if (changed)
    {
        ImGui::SameLine();
        ImGui::PushID(row.label);
        if (ImGui::SmallButton("Reset"))
        {
            Assisi::Editor::ResetTerrainValue(*numbers.changes, row.what);
            edited = true;
        }
        ImGui::PopID();
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Follow the materials and edge picked");
        }
    }
    return edited;
}

/// @brief Draws a Terrain's numbers in place of the list of changes to them.
bool EditTerrainNumbers(const Assisi::Editor::TerrainNumbers &numbers, const char *name)
{
    const std::string label = Core::Format("{} ({})###{}", name, numbers.changes->size(), name);
    if (!ImGui::TreeNode(label.c_str()))
    {
        return false;
    }
    bool edited = false;
    for (const TerrainNumberRow &row : kTerrainNumbers)
    {
        edited |= EditTerrainNumber(numbers, row);
    }
    ImGui::TreePop();
    return edited;
}

} // namespace

bool EditorApp::EditStructFields(void *object, const Assisi::Core::Reflect::StructSpec &spec,
                                 Assisi::Core::StringPool *pool)
{
    using namespace Assisi::Core::Reflect;

    // The nearest pool above a handle is the one it indexes, so a struct that
    // holds its own takes over from its holder's.
    if (Assisi::Core::StringPool *own = FindStringPool(object, spec.fields); own != nullptr)
    {
        pool = own;
    }

    bool anyFieldEdited = false;
    for (std::size_t fieldIndex = 0; fieldIndex < spec.fields.size(); ++fieldIndex)
    {
        const FieldMeta &field = spec.fields[fieldIndex];

        // Bounds and radio name siblings in the struct itself, which is where
        // reflectgen resolved them.
        const RadioVisibility radio = EvaluateRadio(object, spec.fields, field);
        ScopedFieldChrome chrome{radio, false};
        if (!chrome.Visible())
        {
            continue;
        }
        const bool greyed = chrome.Greyed();

        void *fp = static_cast<char *>(object) + field.offset;
        _inspectorPath.push_back(Assisi::Editor::FieldStep{.offset = field.offset});
        ImGui::PushID(field.name.c_str());
        if (greyed)
        {
            ImGui::BeginDisabled();
        }

        bool edited = false;
        switch (field.type)
        {
        case FieldType::Struct:
            if (field.structSpec != nullptr && ImGui::TreeNode(field.name.c_str()))
            {
                edited = EditStructFields(fp, *field.structSpec, pool);
                ImGui::TreePop();
            }
            break;
        case FieldType::PooledString:
            edited = EditPooledString(fp, field, pool);
            break;
        case FieldType::Vector:
        case FieldType::Array:
            if (const std::optional<TerrainNumbers> numbers = TerrainNumbersIn(object, spec.fields, field))
            {
                edited = EditTerrainNumbers(*numbers, field.name.c_str());
                break;
            }
            edited = EditListField(fp, field, pool);
            break;
        case FieldType::AssetId:
            edited = EditNestedAssetId(fp, field);
            break;
        default:
            edited = EditFieldValue(fp, field, ResolveFieldBounds(field, spec.fields, object));
            break;
        }

        if (greyed)
        {
            ImGui::EndDisabled();
        }

        bool settled = false;
        if (edited || ImGui::IsItemDeactivated())
        {
            settled = SettleAfterEdit(_boundBaseline, spec.fields, object, fieldIndex);
        }
        anyFieldEdited |= edited || settled;
        ImGui::PopID();
        _inspectorPath.pop_back();
    }
    return anyFieldEdited;
}

bool EditorApp::EditNestedAssetId(void *fp, const Assisi::Core::Reflect::FieldMeta &field)
{
    // The same [ input ][…] label layout as a component's own asset field. The
    // browser is pinned by the path to this field, since a row's address moves.
    const std::string inputId = "##" + field.name;
    const float browseWidth = ImGui::GetFrameHeight();
    if (_inspectorMeta != nullptr)
    {
        ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - browseWidth - ImGui::GetStyle().ItemSpacing.x);
    }
    const bool edited = AssetIdPathField(inputId.c_str(), *static_cast<Assisi::Core::AssetId *>(fp));
    if (_inspectorMeta != nullptr)
    {
        ImGui::SameLine();
        if (ImGui::Button("...", ImVec2(browseWidth, 0.f)))
        {
            OpenAssetBrowserForPath(*_inspectorMeta);
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Browse assets");
        }
    }
    ImGui::SameLine();
    ImGui::TextUnformatted(field.name.c_str());
    return edited;
}

namespace
{

/// The up, down and remove buttons at the start of row @p row of @p count,
/// giving what was clicked, or @p clicked as it was when nothing was.
Assisi::Editor::ListEdit RowButtons(std::size_t row, std::size_t count, Assisi::Editor::ListEdit clicked)
{
    using Assisi::Editor::ListEdit;
    using Assisi::Editor::ListEditKind;

    ImGui::BeginDisabled(row == 0);
    if (ImGui::ArrowButton("##up", ImGuiDir_Up))
    {
        clicked = ListEdit{.row = row, .kind = ListEditKind::MoveUp};
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(row + 1 >= count);
    if (ImGui::ArrowButton("##down", ImGuiDir_Down))
    {
        clicked = ListEdit{.row = row, .kind = ListEditKind::MoveDown};
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::SmallButton("x"))
    {
        clicked = ListEdit{.row = row, .kind = ListEditKind::Remove};
    }
    if (ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("Remove this row");
    }
    ImGui::SameLine();
    return clicked;
}

/// Opens row @p row's tree node, which is drawn inside PushID(row), from the
/// next frame on, so a struct row just added shows its fields.
void OpenRow(std::size_t row, const Assisi::Core::Reflect::FieldMeta &element)
{
    ImGui::PushID(static_cast<int>(row));
    ImGui::GetStateStorage()->SetInt(ImGui::GetID(element.name.c_str()), 1);
    ImGui::PopID();
}

} // namespace

bool EditorApp::EditListField(void *fp, const Assisi::Core::Reflect::FieldMeta &field,
                              Assisi::Core::StringPool *pool)
{
    using namespace Assisi::Core::Reflect;
    using Assisi::Editor::ListEdit;
    using Assisi::Editor::ListEditKind;

    const ContainerOps &ops = *field.container->ops;
    std::byte *list = static_cast<std::byte *>(fp);
    const std::size_t count = ops.size(list);
    // The count is shown but kept out of the ID, so the node stays open as rows come and go.
    const std::string label = Core::Format("{} ({})###{}", field.name, count, field.name);
    if (!ImGui::TreeNode(label.c_str()))
    {
        return false;
    }

    const bool resizable = ops.pushDefault != nullptr;
    bool edited = false;
    ListEdit clicked;
    for (std::size_t row = 0; row < count; ++row)
    {
        ImGui::PushID(static_cast<int>(row));
        if (resizable)
        {
            clicked = RowButtons(row, count, clicked);
        }
        _inspectorPath.push_back(Assisi::Editor::FieldStep{.offset = 0, .list = &ops, .row = row});
        edited |= EditListRow(ops.at(list, row), Assisi::Editor::ElementFieldMeta(field, row), pool);
        _inspectorPath.pop_back();
        ImGui::PopID();
    }
    if (resizable && ImGui::SmallButton("+ Add"))
    {
        clicked = ListEdit{.row = count, .kind = ListEditKind::Add};
    }

    // Only now, with no row's address still in use, may the list's storage move.
    const bool applied = Assisi::Editor::ApplyListEdit(ops, list, clicked);
    if (applied && clicked.kind == ListEditKind::Add && field.container->elementType == FieldType::Struct)
    {
        OpenRow(count, Assisi::Editor::ElementFieldMeta(field, count));
    }
    ImGui::TreePop();
    return edited || applied;
}

bool EditorApp::EditListRow(std::byte *row, const Assisi::Core::Reflect::FieldMeta &element,
                            Assisi::Core::StringPool *pool)
{
    using Assisi::Core::Reflect::FieldType;

    if (element.container != nullptr)
    {
        return EditListField(row, element, pool);
    }
    switch (element.type)
    {
    case FieldType::Struct:
    {
        if (element.structSpec == nullptr || !ImGui::TreeNode(element.name.c_str()))
        {
            return false;
        }
        const bool edited = EditStructFields(row, *element.structSpec, pool);
        ImGui::TreePop();
        return edited;
    }
    case FieldType::PooledString:
        return EditPooledString(row, element, pool);
    default:
        return EditFieldValue(row, element, {});
    }
}

bool EditorApp::EditPooledString(void *fp, const Assisi::Core::Reflect::FieldMeta &field,
                                 Assisi::Core::StringPool *pool)
{
    // Edited as the text it names in its pool. A new text is appended and the
    // handle repointed; the old bytes stay, since another handle may share them.
    Assisi::Core::PooledString *handle = static_cast<Assisi::Core::PooledString *>(fp);
    if (pool == nullptr)
    {
        return EditFieldValue(fp, field, {});
    }
    std::string text{pool->View(*handle)};
    if (!InputString(field.name.c_str(), text))
    {
        return false;
    }
    *handle = pool->Add(text);
    return true;
}

bool EditorApp::EditComponentFields(void *mut, const Assisi::Core::Reflect::ComponentMeta &meta)
{
    using namespace Assisi::Core::Reflect;

    bool anyEditable = false;
    bool anyFieldEdited = false;

    // By index, because the bound baseline names fields by position: it has to
    // say which one is being edited, and that is the one value it must not
    // restore over.
    for (std::size_t fieldIndex = 0; fieldIndex < meta.fields.size(); ++fieldIndex)
    {
        const FieldMeta &field = meta.fields[fieldIndex];
        anyEditable = true;

        // Hide or grey an AFIELD(radio) listener whose sibling enum is not at one
        // of its active values, then scope the AFIELD(norep) dimming to what is
        // actually drawn — the verdict first, so the `continue` below has no
        // colour push to unwind.
        const RadioVisibility radio = EvaluateRadio(mut, meta.fields, field);
        const bool serverOnly = field.norep;
        ScopedFieldChrome chrome{radio, serverOnly};
        if (!chrome.Visible())
        {
            continue;
        }
        const bool greyed = chrome.Greyed();

        void *fp = static_cast<char *>(mut) + field.offset;
        _inspectorMeta = &meta;
        _inspectorPath.assign(1, Assisi::Editor::FieldStep{.offset = field.offset});
        ImGui::PushID(field.name.c_str());
        if (greyed)
        {
            ImGui::BeginDisabled();
        }

        // The cases here are the ones that need the *owning component* — a
        // browse target pinned as (entity, meta, offset), a scene to list
        // entities from, or a sibling field. Everything decided by the field's
        // type alone falls through to EditFieldValue, which the material panel
        // shares.
        bool edited = false;
        switch (field.type)
        {
        case FieldType::AssetPath:
        {
            auto *ap = static_cast<Assisi::Core::AssetPath *>(fp);
            char buf[Assisi::Core::kAssetPathMax + 1];
            ap->ToCStr(buf, sizeof(buf));

            // Laid out as [ input ][…] fieldName. The input's own label is
            // suppressed (the "##" id) so the button can sit between it and the
            // visible label, and the input is narrowed to leave room for both.
            const float browseW = ImGui::GetFrameHeight();
            ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - browseW - ImGui::GetStyle().ItemSpacing.x);
            const std::string inputId = "##" + field.name;
            if (ImGui::InputText(inputId.c_str(), buf, sizeof(buf)))
            {
                ap->Assign(buf);
                edited = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("...", ImVec2(browseW, 0.f)))
                OpenAssetBrowserFor(meta, field.offset);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Browse assets");
            ImGui::SameLine();
            ImGui::TextUnformatted(field.name.c_str());
            break;
        }
        case FieldType::AssetId:
        {
            // Stored as a GUID, shown and edited as its resolved virtual path —
            // the database translates both ways. Same [ input ][…] label layout
            // as AssetPath above.
            auto *id = static_cast<Assisi::Core::AssetId *>(fp);
            const std::string inputId = "##" + field.name;
            if (AssetIdPathField(inputId.c_str(), *id))
                edited = true;
            ImGui::SameLine();
            if (ImGui::Button("...", ImVec2(ImGui::GetFrameHeight(), 0.f)))
                OpenAssetBrowserFor(meta, field.offset);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Browse assets");
            ImGui::SameLine();
            ImGui::TextUnformatted(field.name.c_str());
            break;
        }
        case FieldType::EntityRef:
        {
            auto *ref = static_cast<Assisi::ECS::Entity *>(fp);
            const bool empty = (*ref == Assisi::ECS::NullEntity);

            std::string preview;
            if (empty)
                preview = "(none)";
            else if (!_scene->IsAlive(*ref))
                preview = Core::Format("[{}:{}] (dangling)", ref->index, ref->generation);
            else
                preview = DescribeEntity(*ref);

            const bool armedForThis =
                _eyedropperArmed && _eyedropperMeta == &meta && _eyedropperFieldOffset == field.offset;
            const char *pickLabel = armedForThis ? "Cancel" : "Pick";

            /* Eyedropper first, then the combo: drawn the other way round, the
               combo's trailing label pushes the button off the window's right
               edge. */
            if (ImGui::Button(pickLabel))
            {
                if (armedForThis)
                {
                    _eyedropperArmed = false;
                    _eyedropperMeta = nullptr;
                }
                else
                {
                    _eyedropperArmed = true;
                    _eyedropperEntity = _selectedEntity;
                    _eyedropperMeta = &meta;
                    _eyedropperFieldOffset = field.offset;
                }
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(armedForThis ? "Picking… left-click an entity in the scene (or click to cancel)"
                                               : "Eyedropper: then left-click an entity in the scene");

            ImGui::SameLine();
            if (ImGui::BeginCombo(field.name.c_str(), preview.c_str()))
            {
                if (ImGui::Selectable("(none)", empty))
                {
                    *ref = Assisi::ECS::NullEntity;
                    edited = true;
                }
                _scene->ForEachEntity(
                    [&](Assisi::ECS::Entity e)
                        {
                            const std::string label = DescribeEntity(e);
                            const bool selected = (e == *ref);
                            if (ImGui::Selectable(label.c_str(), selected))
                            {
                                *ref = e;
                                edited = true;
                            }
                            if (selected)
                                ImGui::SetItemDefaultFocus();
                        });
                ImGui::EndCombo();
            }
            break;
        }
        case FieldType::AssetIdVector:
        {
            // MeshRenderer::materialOverrides is the only field of this type; it
            // gets one browse row per material slot of the resolved mesh.
            if (IsComponent<Assisi::Runtime::MeshRenderer>(meta) && field.name == "materialOverrides")
                edited = EditMaterialSlots(*static_cast<Assisi::Runtime::MeshRenderer *>(mut), meta, field.offset);
            else
                ImGui::TextDisabled("%s: [unsupported vector]", field.name.c_str());
            break;
        }
        case FieldType::InstanceRef:
        {
            auto *ref = static_cast<Assisi::ECS::InstanceId *>(fp);

            // Named by source and id rather than by id alone: the number is a
            // per-world counter and means nothing to the author on its own.
            const auto describe = [this](Assisi::ECS::InstanceId id) -> std::string
                                  {
                                      if (!id.IsValid())
                                          return "(none)";
                                      if (_world == nullptr)
                                          return Core::Format("instance {}", id.value);
                                      const Assisi::Runtime::BlueprintInstance *row = _world->instances.Find(id);
                                      if (row == nullptr)
                                          return Core::Format("instance {} (missing)", id.value);
                                      return Core::Format("{} ({})", row->name.empty() ? row->source : row->name, id.value);
                                  };

            if (ImGui::BeginCombo(field.name.c_str(), describe(*ref).c_str()))
            {
                if (ImGui::Selectable("(none)", !ref->IsValid()))
                {
                    *ref = Assisi::ECS::NullInstance;
                    edited = true;
                }
                if (_world != nullptr)
                {
                    for (const auto &[id, row] : _world->instances.All())
                    {
                        const bool selected = (id == *ref);
                        if (ImGui::Selectable(describe(id).c_str(), selected))
                        {
                            *ref = id;
                            edited = true;
                        }
                        if (selected)
                            ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }
            break;
        }
        case FieldType::PooledString:
            edited = EditPooledString(fp, field, FindStringPool(mut, meta.fields));
            break;
        case FieldType::Vector:
        case FieldType::Array:
            if (const std::optional<TerrainNumbers> numbers = TerrainNumbersIn(mut, meta.fields, field))
            {
                edited = EditTerrainNumbers(*numbers, field.name.c_str());
                break;
            }
            edited = EditListField(fp, field, FindStringPool(mut, meta.fields));
            break;
        case FieldType::Struct:
            // Its fields beneath it, each edited as one on the component would
            // be. The component's pool is handed down for the strings inside.
            if (field.structSpec != nullptr && ImGui::TreeNode(field.name.c_str()))
            {
                edited = EditStructFields(fp, *field.structSpec, FindStringPool(mut, meta.fields));
                ImGui::TreePop();
            }
            break;
        default:
            // Resolved here, against the component being drawn: a bound naming a
            // sibling is only a number once there is an object to read it from.
            edited = EditFieldValue(fp, field, ResolveFieldBounds(field, meta.fields, mut));
            break;
        }

        if (greyed)
        {
            ImGui::EndDisabled();
        }
        if (serverOnly)
        {
            // Dropped here rather than at end of scope so the tag and its tooltip
            // draw in their own colour.
            chrome.EndTint();
            ImGui::SameLine();
            ImGui::TextDisabled("(server-only)");
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("AFIELD(norep): saved with the level, never sent to clients. Every client "
                                  "holds this field's default.");
            }
        }
        // A marker beside each field this instance claims, right-clickable to drop
        // the claim. Per field, not per component, because that is the granularity
        // the override record has: resetting one field leaves the rest following
        // the blueprint.
        if (const nlohmann::json *claim = OverrideClaimFor(_selectedEntity, meta.name);
            claim != nullptr && claim->is_object() && claim->contains(field.name))
        {
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{1.f, 0.82f, 0.4f, 1.f});
            ImGui::TextUnformatted("*");
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Overridden by this instance. Right-click to reset it.");

            if (ImGui::BeginPopupContextItem("##resetfield"))
            {
                // Queued, never applied here: the reset removes and re-adds the
                // component, and this loop still holds a pointer into the pool
                // that would move underneath it. Drained after the loop.
                if (ImGui::MenuItem("Reset to blueprint"))
                    _pendingOverrideReset = PendingOverrideReset{_selectedEntity, meta.name, field.name};
                ImGui::EndPopup();
            }
        }

        bool settled = false;
        if (edited || ImGui::IsItemDeactivated())
        {
            settled = SettleAfterEdit(_boundBaseline, meta.fields, mut, fieldIndex);
        }

        anyFieldEdited |= edited || settled;
        ImGui::PopID();
    }

    _inspectorMeta = nullptr;
    _inspectorPath.clear();

    if (!anyEditable)
        ImGui::TextDisabled("(runtime-only)");

    return anyFieldEdited;
}

bool EditorApp::EditMaterialSlots(Assisi::Runtime::MeshRenderer &mrc, const Assisi::Core::Reflect::ComponentMeta &meta,
                                  std::size_t fieldOffset)
{
    ImGui::TextUnformatted("materialOverrides");

    if (mrc.meshBuffer == nullptr)
    {
        ImGui::TextDisabled("  (resolve a mesh to edit its materials)");
        return false;
    }

    const std::vector<Assisi::Geometry::MaterialData> &slots = mrc.meshBuffer->Materials();
    if (slots.empty())
    {
        ImGui::TextDisabled("  (mesh has no material slots)");
        return false;
    }

    bool edited = false;
    for (std::size_t slot = 0; slot < slots.size(); ++slot)
    {
        ImGui::PushID(static_cast<int32_t>(slot));

        // A nil id means the slot falls back to the mesh's imported default. The
        // overrides vector may be shorter than the slot list.
        Assisi::Core::AssetId slotId;
        if (slot < mrc.materialOverrides.size())
            slotId = mrc.materialOverrides[slot];

        if (AssetIdPathField("##override", slotId))
        {
            if (mrc.materialOverrides.size() <= slot)
                mrc.materialOverrides.resize(slot + 1);
            mrc.materialOverrides[slot] = slotId;
            edited = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("...", ImVec2(ImGui::GetFrameHeight(), 0.f)))
            OpenAssetBrowserForSlot(meta, fieldOffset, static_cast<int32_t>(slot));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Browse materials (.amat)");
        ImGui::SameLine();

        // Edit what this slot actually draws: its override, or — when there is
        // none — the material the mesh imported for the slot, which is the thing
        // on screen. Both are ordinary `.amat` files, and the panel shows the
        // path, so editing a shared mesh default is visible rather than implied.
        const Assisi::Core::AssetId effectiveId =
            slotId.IsNil() ? _assetDatabase.SlotMaterial(mrc.mesh, static_cast<std::uint32_t>(slot)) : slotId;
        const std::optional<std::string> effectivePath = _assetDatabase.PathFor(effectiveId);
        ImGui::BeginDisabled(!effectivePath.has_value());
        if (ImGui::Button("Edit"))
        {
            OpenMaterialEditorForSlot(*effectivePath, _selectedEntity, fieldOffset, static_cast<int32_t>(slot));
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        {
            if (!effectivePath.has_value())
                ImGui::SetTooltip("This slot has no material file to edit.");
            else if (slotId.IsNil())
                ImGui::SetTooltip("Edit '%s' — the mesh's own material for this slot, shared by everything "
                                  "that uses this mesh.",
                                  effectivePath->c_str());
            else
                ImGui::SetTooltip("Edit '%s' in the Material panel.", effectivePath->c_str());
        }
        ImGui::SameLine();

        // Labelled by the mesh's imported material name, index if it has none.
        const std::string &name = slots[slot].Name;
        if (name.empty())
            ImGui::Text("slot %zu", slot);
        else
            ImGui::Text("slot %zu — %s", slot, name.c_str());

        ImGui::PopID();
    }

    return edited;
}

bool EditorApp::AssetIdPathField(const char *inputId, Assisi::Core::AssetId &id)
{
    // Shows the id as its current virtual path; typing a path re-resolves the id
    // through the database, to nil if the path is unknown. Only the input is drawn
    // — the caller owns the browse button and label to its right, so the width is
    // reserved for them here.
    char buf[Assisi::Core::kAssetPathMax + 1] = {};
    if (const std::optional<std::string> path = _assetDatabase.PathFor(id))
        std::snprintf(buf, sizeof(buf), "%s", path->c_str());

    const float browseW = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - browseW - ImGui::GetStyle().ItemSpacing.x);
    if (ImGui::InputText(inputId, buf, sizeof(buf)))
    {
        id = _assetDatabase.IdFor(buf).value_or(Assisi::Core::AssetId{});
        return true;
    }
    return false;
}

void EditorApp::AddComponentToSelected(const Assisi::Core::Reflect::ComponentMeta &meta)
{
    if (_selectedEntity == Assisi::ECS::NullEntity || !_scene->IsAlive(_selectedEntity))
    {
        return;
    }
    // Adding one the entity already has would overwrite it. (The Add Component
    // field filters these out of its suggestions too; this is the backstop.)
    if (meta.getByEntity(_scene, _selectedEntity.index, _selectedEntity.generation) != nullptr)
    {
        return;
    }

    // The Add Component field greys these out; this is the backstop.
    if (_scene->ConflictOf(_selectedEntity, meta.id).has_value())
    {
        return;
    }

    // One transaction: record the absent-before state here, commit only after the
    // add *and* its side effects below (camera-facing placement, physics body), so
    // undo restores exactly what the author saw. The components the add brings
    // with it are recorded first, so undo takes this one off before them.
    std::vector<Assisi::Core::Reflect::ComponentId> recorded;
    for (const Assisi::Core::Reflect::ComponentId requirement : meta.required)
    {
        const Assisi::Core::Reflect::ComponentMeta *required =
            Assisi::Core::Reflect::ComponentRegistry::Instance().ById(requirement);
        if (required->serializable &&
            required->getByEntity(_scene, _selectedEntity.index, _selectedEntity.generation) == nullptr)
        {
            recorded.push_back(requirement);
        }
    }
    recorded.push_back(meta.id);

    Assisi::Editor::EditHistory *history = ActiveHistory();
    if (history != nullptr)
    {
        for (const Assisi::Core::Reflect::ComponentId id : recorded)
        {
            history->RecordBefore(_selectedEntity, id, EditLabel("Add " + meta.name, _selectedEntity),
                                  _selectedEntity);
        }
    }

    // Default-construct through the level loader's own path: its per-field
    // if-contains deserialization leaves every field at its default when given an
    // empty object, so no component needs a bespoke "make default" hook. Nothing
    // in an empty object can be rejected, so the failure branch is unreachable
    // today; it is kept because that is a property of the argument, not the call.
    if (!meta.addToScene(_scene, _selectedEntity.index, _selectedEntity.generation, nlohmann::json::object()))
    {
        Assisi::Core::Log::Error("Editor: could not add a default '{}'.", meta.name);
        return;
    }

    // A few components carry runtime state beyond their reflected fields. Wire it
    // up here so the add takes effect now rather than at the next level reload.
    if (IsComponent<Assisi::Runtime::Transform>(meta))
    {
        // Entities start transform-less, so place the new one in front of the
        // camera rather than at the world origin. GetMut, not Get: Transform is
        // ACOMP(tracked) and the Add above stamped only the default pose — this
        // write replaces it, and consumers must see a tick for the value they will
        // actually read.
        if (auto *tc = _scene->GetMut<Assisi::Runtime::Transform>(_selectedEntity))
        {
            RefreshCameraMatrix();
            const glm::vec3 forward = glm::normalize(_cameraTransform.rotation * glm::vec3(0.f, 0.f, -1.f));
            constexpr float kSpawnDistance = 5.f;
            tc->position = _cameraTransform.position + glm::dvec3(forward * kSpawnDistance);
        }
    }
    else if (IsComponent<Assisi::Runtime::MeshRenderer>(meta))
    {
        ReresolveEntityAssets(_selectedEntity); // nil mesh → fallback cube, so it draws
    }

    if (history != nullptr)
        history->CommitGestures(_selectedEntity, recorded);
}

void EditorApp::RemoveComponentFromSelected(const Assisi::Core::Reflect::ComponentMeta &meta)
{
    if (_selectedEntity == Assisi::ECS::NullEntity || !_scene->IsAlive(_selectedEntity))
    {
        return;
    }

    // Capture the present-before state so undo can bring the component back.
    Assisi::Editor::EditHistory *history = ActiveHistory();
    if (history != nullptr)
        history->RecordBefore(_selectedEntity, meta.id, EditLabel("Remove " + meta.name, _selectedEntity),
                              _selectedEntity);

    // A body goes with its Collider on the world's next reconcile. MeshRenderer
    // needs nothing either: its transient pointers are non-owning, the AssetCache
    // owns the GPU resources.
    (void)_scene->RemoveById(_selectedEntity, meta.id);

    if (history != nullptr)
        history->CommitGesture(_selectedEntity, meta.id);
}

// The inspector's whole replication surface. Declarations in EditorApp.hpp.
void EditorApp::DrawReplicationSection(bool mirrored)
{
    using namespace Assisi::Core::Reflect;

    // The marker's presence is the only gate, and there is deliberately no
    // checkbox here duplicating it: the marker is an ordinary component, added and
    // removed through the same Add Component menu and the same undo path as
    // anything else. A second control meaning the same thing would be a second
    // place for the two to disagree.
    const bool isReplicated = _scene->Has<Assisi::NetSync::Replicated>(_selectedEntity);

    // The session-scoped identity, from whichever side is looking. It is the only
    // name the two machines share — an entity handle means nothing across a
    // connection — so "which one is this on the other screen" has no other answer.
    if (Assisi::NetSync::NetSession *session = NetSessionOrNull(); session != nullptr && session->IsActive())
    {
        Assisi::NetSync::NetId netId = Assisi::NetSync::InvalidNetId;
        if (const Assisi::NetSync::ReplicationServer *server = session->Server())
            netId = server->NetIdOf(_selectedEntity);
        else if (const Assisi::NetSync::ReplicationClient *client = session->Client())
            netId = client->NetIdOf(_selectedEntity);

        if (netId != Assisi::NetSync::InvalidNetId)
            ImGui::TextDisabled("NetId %u", netId.value);
    }

    if (mirrored)
    {
        ImGui::TextColored(ImVec4{0.55f, 0.75f, 1.f, 1.f}, "Mirrored — the host owns this entity.");

        // Which of the two client timelines this entity is on. The discriminator
        // is a replicated RigidBody, invisible in the world, so "why do
        // these two lag differently" has no visible answer without this line.
        const bool bodied = _physics->HasBody(_selectedEntity);
        ImGui::TextDisabled("Replication path: %s", bodied ? "body-corrected" : "interpolated");
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip(bodied ? "Simulated locally and re-anchored by the host's corrections. Renders at "
                              "host time minus transit."
                                     : "No local simulation, so it is interpolated between received snapshots — "
                              "about two snapshot intervals behind.");
        }

        // Derived from the components that arrived, **never** from this mirror's
        // local Replicated marker. The client default-constructs that marker when
        // it creates the entity — the host's real one was stripped from the joined
        // world — so rendering its exclusion mask would show an always-empty
        // policy dressed up as the host's. Observed presence is the only thing a
        // client truthfully knows.
        if (ImGui::TreeNode("Receiving"))
        {
            for (const ComponentMeta *meta : ComponentRegistry::Instance().ReplicableComponents())
            {
                const bool present =
                    meta->getByEntity(_scene, _selectedEntity.index, _selectedEntity.generation) != nullptr;
                if (present)
                    ImGui::BulletText("%s", meta->name.c_str());
                else
                    ImGui::TextDisabled("    %s — not sent", meta->name.c_str());
            }
            ImGui::TextDisabled("Policy is the host's; a joined client cannot author it.");
            ImGui::TreePop();
        }

        // Who controls it, if anyone. Read from the replicated component, so it is
        // an observed fact — unlike the local Replicated marker above.
        if (const auto *claim = _scene->Get<Assisi::NetSync::ControlledBy>(_selectedEntity))
        {
            const Assisi::NetSync::NetSession *session = NetSessionOrNull();
            const bool mine = session != nullptr && session->ControlsEntity(_selectedEntity);
            ImGui::TextDisabled("Controlled by client %u%s", claim->client, mine ? " (you)" : "");
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Assigned by the host at runtime and replicated like any other component. "
                                  "Never authored — a client id belongs to one session.");
            }
        }
    }

    if (!isReplicated)
    {
        ImGui::Separator();
        return;
    }

    // --- what will actually happen to this entity --------------------------
    // Each warning below marks a mismatch between what the author marked and what
    // the wire will do with it. All of them look fine locally.

    // Nothing to send. Transform is replicated and almost everything has one, so
    // this only fires on genuinely empty entities.
    bool anyReplicatedComponent = false;
    for (const ComponentMeta *meta : ComponentRegistry::Instance().SerializableComponents())
    {
        if (meta->replicable && meta->getByEntity(_scene, _selectedEntity.index, _selectedEntity.generation))
        {
            anyReplicatedComponent = true;
            break;
        }
    }
    if (!anyReplicatedComponent)
    {
        ImGui::TextColored(kWarnColor,
                           "Marked Replicated, but none of its components are — clients get an empty entity.");
    }

    // Hierarchy does not replicate: a marked entity in one loses it, on both ends.
    // The EntityRef machinery works; what is unsolved is the semantics — mirrored
    // children of local parents, transform spaces, world-space body state under a
    // parent-relative Transform.
    if (_scene->Get<Assisi::ECS::Parent>(_selectedEntity) != nullptr)
    {
        ImGui::TextColored(kWarnColor, "Parented — mirrors are flat in v1, so clients see this at world space.");
    }

    bool hasChildren = false;
    _scene->ForEachEntity(
        [&](Assisi::ECS::Entity candidate)
        {
            if (hasChildren)
                return;
            const auto *parent = _scene->Get<Assisi::ECS::Parent>(candidate);
            hasChildren = parent != nullptr && parent->parent == _selectedEntity;
        });
    if (hasChildren)
    {
        ImGui::TextColored(kWarnColor,
                           "Has children — a joining client strips this entity from its copy of the level, and "
                           "its children lose their parent link.");
    }

    // Excluding Transform is legal — a pure-data entity has no spatial meaning to
    // send — but on a *placed* entity it produces a mirror stuck at whatever pose
    // the level file had. The server honours the authored policy either way; this
    // warns instead of quietly overriding what someone wrote.
    if (const auto *marker = _scene->Get<Assisi::NetSync::Replicated>(_selectedEntity))
    {
        const std::size_t transformOrdinal =
            ComponentRegistry::Instance().ReplicableOrdinalOf(ComponentIdOf<Assisi::ECS::Transform>());
        const bool placementDependent = _scene->Get<Assisi::Runtime::MeshRenderer>(_selectedEntity) != nullptr ||
                                        _scene->Get<Assisi::Physics::Collider>(_selectedEntity) != nullptr;

        if (marker->excluded.Test(transformOrdinal) && placementDependent)
        {
            ImGui::TextColored(kWarnColor, "Transform is unticked, but this entity is placed — mirrors will sit at the "
                               "level file's pose and never move.");
        }
    }

    // --- per-component policy ----------------------------------------------
    // The capability/policy split, made authorable: every capable component this
    // entity carries gets a checkbox, and unticking one authors an exclusion. An
    // empty mask means everything ticked, which is the default.
    if (!mirrored)
        DrawReplicationPolicy();

    ImGui::Separator();
}

bool EditorApp::IsComponentGameVetoed(const Assisi::Core::Reflect::ComponentMeta &meta) const
{
    return std::find(_netVetoedComponentNames.begin(), _netVetoedComponentNames.end(), meta.name) !=
           _netVetoedComponentNames.end();
}

bool EditorApp::SelectedEntitySends(const Assisi::Core::Reflect::ComponentMeta &meta) const
{
    if (!meta.replicable || IsComponentGameVetoed(meta))
        return false;

    const auto *marker = _scene->Get<Assisi::NetSync::Replicated>(_selectedEntity);
    if (marker == nullptr)
        return false; // the entity does not replicate at all

    const std::size_t ordinal = Assisi::Core::Reflect::ComponentRegistry::Instance().ReplicableOrdinalOf(meta.id);
    return !marker->excluded.Test(ordinal);
}

void EditorApp::SetSelectedEntitySends(const Assisi::Core::Reflect::ComponentMeta &meta, bool sends)
{
    const std::size_t ordinal = Assisi::Core::Reflect::ComponentRegistry::Instance().ReplicableOrdinalOf(meta.id);
    if (ordinal == Assisi::Core::Reflect::ComponentRegistry::kInvalidOrdinal)
        return;

    // A policy change is an edit like any other, so it opens a gesture on the
    // Replicated marker; the end-of-frame sweep commits it.
    if (Assisi::Editor::EditHistory *history = ActiveHistory())
    {
        history->RecordBefore(_selectedEntity, Assisi::Core::Reflect::ComponentIdOf<Assisi::NetSync::Replicated>(),
                              EditLabel("Replication policy", _selectedEntity), _selectedEntity);
    }

    if (Assisi::NetSync::Replicated *marker = _scene->GetMut<Assisi::NetSync::Replicated>(_selectedEntity))
        marker->excluded.Set(ordinal, !sends);
}

void EditorApp::DrawRelevancePolicy()
{
    const auto *marker = _scene->Get<Assisi::NetSync::Replicated>(_selectedEntity);
    if (marker == nullptr)
        return;

    // A mirror's Replicated marker is default-constructed by the client; the
    // host's never travels. Showing its relevance as an authorable dropdown would
    // pass fabricated data off as the host's policy — the same mistake the
    // Receiving list above exists to avoid. Mirrors show observed facts only.
    if (IsMirrored(_selectedEntity))
        return;

    static constexpr const char *kLabels[] = {"Default (the provider decides)", "Always relevant",
                                              "Only its controller"};
    int current = static_cast<int>(marker->relevance);

    ImGui::TextUnformatted("Relevance");
    ImGui::SameLine(180.f);
    ImGui::SetNextItemWidth(-1.f);
    if (ImGui::Combo("##relevance", &current, kLabels, IM_ARRAYSIZE(kLabels)))
    {
        // Undoable like any other edit; the sweep at end of frame commits it.
        if (Assisi::Editor::EditHistory *history = ActiveHistory())
        {
            history->RecordBefore(_selectedEntity, Assisi::Core::Reflect::ComponentIdOf<Assisi::NetSync::Replicated>(),
                                  EditLabel("Relevance", _selectedEntity), _selectedEntity);
        }
        if (Assisi::NetSync::Replicated *mutable_ = _scene->GetMut<Assisi::NetSync::Replicated>(_selectedEntity))
            mutable_->relevance = static_cast<Assisi::NetSync::Relevance>(current);
    }
    if (ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("Always is for anything plot-critical: a radius is a bandwidth tool, not a "
                          "correctness tool. Only-its-controller is for one player's private business, and "
                          "reaches nobody while the entity is uncontrolled.");
    }
}

void EditorApp::DrawReplicationPolicy()
{
    using namespace Assisi::Core::Reflect;

    if (_scene->Get<Assisi::NetSync::Replicated>(_selectedEntity) == nullptr)
        return;

    DrawRelevancePolicy();

    // Rebuilt from the live component set every frame: nothing cached, so adding
    // or removing a component shows up at once, and this list cannot drift from
    // the glyph button on each component header — both read the mask through
    // SelectedEntitySends and write it through SetSelectedEntitySends.
    //
    // Only components the entity actually carries: a checkbox for one it lacks
    // would be asking about something that cannot be sent.
    std::vector<const ComponentMeta *> present;
    for (const ComponentMeta *meta : ComponentRegistry::Instance().ReplicableComponents())
    {
        if (meta->getByEntity(_scene, _selectedEntity.index, _selectedEntity.generation) != nullptr)
            present.push_back(meta);
    }

    // Nothing to list. The "clients get an empty entity" warning above already
    // covers this case, and covers it louder.
    if (present.empty())
        return;

    if (!ImGui::TreeNodeEx("Replicable components", ImGuiTreeNodeFlags_DefaultOpen))
        return;

    for (const ComponentMeta *meta : present)
    {
        const bool gameVeto = IsComponentGameVetoed(*meta);
        bool sends = SelectedEntitySends(*meta);

        // A component the network config forbids gets a dead switch with a reason, not a
        // live one that silently does nothing.
        ImGui::BeginDisabled(gameVeto);
        if (ImGui::Checkbox(meta->name.c_str(), &sends))
            SetSelectedEntitySends(*meta, sends);
        ImGui::EndDisabled();

        if (gameVeto)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("(filtered by the network config)");
        }
    }

    ImGui::TextDisabled("Unticked components stay on this machine.");
    if (ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("The component's header says it *can* replicate; this says whether this entity "
                          "actually sends it. Clients never receive an unticked component, and one already "
                          "delivered is removed from their mirrors.");
    }

    ImGui::TreePop();
}

void EditorApp::DrawInstanceInspector()
{
    const Assisi::Runtime::BlueprintInstance *row = _world->instances.Find(_selectedInstance);
    if (row == nullptr)
    {
        _selectedInstance = {}; // destroyed while it was selected
        ImGui::TextDisabled("That instance is no longer live.");
        return;
    }

    // Scoped to the instance for the reason DrawInspector scopes to the entity:
    // a half-typed field must not land on the next instance selected.
    ImGui::PushID(static_cast<int32_t>(_selectedInstance.value));

    const bool editable = IsEditable();
    ImGui::BeginDisabled(!editable);

    ImGui::TextUnformatted(row->name.empty() ? "(spawned at runtime)" : row->name.c_str());
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.65f, 0.85f, 0.65f, 1.f});
    ImGui::TextUnformatted(row->source.c_str());
    ImGui::PopStyleColor();

    const std::size_t memberCount = Assisi::Runtime::MembersOf(*_scene, _selectedInstance).size();
    ImGui::TextDisabled("instance of a blueprint - %zu live member(s)", memberCount);
    if (ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("This is the copy's placement, not an entity. Editing it moves every member and "
                          "records no overrides — expand the instance in the Entities panel to edit one "
                          "member.");
    }

    ImGui::Separator();
    ImGui::SeparatorText("Placement");

    // Re-read from the row every frame, never cached: the gizmo writes the same
    // fields, and a cached copy would fight it for a frame on every drag.
    glm::dvec3 position = row->transform.position;
    glm::vec3 euler = glm::degrees(glm::eulerAngles(row->transform.rotation));
    float scale = row->transform.scale.x;

    bool edited = false;
    edited |= ImGui::DragScalarN("position", ImGuiDataType_Double, &position.x, 3, 0.01f, nullptr, nullptr, "%.3f");
    edited |= ImGui::DragFloat3("rotation", &euler.x, 0.5f);
    // One number, because uniform scale is all an instance may have. Three would
    // let a non-uniform scale be typed and then silently averaged, which reads as
    // the editor ignoring what was entered.
    edited |= ImGui::DragFloat("scale", &scale, 0.01f, kMinTypedInstanceScale, 0.f, "%.3f");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Uniform: an instance may translate, rotate, or scale evenly, and nothing else.");

    // Any of the three drags still held keeps the gesture open. They are one
    // control to the author, so IsItemActive — which speaks only for the scale
    // drag, the last item drawn — would not do. Being broad is the safe error
    // here: an unrelated held widget only delays the commit, while missing the
    // hold splits one drag into a transaction per frame.
    if (ImGui::IsAnyItemActive())
    {
        _instanceGesture.Hold();
        _captureEditingActive = true;
    }
    if (edited)
    {
        BeginInstanceGesture(_selectedInstance);
        _instanceGesture.Hold();
        _captureEditingActive = true;

        Assisi::Runtime::Transform placement;
        placement.position = position;
        placement.rotation = glm::normalize(glm::quat(glm::radians(euler)));
        placement.scale = glm::vec3(scale);
        ApplyInstancePlacement(_selectedInstance, placement);
    }
    // No close here: SweepInstanceGesture owns that, after every panel has had its
    // say. This panel especially must not close its own — it early-returns when
    // the selection goes away, so the close would be skipped on exactly the frame
    // a mid-drag deselect made it matter.

    if (!row->overrides.empty() || !row->removed.empty())
    {
        ImGui::Separator();
        ImGui::TextDisabled("%zu member(s) overridden, %zu removed", row->overrides.size(), row->removed.size());
    }

    ImGui::EndDisabled();
    ImGui::PopID();

    if (!editable && ImGui::IsWindowHovered())
        ImGui::SetTooltip("This world is inspect-only.");
}

void EditorApp::DrawLightShadowVerdict()
{
    if (!SelectedEntityCastsLocalShadows())
    {
        // castsShadows is off, and the field two lines below says so. Repeating
        // it as a verdict would read as a failure rather than a choice.
        return;
    }

    const Assisi::Render::LocalShadowLightReport *report = _sceneRenderer->ShadowReportFor(_selectedEntity);
    if (report == nullptr)
    {
        // The gather runs a frame behind the selection, and a scene with local
        // shadows switched off entirely never gathers at all. Saying nothing
        // beats guessing at a verdict.
        return;
    }

    const bool shadowed = report->state == Assisi::Render::LocalShadowState::Shadowed;
    ImGui::PushStyleColor(ImGuiCol_Text, shadowed ? ImVec4{0.65f, 0.85f, 0.65f, 1.f}
                                         : report->state == Assisi::Render::LocalShadowState::Demoted
                                             ? ImVec4{1.f, 0.82f, 0.4f, 1.f}
                                             : ImVec4{1.f, 0.5f, 0.4f, 1.f});
    if (report->resolution == 0u)
    {
        ImGui::Text("Shadow: %s", Assisi::Render::LocalShadowStateName(report->state));
    }
    else
    {
        ImGui::Text("Shadow: %s at %u", Assisi::Render::LocalShadowStateName(report->state), report->resolution);
    }
    ImGui::PopStyleColor();
    ImGui::SetItemTooltip("%s", Assisi::Render::DescribeLocalShadowState(report->state));
}

void EditorApp::DrawColliderRole()
{
    using Assisi::Physics::ColliderRole;
    const Assisi::Physics::ColliderPlacement placement =
        Assisi::Physics::ResolveColliderPlacement(*_scene, _selectedEntity);

    // The owner by name where it has one, as the hierarchy panel shows it.
    constexpr std::size_t kOwnerLabelSize = 64;
    char owner[kOwnerLabelSize];
    const Assisi::Runtime::Name *name = _scene->Get<Assisi::Runtime::Name>(placement.owner);
    if (name != nullptr && !name->value.Empty())
    {
        name->value.ToCStr(owner, sizeof(owner));
    }
    else
    {
        std::snprintf(owner, sizeof(owner), "Entity [%u:%u]", placement.owner.index, placement.owner.generation);
    }

    switch (placement.role)
    {
    case ColliderRole::Piece:
        ImGui::TextDisabled("Piece of %s", owner);
        ImGui::SetItemTooltip("Part of that RigidBody's shape: it turns with the body and adds to its mass.");
        break;
    case ColliderRole::Follower:
        ImGui::TextDisabled("Follows %s", owner);
        ImGui::SetItemTooltip("A body of its own that rides along with that entity and adds no mass. It never "
                              "touches its owner.");
        break;
    case ColliderRole::Static:
        ImGui::TextDisabled("Static (no RigidBody)");
        ImGui::SetItemTooltip("Nothing above it moves, so it is fixed geometry. Add a RigidBody here or above it to "
                              "make it move.");
        break;
    case ColliderRole::Own:
    case ColliderRole::Count_:
        // The body's own shape: the RigidBody beside it already says so.
        break;
    }
}

void EditorApp::DrawLodVerdict()
{
    const auto *renderer = _scene->Get<Assisi::Runtime::MeshRenderer>(_selectedEntity);
    const Assisi::ECS::WorldMatrix *world = _scene->Get<Assisi::ECS::WorldMatrix>(_selectedEntity);
    if (renderer == nullptr || renderer->meshBuffer == nullptr || world == nullptr)
    {
        return; // still loading, or nowhere to stand — nothing was drawn to report on
    }

    const Assisi::Runtime::LodReport lod =
        _sceneRenderer->LodReportFor(_selectedEntity, *renderer->meshBuffer, *world);

    if (lod.levelCount <= 1)
    {
        // Worth a line rather than silence: "did my chain import" is the first
        // question at this mesh, and the answer is either this or a level count.
        ImGui::TextDisabled("LOD: one level (no chain)");
        return;
    }

    const int32_t pinned = _sceneRenderer->PinnedLod(_selectedEntity);

    // "pinned" and "forced" are worth telling apart: one of them is about this
    // entity and the other is about every entity, and only one of them is
    // released by the control below.
    // The range rather than a count: levels are numbered from 0, so "of 5"
    // beside the coarsest level reads as one short.
    ImGui::Text("LOD%u (LOD0-LOD%u)%s", lod.level, lod.levelCount - 1u,
                pinned >= 0  ? "  pinned"
                : lod.forced ? "  forced"
                             : "");
    ImGui::SameLine();

    // The measurement first, which is a fraction of the screen and so never
    // passes 1; the bias only when it is doing something, since the value it
    // produces can pass 1 and would read as impossible on its own.
    // Within the slider's display precision of 1, or a drag that lands at
    // 1.0000001 would print "x 1.00 bias".
    const float bias = _sceneRenderer->LodSettings().bias;
    if (std::abs(bias - 1.f) < 0.005f)
    {
        ImGui::TextDisabled("size %.4f", static_cast<double>(lod.screenSize));
    }
    else
    {
        ImGui::TextDisabled("size %.4f x %.2f bias = %.4f", static_cast<double>(lod.screenSize),
                            static_cast<double>(bias), static_cast<double>(lod.biasedScreenSize));
    }
    ImGui::SetItemTooltip("The instance's bounding-sphere diameter over the viewport's height: 1 fills the screen. "
                          "The chain's thresholds are compared against it after the LOD bias.");

    // The switch points on either side, each named only where there is one: a
    // threshold is tuned by watching the size approach the number beside it.
    std::string switches;
    if (!_sceneRenderer->LodSettings().enabled)
    {
        switches = "selection is off - every instance draws LOD0";
    }
    else if (lod.forced)
    {
        switches = "pinned, so no threshold is being read";
    }
    else
    {
        if (lod.regainAt > 0.f)
        {
            switches = Core::Format("back to LOD{} at {:.4f}", lod.level - 1u, lod.regainAt);
        }
        if (lod.dropBelow > 0.f)
        {
            if (!switches.empty())
            {
                switches += "    ";
            }
            switches += Core::Format("down to LOD{} below {:.4f}", lod.level + 1u, lod.dropBelow);
        }
        else
        {
            switches += "    coarsest level";
        }
    }
    ImGui::TextDisabled("%s", switches.c_str());

    DrawLodPin(pinned, lod.levelCount);
}

void EditorApp::DrawLodPin(int32_t pinned, uint32_t levelCount)
{
    // Only the levels this chain actually has, unlike the viewport-wide force,
    // which stands over meshes of every depth and can only offer a range.
    const std::string preview = pinned < 0 ? "Auto" : Core::Format("LOD{}", pinned);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.f);
    if (ImGui::BeginCombo("Pin this instance", preview.c_str()))
    {
        if (ImGui::Selectable("Auto", pinned < 0))
        {
            _sceneRenderer->PinLod(_selectedEntity, -1);
        }
        for (uint32_t level = 0; level < levelCount; ++level)
        {
            const std::string label = Core::Format("LOD{}", level);
            if (ImGui::Selectable(label.c_str(), pinned == static_cast<int32_t>(level)))
            {
                _sceneRenderer->PinLod(_selectedEntity, static_cast<int32_t>(level));
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Draws this one instance at the level you pick, leaving every other instance on the "
                          "level it earned. One at a time — pinning another releases this one, and so does "
                          "loading a level. Never saved.");
}

namespace
{
/// A row of buttons that each write a value and nothing else.
///
/// Deliberately not a preset enum. A preset is an AUTHORITY — a level saved as
/// "Arctic" follows the Arctic numbers wherever they go next, which is why
/// Skybox's knobs grey out under one. A button is a SHORTCUT: click it, get
/// sensible values, keep editing, with no Custom state to escape from and no
/// field that quietly stops being read. Place and pacing and planet are
/// orthogonal axes, so a preset spanning them would have to grey a day length
/// because of where the level is, and pacing has nothing to do with place.
///
/// @return true if a button was pressed.
bool ButtonRow(const char *label, std::initializer_list<const char *> names, int32_t &pressed)
{
    ImGui::TextDisabled("%s", label);
    ImGui::SameLine();
    int32_t index = 0;
    bool any = false;
    for (const char *name : names)
    {
        if (index > 0)
        {
            ImGui::SameLine();
        }
        if (ImGui::SmallButton(name))
        {
            pressed = index;
            any = true;
        }
        ++index;
    }
    return any;
}

/// Which quarter of the year @p dayOfYear falls in, by its northern name. The
/// tooltip beside the season buttons says so, and a southern latitude genuinely
/// gets the opposite season — which is correct, not a bug.
const char *SeasonName(double dayOfYear, float yearLengthDays)
{
    const double fraction = yearLengthDays > 0.f ? dayOfYear / static_cast<double>(yearLengthDays) : 0.0;
    if (fraction < 0.25)
        return "spring";
    if (fraction < 0.5)
        return "summer";
    if (fraction < 0.75)
        return "autumn";
    return "winter";
}

/// The moon's phase in words. Waxing and waning are the elongation's, not the
/// lit fraction's — half lit says nothing about which way it is going.
const char *PhaseName(float litFraction, bool waxing)
{
    if (litFraction < 0.03f)
        return "new";
    if (litFraction > 0.97f)
        return "full";
    if (litFraction < 0.47f)
        return waxing ? "waxing crescent" : "waning crescent";
    if (litFraction < 0.53f)
        return waxing ? "first quarter" : "last quarter";
    return waxing ? "waxing gibbous" : "waning gibbous";
}

const char *BodyName(Assisi::Runtime::LightingBody body)
{
    switch (body)
    {
    case Assisi::Runtime::LightingBody::Sun:
        return "Sun";
    case Assisi::Runtime::LightingBody::Moon:
        return "Moon";
    case Assisi::Runtime::LightingBody::None:
        break;
    }
    return "nothing";
}
} // namespace

void EditorApp::DrawTimeOfDayControls()
{
    using Assisi::Runtime::TimeOfDay;

    TimeOfDay *clock = _scene->GetMut<TimeOfDay>(_selectedEntity);
    if (clock == nullptr)
    {
        return;
    }
    const Assisi::Runtime::SkyResolution &sky = _sceneRenderer->LastSky();
    bool edited = false;

    // Scrubbing goes through Jump rather than writing the field, so a scrub
    // counts as a cut and the cascades are redrawn on the frame it happens. A
    // scrub that merely wrote the hour would leave the old sun's shadows up
    // until something else invalidated them.
    float hour = static_cast<float>(clock->hour);
    if (ImGui::SliderFloat("Hour", &hour, 0.f, 24.f, "%.2f"))
    {
        edited |= Assisi::Runtime::Jump(*clock, clock->day, static_cast<double>(hour));
    }

    float dayOfYear = static_cast<float>(clock->dayOfYear);
    if (ImGui::SliderFloat("Day of year", &dayOfYear, 0.f, clock->yearLengthDays, "%.2f"))
    {
        edited |= Assisi::Runtime::JumpSeason(*clock, static_cast<double>(dayOfYear));
    }

    int32_t pressed = 0;
    if (ButtonRow("Jump to", {"Dawn", "Noon", "Dusk", "Midnight"}, pressed))
    {
        const double hours[] = {6.0, 12.0, 18.0, 0.0};
        edited |= Assisi::Runtime::JumpForwardTo(*clock, hours[pressed]);
    }
    if (ButtonRow("Season", {"Spring eq.", "Summer", "Autumn eq.", "Winter"}, pressed))
    {
        edited |= Assisi::Runtime::JumpSeason(*clock, 0.25 * static_cast<double>(pressed) *
                                              static_cast<double>(clock->yearLengthDays));
    }
    ImGui::SetItemTooltip("Northern names. A southern latitude gets the opposite season, which is correct.");

    // A rate change is a plain field write and is NOT a jump: the clock is
    // integrated, so changing the pace under it is continuous.
    if (ButtonRow("Pace", {"24 h", "30 min", "10 min", "1 min", "6 s"}, pressed))
    {
        const float lengths[] = {86400.f, 1800.f, 600.f, 60.f, 6.f};
        clock->dayLengthSeconds = lengths[pressed];
        edited = true;
    }

    edited |= ImGui::Checkbox("Pause day", &clock->paused);
    ImGui::SameLine();
    edited |= ImGui::Checkbox("Freeze season", &clock->seasonsPaused);

    const int32_t hourPart = static_cast<int32_t>(clock->hour);
    const int32_t minutePart = static_cast<int32_t>((clock->hour - static_cast<double>(hourPart)) * 60.0);
    ImGui::TextDisabled("Day %d, %02d:%02d — day %.1f of %.0f (%s)", clock->day, hourPart, minutePart, clock->dayOfYear,
                        static_cast<double>(clock->yearLengthDays),
                        SeasonName(clock->dayOfYear, clock->yearLengthDays));
    ImGui::TextDisabled("declination %+.1f deg", static_cast<double>(sky.declinationDegrees));

    // Polar night and the midnight sun are steady states here, not errors, and
    // saying so is what stops the first report of "the sun is gone".
    if (sky.daylightHours <= 0.f)
    {
        ImGui::TextDisabled("polar night — no sunrise at this latitude today");
    }
    else if (sky.daylightHours >= 24.f)
    {
        ImGui::TextDisabled("midnight sun — the sun does not set today");
    }
    else
    {
        ImGui::TextDisabled("daylight %.2f h", static_cast<double>(sky.daylightHours));
    }

    // The panel says "cascades never settle" at the fast end and this is why: at
    // six seconds a day the sun turns a degree every frame.
    ImGui::TextDisabled("sun %.4f deg/s (%.4f deg/frame at 60 Hz)",
                        static_cast<double>(glm::degrees(sky.sunAngularVelocity)),
                        static_cast<double>(glm::degrees(sky.sunAngularVelocity)) / 60.0);
    ImGui::TextDisabled("lighting: %s at %.3f", BodyName(sky.light.body), static_cast<double>(sky.light.intensity));

    if (edited)
    {
        _scene->MarkChanged(_selectedEntity, Assisi::Core::Reflect::ComponentIdOf<TimeOfDay>());
    }
}

void EditorApp::DrawSunControls()
{
    using Assisi::Runtime::Sun;

    Sun *sun = _scene->GetMut<Sun>(_selectedEntity);
    if (sun == nullptr)
    {
        return;
    }
    bool edited = false;
    int32_t pressed = 0;

    if (ButtonRow("Place", {"Equator", "Mid-latitude", "Arctic Circle"}, pressed))
    {
        // The circle for THIS planet, computed from the tilt it actually has,
        // rather than Earth's 66.5 quoted at a world that is not Earth.
        const float latitudes[] = {0.f, 45.f, 90.f - sun->axialTiltDegrees};
        sun->latitudeDegrees = latitudes[pressed];
        edited = true;
    }
    if (ButtonRow("Planet", {"Earth", "No seasons", "Extreme"}, pressed))
    {
        const float tilts[] = {23.44f, 0.f, 45.f};
        sun->axialTiltDegrees = tilts[pressed];
        edited = true;
    }
    ImGui::SetItemTooltip("No seasons is a tilt of zero: a permanent equinox, twelve hours of day at every "
                          "latitude, and the sun due east every morning.");

    if (edited)
    {
        _scene->MarkChanged(_selectedEntity, Assisi::Core::Reflect::ComponentIdOf<Sun>());
    }
}

void EditorApp::DrawMoonReadout()
{
    const Assisi::Runtime::Moon *moon = _scene->Get<Assisi::Runtime::Moon>(_selectedEntity);
    if (moon == nullptr)
    {
        return;
    }
    if (_scene->Get<Assisi::Runtime::Sun>(_selectedEntity) == nullptr)
    {
        ImGui::TextDisabled("no Sun on this entity — the moon has no ecliptic to orbit and is not drawn");
        return;
    }

    const Assisi::Runtime::SkyResolution &sky = _sceneRenderer->LastSky();

    bool waxing = true;
    if (const Assisi::Runtime::TimeOfDay *clock = _scene->Get<Assisi::Runtime::TimeOfDay>(_selectedEntity))
    {
        const float elongation = Assisi::Runtime::OrbitOf(*clock, *moon).elongationRadians;
        const float turns = elongation / glm::two_pi<float>();
        waxing = (turns - std::floor(turns)) < 0.5f;
    }
    ImGui::TextDisabled("phase: %s, %.0f%% lit", PhaseName(sky.moonLitFraction, waxing),
                        static_cast<double>(sky.moonLitFraction) * 100.0);

    // The fallback is a flat white disk, which looks like a perfectly plausible
    // moon — which is exactly why it needs a line saying it is the fallback.
    switch (_sceneRenderer->MoonTextureState())
    {
    case Assisi::Render::SkyPass::MoonTexture::Loaded:
        ImGui::TextDisabled("texture: loaded");
        break;
    case Assisi::Render::SkyPass::MoonTexture::Failed:
        ImGui::TextDisabled("texture: white fallback (the load failed)");
        break;
    case Assisi::Render::SkyPass::MoonTexture::NotLoaded:
        ImGui::TextDisabled("texture: not yet drawn");
        break;
    }
}

void EditorApp::DrawClockedAimNotice()
{
    if (_scene->Get<Assisi::Runtime::Sun>(_selectedEntity) == nullptr)
    {
        return;
    }
    // Radio gating cannot reach across components, so this is the honest minimum:
    // say that the field below is not read rather than leaving it looking live.
    ImGui::TextDisabled("aim comes from the clock (Sun) — `direction` is not read");
}

void EditorApp::DrawInspector()
{
    using namespace Assisi::Core::Reflect;

    ImGui::Begin("Inspector");

    // An instance is selected, not an entity. Expansion leaves only members, no
    // root entity, so what there is to edit is the *record* — where the copy
    // stands. Without this branch the panel reads "no entity selected" over a
    // perfectly good selection and the placement can only be dragged, never typed.
    if (_selectedEntity == Assisi::ECS::NullEntity && _selectedInstance.IsValid())
    {
        DrawInstanceInspector();
        ImGui::End();
        return;
    }

    if (_selectedEntity == Assisi::ECS::NullEntity || !_scene->IsAlive(_selectedEntity))
    {
        ImGui::TextDisabled("No entity selected.");
        ImGui::TextDisabled("Left-click an object in the scene.");
        ImGui::End();
        return;
    }

    // Every widget below is scoped to the entity. A click that changes the
    // selection also takes focus from a half-typed field before this panel runs,
    // and ImGui applies that text to whichever widget next draws with the same
    // ID — without this scope, the same field on the newly selected entity.
    ImGui::PushID(static_cast<int32_t>(_selectedEntity.index));
    ImGui::PushID(static_cast<int32_t>(_selectedEntity.generation));

    // A resident world that is not the edited one is inspect-only, and the whole
    // panel is disabled rather than parts of it: an edit here could be neither
    // captured (histories bind the edited world) nor saved. A mirror is disabled
    // for a different reason with the same answer — the host owns it.
    const bool mirrored = IsMirrored(_selectedEntity);
    const bool editable = IsEditable(_selectedEntity);
    ImGui::BeginDisabled(!editable);

    ImGui::TextUnformatted(DescribeEntity(_selectedEntity).c_str());

    // A blueprint member's header: which blueprint, which member, which instance,
    // and a way back to the instance. Without it a member reads as an ordinary
    // entity right up until a save turns the edit into an override.
    if (const auto *tag = _scene->Get<Assisi::ECS::BlueprintMember>(_selectedEntity))
    {
        if (const Assisi::Runtime::BlueprintInstance *row = _world->instances.Find(tag->instanceId))
        {
            const Assisi::Runtime::BlueprintResult definition = Assisi::Runtime::GetBlueprintDefinition(row->source);
            const std::string memberPath = definition && tag->memberIndex < (*definition)->members.size()
                                               ? (*definition)->members[tag->memberIndex].name
                                               : Core::Format("#{}", tag->memberIndex);

            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.65f, 0.85f, 0.65f, 1.f});
            ImGui::Text("%s of %s", memberPath.c_str(), row->source.c_str());
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Editing a field here records an override on this instance — the fields you "
                                  "do not touch keep following the blueprint.");
            }

            if (ImGui::SmallButton("Select instance"))
            {
                _selectedInstance = tag->instanceId;
                _selectedEntity = Assisi::ECS::NullEntity;
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", row->name.empty() ? "(spawned at runtime)" : row->name.c_str());
        }
    }

    DrawReplicationSection(mirrored);

    // The rename box, shown for every entity. It reads the optional Name component
    // and creates one on the first edit, so naming is click-and-type with no "add
    // component" step. An empty name leaves the entity showing its id in the list.
    {
        const Assisi::Runtime::Name *nameComp = _scene->Get<Assisi::Runtime::Name>(_selectedEntity);

        // Opened before the box is drawn, so the first keystroke's *creation* of
        // the Name component is captured as absent -> present. The sweep at end of
        // frame closes it.
        //
        // Never for a mirror. The disabled widget makes the edit impossible and
        // the sweep would drop the no-op anyway, but "a mirror never enters edit
        // history" is a rule worth stating where it applies.
        if (Assisi::Editor::EditHistory *history = editable ? ActiveHistory() : nullptr)
            history->RecordBefore(_selectedEntity, Assisi::Core::Reflect::ComponentIdOf<Assisi::Runtime::Name>(),
                                  EditLabel("Rename", _selectedEntity), _selectedEntity);

        char nameBuf[Assisi::Core::kEntityNameMax + 1] = {};
        if (nameComp != nullptr)
            nameComp->value.ToCStr(nameBuf, sizeof(nameBuf));
        ImGui::SetNextItemWidth(-1.f);
        const bool edited = ImGui::InputTextWithHint("##entityname", "Name", nameBuf, sizeof(nameBuf));

        // The Rename door (Naming.hpp): refused, not auto-suffixed, because this
        // name was typed on purpose. Checked every frame and written only on a
        // keystroke, so the reason sits under the field while the bad name is
        // still in it. The rule is the loader's, so a name this box accepts is a
        // name the level reloads with.
        const std::string_view typed{nameBuf};
        std::string_view refusal;
        if (const auto allowed = Assisi::Runtime::CheckEntityName(*_scene, _selectedEntity, typed);
            !allowed.has_value())
        {
            refusal = Assisi::Runtime::ToString(allowed.error());
        }

        if (edited && refusal.empty())
        {
            // Adds the component if the entity had none, which is what makes
            // naming click-and-type. Empty clears it.
            (void)Assisi::Runtime::RenameEntity(*_scene, _selectedEntity, typed);
        }
        if (!refusal.empty())
        {
            // Repeated every frame the box holds a bad name, not once on the
            // keystroke that made it bad. The box still shows what was typed, so a
            // one-shot message would leave the author staring at a name the entity
            // does not have with no reason given.
            ImGui::TextColored(ImVec4(1.f, 0.5f, 0.4f, 1.f), "%.*s", static_cast<int>(refusal.size()), refusal.data());
        }
    }
    ImGui::Separator();

    bool anyFieldEdited = false;

    // A delete-confirm is armed for one component of one entity. Drop it when the
    // selection moves rather than carry it to the newly selected entity.
    if (_pendingDeleteEntity != _selectedEntity)
        _pendingDeleteComponent = Assisi::Core::Reflect::kInvalidComponentId;

    // SerializableComponents() skips ACOMP(transient) components, which have
    // nothing to save and are shown read-only after this loop.
    for (const auto *meta : ComponentRegistry::Instance().SerializableComponents())
    {
        // Name belongs to the rename box above, not to this generic list.
        if (IsComponent<Assisi::Runtime::Name>(*meta))
            continue;

        const void *compPtr = meta->getByEntity(_scene, _selectedEntity.index, _selectedEntity.generation);

        if (!compPtr)
            continue;

        ImGui::PushID(meta->name.c_str());

        // Per-component delete. X arms a two-step confirm that replaces it with
        // [Delete] [Cancel]; either way the buttons sit left of the header, so the
        // row reads "[X] ComponentName".
        bool deleted = false;
        const ComponentId requirer = _scene->RequirerOf(_selectedEntity, meta->id);
        if (requirer != kInvalidComponentId)
        {
            // The scene would refuse the removal; say why instead of offering it.
            ImGui::BeginDisabled();
            ImGui::SmallButton("X");
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            {
                ImGui::SetTooltip("Required by %s", ComponentRegistry::Instance().ById(requirer)->name.c_str());
            }
        }
        else if (_pendingDeleteComponent == meta->id)
        {
            if (ImGui::SmallButton("Delete"))
            {
                RemoveComponentFromSelected(*meta);
                _pendingDeleteComponent = Assisi::Core::Reflect::kInvalidComponentId;
                deleted = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Cancel"))
                _pendingDeleteComponent = Assisi::Core::Reflect::kInvalidComponentId;
        }
        else if (ImGui::SmallButton("X"))
        {
            _pendingDeleteComponent = meta->id;
            _pendingDeleteEntity = _selectedEntity;
        }
        else if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Remove component");
        }

        if (deleted)
        {
            // The component is gone and compPtr with it; its fields must not draw.
            ImGui::PopID();
            continue;
        }

        ImGui::SameLine();
        // AllowOverlap: a CollapsingHeader spans the full row, so anything drawn
        // over it with SameLine() is visible but never receives the click — the
        // header's hit box swallows it first. The send-toggle glyph below sits
        // exactly there.
        const bool headerOpen = ImGui::CollapsingHeader(meta->name.c_str(), ImGuiTreeNodeFlags_DefaultOpen |
                                                        ImGuiTreeNodeFlags_AllowOverlap);

        // The per-component send toggle, on the header. Drawn only on an entity
        // that replicates at all — nothing travels from a local entity, so the
        // glyph's *absence* is itself the answer there.
        //
        // The other half of this control is the "Replicable components" checklist
        // in DrawReplicationPolicy. Neither holds state: both read
        // SelectedEntitySends and write SetSelectedEntitySends, so they are two
        // renderings of one mask, not two copies to keep in step.
        if (meta->replicable && _scene->Has<Assisi::NetSync::Replicated>(_selectedEntity))
        {
            const bool gameVeto = IsComponentGameVetoed(*meta);
            const bool sends = SelectedEntitySends(*meta);

            ImGui::SameLine();
            // A button, not a label. The idle frame is transparent so it still
            // reads as a glyph beside the header; hover and active must stay
            // visible, or nothing signals that it can be clicked at all.
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.f, 0.f, 0.f, 0.f});
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{1.f, 1.f, 1.f, 0.20f});
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{1.f, 1.f, 1.f, 0.35f});
            ImGui::PushStyleColor(ImGuiCol_Text, sends ? kWireColor : kWireOffColor);
            ImGui::BeginDisabled(gameVeto || !editable);
            if (ImGui::SmallButton(kWireGlyph))
                SetSelectedEntitySends(*meta, !sends);
            ImGui::EndDisabled();
            ImGui::PopStyleColor(4);

            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            {
                if (gameVeto)
                    ImGui::SetTooltip(
                        "Never sent — the network config's neverReplicate list forbids this component type.");
                else if (!editable)
                    ImGui::SetTooltip(sends ? "Sent to clients." : "Withheld — stays on this machine.");
                else if (sends)
                    ImGui::SetTooltip("Sent to clients. Click to withhold it — mirrors that already have it "
                                      "will drop it.");
                else
                    ImGui::SetTooltip("Withheld: stays on this machine. Click to send it.");
            }
        }

        // Whether this instance overrides the component. A member's inspector
        // otherwise looks like any other entity's, right up until a save turns the
        // edit into an override. The marking doubles as the cheap substitute for
        // an override validator: a component shown as overridden that nobody
        // touched is visible at once.
        if (const nlohmann::json *claim = OverrideClaimFor(_selectedEntity, meta->name))
        {
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{1.f, 0.82f, 0.4f, 1.f});
            ImGui::TextUnformatted(claim->is_null() ? "removed" : "overridden");
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("This instance changed %s. Fields it did not change still follow the "
                                  "blueprint.",
                                  claim->is_null() ? "whether it has this component" : "some of these fields");
            }

            ImGui::SameLine();
            ImGui::BeginDisabled(!editable);
            if (ImGui::SmallButton("Reset##component"))
                _pendingOverrideReset = PendingOverrideReset{_selectedEntity, meta->name, /*field=*/ {}};
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Drop this instance's claim and follow the blueprint again.");
        }

        if (headerOpen)
        {
            // Opens the gesture: snapshot the component's pre-edit JSON before the
            // widgets below write it in place. Idempotent across a drag, and the
            // end-of-frame sweep commits or drops it — see EditHistory's
            // record-before-write capture section. The gizmo opens this same
            // (entity, Transform) gesture, so a gizmo drag and an inspector
            // Transform edit coalesce into one transaction rather than two.
            // Never for a mirror — see the rename box above.
            if (Assisi::Editor::EditHistory *history = editable ? ActiveHistory() : nullptr)
                history->RecordBefore(_selectedEntity, meta->id, EditLabel("Edit " + meta->name, _selectedEntity),
                                      _selectedEntity);

            // Only worth saying on an entity that is *trying* to replicate: on a
            // local one every component is unreplicated, so this would be noise on
            // every row.
            if (!meta->replicable && _scene->Has<Assisi::NetSync::Replicated>(_selectedEntity))
            {
                ImGui::TextDisabled("not replicated — type lacks ACOMP(replicable)");
                if (ImGui::IsItemHovered())
                {
                    ImGui::SetTooltip("Clients will never see this component's values. Replication is opt-in "
                                      "per type, in the component's header, not per entity.");
                }
            }

            // What the shadow system actually did with this light, under its own
            // fields. The panel's table says it for every light at once; this
            // says it where an author is already looking at the light they think
            // is wrong, which is the whole of the thirty-second fix.
            if (meta->id == ComponentIdOf<Assisi::Runtime::SpotLight>() ||
                meta->id == ComponentIdOf<Assisi::Runtime::PointLight>())
            {
                DrawLightShadowVerdict();
            }

            // Which level of the mesh's chain this instance drew at, beside the
            // mesh that carries the chain. The overlay's tally counts levels
            // across the scene; this is the one instance an artist is judging.
            if (meta->id == ComponentIdOf<Assisi::Runtime::MeshRenderer>())
            {
                DrawLodVerdict();
            }

            // A Collider means something different by where it sits, and
            // nothing in its own fields says which.
            if (meta->id == ComponentIdOf<Assisi::Physics::Collider>())
            {
                DrawColliderRole();
                // Only for a collider of a whole model: one already holding a
                // single piece is what a collider blueprint is made of.
                if (const Assisi::Physics::Collider *collider = _scene->Get<Assisi::Physics::Collider>(_selectedEntity);
                    collider != nullptr &&
                    (collider->shape == Assisi::Physics::ColliderShape::Convex ||
                     collider->shape == Assisi::Physics::ColliderShape::Mesh) &&
                    collider->collisionPiece == Assisi::Physics::kAllCollisionPieces)
                {
                    DrawColliderBlueprintButton(collider->collisionAsset);
                }
            }

            // The clock's own controls, above the generic fields rather than
            // instead of them: scrubbing and jumping are gestures the reflected
            // rows cannot express, and both hours are doubles, which the generic
            // inspector shows as a text box.
            if (meta->id == ComponentIdOf<Assisi::Runtime::TimeOfDay>())
            {
                DrawTimeOfDayControls();
            }
            else if (meta->id == ComponentIdOf<Assisi::Runtime::Sun>())
            {
                DrawSunControls();
            }
            else if (meta->id == ComponentIdOf<Assisi::Runtime::Moon>())
            {
                DrawMoonReadout();
            }
            else if (meta->id == ComponentIdOf<Assisi::Runtime::DirectionalLight>())
            {
                DrawClockedAimNotice();
            }

            const std::optional<std::uint8_t> presetBefore = PresetBeforeEdit(compPtr, meta->id);
            const bool edited = EditComponentFields(const_cast<void *>(compPtr), *meta);
            // The field widgets write component memory by offset, bypassing
            // Scene::GetMut's change stamping, so the change is reported by hand.
            // A no-op for untracked components; for a tracked one (Transform) this
            // is what re-propagates the edit.
            if (edited)
            {
                if (presetBefore.has_value())
                {
                    SettlePresetFields(const_cast<void *>(compPtr), meta->id, *presetBefore);
                }
                // In the same gesture as the edit, so one undo takes back both:
                // a moved node changes the handles its neighbours draw with.
                Assisi::Editor::SettleSplines(const_cast<void *>(compPtr), meta->fields);
                _scene->MarkChanged(_selectedEntity, meta->id);
            }
            anyFieldEdited |= edited;
        }
        ImGui::PopID();
    }

    // Apply a reset requested above, now that the component loop's pointers are
    // dead anyway. Never at the click: the reset swaps the component out from
    // under the loop and out from under the frame's open capture gesture.
    if (_pendingOverrideReset.has_value())
    {
        const PendingOverrideReset request = *_pendingOverrideReset;
        _pendingOverrideReset.reset();
        ResetOverride(request.entity, request.component, request.field);
    }

    // A typed asset-id edit changes mesh/materialOverrides; re-resolve so the new
    // asset shows without a level reload. Cheap: the AssetCache Resolve* calls are
    // cached lookups. Browser picks re-resolve in SelectAsset instead.
    if (anyFieldEdited)
        ReresolveEntityAssets(_selectedEntity);

    // Runtime components: what the simulation and other systems wrote this
    // frame. Never saved, so shown read-only — an edit here would be gone the
    // next step.
    for (const ComponentMeta &meta : ComponentRegistry::Instance().All())
    {
        if (meta.serializable || !meta.getByEntity || meta.fields.empty())
        {
            continue;
        }
        const void *compPtr = meta.getByEntity(_scene, _selectedEntity.index, _selectedEntity.generation);
        if (compPtr == nullptr)
        {
            continue;
        }
        ImGui::PushID(meta.name.c_str());
        if (ImGui::CollapsingHeader((meta.name + " (runtime)").c_str()))
        {
            ImGui::BeginDisabled();
            (void)EditComponentFields(const_cast<void *>(compPtr), meta);
            ImGui::EndDisabled();
        }
        ImGui::PopID();
    }

    // --- Add Component ---------------------------------------------------------
    ImGui::Separator();
    ImGui::TextUnformatted("Add Component");
    ImGui::SetNextItemWidth(-1.f);

    ImGuiSuggestionNav nav;
    const bool entered = ImGui::InputText("##addcomponent", _addComponentBuf, sizeof(_addComponentBuf),
                                          ImGuiInputTextFlags_EnterReturnsTrue | kImGuiSuggestionNavFlags,
                                          ImGuiSuggestionNavCallback, &nav);

    const auto toLower = [](std::string text)
                         {
                             std::transform(text.begin(), text.end(), text.begin(),
                                            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                             return text;
                         };
    const std::string queryLower = toLower(_addComponentBuf);

    if (queryLower.empty())
    {
        _addComponentSelected = 0; // nothing to highlight until the field has text
    }
    else
    {
        // Addable components (serializable, not already on the entity) whose
        // lowercased name contains the query, ranked by match position first so a
        // prefix wins, then by name length, then alphabetically. Recomputed every
        // frame, so it tracks each keystroke and deletion. One the entity's
        // components exclude is listed greyed out, naming the clash, rather than
        // left out so the author is not left wondering where it went.
        struct Match
        {
            const ComponentMeta *meta;
            std::size_t pos;
            std::optional<Assisi::ECS::ComponentConflict> conflict;
        };
        std::vector<Match> matches;
        for (const ComponentMeta *meta : ComponentRegistry::Instance().SerializableComponents())
        {
            if (IsComponent<Assisi::Runtime::Name>(*meta)) // owned by the rename box, never added here
                continue;
            if (meta->getByEntity(_scene, _selectedEntity.index, _selectedEntity.generation) != nullptr)
                continue;
            const std::string nameLower = toLower(meta->name);
            const std::size_t pos = nameLower.find(queryLower);
            if (pos == std::string::npos)
                continue;
            matches.push_back(Match{meta, pos, _scene->ConflictOf(_selectedEntity, meta->id)});
        }
        std::sort(matches.begin(), matches.end(),
                  [](const Match &a, const Match &b)
            {
                if (a.pos != b.pos)
                    return a.pos < b.pos;
                if (a.meta->name.size() != b.meta->name.size())
                    return a.meta->name.size() < b.meta->name.size();
                return a.meta->name < b.meta->name;
            });

        constexpr std::size_t kMaxSuggestions = 8;
        const std::size_t shown = std::min(matches.size(), kMaxSuggestions);

        _addComponentSelected = ImGuiAdvanceSuggestion(_addComponentSelected, nav, shown);
        if (shown == 0)
        {
            ImGui::TextDisabled("(no matching component)");
        }
        else
        {
            // Enter adds the highlighted row; clicking a row adds it directly.
            const Match &highlighted = matches[static_cast<std::size_t>(_addComponentSelected)];
            if (entered && !highlighted.conflict.has_value())
            {
                AddComponentToSelected(*highlighted.meta);
                _addComponentBuf[0] = '\0';
                _addComponentSelected = 0;
                // -1 re-focuses the previous widget, the input itself, so the
                // author can add another component without re-clicking it.
                ImGui::SetKeyboardFocusHere(-1);
            }
            else
            {
                for (std::size_t i = 0; i < shown; ++i)
                {
                    ImGui::PushID(static_cast<int32_t>(i));
                    const ImGuiSelectableFlags flags =
                        matches[i].conflict.has_value() ? ImGuiSelectableFlags_Disabled : ImGuiSelectableFlags_None;
                    if (ImGui::Selectable(matches[i].meta->name.c_str(),
                                          static_cast<int32_t>(i) == _addComponentSelected, flags))
                    {
                        AddComponentToSelected(*matches[i].meta);
                        _addComponentBuf[0] = '\0';
                        _addComponentSelected = 0;
                    }
                    if (matches[i].conflict.has_value() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    {
                        const Assisi::ECS::ComponentConflict &conflict = *matches[i].conflict;
                        ImGui::SetTooltip("%s and %s exclude each other",
                                          ComponentRegistry::Instance().ById(conflict.wanted)->name.c_str(),
                                          ComponentRegistry::Instance().ById(conflict.present)->name.c_str());
                    }
                    ImGui::PopID();
                }
            }
        }
    }

    // Feeds the end-of-frame capture sweep: while an inspector widget is being
    // manipulated (a drag held, a text field focused) its gesture must stay open
    // until release. Scoped to this window and its children so activity elsewhere
    // — the AA combo, the Save-As field — cannot hold a component gesture open.
    if (ImGui::IsAnyItemActive() && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
        _captureEditingActive = true;

    ImGui::EndDisabled();
    ImGui::PopID();
    ImGui::PopID();
    ImGui::End();
}

} // namespace Assisi::Editor
