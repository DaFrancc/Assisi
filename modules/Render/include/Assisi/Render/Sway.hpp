/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file Sway.hpp
/// @brief How models bend in the wind: a plant leans with the gust passing over
/// it, its branches swing and its leaves flutter.
///
/// It is worked out in two steps. How far one copy leans is found once, from the
/// wind where it stands (SwingAt). Each of its vertices then moves by a share of
/// that, from its height and its VertexWind (SwayOffset). Nothing is remembered:
/// both depend only on the wind, the place and the time.
///
/// Only the drawn position moves. Lighting and shadow lookups keep using the
/// place the vertex is at in still air, because the shadow maps hold the plant
/// standing still: a leaf that looked its shadow up where it is drawn would
/// flicker as it crossed its own tree's shadow.
///
/// **These functions are the specification, and wind/swing.glsl and
/// wind/sway.glsl their transcription**; the tests hold the CPU form.

#include <Assisi/Geometry/MeshData.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/Gusts.hpp>

#include <cstdint>

namespace Assisi::Render
{

/// The farthest the wind may move models from the camera, in metres.
inline constexpr float kMaxSwayRadius = 500.0f;

/// @brief How much of the level the player's machine shows moving in the wind.
struct SwaySettings
{
    /// Models this far from the camera stand still, in metres. They move less
    /// toward it, so none is seen to stop. 0 keeps every model still. About where
    /// a 20 m tree becomes its impostor, which never moves.
    float radius = 150.0f;

    bool operator==(const SwaySettings &) const = default;
};

/// @brief @p settings in range; a radius that is not a number is the default.
[[nodiscard]] SwaySettings Sanitized(SwaySettings settings);

/// @brief What the vertex shader needs to move any copy; mirrors
/// wind/sway.glsl's SwayConstants.
struct SwayConstants
{
    /// Where the two waves of the trunks (xy) and of the branches (zw) are in
    /// their cycles, from 0 to 1.
    glm::vec4 trunkAndBranch{0.0f};
    /// xy = the same for the leaves'; z = what the view's origin adds to a copy's
    /// own place in every cycle; w = how far a leaf flutters, as a share of its
    /// copy's lean.
    glm::vec4 leafAndPlace{0.0f};
    /// xy = which way the steady wind blows, along x and z.
    glm::vec4 toward{0.0f};
};

/// @brief The wind one view's copies stand in.
struct SwayView
{
    GustConstants gusts;
    SwayConstants constants;
    /// SwaySettings::radius, measured from the view's origin.
    float radius = 0.0f;
};

/// @brief The wind around a camera at @p origin, which the view is measured
/// from, at @p seconds on the shared clock.
[[nodiscard]] SwayView MakeSwayView(const Gusts &gusts, const SwaySettings &settings, glm::dvec3 origin,
                                    double seconds);

/// @brief How far one copy leans. A default one stands still.
struct Swing
{
    /// How far the wind carries its top, in metres.
    float lean = 0.0f;
    /// One over its height.
    float perHeight = 0.0f;
};

/// @brief The swing of a copy whose origin is @p foot from the view's origin and
/// which stands @p height metres above it. @p amount multiplies how far it leans.
[[nodiscard]] Swing SwingAt(const SwayView &view, glm::vec3 foot, float height, float amount);

/// @brief How far a vertex of a copy moves from where it is in still air.
/// @p offset is where it is from the copy's origin @p foot, as the copy stands.
[[nodiscard]] glm::vec3 SwayOffset(const SwayConstants &constants, const Swing &swing, Geometry::VertexWind wind,
                                   glm::vec3 foot, glm::vec3 offset);

/// @brief The farthest any vertex of a copy moves, for growing its bounds.
[[nodiscard]] float SwayReach(const Swing &swing);

/// @brief The farthest a copy @p height metres tall moves in any wind.
[[nodiscard]] float MaxSwayReach(float height, float amount);

/// @brief What an instance record says about the wind. Zero draws the instance
/// as it is.
struct InstanceSway
{
    /// A Swing as two half floats, its lean first, or 0 for one that stands still.
    uint32_t swing = 0u;
    /// What to add to a vertex's index in the arena for its VertexWind's.
    uint32_t windOffset = 0u;

    friend bool operator==(const InstanceSway &, const InstanceSway &) = default;
};

/// @brief @p swing as InstanceSway::swing holds it.
[[nodiscard]] uint32_t PackSwing(const Swing &swing);
[[nodiscard]] Swing UnpackSwing(uint32_t packed);

} // namespace Assisi::Render
