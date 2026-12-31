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

void UiMovies::Add(Mondrian::TextureId texture, std::shared_ptr<const Movie::MovieFile> movie)
{
    Entry &entry = _entries.emplace_back();
    entry.movie = std::move(movie);
    entry.texture = texture;
    _setPicture(texture, Nothing());
}

const UiMovies::Entry *UiMovies::Find(Mondrian::TextureId texture) const
{
    const std::vector<Entry>::const_iterator found = std::ranges::find(_entries, texture, &Entry::texture);
    return found != _entries.end() ? &*found : nullptr;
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
        entry.state = entry.state.Without(State::Drawn).Without(State::Changed);
        if (!drawn)
        {
            Stop(entry, sounds);
            continue;
        }
        if (entry.player == nullptr)
        {
            entry.player = std::make_unique<Movie::MoviePlayer>(
                entry.movie, sounds != nullptr ? Movie::MovieSound::Play : Movie::MovieSound::Leave);
        }
        if (entry.player->Update(now))
        {
            _setPicture(entry.texture, *entry.player->Picture());
            entry.state = entry.state.With(State::Changed);
        }
        if (sounds != nullptr)
        {
            KeepSoundPlaying(entry, *sounds);
        }
    }
}

void UiMovies::KeepSoundPlaying(Entry &entry, Audio::SoundOutput &sounds)
{
    if (entry.sound)
    {
        sounds.Hold(*entry.sound);
        return;
    }
    std::shared_ptr<const Audio::PcmClip> clip = entry.player->Sound();
    if (clip == nullptr || entry.state.Has(State::SoundAsked))
    {
        return;
    }
    // Before it can be refused, so that a refusal is logged once and not every
    // frame.
    entry.state = entry.state.With(State::SoundAsked);
    const std::expected<Audio::SoundHandle, Audio::AudioError> sound =
        sounds.Claim(std::move(clip), Audio::ToBusId(Audio::DefaultBus::Music));
    if (!sound)
    {
        Core::Log::Warn("UI: a movie plays without its sound ({}).", Audio::ToString(sound.error()));
        return;
    }
    sounds.SetLooping(*sound, true);
    sounds.Play(*sound);
    entry.sound = *sound;
}

void UiMovies::Stop(Entry &entry, Audio::SoundOutput *sounds)
{
    if (entry.player == nullptr)
    {
        return;
    }
    if (entry.sound && sounds != nullptr)
    {
        sounds->Stop(*entry.sound);
    }
    entry.sound.reset();
    entry.state = entry.state.Without(State::SoundAsked);
    entry.player.reset();
    _setPicture(entry.texture, Nothing());
}

} // namespace Assisi::App
