// Which materials cover the ground at a spot and in what mix, and the slow
// changes of shade across it. Shared by the ground's own shading and by the
// picture of it that is drawn far away, so the two agree where one fades into
// the other.
//
// The including shader declares uGroundPoints, the texture of a
// Geometry::GroundMap: x and y name a point's two materials, and z says how
// much of the second there is, of 255.

const float kGroundShareMax = 255.0;

// The wavelengths of the changes of shade, in metres, and how strong each is.
const vec2 kShadeWavelengths = vec2(19.0, 113.0);
const vec2 kShadeStrengths   = vec2(0.08, 0.1);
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
                 SmoothNoise(place / kShadeWavelengths.y) * kShadeStrengths.y;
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

// The materials four points name, their firsts and their seconds, and how much
// there is of each.
struct NearMaterials
{
    uvec4 firsts;
    uvec4 seconds;
    vec4  ofFirsts;
    vec4  ofSeconds;
};

// How much of all four points is of material @p name.
float AmountOf(uint name, NearMaterials near)
{
    return dot(near.ofFirsts, vec4(equal(near.firsts, uvec4(name)))) +
           dot(near.ofSeconds, vec4(equal(near.seconds, uvec4(name))));
}

// The material there is most of.
uint MostOf(NearMaterials near)
{
    vec4  most  = max(near.ofFirsts, near.ofSeconds);
    uvec4 names = mix(near.firsts, near.seconds, greaterThan(near.ofSeconds, near.ofFirsts));
    uint  left  = most.x >= most.y ? names.x : names.y;
    uint  right = most.z >= most.w ? names.z : names.w;
    return max(most.x, most.y) >= max(most.z, most.w) ? left : right;
}

// @p near with none of material @p name.
NearMaterials Without(uint name, NearMaterials near)
{
    near.ofFirsts *= vec4(notEqual(near.firsts, uvec4(name)));
    near.ofSeconds *= vec4(notEqual(near.seconds, uvec4(name)));
    return near;
}

// The mix at @p at, counted along the points.
GroundMix GroundMixAt(vec2 at)
{
    vec2  last   = vec2(textureSize(uGroundPoints, 0) - 1);
    vec2  within = clamp(at, vec2(0.0), last);
    ivec2 low    = ivec2(min(floor(within), last - 1.0));
    vec2  part   = within - vec2(low);
    uvec4 nw = texelFetch(uGroundPoints, low, 0);
    uvec4 ne = texelFetch(uGroundPoints, low + ivec2(1, 0), 0);
    uvec4 sw = texelFetch(uGroundPoints, low + ivec2(0, 1), 0);
    uvec4 se = texelFetch(uGroundPoints, low + ivec2(1, 1), 0);

    // One material all round, which most ground is.
    if (nw.z + ne.z + sw.z + se.z == 0u && nw.x == ne.x && nw.x == sw.x && nw.x == se.x)
    {
        return GroundMix(nw.x, nw.x, 0.0);
    }

    vec4 shares = vec4((1.0 - part.x) * (1.0 - part.y), part.x * (1.0 - part.y), (1.0 - part.x) * part.y,
                       part.x * part.y);
    vec4 second = vec4(nw.z, ne.z, sw.z, se.z) / kGroundShareMax;
    NearMaterials points = NearMaterials(uvec4(nw.x, ne.x, sw.x, se.x), uvec4(nw.y, ne.y, sw.y, se.y),
                                         shares * (1.0 - second), shares * second);
    // Everything of one material counted together, under each of its names. In
    // vectors, not a loop over an array: this runs for every pixel of a border,
    // and the loop cost more than drawing both materials.
    NearMaterials near = points;
    near.ofFirsts  = vec4(AmountOf(points.firsts.x, points), AmountOf(points.firsts.y, points),
                          AmountOf(points.firsts.z, points), AmountOf(points.firsts.w, points));
    near.ofSeconds = vec4(AmountOf(points.seconds.x, points), AmountOf(points.seconds.y, points),
                          AmountOf(points.seconds.z, points), AmountOf(points.seconds.w, points));

    uint          first  = MostOf(near);
    NearMaterials others = Without(first, near);
    uint          next   = MostOf(others);
    NearMaterials rest   = Without(next, others);
    vec4          thirds = max(rest.ofFirsts, rest.ofSeconds);
    float         third  = max(max(thirds.x, thirds.y), max(thirds.z, thirds.w));

    // Both are counted above the third, so as it overtakes the second and takes
    // its place there is none of either, and nothing jumps.
    float aboveFirst = AmountOf(first, points) - third;
    float aboveNext  = max(AmountOf(next, Without(first, points)) - third, 0.0);
    float both       = aboveFirst + aboveNext;
    return GroundMix(first, next, both > 0.0 ? aboveNext / both : 0.0);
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
