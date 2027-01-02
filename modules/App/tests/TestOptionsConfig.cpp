/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

#include <Assisi/App/OptionsConfig.hpp>
#include <Assisi/Core/AssetSystem.hpp>

#include <filesystem>
#include <string_view>
#include <string>

using namespace Assisi::App;
using namespace Assisi::Render;

TEST_CASE("Shadow settings survive a write and a read")
{
    OptionsConfig written;
    written.shadows.sun.enabled = false;
    written.shadows.sun.cascadeCount = 6;
    written.shadows.sun.resolution = 1024;
    written.shadows.sun.format = ShadowMapFormat::D16;
    written.shadows.sun.maxDistance = 55.f;
    written.shadows.sun.splitLambda = 0.6f;
    written.shadows.sun.filter = ShadowFilter::Vogel;
    written.shadows.sun.depthBiasTexels = 2.25f;
    written.shadows.sun.slopeBias = 3.5f;
    written.shadows.sun.normalOffsetTexels = 0.75f;
    written.shadows.sun.cascadeBlend = 0.1f;
    written.shadows.sun.cadence.enabled = false;
    written.shadows.sun.cadence.shadowStep = 0.25f;

    written.shadows.local.enabled = false;
    written.shadows.local.atlasResolution = 8192;
    written.shadows.local.format = ShadowMapFormat::D32;
    written.shadows.local.faceResolution = 1024;
    written.shadows.local.filter = ShadowFilter::Pcf5x5;
    written.shadows.local.depthBiasTexels = 0.5f;
    written.shadows.local.slopeBias = 1.25f;
    written.shadows.local.normalOffsetTexels = 4.f;
    written.shadows.local.sourceRadius = 0.3f;
    written.shadows.local.cache.redrawMovingLightsEveryFrame = true;
    written.shadows.pcss = ShadowPcss::SunAndLocals;

    const OptionsConfig read = OptionsConfig::FromJsonText(written.ToJsonText());

    CHECK(read.shadows.sun.enabled == written.shadows.sun.enabled);
    CHECK(read.shadows.sun.cascadeCount == written.shadows.sun.cascadeCount);
    CHECK(read.shadows.sun.resolution == written.shadows.sun.resolution);
    CHECK(read.shadows.sun.format == written.shadows.sun.format);
    CHECK(read.shadows.sun.maxDistance == doctest::Approx(written.shadows.sun.maxDistance));
    CHECK(read.shadows.sun.splitLambda == doctest::Approx(written.shadows.sun.splitLambda));
    CHECK(read.shadows.sun.filter == written.shadows.sun.filter);
    CHECK(read.shadows.sun.depthBiasTexels == doctest::Approx(written.shadows.sun.depthBiasTexels));
    CHECK(read.shadows.sun.slopeBias == doctest::Approx(written.shadows.sun.slopeBias));
    CHECK(read.shadows.sun.normalOffsetTexels == doctest::Approx(written.shadows.sun.normalOffsetTexels));
    CHECK(read.shadows.sun.cascadeBlend == doctest::Approx(written.shadows.sun.cascadeBlend));
    CHECK(read.shadows.sun.cadence.enabled == written.shadows.sun.cadence.enabled);
    CHECK(read.shadows.sun.cadence.shadowStep == doctest::Approx(written.shadows.sun.cadence.shadowStep));

    CHECK(read.shadows.local.enabled == written.shadows.local.enabled);
    CHECK(read.shadows.local.atlasResolution == written.shadows.local.atlasResolution);
    CHECK(read.shadows.local.format == written.shadows.local.format);
    CHECK(read.shadows.local.faceResolution == written.shadows.local.faceResolution);
    CHECK(read.shadows.local.filter == written.shadows.local.filter);
    CHECK(read.shadows.local.depthBiasTexels == doctest::Approx(written.shadows.local.depthBiasTexels));
    CHECK(read.shadows.local.slopeBias == doctest::Approx(written.shadows.local.slopeBias));
    CHECK(read.shadows.local.normalOffsetTexels == doctest::Approx(written.shadows.local.normalOffsetTexels));
    CHECK(read.shadows.local.sourceRadius == doctest::Approx(written.shadows.local.sourceRadius));
    CHECK(read.shadows.local.cache.redrawMovingLightsEveryFrame);
    CHECK(read.shadows.pcss == written.shadows.pcss);
}

