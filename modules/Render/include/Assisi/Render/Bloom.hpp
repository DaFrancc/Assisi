/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file Bloom.hpp
/// @brief The glow bright light spreads around itself: the ranges of its
/// settings, and the filters that make it. Whether it runs is the player's
/// choice; how strong and how wide is the scene's, in PostProcessSettings.
///
/// Bloom blurs the scene's radiance, wider and wider, and mixes a little of the
/// blur back in before the tone map. Everything glows by the same share, so it
/// shows only around light far brighter than its surroundings: the sun, a lamp,
/// a highlight. There is no brightness threshold.
///
/// The blur is a chain of smaller and smaller copies of the scene, each half the
/// size of the one before, then climbed back up: each copy is blended over the
/// next larger one. **These functions are the specification and
/// bloom_down.frag and bloom_up.frag their transcription**; the tests hold the
/// CPU form.

#include <Assisi/Math/GLM.hpp>

#include <array>
#include <cstdint>

namespace Assisi::Render
{

/// @name Ranges the bloom's settings are held inside
/// @{
/// The share of the blur in the finished picture. Past the ceiling the whole
/// picture is a smear.
inline constexpr float kMinBloomIntensity = 0.0f;
inline constexpr float kMaxBloomIntensity = 0.5f;
inline constexpr float kDefaultBloomIntensity = 0.05f;

/// How much of each copy's glow comes from the smaller, blurrier copies under
/// it rather than from its own size: low keeps the glow tight around a light,
/// high spreads it wide.
inline constexpr float kMinBloomScatter = 0.0f;
inline constexpr float kMaxBloomScatter = 0.95f;
inline constexpr float kDefaultBloomScatter = 0.7f;
/// @}

/// @brief The most copies in the chain, whatever the screen. Enough for an 8K
/// screen to reach the same smallest copy as a 1080p one.
inline constexpr uint32_t kMaxBloomLevels = 10u;

/// @brief How many copies a screen @p height pixels tall blurs through.
///
/// The first is half the screen, and the last is about eight pixels tall,
/// whatever the resolution, so the glow covers the same share of the screen on
/// every display.
[[nodiscard]] uint32_t BloomLevelCount(uint32_t height);

/// @brief The size of copy @p level of a @p width by @p height screen: half
/// the screen at level 0, halving again at each level, and never less than a
/// pixel.
[[nodiscard]] glm::uvec2 BloomLevelExtent(uint32_t width, uint32_t height, uint32_t level);

/// @brief The share of copy @p level, of @p count, in the finished glow: each
/// copy keeps one less @p scatter of itself and takes the rest from the copies
/// under it, so the shares add up to one and an even picture stays even.
[[nodiscard]] float BloomLevelWeight(uint32_t level, uint32_t count, float scatter);

/// @brief A scene sample as the first downsample reads it: not a number becomes
/// black and anything past the largest half float is held to it, so one broken
/// pixel cannot spread over the screen.
[[nodiscard]] glm::vec3 BloomSafeRadiance(const glm::vec3 &radiance);

/// @brief How bright a sample of the scene is when the first copy counts it for
/// half as much as a dark one. Low enough that a single blinding pixel does not
/// flash as a large square when it comes and goes, high enough that a small, very
/// bright light keeps its glow.
inline constexpr float kBloomHalfWeightLuminance = 1024.0f;

/// @brief The four samples a pixel is made from, going down or climbing up: one
/// toward each of its corners. The sampler averages four pixels in each.
using BloomTaps = std::array<glm::vec3, 4>;

/// @brief One pixel of a copy from four samples of the copy above it, each a
/// source pixel out from the middle both ways, so every pixel of a 4x4 block
/// counts the same.
///
/// With @p tamed, as the first copy of the scene takes it, each sample also
/// counts for less the brighter it is; see kBloomHalfWeightLuminance.
[[nodiscard]] glm::vec3 BloomDownsample(const BloomTaps &taps, bool tamed);

/// @brief One pixel climbing back up from four samples of the smaller copy, each
/// half of its pixels out from the middle both ways. With the sampler's own
/// blending that is a smooth bump, so no edge of the smaller copy's pixels shows.
[[nodiscard]] glm::vec3 BloomUpsample(const BloomTaps &taps);

/// @brief The bloom shaders' push constants. Field order and types match
/// bloom_down.frag's and bloom_up.frag's PushConstants blocks.
struct BloomConstants
{
    /// One pixel of the copy being read, in texture coordinates.
    glm::vec2 texelSize{0.0f};
    /// Climbing up: the share the smaller copy takes over the larger one.
    float scatter = 0.0f;
    /// Going down: 1 for the first copy of the scene, which weights its samples
    /// by their brightness and guards against broken pixels.
    uint32_t tamed = 0u;
};

} // namespace Assisi::Render
