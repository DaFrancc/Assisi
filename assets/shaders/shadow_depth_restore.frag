#version 460
#extension GL_EXT_samplerless_texture_functions : require

// Writes one of a cascade's two depth slices over the other, wherever the
// viewport covers: the still depth back into the slice the shader reads, over
// the texels movers were drawn into, or the whole of either. Drawn through the
// tile reset's triangle with depth test Always.
//
// A map that slid over the world is copied from where its depth now belongs,
// with the distance it moved along the light taken off every depth.
//
// A draw rather than a copy because both slices stay depth targets throughout:
// a copy moves both images to transfer layouts, which a GPU that compresses
// depth pays for across the whole array, every frame something moved.

layout(binding = 0) uniform texture2DArray uSource;

layout(push_constant) uniform PushConstants
{
    uint  cascade;
    uint  padding0;
    ivec2 texels;
    float depth;
    uint  padding1;
    uint  padding2;
    uint  padding3;
} uPush;

// What a map holds where nothing is.
const float kNothing = 1.0;

void main()
{
    ivec2 texel = ivec2(gl_FragCoord.xy) + uPush.texels;
    ivec2 size  = textureSize(uSource, 0).xy;
    if (any(lessThan(texel, ivec2(0))) || any(greaterThanEqual(texel, size)))
    {
        gl_FragDepth = kNothing;
        return;
    }
    float stored = texelFetch(uSource, ivec3(texel, int(uPush.cascade)), 0).r;
    // Zero is a caster flattened onto the near side, its own depth unknown. When
    // that side moves toward the light the depth is needed, and the caster is
    // drawn again; until then the place is empty.
    bool unknown = stored <= 0.0 && uPush.depth < 0.0;
    gl_FragDepth = stored >= kNothing || unknown ? kNothing : clamp(stored - uPush.depth, 0.0, kNothing);
}