TEST_CASE("Every contact-hardening setting survives a write and a read, and a typo is off")
{
    for (const ShadowPcss pcss : {ShadowPcss::Off, ShadowPcss::Sun, ShadowPcss::SunAndLocals})
    {
        OptionsConfig written;
        written.shadows.pcss = pcss;
        CHECK(OptionsConfig::FromJsonText(written.ToJsonText()).shadows.pcss == pcss);
    }

    // An unrecognised value costs that one field, and what it costs it is the
    // cheap answer rather than a search nobody asked for.
    const OptionsConfig typo = OptionsConfig::FromJsonText(R"({ "shadows": { "pcss": "sunAndLocal" } })");
    CHECK(typo.shadows.pcss == ShadowPcss::Off);
}

TEST_CASE("The two shadow halves are written to their own sections")
{
    // They are separate documents' worth of knobs, and a reader that pointed
    // both at one section would silently have each overwrite the other's
    // same-named fields — filter, and all three biases.
    OptionsConfig differing;
    differing.shadows.sun.filter = ShadowFilter::Point;
    differing.shadows.local.filter = ShadowFilter::Vogel;
    differing.shadows.sun.slopeBias = 1.f;
    differing.shadows.local.slopeBias = 7.f;

    const std::string text = differing.ToJsonText();
    CHECK(text.find("\"sun\"") != std::string::npos);
    CHECK(text.find("\"local\"") != std::string::npos);

    const OptionsConfig read = OptionsConfig::FromJsonText(text);
    CHECK(read.shadows.sun.filter == ShadowFilter::Point);
    CHECK(read.shadows.local.filter == ShadowFilter::Vogel);
    CHECK(read.shadows.sun.slopeBias == doctest::Approx(1.f));
    CHECK(read.shadows.local.slopeBias == doctest::Approx(7.f));
}

TEST_CASE("A settings file from before the split loads defaults rather than failing")
{
    // The shape that shipped before the sun and local halves were separated:
    // the sun's knobs sitting directly under "shadows". It names no half, so
    // neither half can be read from it — but the rest of the document still
    // loads, and nothing downstream sees a half-built value.
    const std::string legacy = R"({
        "antiAliasing": { "mode": "fxaa", "msaaSamples": 8 },
        "shadows": {
            "enabled": true,
            "cascades": 6,
            "resolution": 4096,
            "format": "d16",
            "filter": "vogel"
        },
        "frameSync": { "mode": "fpsLimit", "fpsLimit": 144 }
    })";

    const OptionsConfig read = OptionsConfig::FromJsonText(legacy);
    const OptionsConfig defaults;

    CHECK(read.shadows.sun.cascadeCount == defaults.shadows.sun.cascadeCount);
    CHECK(read.shadows.sun.resolution == defaults.shadows.sun.resolution);
    CHECK(read.shadows.sun.filter == defaults.shadows.sun.filter);
    CHECK(read.shadows.local.atlasResolution == defaults.shadows.local.atlasResolution);

    // The document is not rejected over it: everything outside the shadow
    // section is read exactly as before.
    CHECK(read.aaMode == AaMode::FXAA);
    CHECK(read.msaaSamples == 8);
    CHECK(read.frameSync == FrameSyncMode::FpsLimit);
    CHECK(read.fpsLimit == 144);
}

