// Compresses a block of 4 by 4 texels, each value from 0 to 1, for a graphics
// card to read as a texture. Quick rather than thorough: the ends of the line the
// block's values are laid along are the corners of the box they fill.
//
// A workgroup is one block, and each of its invocations one texel. All of them do
// a share of the work: left to one, the other fifteen wait, which takes several
// times as long as painting the texels.

#extension GL_EXT_control_flow_attributes : require

const int   kBlockTexels = 16;
const float kLeastLine   = 1e-8;

// Steps along a line, less one.
const float kColorSteps = 15.0;
const float kAlphaSteps = 7.0;
const float kBumpSteps  = 3.0;

// How much each channel counts toward which way a block's values run. No two
// alike, so that channels running against each other do not cancel out.
const vec4 kRunning = vec4(0.3, 0.59, 0.11, 0.05);
const vec4 kNoAlpha = vec4(1.0, 1.0, 1.0, 0.0);

shared vec4 blockColor[kBlockTexels];
shared vec4 blockBumps[kBlockTexels];
// Each texel's step along its line, packed as the formats have them.
shared uint colorSteps[2];
shared uint alphaSteps[2];
shared uint bumpSteps;

// The line a block's values are laid along.
struct Line
{
    vec4 start;
    vec4 end;
};

// What the texels of a block come to, one after another.
struct Sums
{
    vec4  low;
    vec4  high;
    vec4  sum;
    vec4  running; // each channel times how far along the texel runs
    float along;
};

// A quarter of the block's, for each quarter.
const int kQuarter = 4;
shared Sums colorQuarters[kBlockTexels / kQuarter];
shared Sums bumpQuarters[kBlockTexels / kQuarter];

Sums NoSums()
{
    return Sums(vec4(1.0), vec4(0.0), vec4(0.0), vec4(0.0), 0.0);
}

void Add(inout Sums sums, vec4 texel)
{
    float along = dot(texel, kRunning);
    sums.low  = min(sums.low, texel);
    sums.high = max(sums.high, texel);
    sums.sum += texel;
    sums.running += texel * along;
    sums.along += along;
}

void Join(inout Sums sums, Sums other)
{
    sums.low  = min(sums.low, other.low);
    sums.high = max(sums.high, other.high);
    sums.sum += other.sum;
    sums.running += other.running;
    sums.along += other.along;
}

// A channel that falls as the block's values rise runs the other way.
Line LineOf(Sums sums)
{
    bvec4 falls = lessThan(sums.running * float(kBlockTexels), sums.sum * sums.along);
    return Line(mix(sums.low, sums.high, falls), mix(sums.high, sums.low, falls));
}

// How far along @p line @p texel lies, 0 to 1.
float AlongLine(vec4 texel, Line line)
{
    vec4 whole = line.end - line.start;
    return clamp(dot(texel - line.start, whole) / max(dot(whole, whole), kLeastLine), 0.0, 1.0);
}

// Steps numbered as the formats have them: the two ends, then those between.
uint EndsFirst(uint along, uint last)
{
    return along == 0u ? 0u : along == last ? 1u : along + 1u;
}

// An end of a BC7 line in seven bits a channel, and the eighth they share.
uvec4 SevenBits(vec4 value, out uint eighth)
{
    vec4  whole = value * 255.0;
    uvec4 even  = uvec4(clamp(round(whole * 0.5), 0.0, 127.0));
    uvec4 odd   = uvec4(clamp(round((whole - 1.0) * 0.5), 0.0, 127.0));
    vec4  offEven = vec4(even * 2u) - whole;
    vec4  offOdd  = vec4(odd * 2u + 1u) - whole;
    eighth = dot(offOdd, offOdd) < dot(offEven, offEven) ? 1u : 0u;
    return eighth == 1u ? odd : even;
}

uint FiveSixFive(vec3 value)
{
    uvec3 whole = uvec3(round(clamp(value, 0.0, 1.0) * vec3(31.0, 63.0, 31.0)));
    return (whole.r << 11) | (whole.g << 5) | whole.b;
}

// Four channels along one line of sixteen steps: BC7's mode 6, whose number is
// the seventh bit. Then two ends of four channels, seven bits each.
uvec4 PackBC7(Line line)
{
    uint  eighthStart;
    uint  eighthEnd;
    uvec4 first = SevenBits(line.start, eighthStart);
    uvec4 last  = SevenBits(line.end, eighthEnd);
    return uvec4((1u << 6) | (first.r << 7) | (last.r << 14) | (first.g << 21) | (last.g << 28),
                 (last.g >> 4) | (first.b << 3) | (last.b << 10) | (first.a << 17) | (last.a << 24) |
                     (eighthStart << 31),
                 eighthEnd | colorSteps[0], colorSteps[1]);
}

