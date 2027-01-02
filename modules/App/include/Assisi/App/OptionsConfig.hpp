/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file OptionsConfig.hpp
/// @brief User-facing runtime options persisted to options.json.

#include <Assisi/App/AppConfig.hpp>
#include <Assisi/Audio/Speakers.hpp>
#include <Assisi/Render/CloudQuality.hpp>
#include <Assisi/Render/ImpostorSettings.hpp>
#include <Assisi/Render/Sway.hpp>
#include <Assisi/Render/EnvironmentSettings.hpp>
#include <Assisi/Render/PostProcess.hpp>
#include <Assisi/Render/ShadowSettings.hpp>
#include <Assisi/Render/SsaoSettings.hpp>
#include <Assisi/Window/InputBindings.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace Assisi::App
{

/// @brief How the frame rate is governed. The two modes are mutually exclusive —
/// exactly one paces the loop at a time.
enum class FrameSyncMode : std::uint8_t
{
    VSync,    ///< FIFO present mode — frame rate locked to the display refresh; fpsLimit is ignored.
    FpsLimit, ///< No wait for the display — frame rate governed by OptionsConfig::fpsLimit.
};

/// @brief User preferences loaded from and saved to options.json under the user root.
///
/// The one writable settings file. Everything here is the player's, holds only
/// what they changed, and is safe to delete — doing so restores what the build
/// ships. Two kinds of value live here and resolve slightly differently: most
/// override a default that is a field initialiser below, while the window size
/// and the action bindings override a default that ships as a file under
/// `assets/config/`. Both are the player's, which is why they are together.
struct OptionsConfig
{
    /// @brief The tap interval the player chose, or nullopt to keep the game's
    /// standard. Ignored when the game holds everyone to its standard.
    std::optional<double> multiTapSeconds;

    /// @brief The window size the player chose, or nullopt to keep the shipped
    /// one. A size is stored only once it differs from what shipped, so a patch
    /// that changes the default reaches everyone who never picked a size.
    std::optional<int32_t> width;
    std::optional<int32_t> height;

    /// @brief The actions the player rebound, and only those.
    ///
    /// Applied over the shipped bindings per action, so an action absent here
    /// keeps what shipped. Empty on a fresh install.
    Window::InputBindings bindings;

    /// @brief The bus volumes the player set, by bus name, and only those. A bus
    /// absent here plays at the volume the game gives it. Keyed by name because
    /// the game declares its own buses, so the set is not known here.
    std::map<std::string, float, std::less<>> busVolumes;

    /// @brief What the player hears through. Never chosen for them: a game that
    /// wants to can ask PlayerSettings::DetectSpeakers and set it.
    Audio::SpeakerMode speakers = Audio::SpeakerMode::Stereo;

    Render::AaMode aaMode = Render::AaMode::None;
    int32_t msaaSamples = 4; ///< MSAA sample count; valid values: 2, 4, 8.

    /// @brief Tone curve, brightness and dither. Sanitized on load — the file is
    /// hand-editable and these lanes reach a shader. The level's
    /// PostProcessVolumes set the exposure, grade and glow under them.
    Render::TonemapSettings tonemap;

    /// @brief Whether bright light glows. How strongly is the level's.
    bool bloomEnabled = true;

    /// @brief The shadow knobs, in their sun and local halves. Sanitized on
    /// load for the same reason, and one more: these size a GPU allocation, so
    /// a hand-typed resolution reaches createTexture if nothing clamps it.
    Render::ShadowSettings shadows;

    /// @brief Whether the sky is reflected, and how finely. Sanitized on load:
    /// the resolution sizes the probe's cubes.
    Render::EnvironmentSettings environment;

    /// @brief Screen-space ambient occlusion. Sanitized on load: the sample
    /// count bounds a loop over a fixed-size kernel.
    Render::SsaoSettings ambientOcclusion;

    /// @brief Whether the player chose to draw the level's fog, or nullopt to
    /// leave it on. Read only when the game lets players choose: see FogEnabled.
    std::optional<bool> fogEnabled;

    /// @brief How sharp models far off are. Sanitized on load: it sizes textures.
    Render::ImpostorSettings impostors;

    /// How far from the camera models move in the wind.
    Render::SwaySettings sway;

    /// @brief How finely the clouds are drawn. Sanitized on load: the
    /// resolution sizes the clouds' sky map.
    Render::CloudQuality clouds;

    /// @brief Whether the player chose to draw a level's clouds, or nullopt to
    /// leave them on. Read only when the game lets players choose: see
    /// CloudsEnabled.
    std::optional<bool> cloudsEnabled;

    /// @brief Whether the player chose to draw a level's water, or nullopt to
    /// leave it on. Read only when the game lets players choose: see
    /// WaterEnabled.
    std::optional<bool> waterEnabled;

    FrameSyncMode frameSync = FrameSyncMode::VSync;

    /// @brief Target frame rate, applied only when frameSync == FpsLimit. Sentinel
    /// values: -1 means unlimited (no CPU-side cap); 0 is invalid and never stored.
    /// Any positive value is the FPS cap the frame pacer targets.
    std::int16_t fpsLimit = -1;

    /// @brief Whether the player chose to snap frame times to the display's
    /// refresh, or nullopt to follow the game's choice.
    std::optional<FrameSnap> frameSnap;

    /// @brief The frame snapping to run with: the player's choice when they
    /// made one, the game's otherwise.
    [[nodiscard]] FrameSnap FrameSnapping(const AppConfig &config) const
    {
        return frameSnap ? *frameSnap : config.frameSnap;
    }

    /// @brief Whether to draw the level's fog: the player's choice when
    /// @p config lets players choose and they have, on otherwise. Off keeps the
    /// draw distance the fog sets, so it changes how the edge looks, never what
    /// is drawn.
    [[nodiscard]] bool FogEnabled(const AppConfig &config) const
    {
        return config.playerSetsFog && fogEnabled ? *fogEnabled : true;
    }

    /// @brief Whether to draw a level's clouds: the player's choice when
    /// @p config lets players choose and they have, on otherwise. Off keeps the
    /// light the clouds give the sky, so it changes the sky, never how the
    /// level is lit.
    [[nodiscard]] bool CloudsEnabled(const AppConfig &config) const
    {
        return config.playerSetsClouds && cloudsEnabled ? *cloudsEnabled : true;
    }

    /// @brief Whether to draw a level's Oceans and Lakes: the player's choice
    /// when @p config lets players choose and they have, on otherwise.
    [[nodiscard]] bool WaterEnabled(const AppConfig &config) const
    {
        return config.playerSetsWater && waterEnabled ? *waterEnabled : true;
    }

    /// @brief The tap interval to run with: the player's when @p config lets
    /// players choose and they have, the game's standard otherwise.
    [[nodiscard]] double MultiTapSeconds(const AppConfig &config) const
    {
        return config.playerSetsMultiTap && multiTapSeconds ? *multiTapSeconds : config.multiTapSeconds;
    }

    /// @brief What a player who has changed nothing plays with: the engine's
    /// defaults, with the ones the game sets in @p config over them.
    [[nodiscard]] static OptionsConfig Defaults(const AppConfig &config);

    /// @brief Parse @p text as an options document.
    ///
    /// Anything the document does not mention keeps its value in @p defaults, and
    /// a document that will not parse at all yields @p defaults entire — a file
    /// someone hand-edited into nonsense costs the settings, never the launch.
    [[nodiscard]] static OptionsConfig FromJsonText(std::string_view text, const OptionsConfig &defaults);

    /// @brief The same, over the engine's own defaults.
    [[nodiscard]] static OptionsConfig FromJsonText(std::string_view text);

    /// @brief Every setting, as an options document, with floats rounded to four
    /// decimal places. Round-trips through FromJsonText. The window size, the
    /// multi-tap interval, bus volumes and bindings appear only once set, since
    /// until then they follow the game's own files.
    [[nodiscard]] std::string ToJsonText() const;

    /// @brief Reads options.json from the user root, and writes it back with
    /// every setting in it when it is missing or lacks any.
    ///
    /// Returns @p defaults if the file is missing or malformed. A malformed file
    /// is left as it is, so a hand edit gone wrong can be put right rather than
    /// being replaced.
    static OptionsConfig LoadFromJson(const OptionsConfig &defaults);

    /// @brief Writes the current settings to options.json under the user root.
    void SaveToJson() const;
};

} // namespace Assisi::App