TEST_CASE("Hand-typed shadow values are clamped before they size an allocation")
{
    // options.json is hand-editable and these numbers reach createTexture, so
    // the read is the last place that can refuse an absurd one.
    const std::string absurd = R"({
        "shadows": {
            "sun": { "resolution": 100000, "cascades": 99, "maxDistance": 1e9 },
            "local": { "atlasResolution": 100000, "faceResolution": 65536 }
        }
    })";

    const OptionsConfig read = OptionsConfig::FromJsonText(absurd);

    CHECK(read.shadows.sun.resolution == kMaxShadowResolution);
    CHECK(read.shadows.sun.cascadeCount == kMaxShadowCascades);
    CHECK(read.shadows.sun.maxDistance == doctest::Approx(kMaxShadowDistance));
    CHECK(read.shadows.local.atlasResolution == kMaxShadowAtlasResolution);
    CHECK(read.shadows.local.faceResolution == kMaxShadowFaceResolution);
}

TEST_CASE("Sky reflection settings survive a write and a read")
{
    OptionsConfig written;
    written.environment.enabled = false;
    written.environment.resolution = 256;
    written.environment.sampleCount = 128;
    written.environment.rebakeDegrees = 2.5f;

    const OptionsConfig read = OptionsConfig::FromJsonText(written.ToJsonText());
    CHECK(read.environment.enabled == written.environment.enabled);
    CHECK(read.environment.resolution == written.environment.resolution);
    CHECK(read.environment.sampleCount == written.environment.sampleCount);
    CHECK(read.environment.rebakeDegrees == doctest::Approx(written.environment.rebakeDegrees));
}

TEST_CASE("A hand-typed probe size is clamped before it sizes an allocation")
{
    const std::string absurd = R"({ "environment": { "resolution": 100000, "samples": 0 } })";
    const OptionsConfig read = OptionsConfig::FromJsonText(absurd);
    CHECK(read.environment.resolution == kMaxProbeResolution);
    CHECK(read.environment.sampleCount == kMinProbeSampleCount);
}

TEST_CASE("A settings file from before sky reflections existed turns them on at their defaults")
{
    const OptionsConfig read = OptionsConfig::FromJsonText(R"({ "antiAliasing": { "mode": "fxaa" } })");
    CHECK(read.environment == EnvironmentSettings{});
}

TEST_CASE("Ambient occlusion settings survive a write and a read")
{
    OptionsConfig written;
    written.ambientOcclusion.enabled = true;
    written.ambientOcclusion.sampleCount = 20;
    written.ambientOcclusion.radius = 1.25f;
    written.ambientOcclusion.strength = 1.75f;

    const OptionsConfig read = OptionsConfig::FromJsonText(written.ToJsonText());
    CHECK(read.ambientOcclusion.enabled == written.ambientOcclusion.enabled);
    CHECK(read.ambientOcclusion.sampleCount == written.ambientOcclusion.sampleCount);
    CHECK(read.ambientOcclusion.radius == doctest::Approx(written.ambientOcclusion.radius));
    CHECK(read.ambientOcclusion.strength == doctest::Approx(written.ambientOcclusion.strength));
}

TEST_CASE("A hand-typed occlusion kernel is clamped before it reaches a shader")
{
    // The sample count is a loop bound over a fixed-size kernel in a constant
    // buffer; past its capacity the shader reads off the end.
    const std::string absurd = R"({ "ambientOcclusion": { "samples": 100000, "radius": -3.0 } })";
    const OptionsConfig read = OptionsConfig::FromJsonText(absurd);
    CHECK(read.ambientOcclusion.sampleCount == kMaxSsaoSampleCount);
    CHECK(read.ambientOcclusion.radius == doctest::Approx(kMinSsaoRadius));
}

TEST_CASE("A settings file from before ambient occlusion existed loads it off, at its defaults")
{
    const OptionsConfig read = OptionsConfig::FromJsonText(R"({ "antiAliasing": { "mode": "fxaa" } })");
    CHECK(read.ambientOcclusion == SsaoSettings{});
}

