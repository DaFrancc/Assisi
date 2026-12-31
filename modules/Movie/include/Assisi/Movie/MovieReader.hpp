/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file MovieReader.hpp
/// @brief A movie's pictures one after another, and its sound.

#include <Assisi/Audio/Clip.hpp>
#include <Assisi/Image/Image.hpp>
#include <Assisi/Movie/Movie.hpp>

#include <memory>
#include <optional>

namespace Assisi::Movie
{

/// @brief Decodes a movie's pictures in order. Any one thread at a time.
class MovieReader
{
  public:
    virtual ~MovieReader() = default;

    /// @brief Decodes the next picture and says when it is shown, in seconds
    /// from the first. Nothing at the end, or where the file is broken.
    [[nodiscard]] virtual std::optional<double> Next() = 0;

    /// @brief Writes the picture Next decoded into @p image, whose memory is
    /// used again when it has any. Apart from Next because making colours of a
    /// video's picture is most of the work, and one nobody will see needs none.
    virtual void CopyTo(Image::DecodedImage &image) = 0;

    /// @brief Starts over, so that Next gives the first picture again.
    virtual void Rewind() = 0;
};

/// @brief A reader of @p movie, which must outlive it; null when its decoder
/// cannot be made.
[[nodiscard]] std::unique_ptr<MovieReader> OpenMovie(const MovieFile &movie);

/// @brief All of @p movie's sound, silent where it has none and exactly as long
/// as its pictures, so the two stay together when both start over. Null for a
/// movie without sound.
[[nodiscard]] std::shared_ptr<const Audio::PcmClip> DecodeSound(const MovieFile &movie);

} // namespace Assisi::Movie
