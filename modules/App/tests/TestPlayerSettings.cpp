/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <doctest/doctest.h>

#include <Assisi/App/OptionsConfig.hpp>
#include <Assisi/App/PlayerSettings.hpp>
#include <Assisi/Audio/AudioContext.hpp>
#include <Assisi/Audio/AudioDevice.hpp>
#include <Assisi/Audio/BusConfig.hpp>
#include <Assisi/Audio/BusLayout.hpp>
#include <Assisi/Audio/Mixer.hpp>

#include <expected>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

using namespace Assisi;

namespace
{

std::unique_ptr<Audio::Mixer> MakeMixer()
{
    std::expected<std::unique_ptr<Audio::Mixer>, Audio::AudioError> mixer =
        Audio::Mixer::Create(Audio::BusLayout::Defaults());
    REQUIRE(mixer.has_value());
    return std::move(*mixer);
}

} // namespace

TEST_CASE("Applying audio settings sets each bus the options name, and only those")
{
    std::unique_ptr<Audio::Mixer> mixer = MakeMixer();
    App::OptionsConfig options;
    App::PlayerSettings settings(options, mixer.get(), nullptr, nullptr);

    settings.Options().busVolumes["Music"] = 0.25f;
    CHECK(mixer->BusVolume(Audio::ToBusId(Audio::DefaultBus::Music)) == doctest::Approx(1.0f));

    settings.ApplyAudio();
    CHECK(mixer->BusVolume(Audio::ToBusId(Audio::DefaultBus::Music)) == doctest::Approx(0.25f));
    CHECK(mixer->BusVolume(Audio::ToBusId(Audio::DefaultBus::Sfx)) == doctest::Approx(1.0f));
}

TEST_CASE("A volume for a bus the game does not have is skipped and kept")
{
    std::unique_ptr<Audio::Mixer> mixer = MakeMixer();
    App::OptionsConfig options;
    App::PlayerSettings settings(options, mixer.get(), nullptr, nullptr);

    settings.Options().busVolumes["Footsteps"] = 0.5f;
    settings.ApplyAudio();
    CHECK(options.busVolumes.contains("Footsteps"));
}

TEST_CASE("Settings list every bus, and show the player's volume where set and the game's elsewhere")
{
    Audio::BusConfig config;
    config.buses.push_back(Audio::BusDeclaration{.name   = Core::InternedString{"Footsteps"},
                                                 .parent = Core::InternedString{"SFX"},
                                                 .volume = 0.75f});
    const std::expected<Audio::BusLayout, Audio::AudioError> layout = Audio::BusLayout::FromConfig(config);
    REQUIRE(layout.has_value());
    std::expected<std::unique_ptr<Audio::Mixer>, Audio::AudioError> mixer = Audio::Mixer::Create(*layout);
    REQUIRE(mixer.has_value());

    App::OptionsConfig options;
    options.busVolumes["Music"] = 0.25f;
    const App::PlayerSettings settings(options, mixer->get(), nullptr, nullptr);

    const std::vector<std::string_view> buses = settings.Buses();
    REQUIRE(buses.size() == layout->Count());
    CHECK(buses.front() == "Master");
    CHECK(buses.back() == "Footsteps");

    CHECK(settings.BusVolume("Music") == doctest::Approx(0.25f));
    CHECK(settings.BusVolume("Footsteps") == doctest::Approx(0.75f));
    CHECK(settings.BusVolume("SFX") == doctest::Approx(1.0f));
    CHECK_FALSE(settings.BusVolume("Nowhere").has_value());
}

TEST_CASE("Settings without a mixer change the options and apply nothing")
{
    App::OptionsConfig options;
    App::PlayerSettings settings(options, nullptr, nullptr, nullptr);

    settings.Options().busVolumes["Music"] = 0.5f;
    settings.ApplyAudio();
    CHECK(options.busVolumes.at("Music") == doctest::Approx(0.5f));

    CHECK(settings.OutputDevices().empty());
    CHECK_FALSE(settings.OutputDevice().has_value());
    CHECK_FALSE(settings.DetectSpeakers(std::nullopt).has_value());
    CHECK_FALSE(settings.SetOutputDevice(std::nullopt).has_value());
}

TEST_CASE("Applying audio settings plays through the speakers the options say")
{
    std::unique_ptr<Audio::Mixer> mixer = MakeMixer();
    const std::expected<Audio::AudioContext, Audio::AudioError> context =
        Audio::AudioContext::Create(Audio::AudioBackend::Null);
    REQUIRE(context.has_value());
    App::OptionsConfig options;
    std::expected<Audio::AudioDevice, Audio::AudioError> device =
        Audio::AudioDevice::Open(*context, std::nullopt, options.speakers);
    REQUIRE(device.has_value());
    App::PlayerSettings settings(options, mixer.get(), &*context, &*device);

    settings.Options().speakers = Audio::SpeakerMode::Mono;
    CHECK(device->Mode() == Audio::SpeakerMode::Stereo);
    settings.ApplyAudio();
    CHECK(device->Mode() == Audio::SpeakerMode::Mono);
    CHECK(device->Layout() == Audio::SpeakerLayout::Mono);
}

TEST_CASE("A device the system lists can be chosen, and let go of again")
{
    std::unique_ptr<Audio::Mixer> mixer = MakeMixer();
    const std::expected<Audio::AudioContext, Audio::AudioError> context =
        Audio::AudioContext::Create(Audio::AudioBackend::Null);
    REQUIRE(context.has_value());
    App::OptionsConfig options;
    std::expected<Audio::AudioDevice, Audio::AudioError> device =
        Audio::AudioDevice::Open(*context, std::nullopt, options.speakers);
    REQUIRE(device.has_value());
    App::PlayerSettings settings(options, mixer.get(), &*context, &*device);

    const std::vector<Audio::DeviceInfo> outputs = settings.OutputDevices();
    REQUIRE_FALSE(outputs.empty());
    CHECK_FALSE(settings.OutputDevice().has_value());
    REQUIRE(settings.SetOutputDevice(outputs.front().id).has_value());
    CHECK(settings.OutputDevice() == outputs.front().id);
    CHECK(device->ChosenDevice() == outputs.front().id);
    REQUIRE(settings.SetOutputDevice(std::nullopt).has_value());
    CHECK_FALSE(settings.OutputDevice().has_value());
}