TEST_CASE("The player's bloom switch survives a write and a read")
{
    OptionsConfig written;
    written.bloomEnabled = false;
    CHECK_FALSE(OptionsConfig::FromJsonText(written.ToJsonText()).bloomEnabled);
    written.bloomEnabled = true;
    CHECK(OptionsConfig::FromJsonText(written.ToJsonText()).bloomEnabled);
}

TEST_CASE("A settings file from before bloom existed loads it on")
{
    const OptionsConfig read = OptionsConfig::FromJsonText(R"({ "antiAliasing": { "mode": "fxaa" } })");
    CHECK(read.bloomEnabled);
}

TEST_CASE("The player's brightness survives a write and a read, and an older file's grade is ignored")
{
    // Contrast and saturation are the level's now; a file from before keeps
    // its brightness and loses the grade, which the level's look replaces.
    const OptionsConfig older = OptionsConfig::FromJsonText(
        R"({ "toneMap": { "exposureStops": 1.5, "contrast": 2.0, "saturation": 0.0, "dither": false } })");
    CHECK(older.tonemap.exposureStops == doctest::Approx(1.5f));
    CHECK_FALSE(older.tonemap.dither);
    CHECK(older.ToJsonText().find("contrast") == std::string::npos);

    const OptionsConfig read = OptionsConfig::FromJsonText(older.ToJsonText());
    CHECK(read.tonemap.exposureStops == doctest::Approx(1.5f));
    CHECK_FALSE(read.tonemap.dither);
}

TEST_CASE("A player's fog choice survives a write and a read, and is stored only once made")
{
    OptionsConfig written;
    CHECK(written.ToJsonText().find("\"fog\"") == std::string::npos);
    CHECK_FALSE(OptionsConfig::FromJsonText(written.ToJsonText()).fogEnabled.has_value());

    written.fogEnabled = false;
    const OptionsConfig read = OptionsConfig::FromJsonText(written.ToJsonText());
    REQUIRE(read.fogEnabled.has_value());
    CHECK_FALSE(*read.fogEnabled);
}

TEST_CASE("Fog is drawn unless the game lets players choose and they turned it off")
{
    AppConfig closed;
    closed.playerSetsFog = false;
    AppConfig open;
    open.playerSetsFog = true;

    OptionsConfig off;
    off.fogEnabled = false;
    CHECK(off.FogEnabled(closed));
    CHECK_FALSE(off.FogEnabled(open));

    const OptionsConfig unchosen;
    CHECK(unchosen.FogEnabled(open));
    CHECK(unchosen.FogEnabled(closed));
    // Closed is the default: a game opts its players in.
    CHECK_FALSE(AppConfig{}.playerSetsFog);
}

TEST_CASE("Every setting is written, defaults included, so the file shows what there is to change")
{
    const std::string text = OptionsConfig{}.ToJsonText();
    CHECK(text.find("antiAliasing") != std::string::npos);
    CHECK(text.find("\"sun\"") != std::string::npos);
    CHECK(text.find("depthBiasTexels") != std::string::npos);
    CHECK(text.find("\"cadence\"") != std::string::npos);
    CHECK(text.find("redrawMovingLightsEveryFrame") != std::string::npos);
}

TEST_CASE("A float is saved to four decimal places, so a slider dragged back to its default is the default")
{
    OptionsConfig nearly;
    nearly.shadows.local.depthBiasTexels += 0.00001f;
    CHECK(nearly.ToJsonText() == OptionsConfig{}.ToJsonText());

    OptionsConfig moved;
    moved.shadows.local.depthBiasTexels = 0.123456f;
    const std::string text = moved.ToJsonText();
    CHECK(text.find("0.1235") != std::string::npos);
    CHECK(text.find("0.123456") == std::string::npos);
    CHECK(OptionsConfig::FromJsonText(text).shadows.local.depthBiasTexels == doctest::Approx(0.1235f));
}

