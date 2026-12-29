#version 450

// Climbing the bloom's chain back up: the smaller copy, smoothed by four
// bilinear taps, is blended over the larger one by the scatter, which this
// writes as its alpha. A transcription of Render::BloomUpsample in Bloom.hpp,
// which the tests hold; the two must agree.

layout(location = 0) in  vec2 vTexCoords;
layout(location = 0) out vec4 outColor;

// Texture_SRV/Sampler are separate descriptors in NVRHI's Vulkan backend, offset
// by VulkanBindingOffsets: shaderResource at +0, sampler at +128.
layout(binding = 0)   uniform texture2D uSource;
layout(binding = 128) uniform sampler   uSourceSampler;

// Render::BloomConstants.
layout(push_constant) uniform PushConstants
{
    vec2  texelSize; // one pixel of the smaller copy, in texture coordinates
    float scatter;   // the share the smaller copy takes over the larger
    uint  tamed;     // unused going up
} pc;

vec3 Tap(vec2 offset)
{
    return texture(sampler2D(uSource, uSourceSampler), vTexCoords + offset * pc.texelSize).rgb;
}

void main()
{
    vec3 glow = 0.25 * (Tap(vec2(-0.5, -0.5)) + Tap(vec2(0.5, -0.5)) + Tap(vec2(-0.5, 0.5)) + Tap(vec2(0.5, 0.5)));
    outColor = vec4(glow, pc.scatter);
}
