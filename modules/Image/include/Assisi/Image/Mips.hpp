/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file Image/Mips.hpp
/// @brief The smaller copies of an RGBA8 image.
///
/// Nothing here reads a file or touches a device, so one call serves a
/// build-time tool and a worker thread.

#include <Assisi/Image/Image.hpp>

namespace Assisi::Image
{

/// @brief Fill @p image's chain from the RGBA8 texels at @p base. @p image must
///        already carry its dimensions and colour space.
///
/// A level that fails to downsample truncates the chain rather than leaving a
/// hole: an unwritten level still reaches the GPU, from memory nobody zeroed.
void BuildMipChain(DecodedImage &image, const unsigned char *base, bool generateMips);

/// @brief Rescale the alpha of every mip below the base of RGBA8 @p image so the
///        share of texels at or above @p cutoff is the base level's.
///
/// What a cutout material needs from its colour map's mips. Averaging alpha
/// pulls thin solid strokes, a blade of grass or a leaf's edge, below the cutoff
/// one level at a time, so a cutout surface thins and vanishes with distance;
/// scaling each level's alpha back up keeps its apparent density (Castaño,
/// "Computing Alpha Mipmaps", 2010). Colour is untouched. Nothing changes for a
/// cutoff of zero or less, an image entirely cut or entirely kept at its base,
/// or an image that is not RGBA8.
void PreserveAlphaCoverage(DecodedImage &image, float cutoff);

} // namespace Assisi::Image
