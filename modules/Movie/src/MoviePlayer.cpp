/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/Movie/MoviePlayer.hpp>

#include <Assisi/Core/Logger.hpp>
#include <Assisi/Movie/MovieReader.hpp>

#include <cstddef>
#include <utility>

namespace Assisi::Movie
{

namespace
{

/// Pictures decoded before they are due. Each takes as much memory as it has
/// pixels, eight megabytes at 1920x1080, and a few cover one that is slow.
constexpr std::size_t kPicturesAhead = 3;

/// How long after a picture was due it is no longer worth making, in seconds.
constexpr double kLate = 0.1;

/// Late pictures passed over in a row. One is shown after that many, so a movie
/// that decodes too slowly to keep up still moves.
constexpr std::size_t kMostPassedOver = 4;

} // namespace

MoviePlayer::MoviePlayer(std::shared_ptr<const MovieFile> movie, MovieSound sound, MovieEnd end)
    : _movie(std::move(movie)), _end(end), _wantsSound(sound), _thread([this] { Decode(); })
{
}

MoviePlayer::~MoviePlayer()
{
    {
        const std::lock_guard<std::mutex> lock(_mutex);
        _stopping = true;
    }
    _changed.notify_one();
    _thread.join();
}

bool MoviePlayer::Update(Clock::time_point now)
{
    bool isNew = false;
    {
        const std::lock_guard<std::mutex> lock(_mutex);
        if (!_startedAt)
        {
            if (_ahead.empty())
            {
                return false;
            }
            _startedAt = now;
        }
        _position = *PositionAt(now);
        while (!_ahead.empty() && _ahead.front().at <= _position)
        {
            if (_current)
            {
                _spare.push_back(std::move(*_current));
            }
            _current = std::move(_ahead.front().image);
            _ahead.pop_front();
            isNew = true;
        }
    }
    if (isNew)
    {
        _changed.notify_one();
    }
    return isNew;
}

std::optional<double> MoviePlayer::PositionAt(Clock::time_point now) const
{
    if (!_startedAt)
    {
        return std::nullopt;
    }
    return std::chrono::duration<double>(now - *_startedAt).count();
}

std::shared_ptr<const Audio::PcmClip> MoviePlayer::Sound() const
{
    if (!_startedAt)
    {
        return nullptr;
    }
    const std::lock_guard<std::mutex> lock(_mutex);
    return _sound;
}

std::optional<Image::DecodedImage> MoviePlayer::WaitForRoom()
{
    std::unique_lock<std::mutex> lock(_mutex);
    _changed.wait(lock, [this] { return _stopping || _ahead.size() < kPicturesAhead; });
    if (_stopping)
    {
        return std::nullopt;
    }
    if (_spare.empty())
    {
        return Image::DecodedImage{};
    }
    Image::DecodedImage image = std::move(_spare.back());
    _spare.pop_back();
    return image;
}

bool MoviePlayer::IsLate(double at)
{
    const std::lock_guard<std::mutex> lock(_mutex);
    return at + kLate < _position;
}

void MoviePlayer::Decode()
{
    if (_wantsSound == MovieSound::Play)
    {
        // Before the first picture, since the two start together.
        if (std::optional<Audio::PcmClip> sound = DecodeSound(*_movie))
        {
            const std::lock_guard<std::mutex> lock(_mutex);
            _sound = std::make_shared<const Audio::PcmClip>(std::move(*sound));
        }
    }
    const std::unique_ptr<MovieReader> reader = OpenMovie(*_movie);
    if (reader == nullptr)
    {
        Core::Log::Error("Movie: a movie's decoder could not be made, so it shows nothing.");
        return;
    }

    double playingSince = 0.0;
    std::size_t passedOver = 0;
    bool foundAny = false;
    while (std::optional<Image::DecodedImage> image = WaitForRoom())
    {
        std::optional<double> at = reader->Next();
        if (!at)
        {
            // Nothing follows a single picture or a movie that is held, so what
            // is up stays. And a movie that starts over to no picture at all
            // would do so for ever.
            if (!foundAny || _movie->seconds <= 0.0 || _end == MovieEnd::Hold)
            {
                return;
            }
            reader->Rewind();
            playingSince += _movie->seconds;
            foundAny = false;
            at = reader->Next();
            if (!at)
            {
                return;
            }
        }
        foundAny = true;
        const double due = playingSince + *at;
        if (passedOver < kMostPassedOver && IsLate(due))
        {
            ++passedOver;
            const std::lock_guard<std::mutex> lock(_mutex);
            _spare.push_back(std::move(*image));
            continue;
        }
        passedOver = 0;
        reader->CopyTo(*image);
        const std::lock_guard<std::mutex> lock(_mutex);
        _ahead.push_back(Due{.image = std::move(*image), .at = due});
    }
}

} // namespace Assisi::Movie
