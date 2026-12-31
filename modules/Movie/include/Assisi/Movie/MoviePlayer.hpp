/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file MoviePlayer.hpp
/// @brief Plays a movie, once or over and over: the picture that is due now,
///        decoded ahead of time on a thread of its own.

#include <Assisi/Audio/Clip.hpp>
#include <Assisi/Image/Image.hpp>
#include <Assisi/Movie/Movie.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace Assisi::Movie
{

/// @brief Whether a player decodes a movie's sound, for something that plays it.
enum class MovieSound : std::uint8_t
{
    Play,
    Leave,
    Count_
};

/// @brief What a player does when the movie ends.
enum class MovieEnd : std::uint8_t
{
    StartOver,
    Hold, ///< The last picture stays up.
    Count_
};

/// @brief One playing of a movie, from when it is made until it is destroyed.
///
/// It has a thread rather than using the job system because a movie has to keep
/// moving while every worker is busy, as when a level loads behind it. Every
/// method is called from the thread that made it.
class MoviePlayer
{
  public:
    using Clock = std::chrono::steady_clock;

    MoviePlayer(std::shared_ptr<const MovieFile> movie, MovieSound sound, MovieEnd end = MovieEnd::StartOver);
    /// @brief Waits for the picture being decoded to be finished.
    ~MoviePlayer();

    MoviePlayer(const MoviePlayer &) = delete;
    MoviePlayer &operator=(const MoviePlayer &) = delete;
    MoviePlayer(MoviePlayer &&) = delete;
    MoviePlayer &operator=(MoviePlayer &&) = delete;

    /// @brief Moves on to the picture due at @p now. The first is due as soon as
    /// it is decoded, and the movie's time counts from then.
    ///
    /// @return whether Picture gives a different one than before.
    [[nodiscard]] bool Update(Clock::time_point now);

    /// @brief The picture that is up, or null before the first is decoded. Until
    /// the next Update.
    [[nodiscard]] const Image::DecodedImage *Picture() const { return _current ? &*_current : nullptr; }

    /// @brief How long the movie has played at @p now, in seconds since its first
    /// picture was up, every time through counted, and the time since its end for
    /// one that is held. Empty before that picture.
    [[nodiscard]] std::optional<double> PositionAt(Clock::time_point now) const;

    [[nodiscard]] MovieEnd End() const { return _end; }

    /// @brief The movie's sound, to be played as the pictures are from when the
    /// first is up; null before that, and for a movie without any.
    [[nodiscard]] std::shared_ptr<const Audio::PcmClip> Sound() const;

  private:
    /// A decoded picture and when it is due, in seconds since the first one.
    struct Due
    {
        Image::DecodedImage image;
        double at = 0.0;
    };

    /// The thread: decodes the sound, then pictures for as long as it is let.
    void Decode();
    /// Waits until another picture is wanted, and gives memory for it, or
    /// nothing when the player is going away.
    [[nodiscard]] std::optional<Image::DecodedImage> WaitForRoom();
    /// Whether the picture due at @p at is one no Update will show any more.
    [[nodiscard]] bool IsLate(double at);

    std::shared_ptr<const MovieFile> _movie;
    MovieEnd _end;

    /// The calling thread's own.
    std::optional<Image::DecodedImage> _current;
    std::optional<Clock::time_point> _startedAt;

    /// Guards everything below but the thread.
    mutable std::mutex _mutex;
    std::condition_variable _changed;
    std::deque<Due> _ahead;
    /// Memory of pictures that have been shown, for the next ones.
    std::vector<Image::DecodedImage> _spare;
    std::shared_ptr<const Audio::PcmClip> _sound;
    /// How far the movie has got, in seconds since its first picture.
    double _position = 0.0;
    MovieSound _wantsSound;
    bool _stopping = false;

    /// Last, so that everything it uses is there before it starts.
    std::thread _thread;
};

} // namespace Assisi::Movie
