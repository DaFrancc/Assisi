// What an impostor's two textures hold.
//
// The first is the surface's colour, and in alpha how much of the texel the
// model covers. The second is its normal in xy, folded onto an octahedron, how
// far it stands in front of the model's middle in z, and its gloss in w.

vec2 PackNormal(vec3 n)
{
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    vec2 folded = (1.0 - abs(n.zx)) * mix(vec2(-1.0), vec2(1.0), greaterThanEqual(n.xz, vec2(0.0)));
    return (n.y >= 0.0 ? n.xz : folded) * 0.5 + 0.5;
}

vec3 UnpackNormal(vec2 packed_)
{
    vec2 p = packed_ * 2.0 - 1.0;
    vec3 n = vec3(p.x, 1.0 - abs(p.x) - abs(p.y), p.y);
    if (n.y < 0.0)
    {
        n.xz = (1.0 - abs(n.zx)) * mix(vec2(-1.0), vec2(1.0), greaterThanEqual(n.xz, vec2(0.0)));
    }
    return normalize(n);
}

// Roughness and whether it is metal in one number: the lower half is the
// roughness of what is not metal, and the upper half that of what is.
float PackGloss(float roughness, float metallic)
{
    return 0.5 * roughness + (metallic >= 0.5 ? 0.5 : 0.0);
}

void UnpackGloss(float gloss, out float roughness, out float metallic)
{
    metallic  = gloss > 0.5 ? 1.0 : 0.0;
    roughness = 2.0 * gloss - metallic;
}
