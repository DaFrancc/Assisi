#version 450

// One copy of the bloom's chain, half the size of the copy above it: four
// bilinear taps, which between them average a 4x4 block. A transcription of
// Render::BloomDownsample and Render::BloomSafeRadiance in Bloom.hpp, which the
// tests hold; the two must agree.

layout(location = 0) in  vec2 vTexCoords;
layout(location = 0) out vec4 outColor;

// Texture_SRV/Sampler are separate descriptors in NVRHI's Vulkan backend, offset
// by VulkanBindingOffsets: shaderResource at +0, sampler at +128.
layout(binding = 0)   uniform texture2D uSource;
layout(binding = 128) uniform sampler   uSourceSampler;

// Render::BloomConstants.
layout(push_constant) uniform PushConstants
{
    vec2  texelSize; // one pixel of the copy read, in texture coordinates
    float scatter;   // unused going down
    uint  tamed;     // 1 for the first copy of the scene
} pc;

const vec3  kLumaWeights         = vec3(0.2126, 0.7152, 0.0722);
const float kMaxHalfFloat        = 65504.0;
// Render::kBloomHalfWeightLuminance.
const float kHalfWeightLuminance = 1024.0;

// Render::BloomSafeRadiance: not a number to black, held under the largest
// half float, so one broken pixel cannot spread over the screen.
vec3 SafeRadiance(vec3 radiance)
{
    return mix(vec3(0.0), min(radiance, vec3(kMaxHalfFloat)), greaterThan(radiance, vec3(0.0)));
}

vec3 Tap(vec2 offset)
{
    vec3 radiance = texture(sampler2D(uSource, uSourceSampler), vTexCoords + offset * pc.texelSize).rgb;
    return pc.tamed != 0u ? SafeRadiance(radiance) : radiance;
}

void main()
{
    vec3  sum   = vec3(0.0);
    float total = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        vec3  tap    = Tap(vec2(i & 1, i >> 1) * 2.0 - 1.0);
        float weight = pc.tamed != 0u ? 1.0 / (1.0 + dot(tap, kLumaWeights) / kHalfWeightLuminance) : 1.0;
        sum   += tap * weight;
        total += weight;
    }
    outColor = vec4(sum / total, 1.0);
}