TEST_CASE("A document that will not parse costs the settings, not the launch")
{
    const OptionsConfig read = OptionsConfig::FromJsonText("{ this is not json");
    const OptionsConfig defaults;
    CHECK(read.shadows.sun.cascadeCount == defaults.shadows.sun.cascadeCount);
    CHECK(read.aaMode == defaults.aaMode);
}

TEST_CASE("A fresh install pins neither the window size nor the bindings")
{
    // Both default to files under assets/config/, so writing them out at a
    // value nobody chose would freeze this build's defaults onto the player and
    // no later change would ever reach them.
    const std::string text = OptionsConfig{}.ToJsonText();
    CHECK(text.find("window") == std::string::npos);
    CHECK(text.find("input") == std::string::npos);
}

TEST_CASE("Bus volumes the player set survive a write and a read, and none are written until one is set")
{
    // The section is there to show where volumes go, and holds none.
    CHECK(nlohmann::json::parse(OptionsConfig{}.ToJsonText())["audio"]["volumes"].empty());

    OptionsConfig written;
    written.busVolumes["Music"]     = 0.5f;
    written.busVolumes["Footsteps"] = 0.25f;

    const OptionsConfig read = OptionsConfig::FromJsonText(written.ToJsonText());
    REQUIRE(read.busVolumes.size() == 2);
    CHECK(read.busVolumes.at("Music") == doctest::Approx(0.5f));
    CHECK(read.busVolumes.at("Footsteps") == doctest::Approx(0.25f));
}

TEST_CASE("The speaker mode survives a write and a read, and is stereo when missing or misspelt")
{
    using Assisi::Audio::SpeakerMode;
    for (const SpeakerMode mode : {SpeakerMode::Mono, SpeakerMode::Stereo, SpeakerMode::Surround})
    {
        OptionsConfig written;
        written.speakers = mode;
        CHECK(OptionsConfig::FromJsonText(written.ToJsonText()).speakers == mode);
    }
    CHECK(OptionsConfig::FromJsonText("{}").speakers == SpeakerMode::Stereo);
    CHECK(OptionsConfig::FromJsonText(R"({"audio": {"speakers": "suround"}})").speakers == SpeakerMode::Stereo);
}

TEST_CASE("A chosen window size and a rebound action survive a write and a read")
{
    OptionsConfig written;
    written.width = 1920;
    written.height = 1080;
    written.bindings.actions[Assisi::Core::ShortString("Jump")] = {Assisi::Core::ShortString("F")};

    const OptionsConfig read = OptionsConfig::FromJsonText(written.ToJsonText());

    REQUIRE(read.width.has_value());
    REQUIRE(read.height.has_value());
    CHECK(*read.width == 1920);
    CHECK(*read.height == 1080);
    REQUIRE(read.bindings.actions.size() == 1);
    CHECK(read.bindings.actions.at(Assisi::Core::ShortString("Jump")).front().View() == "F");
}

TEST_CASE("A chosen tap interval survives a write and a read, and is used only when the game allows it")
{
    constexpr double kPlayerChoice = 0.45;
    OptionsConfig written;
    written.multiTapSeconds = kPlayerChoice;
    const OptionsConfig read = OptionsConfig::FromJsonText(written.ToJsonText());
    REQUIRE(read.multiTapSeconds.has_value());
    CHECK(*read.multiTapSeconds == kPlayerChoice);

    AppConfig game;
    CHECK(read.MultiTapSeconds(game) == kPlayerChoice);
    CHECK(OptionsConfig{}.MultiTapSeconds(game) == game.multiTapSeconds);

    game.playerSetsMultiTap = false;
    CHECK(read.MultiTapSeconds(game) == game.multiTapSeconds);
}

