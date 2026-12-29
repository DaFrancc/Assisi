/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/Bloom.hpp>

#include <algorithm>
#include <bit>
#include <cmath>

namespace Assisi::Render
{
namespace
{

// The smallest copy is about two to this power pixels tall.
constexpr uint32_t kSmallestLevelLog2 = 3u;

// The largest finite half float, the scene target's format.
constexpr float kMaxHalfFloat = 65504.0f;

constexpr glm::vec3 kLumaWeights{0.2126f, 0.7152f, 0.0722f};

} // namespace

uint32_t BloomLevelCount(uint32_t height)
{
    if (height < 2u)
    {
        return 1u;
    }
    // Copy n is the height over 2^(n+1), so with this many the last is between
    // 2^kSmallestLevelLog2 and twice that tall.
    const uint32_t log2 = static_cast<uint32_t>(std::bit_width(height)) - 1u;
    const uint32_t levels = log2 > kSmallestLevelLog2 ? log2 - kSmallestLevelLog2 : 1u;
    return std::clamp(levels, 1u, kMaxBloomLevels);
}

glm::uvec2 BloomLevelExtent(uint32_t width, uint32_t height, uint32_t level)
{
    const uint32_t shift = std::min(level + 1u, 31u);
    return glm::max(glm::uvec2(width >> shift, height >> shift), glm::uvec2(1u));
}

float BloomLevelWeight(uint32_t level, uint32_t count, float scatter)
{
    if (count == 0u || level >= count)
    {
        return 0.0f;
    }
    const float reached = std::pow(scatter, static_cast<float>(level));
    return level + 1u == count ? reached : reached * (1.0f - scatter);
}

glm::vec3 BloomSafeRadiance(const glm::vec3 &radiance)
{
    glm::vec3 safe(0.0f);
    for (glm::length_t channel = 0; channel < 3; ++channel)
    {
        const float value = radiance[channel];
        // A comparison with not-a-number is false, so it stays at zero.
        safe[channel] = value > 0.0f ? std::min(value, kMaxHalfFloat) : 0.0f;
    }
    return safe;
}

glm::vec3 BloomDownsample(const BloomTaps &taps, bool tamed)
{
    glm::vec3 sum(0.0f);
    float total = 0.0f;
    for (const glm::vec3 &tap : taps)
    {
        const float weight = tamed ? 1.0f / (1.0f + glm::dot(tap, kLumaWeights) / kBloomHalfWeightLuminance) : 1.0f;
        sum += tap * weight;
        total += weight;
    }
    return sum / total;
}

glm::vec3 BloomUpsample(const BloomTaps &taps)
{
    return 0.25f * (taps[0] + taps[1] + taps[2] + taps[3]);
}

} // namespace Assisi::Render
