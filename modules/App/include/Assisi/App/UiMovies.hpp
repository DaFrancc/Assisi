/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file UiMovies.hpp
/// @brief Plays the movies a UI shows: each from when something draws its
///        texture until nothing does.

#include <Assisi/Audio/SoundOutput.hpp>
#include <Assisi/Core/Bitmask.hpp>
#include <Assisi/Image/Image.hpp>
#include <Assisi/Mondrian/DrawList.hpp>
#include <Assisi/Movie/MoviePlayer.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace Assisi::App
{

/// @brief The movies among a UI's textures. Main thread only.
///
/// A screen shows a movie as it shows any texture and knows nothing of it. What
/// is playing follows from what is drawn: one drawn again after it was not
/// starts from its beginning.
class UiMovies
{
  public:
    /// @brief Puts @p picture in a texture that was given to Add, whatever size
    /// it had before.
    using PictureSetter = std::function<void(Mondrian::TextureId texture, const Image::DecodedImage &picture)>;

    explicit UiMovies(PictureSetter setPicture) : _setPicture(std::move(setPicture)) {}

    /// @brief Plays @p movie in @p texture whenever that is drawn. It is
    /// see-through until then.
    void Add(Mondrian::TextureId texture, std::shared_ptr<const Movie::MovieFile> movie);

    /// @brief Notes what @p drawList draws, for the next Update. Every list on
    /// screen has to be, once a frame.
    void NoteDrawn(const Mondrian::DrawList &drawList);

    /// @brief Starts, moves on and stops each movie for what was noted since the
    /// last call. Their sounds play on @p sounds, or not at all when it is null.
    void Update(Movie::MoviePlayer::Clock::time_point now, Audio::SoundOutput *sounds);

    /// @brief Whether the last Update changed a picture @p drawList draws, so
    /// that what was drawn from it before is out of date.
    [[nodiscard]] bool ChangedIn(const Mondrian::DrawList &drawList) const;

  private:
    enum class State : std::uint8_t
    {
        Drawn,      ///< Something has drawn it since the last Update.
        Changed,    ///< The last Update gave it another picture.
        SoundAsked, ///< Its sound was asked for, whether or not there was room.
        Count_
    };

    struct Entry
    {
        std::shared_ptr<const Movie::MovieFile> movie;
        /// Null while it is not playing.
        std::unique_ptr<Movie::MoviePlayer> player;
        /// Empty until its sound has started, and for one without.
        std::optional<Audio::SoundHandle> sound;
        Mondrian::TextureId texture;
        Core::Bitmask<State, std::uint8_t> state;
    };

    [[nodiscard]] const Entry *Find(Mondrian::TextureId texture) const;
    static void KeepSoundPlaying(Entry &entry, Audio::SoundOutput &sounds);
    void Stop(Entry &entry, Audio::SoundOutput *sounds);

    PictureSetter _setPicture;
    std::vector<Entry> _entries;
};

} // namespace Assisi::App
