#ifndef ASSISI_NOISE_GLSL
#define ASSISI_NOISE_GLSL

// Jimenez's interleaved gradient noise, whose constants are the function: a
// value in [0, 1) for a pixel, spread evenly over every few neighbours.
float InterleavedGradientNoise(vec2 position)
{
    return fract(52.9829189 * fract(dot(position, vec2(0.06711056, 0.00583715))));
}

#endif