// Alpha along a line of eight steps, then red, green and blue along one of four.
uvec4 PackBC3(Line line)
{
    uint highest = uint(round(line.start.a * 255.0));
    uint lowest  = uint(round(line.end.a * 255.0));
    return uvec4(highest | (lowest << 8) | alphaSteps[0], alphaSteps[1],
                 FiveSixFive(line.start.rgb) | (FiveSixFive(line.end.rgb) << 16), bumpSteps);
}

// Puts the block's texel @p index in place. @pre Every invocation, for its own.
void SetTexel(uint index, vec4 color, vec4 bumps)
{
    blockColor[index] = color;
    blockBumps[index] = bumps;
    if (index == 0u)
    {
        colorSteps[0] = 0u;
        colorSteps[1] = 0u;
        alphaSteps[0] = 0u;
        alphaSteps[1] = 0u;
        bumpSteps     = 0u;
    }
    barrier();
}

// The block compressed, the same in every invocation: @p color as BC7 and
// @p bumps as BC3. @pre SetTexel, in every invocation.
void CompressBlock(uint index, out uvec4 color, out uvec4 bumps)
{
    // Added up in two goes, a quarter of the block and then the quarters, which
    // is half the adding for each invocation.
    uint quarter = index / uint(kQuarter);
    Sums colorSums = NoSums();
    Sums bumpSums  = NoSums();
    if (index % uint(kQuarter) == 0u)
    {
        [[unroll]] for (int i = 0; i < kQuarter; ++i)
        {
            Add(colorSums, blockColor[quarter * uint(kQuarter) + uint(i)]);
            Add(bumpSums, blockBumps[quarter * uint(kQuarter) + uint(i)]);
        }
        colorQuarters[quarter] = colorSums;
        bumpQuarters[quarter]  = bumpSums;
    }
    barrier();
    colorSums = NoSums();
    bumpSums  = NoSums();
    [[unroll]] for (int i = 0; i < kBlockTexels / kQuarter; ++i)
    {
        Join(colorSums, colorQuarters[i]);
        Join(bumpSums, bumpQuarters[i]);
    }
    Line colorLine = LineOf(colorSums);
    // The first texel's step has its top bit left out, so it must be in the half
    // of the line nearer the start.
    if (round(AlongLine(blockColor[0], colorLine) * kColorSteps) > floor(kColorSteps * 0.5))
    {
        colorLine = Line(colorLine.end, colorLine.start);
    }
    Line bumpLine = LineOf(bumpSums);
    // Eight steps are only had with the higher end first.
    bumpLine.start.a = bumpSums.high.a;
    bumpLine.end.a   = bumpSums.low.a;

    uint along = uint(round(AlongLine(blockColor[index], colorLine) * kColorSteps));
    // Four bits each, but for the first, which has the bit below it to itself.
    atomicOr(colorSteps[index >> 3], along << (index == 0u ? 1u : (index & 7u) * 4u));

    along = uint(round((bumpSums.high.a - blockBumps[index].a) /
                       max(bumpSums.high.a - bumpSums.low.a, kLeastLine) * kAlphaSteps));
    // With both ends the same, the format takes the last two codes for nought and
    // one, whatever the ends are.
    bool level = round(bumpSums.high.a * 255.0) == round(bumpSums.low.a * 255.0);
    uint code  = level ? 0u : EndsFirst(along, uint(kAlphaSteps));
    // Three bits each after the two ends, so one of them lies across both words.
    uint at = 16u + index * 3u;
    if (at < 32u)
    {
        atomicOr(alphaSteps[0], code << at);
    }
    if (at + 3u > 32u)
    {
        atomicOr(alphaSteps[1], at < 32u ? code >> (32u - at) : code << (at - 32u));
    }

    Line flatLine = Line(bumpLine.start * kNoAlpha, bumpLine.end * kNoAlpha);
    along = uint(round(AlongLine(blockBumps[index] * kNoAlpha, flatLine) * kBumpSteps));
    atomicOr(bumpSteps, EndsFirst(along, uint(kBumpSteps)) << (index * 2u));
    barrier();

    color = PackBC7(colorLine);
    bumps = PackBC3(bumpLine);
}