TEST_CASE("A chosen frame snapping survives a write and a read, and an unchosen one follows the game")
{
    // Unchosen is still written, as "game", so the file shows the setting.
    CHECK(nlohmann::json::parse(OptionsConfig{}.ToJsonText())["frameSync"]["snap"] == "game");
    CHECK_FALSE(OptionsConfig::FromJsonText(OptionsConfig{}.ToJsonText()).frameSnap.has_value());

    OptionsConfig written;
    written.frameSnap = FrameSnap::Unsnapped;
    const OptionsConfig read = OptionsConfig::FromJsonText(written.ToJsonText());
    REQUIRE(read.frameSnap.has_value());
    CHECK(*read.frameSnap == FrameSnap::Unsnapped);

    AppConfig game;
    CHECK(read.FrameSnapping(game) == FrameSnap::Unsnapped);
    CHECK(OptionsConfig{}.FrameSnapping(game) == FrameSnap::Snapped);

    game.frameSnap = FrameSnap::Unsnapped;
    CHECK(OptionsConfig::FromJsonText(R"({ "frameSync": { "snap": "snapped" } })").FrameSnapping(game) ==
          FrameSnap::Snapped);
}

TEST_CASE("Loading writes a missing or incomplete options.json back with every setting, and leaves a broken one")
{
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "assisi-options-complete";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    REQUIRE(Assisi::Core::AssetSystem::SetUserRoot(root).has_value());
    const std::filesystem::path file = root / "options.json";

    (void)OptionsConfig::LoadFromJson(OptionsConfig{});
    REQUIRE(std::filesystem::exists(file));
    CHECK(Assisi::Core::AssetSystem::ReadUserText("options.json").value() == OptionsConfig{}.ToJsonText());

    REQUIRE(Assisi::Core::AssetSystem::WriteText("options.json", R"({"shadows": {"local": {"filter": "point"}}})"));
    const OptionsConfig partial = OptionsConfig::LoadFromJson(OptionsConfig{});
    CHECK(partial.shadows.local.filter == ShadowFilter::Point);
    CHECK(Assisi::Core::AssetSystem::ReadUserText("options.json").value() == partial.ToJsonText());

    constexpr std::string_view kBroken = "{ \"shadows\": ";
    REQUIRE(Assisi::Core::AssetSystem::WriteText("options.json", kBroken));
    (void)OptionsConfig::LoadFromJson(OptionsConfig{});
    CHECK(Assisi::Core::AssetSystem::ReadUserText("options.json").value() == kBroken);

    std::filesystem::remove_all(root);
}

TEST_CASE("The game's sun shadow defaults apply until the player's options say otherwise")
{
    const AppConfig config = AppConfig::FromJsonText(
        R"({"version": 1, "type": "AppConfig", "sunShadowCascades": 6, "sunShadowDistance": 350.0})");
    const OptionsConfig defaults = OptionsConfig::Defaults(config);
    CHECK(defaults.shadows.sun.cascadeCount == 6);
    CHECK(defaults.shadows.sun.maxDistance == doctest::Approx(350.f));

    const std::filesystem::path root = std::filesystem::temp_directory_path() / "assisi-options-game-defaults";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    REQUIRE(Assisi::Core::AssetSystem::SetUserRoot(root).has_value());

    // A first launch, with no file.
    CHECK(OptionsConfig::LoadFromJson(defaults).ToJsonText() == defaults.ToJsonText());
    CHECK(Assisi::Core::AssetSystem::ReadUserText("options.json").value() == defaults.ToJsonText());

    // A player who set one of the two keeps the game's other one.
    REQUIRE(Assisi::Core::AssetSystem::WriteText("options.json", R"({"shadows": {"sun": {"maxDistance": 120.0}}})"));
    const OptionsConfig chosen = OptionsConfig::LoadFromJson(defaults);
    CHECK(chosen.shadows.sun.cascadeCount == 6);
    CHECK(chosen.shadows.sun.maxDistance == doctest::Approx(120.f));

    REQUIRE(Assisi::Core::AssetSystem::WriteText("options.json", "{ \"shadows\": "));
    CHECK(OptionsConfig::LoadFromJson(defaults).ToJsonText() == defaults.ToJsonText());

    std::filesystem::remove_all(root);
}

