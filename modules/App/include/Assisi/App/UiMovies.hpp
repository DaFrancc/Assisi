/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file UiMovies.hpp
/// @brief Plays the movies a UI shows: each from when something draws its
///        texture until nothing does.

#include <Assisi/Audio/SoundOutput.hpp>
#include <Assisi/Core/AssetId.hpp>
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
///
/// A movie's sound goes to the Music bus, unless an emitter's clip is the movie:
/// then the emitter plays it (AudioSystems.hpp), and this does not.
class UiMovies
{
  public:
    /// @brief Puts @p picture in a texture that was given to Add, whatever size
    /// it had before.
    using PictureSetter = std::function<void(Mondrian::TextureId texture, const Image::DecodedImage &picture)>;

    explicit UiMovies(PictureSetter setPicture) : _setPicture(std::move(setPicture)) {}

    /// @brief Plays @p movie, the asset @p id, in @p texture whenever that is
    /// drawn. It is see-through until then.
    void Add(Mondrian::TextureId texture, Core::AssetId id, std::shared_ptr<const Movie::MovieFile> movie);

    /// @brief Has the movie in @p texture play once the next time it starts, and
    /// then hold its last picture. After that it plays over and over again.
    void PlayOnceNext(Mondrian::TextureId texture);

    /// @brief Goes on with what is playing in @p from, picture and sound, for each
    /// movie that both have. It stops there. What is taken over has to be drawn
    /// here before the next Update, and @p from has to have played its sounds on
    /// the output this one does.
    void TakeOver(UiMovies &from);

    /// @brief In place of Update, shows each picture that the last Update of
    /// @p playing gave a movie both have, for one that TakeOver took from here.
    void Mirror(const UiMovies &playing);

    /// @brief The movie in @p texture, or null when it holds none.
    [[nodiscard]] const Movie::MovieFile *MovieIn(Mondrian::TextureId texture) const;

    /// @brief Notes what @p drawList draws, for the next Update. Every list on
    /// screen has to be, once a frame.
    void NoteDrawn(const Mondrian::DrawList &drawList);

    /// @brief Notes that an emitter's clip is the asset @p id, and with it
    /// @p sound, that asset's sound, or null while it loads. If the asset is a
    /// movie here, its sound is left to the emitter. Every emitter has to be, once
    /// a frame.
    void NoteEmitter(Core::AssetId id, std::shared_ptr<const Audio::PcmClip> sound);

    /// @brief How long the movie @p id has been showing at @p now, in seconds,
    /// every time through counted. Empty while it is not showing, and for an asset
    /// that is no movie here.
    [[nodiscard]] std::optional<double> PositionOf(Core::AssetId id, Movie::MoviePlayer::Clock::time_point now) const;
    /// @brief The same for the movie in @p texture.
    [[nodiscard]] std::optional<double> PositionIn(Mondrian::TextureId texture,
                                                   Movie::MoviePlayer::Clock::time_point now) const;

    /// @brief Starts, moves on and stops each movie for what was noted since the
    /// last call. Sounds left to no emitter play on @p sounds, or not at all when
    /// it is null.
    void Update(Movie::MoviePlayer::Clock::time_point now, Audio::SoundOutput *sounds);

    /// @brief Whether the last Update changed a picture @p drawList draws, so
    /// that what was drawn from it before is out of date.
    [[nodiscard]] bool ChangedIn(const Mondrian::DrawList &drawList) const;

  private:
    enum class State : std::uint8_t
    {
        Drawn,      ///< Something has drawn it since the last Update.
        Changed,    ///< The last Update gave it another picture.
        OnEmitter,  ///< An emitter has named it since the last Update.
        SoundAsked, ///< Its sound was asked for, whether or not there was room.
        OnceNext,   ///< It plays only once the next time it starts.
        Count_
    };

    struct Entry
    {
        std::shared_ptr<const Movie::MovieFile> movie;
        /// Null while it is not playing.
        std::unique_ptr<Movie::MoviePlayer> player;
        /// Its sound, once it is there. Kept while an emitter plays it too, for
        /// when that emitter goes.
        std::shared_ptr<const Audio::PcmClip> clip;
        Core::AssetId id;
        /// What plays on the Music bus. Empty while nothing does.
        std::optional<Audio::SoundHandle> sound;
        Mondrian::TextureId texture;
        Core::Bitmask<State, std::uint8_t> state;
    };

    [[nodiscard]] const Entry *Find(Mondrian::TextureId texture) const;
    static void KeepSoundPlaying(Entry &entry, double position, Audio::SoundOutput &sounds);
    static void StopSound(Entry &entry, Audio::SoundOutput *sounds);
    void Stop(Entry &entry, Audio::SoundOutput *sounds);

    PictureSetter _setPicture;
    std::vector<Entry> _entries;
};

} // namespace Assisi::App
