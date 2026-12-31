/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/App/UiMovies.hpp>

#include <Assisi/Audio/BusLayout.hpp>
#include <Assisi/Core/Logger.hpp>

#include <algorithm>
#include <expected>
#include <utility>

namespace Assisi::App
{

namespace
{

/// One see-through pixel: what a movie's texture holds while it is not playing,
/// so that it takes no memory worth naming.
Image::DecodedImage Nothing()
{
    Image::DecodedImage image;
    image.width = 1;
    image.height = 1;
    image.format = Image::PixelFormat::Rgba8;
    image.colorSpace = Image::ColorSpace::Linear;
    image.mips.emplace_back(Image::kRgba8BytesPerTexel, static_cast<unsigned char>(0));
    return image;
}

} // namespace

void UiMovies::Add(Mondrian::TextureId texture, Core::AssetId id, std::shared_ptr<const Movie::MovieFile> movie)
{
    Entry &entry = _entries.emplace_back();
    entry.movie = std::move(movie);
    entry.id = id;
    entry.texture = texture;
    _setPicture(texture, Nothing());
}

const UiMovies::Entry *UiMovies::Find(Mondrian::TextureId texture) const
{
    const std::vector<Entry>::const_iterator found = std::ranges::find(_entries, texture, &Entry::texture);
    return found != _entries.end() ? &*found : nullptr;
}

const Movie::MovieFile *UiMovies::MovieIn(Mondrian::TextureId texture) const
{
    const Entry *const entry = Find(texture);
    return entry != nullptr ? entry->movie.get() : nullptr;
}

void UiMovies::PlayOnceNext(Mondrian::TextureId texture)
{
    const std::vector<Entry>::iterator found = std::ranges::find(_entries, texture, &Entry::texture);
    if (found != _entries.end())
    {
        found->state = found->state.With(State::OnceNext);
    }
}

void UiMovies::TakeOver(UiMovies &from)
{
    for (Entry &playing : from._entries)
    {
        const std::vector<Entry>::iterator found = std::ranges::find(_entries, playing.id, &Entry::id);
        if (playing.player == nullptr || found == _entries.end())
        {
            continue;
        }
        found->player = std::move(playing.player);
        found->clip = std::move(playing.clip);
        found->sound = std::exchange(playing.sound, std::nullopt);
        playing.state = playing.state.Without(State::SoundAsked);
        // The player gives a picture out once, and this one is out already.
        if (const Image::DecodedImage *const picture = found->player->Picture())
        {
            _setPicture(found->texture, *picture);
        }
    }
}

void UiMovies::Mirror(const UiMovies &playing)
{
    for (Entry &entry : _entries)
    {
        entry.state = entry.state.Without(State::Changed);
        const std::vector<Entry>::const_iterator found = std::ranges::find(playing._entries, entry.id, &Entry::id);
        if (found != playing._entries.end() && found->player != nullptr && found->state.Has(State::Changed))
        {
            _setPicture(entry.texture, *found->player->Picture());
            entry.state = entry.state.With(State::Changed);
        }
    }
}

void UiMovies::NoteDrawn(const Mondrian::DrawList &drawList)
{
    if (_entries.empty())
    {
        return;
    }
    for (const Mondrian::DrawEntry &draw : drawList.Entries())
    {
        const std::vector<Entry>::iterator found = std::ranges::find(_entries, draw.texture, &Entry::texture);
        if (found != _entries.end())
        {
            found->state = found->state.With(State::Drawn);
        }
    }
}

void UiMovies::NoteEmitter(Core::AssetId id, std::shared_ptr<const Audio::PcmClip> sound)
{
    const std::vector<Entry>::iterator found = std::ranges::find(_entries, id, &Entry::id);
    if (found == _entries.end())
    {
        return;
    }
    found->state = found->state.With(State::OnEmitter);
    if (found->player != nullptr && found->clip == nullptr)
    {
        found->clip = std::move(sound);
    }
}

std::optional<double> UiMovies::PositionOf(Core::AssetId id, Movie::MoviePlayer::Clock::time_point now) const
{
    const std::vector<Entry>::const_iterator found = std::ranges::find(_entries, id, &Entry::id);
    if (found == _entries.end() || found->player == nullptr)
    {
        return std::nullopt;
    }
    return found->player->PositionAt(now);
}

std::optional<double> UiMovies::PositionIn(Mondrian::TextureId texture, Movie::MoviePlayer::Clock::time_point now) const
{
    const Entry *const entry = Find(texture);
    return entry != nullptr && entry->player != nullptr ? entry->player->PositionAt(now) : std::nullopt;
}

bool UiMovies::ChangedIn(const Mondrian::DrawList &drawList) const
{
    if (_entries.empty())
    {
        return false;
    }
    return std::ranges::any_of(drawList.Entries(),
                               [this](const Mondrian::DrawEntry &draw)
                               {
                                   const Entry *const entry = Find(draw.texture);
                                   return entry != nullptr && entry->state.Has(State::Changed);
                               });
}

void UiMovies::Update(Movie::MoviePlayer::Clock::time_point now, Audio::SoundOutput *sounds)
{
    for (Entry &entry : _entries)
    {
        const bool drawn = entry.state.Has(State::Drawn);
        const bool onEmitter = entry.state.Has(State::OnEmitter);
        entry.state = entry.state.Without(State::Drawn).Without(State::Changed).Without(State::OnEmitter);
        if (!drawn)
        {
            Stop(entry, sounds);
            continue;
        }
        if (entry.player == nullptr)
        {
            // Decoded without an output too: one that opens while the movie
            // plays, as at start-up, has the sound join in.
            entry.player = std::make_unique<Movie::MoviePlayer>(
                entry.movie, !onEmitter ? Movie::MovieSound::Play : Movie::MovieSound::Leave,
                entry.state.Has(State::OnceNext) ? Movie::MovieEnd::Hold : Movie::MovieEnd::StartOver);
            entry.state = entry.state.Without(State::OnceNext);
        }
        if (entry.player->Update(now))
        {
            _setPicture(entry.texture, *entry.player->Picture());
            entry.state = entry.state.With(State::Changed);
        }
        if (onEmitter)
        {
            StopSound(entry, sounds);
        }
        else if (const std::optional<double> position = entry.player->PositionAt(now); position && sounds != nullptr)
        {
            KeepSoundPlaying(entry, *position, *sounds);
        }
    }
}

void UiMovies::KeepSoundPlaying(Entry &entry, double position, Audio::SoundOutput &sounds)
{
    if (entry.sound)
    {
        sounds.Hold(*entry.sound);
        return;
    }
    if (entry.clip == nullptr)
    {
        entry.clip = entry.player->Sound();
    }
    if (entry.clip == nullptr || entry.state.Has(State::SoundAsked))
    {
        return;
    }
    // Before it can be refused, so that a refusal is logged once and not every
    // frame.
    entry.state = entry.state.With(State::SoundAsked);
    const bool startsOver = entry.player->End() == Movie::MovieEnd::StartOver;
    if (!startsOver && position >= entry.movie->seconds)
    {
        return;
    }
    const std::expected<Audio::SoundHandle, Audio::AudioError> sound =
        sounds.Claim(entry.clip, Audio::ToBusId(Audio::DefaultBus::Music));
    if (!sound)
    {
        Core::Log::Warn("UI: a movie plays without its sound ({}).", Audio::ToString(sound.error()));
        return;
    }
    sounds.SetLooping(*sound, startsOver);
    sounds.SetStart(*sound, position);
    sounds.Play(*sound);
    entry.sound = *sound;
}

void UiMovies::StopSound(Entry &entry, Audio::SoundOutput *sounds)
{
    if (entry.sound && sounds != nullptr)
    {
        sounds->Stop(*entry.sound);
    }
    entry.sound.reset();
    entry.state = entry.state.Without(State::SoundAsked);
}

void UiMovies::Stop(Entry &entry, Audio::SoundOutput *sounds)
{
    if (entry.player == nullptr)
    {
        return;
    }
    StopSound(entry, sounds);
    entry.clip.reset();
    entry.player.reset();
    _setPicture(entry.texture, Nothing());
}

} // namespace Assisi::App
