// Which materials cover the ground at a spot and in what mix, and the slow
// changes of shade across it. Shared by the ground's own shading and by the
// picture of it that is drawn far away, so the two agree where one fades into
// the other.
//
// The including shader declares uGroundPoints, the texture of a
// Geometry::GroundMap: x and y name a point's two materials, and z says how
// much of the second there is, of 255.

const float kGroundShareMax = 255.0;

// The wavelengths of the changes of shade, in metres. None is a multiple of
// another, so together they do not repeat.
const vec3 kShadeWavelengths = vec3(11.0, 37.0, 131.0);
const vec3 kShadeStrengths   = vec3(0.06, 0.07, 0.08);
// How far the shade leans to warm and to cool.
const float kShadeWarmth     = 0.35;

// How far the edges between points are bent, in points, and the points one
// bend is long: enough to hide that they stand in rows.
const vec2 kBendReach  = vec2(0.42, 0.2);
const vec2 kBendLength = vec2(1.7, 0.6);

const uint  kHashX     = 0x8DA6B343u;
const uint  kHashZ     = 0xD8163841u;
const uint  kHashMix   = 0x5BD1E995u;
const uint  kHashShift = 15u;
const float kHashRange = 65535.0;

// Two values from -1 to 1, the same every time for a lattice point.
vec2 LatticeValues(ivec2 at)
{
    uint hash = uint(at.x) * kHashX ^ uint(at.y) * kHashZ;
    hash = (hash ^ (hash >> kHashShift)) * kHashMix;
    hash ^= hash >> kHashShift;
    return vec2(hash & 0xFFFFu, hash >> 16) / kHashRange * 2.0 - 1.0;
}

// Two smooth fields of hills and hollows from -1 to 1.
vec2 SmoothNoise(vec2 at)
{
    ivec2 low   = ivec2(floor(at));
    vec2  part  = at - vec2(low);
    vec2  eased = part * part * (3.0 - 2.0 * part);
    return mix(mix(LatticeValues(low), LatticeValues(low + ivec2(1, 0)), eased.x),
               mix(LatticeValues(low + ivec2(0, 1)), LatticeValues(low + ivec2(1, 1)), eased.x), eased.y);
}

// What the ground's colour is multiplied by at @p place, in metres from its
// north-west corner.
vec3 GroundShade(vec2 place)
{
    vec2 shade = SmoothNoise(place / kShadeWavelengths.x) * kShadeStrengths.x +
                 SmoothNoise(place / kShadeWavelengths.y) * kShadeStrengths.y +
                 SmoothNoise(place / kShadeWavelengths.z) * kShadeStrengths.z;
    float warmth = shade.y * kShadeWarmth;
    return vec3(1.0 + shade.x) * vec3(1.0 + warmth, 1.0, 1.0 - warmth);
}

// The two materials there is most of at a spot.
struct GroundMix
{
    uint  first;
    uint  second;
    float share; // how much of the two is the second
};

// How many different materials four points can name.
const int kMostNear = 8;

// The mix at @p at, counted along the points.
GroundMix GroundMixAt(vec2 at)
{
    vec2  last  = vec2(textureSize(uGroundPoints, 0) - 1);
    vec2  within = clamp(at, vec2(0.0), last);
    ivec2 low   = ivec2(min(floor(within), last - 1.0));
    vec2  part  = within - vec2(low);
    uvec4 nw = texelFetch(uGroundPoints, low, 0);
    uvec4 ne = texelFetch(uGroundPoints, low + ivec2(1, 0), 0);
    uvec4 sw = texelFetch(uGroundPoints, low + ivec2(0, 1), 0);
    uvec4 se = texelFetch(uGroundPoints, low + ivec2(1, 1), 0);

    // One material all round, which most ground is.
    if (nw.z + ne.z + sw.z + se.z == 0u && nw.x == ne.x && nw.x == sw.x && nw.x == se.x)
    {
        return GroundMix(nw.x, nw.x, 0.0);
    }

    vec4 near    = vec4((1.0 - part.x) * (1.0 - part.y), part.x * (1.0 - part.y), (1.0 - part.x) * part.y,
                        part.x * part.y);
    vec4 seconds = vec4(nw.z, ne.z, sw.z, se.z) / kGroundShareMax;
    uint names[kMostNear]    = uint[](nw.x, ne.x, sw.x, se.x, nw.y, ne.y, sw.y, se.y);
    float amounts[kMostNear] = float[](near.x * (1.0 - seconds.x), near.y * (1.0 - seconds.y),
                                       near.z * (1.0 - seconds.z), near.w * (1.0 - seconds.w),
                                       near.x * seconds.x, near.y * seconds.y,
                                       near.z * seconds.z, near.w * seconds.w);
    // Everything of one material counted where it is first named, and the three
    // there is most of kept.
    uvec2 best    = uvec2(nw.x);
    vec3  most    = vec3(0.0);
    for (int i = 0; i < kMostNear; ++i)
    {
        float amount = amounts[i];
        for (int j = i + 1; j < kMostNear; ++j)
        {
            if (names[j] == names[i])
            {
                amount += amounts[j];
                amounts[j] = 0.0;
            }
        }
        if (amount > most.x)
        {
            most = vec3(amount, most.xy);
            best = uvec2(names[i], best.x);
        }
        else if (amount > most.y)
        {
            most.yz = vec2(amount, most.y);
            best.y  = names[i];
        }
        else if (amount > most.z)
        {
            most.z = amount;
        }
    }
    // Both are counted above the third, so as it overtakes the second and takes
    // its place there is none of either, and nothing jumps.
    vec2  above = most.xy - most.z;
    float both  = above.x + above.y;
    return GroundMix(best.x, best.y, both > 0.0 ? above.y / both : 0.0);
}

// How narrow the mix of two materials is drawn, against how wide it is: up
// close, where their bumps keep it from looking cut, and far off.
const float kBlendUpClose = 0.4;
const float kBlendFarOff  = 0.7;

// How much of the second material shows where @p lean says which there is more
// of: -1 for all the first, 1 for all the second. @p upClose is one near the
// camera and zero far off.
float ShownShare(float lean, float upClose)
{
    float blend = mix(kBlendFarOff, kBlendUpClose, upClose);
    return smoothstep(-blend, blend, lean);
}

// Where to look for the mix at @p at so the edges between points are ragged.
vec2 GroundBend(vec2 at)
{
    return at + SmoothNoise(at / kBendLength.x) * kBendReach.x + SmoothNoise(at / kBendLength.y) * kBendReach.y;
}