TEST_CASE("A game that sets no shadow defaults has the engine's, and values out of range are corrected")
{
    CHECK(OptionsConfig::Defaults(AppConfig{}).ToJsonText() == OptionsConfig{}.ToJsonText());

    AppConfig wild;
    wild.sunShadowCascades = 1000;
    wild.sunShadowDistance = 1.0e6f;
    const OptionsConfig defaults = OptionsConfig::Defaults(wild);
    CHECK(defaults.shadows.sun.cascadeCount == kMaxShadowCascades);
    CHECK(defaults.shadows.sun.maxDistance == doctest::Approx(kMaxShadowDistance));
}

TEST_CASE("What the player changed survives a restart")
{
    // The round-trips above never touch a disk. This is the clause that says a
    // rebind is still there after the process that made it is gone, which is the
    // whole reason the settings live under the writable user root rather than
    // beside the shipped defaults.
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "assisi-options-restart";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    REQUIRE(Assisi::Core::AssetSystem::SetUserRoot(root).has_value());

    OptionsConfig written;
    written.width = 1600;
    written.bindings.actions[Assisi::Core::ShortString("Fire")] = {Assisi::Core::ShortString("LeftMouse")};
    written.SaveToJson();

    // A second load, as a relaunch would do it.
    const OptionsConfig reloaded = OptionsConfig::LoadFromJson(OptionsConfig{});

    REQUIRE(reloaded.width.has_value());
    CHECK(*reloaded.width == 1600);
    REQUIRE(reloaded.bindings.actions.size() == 1);
    CHECK(reloaded.bindings.actions.at(Assisi::Core::ShortString("Fire")).front().View() == "LeftMouse");

    std::filesystem::remove_all(root);
}

TEST_CASE("How far off models sway survives a write and a read, and is brought into range on load")
{
    OptionsConfig written;
    written.sway.radius = 35.f;
    CHECK(OptionsConfig::FromJsonText(written.ToJsonText()).sway == written.sway);
    CHECK(OptionsConfig::FromJsonText(R"({"sway": {"radius": -3}})").sway.radius == 0.f);
    CHECK(OptionsConfig::FromJsonText("{}").sway == Assisi::Render::SwaySettings{});
}

TEST_CASE("The size of impostors' photos survives a write and a read, and is brought into range on load")
{
    OptionsConfig written;
    written.impostors.photoSize = 256;
    CHECK(OptionsConfig::FromJsonText(written.ToJsonText()).impostors == written.impostors);
    CHECK(OptionsConfig::FromJsonText(R"({"impostors": {"photoSize": 7}})").impostors.photoSize == 128);
}

TEST_CASE("The clouds' quality survives a write and a read, and is brought into range on load")
{
    OptionsConfig written;
    written.clouds = CloudQuality{.resolution = 512, .steps = 96};
    const OptionsConfig read = OptionsConfig::FromJsonText(written.ToJsonText());
    CHECK(read.clouds == written.clouds);
    CHECK_FALSE(read.cloudsEnabled.has_value());

    const OptionsConfig wild =
        OptionsConfig::FromJsonText(R"({"clouds": {"resolution": 100000, "steps": 0, "enabled": false}})");
    CHECK(wild.clouds.resolution == kMaxCloudMapResolution);
    CHECK(wild.clouds.steps == kMinCloudSteps);
    REQUIRE(wild.cloudsEnabled.has_value());
    CHECK_FALSE(*wild.cloudsEnabled);
}

TEST_CASE("Clouds are drawn unless the game lets players choose and they turned them off")
{
    AppConfig closed;
    AppConfig open;
    open.playerSetsClouds = true;

    OptionsConfig off;
    off.cloudsEnabled = false;
    CHECK(off.CloudsEnabled(closed));
    CHECK_FALSE(off.CloudsEnabled(open));
    CHECK(OptionsConfig{}.CloudsEnabled(open));
    CHECK_FALSE(AppConfig{}.playerSetsClouds);
}
