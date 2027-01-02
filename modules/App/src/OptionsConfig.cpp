/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/App/OptionsConfig.hpp>

#include <Assisi/Core/AssetSystem.hpp>
#include <Assisi/Core/Logger.hpp>
#include <Assisi/Core/Reflect/AssetTypeRegistry.hpp>

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdint>
#include <string>
#include <typeindex>
#include <utility>

namespace Assisi::App
{

static Render::AaMode AaModeFromString(const std::string &str)
{
    if (str == "msaa")
        return Render::AaMode::MSAA;
    if (str == "fxaa")
        return Render::AaMode::FXAA;
    if (str == "msaa+fxaa")
        return Render::AaMode::MSAA_FXAA;
    return Render::AaMode::None;
}

static const char *AaModeToString(Render::AaMode mode)
{
    switch (mode)
    {
    case Render::AaMode::MSAA:
        return "msaa";
    case Render::AaMode::FXAA:
        return "fxaa";
    case Render::AaMode::MSAA_FXAA:
        return "msaa+fxaa";
    default:
        return "none";
    }
}

static Render::TonemapOperator TonemapOperatorFromString(const std::string &str)
{
    if (str == "aces")
        return Render::TonemapOperator::Aces;
    if (str == "reinhard")
        return Render::TonemapOperator::Reinhard;
    return Render::TonemapOperator::AgX;
}

static const char *TonemapOperatorToString(Render::TonemapOperator op)
{
    switch (op)
    {
    case Render::TonemapOperator::Aces:
        return "aces";
    case Render::TonemapOperator::Reinhard:
        return "reinhard";
    default:
        return "agx";
    }
}

static Render::ShadowFilter ShadowFilterFromString(const std::string &str)
{
    if (str == "point")
        return Render::ShadowFilter::Point;
    if (str == "pcf5x5")
        return Render::ShadowFilter::Pcf5x5;
    if (str == "vogel")
        return Render::ShadowFilter::Vogel;
    return Render::ShadowFilter::Pcf3x3;
}

static const char *ShadowFilterToString(Render::ShadowFilter filter)
{
    switch (filter)
    {
    case Render::ShadowFilter::Point:
        return "point";
    case Render::ShadowFilter::Pcf5x5:
        return "pcf5x5";
    case Render::ShadowFilter::Vogel:
        return "vogel";
    default:
        return "pcf3x3";
    }
}

static Render::ShadowPcss ShadowPcssFromString(const std::string &str)
{
    if (str == "sun")
        return Render::ShadowPcss::Sun;
    if (str == "sunAndLocals")
        return Render::ShadowPcss::SunAndLocals;
    return Render::ShadowPcss::Off;
}

static const char *ShadowPcssToString(Render::ShadowPcss pcss)
{
    switch (pcss)
    {
    case Render::ShadowPcss::Sun:
        return "sun";
    case Render::ShadowPcss::SunAndLocals:
        return "sunAndLocals";
    default:
        return "off";
    }
}

static Render::ShadowMapFormat ShadowFormatFromString(const std::string &str)
{
    return str == "d16" ? Render::ShadowMapFormat::D16 : Render::ShadowMapFormat::D32;
}

static const char *ShadowFormatToString(Render::ShadowMapFormat format)
{
    return format == Render::ShadowMapFormat::D16 ? "d16" : "d32";
}

static Audio::SpeakerMode SpeakerModeFromString(const std::string &str)
{
    if (str == "mono")
    {
        return Audio::SpeakerMode::Mono;
    }
    if (str == "surround")
    {
        return Audio::SpeakerMode::Surround;
    }
    return Audio::SpeakerMode::Stereo;
}

static const char *SpeakerModeToString(Audio::SpeakerMode mode)
{
    switch (mode)
    {
    case Audio::SpeakerMode::Mono:
        return "mono";
    case Audio::SpeakerMode::Surround:
        return "surround";
    case Audio::SpeakerMode::Stereo:
    case Audio::SpeakerMode::Count_:
        break;
    }
    return "stereo";
}

/// @brief The player's frame snapping, or nullopt for "game" and anything else
/// the file might hold, which defers to the game's choice.
static std::optional<FrameSnap> FrameSnapFromString(const std::string &str)
{
    if (str == "snapped")
    {
        return FrameSnap::Snapped;
    }
    if (str == "unsnapped")
    {
        return FrameSnap::Unsnapped;
    }
    return std::nullopt;
}

static const char *FrameSnapToString(std::optional<FrameSnap> snap)
{
    if (!snap)
    {
        return "game";
    }
    return *snap == FrameSnap::Unsnapped ? "unsnapped" : "snapped";
}

/// @brief Reads @p key into @p field when the object has it, and leaves the
/// default when it does not.
///
/// A missing key is the normal case — options.json only ever holds what someone
/// changed — so absence is not an error. A key of the wrong type throws, which
/// the caller's handler turns into one warning and a whole-file fallback; that
/// is deliberate, since a file that has been mangled badly enough to have a
/// string where a float goes is not one to trust field by field.
template <typename T> void ReadField(const nlohmann::json &json, const char *key, T &field)
{
    if (const auto entry = json.find(key); entry != json.end())
    {
        field = entry->get<T>();
    }
}

/// @brief The same, for a field stored as a string and mapped by @p parse.
///
/// Each parse function falls back to its own default for an unrecognised
/// string, so a typo costs that one field rather than the file.
template <typename T, typename Parse>
void ReadMapped(const nlohmann::json &json, const char *key, T &field, Parse parse)
{
    if (const auto entry = json.find(key); entry != json.end())
    {
        field = parse(entry->get<std::string>());
    }
}

OptionsConfig OptionsConfig::Defaults(const AppConfig &config)
{
    OptionsConfig defaults;
    defaults.shadows.sun.cascadeCount = config.sunShadowCascades;
    defaults.shadows.sun.maxDistance = config.sunShadowDistance;
    defaults.shadows = Render::Sanitized(defaults.shadows);
    return defaults;
}

OptionsConfig OptionsConfig::FromJsonText(std::string_view text)
{
    return FromJsonText(text, OptionsConfig{});
}

OptionsConfig OptionsConfig::FromJsonText(std::string_view text, const OptionsConfig &defaults)
{
    OptionsConfig cfg = defaults;

    try
    {
        const nlohmann::json json = nlohmann::json::parse(text);

        if (json.contains("antiAliasing"))
        {
            const auto &aa = json.at("antiAliasing");
            if (aa.contains("mode"))
            {
                cfg.aaMode = AaModeFromString(aa.at("mode").get<std::string>());
            }
            if (aa.contains("msaaSamples"))
            {
                const int32_t samples = aa.at("msaaSamples").get<int32_t>();
                if (samples == 2 || samples == 4 || samples == 8)
                {
                    cfg.msaaSamples = samples;
                }
            }
        }

        if (json.contains("toneMap"))
        {
            const auto &tm = json.at("toneMap");
            ReadMapped(tm, "operator", cfg.tonemap.op, TonemapOperatorFromString);
            ReadField(tm, "exposureStops", cfg.tonemap.exposureStops);
            ReadField(tm, "dither", cfg.tonemap.dither);
            // Whatever the file said, the shader only ever sees values in range.
            cfg.tonemap = Render::Sanitized(cfg.tonemap);
        }

        if (json.contains("bloom"))
        {
            ReadField(json.at("bloom"), "enabled", cfg.bloomEnabled);
        }

        if (json.contains("shadows"))
        {
            const auto &sh = json.at("shadows");
            Render::ShadowSettings &shadows = cfg.shadows;
            ReadMapped(sh, "pcss", shadows.pcss, ShadowPcssFromString);
            if (sh.contains("sun"))
            {
                const auto &sun = sh.at("sun");
                ReadField(sun, "enabled", shadows.sun.enabled);
                ReadField(sun, "cascades", shadows.sun.cascadeCount);
                ReadField(sun, "resolution", shadows.sun.resolution);
                ReadMapped(sun, "format", shadows.sun.format, ShadowFormatFromString);
                ReadField(sun, "maxDistance", shadows.sun.maxDistance);
                ReadField(sun, "splitLambda", shadows.sun.splitLambda);
                ReadMapped(sun, "filter", shadows.sun.filter, ShadowFilterFromString);
                ReadField(sun, "depthBiasTexels", shadows.sun.depthBiasTexels);
                ReadField(sun, "slopeBias", shadows.sun.slopeBias);
                ReadField(sun, "normalOffsetTexels", shadows.sun.normalOffsetTexels);
                ReadField(sun, "cascadeBlend", shadows.sun.cascadeBlend);
                if (sun.contains("cadence"))
                {
                    const auto &cadence = sun.at("cadence");
                    ReadField(cadence, "enabled", shadows.sun.cadence.enabled);
                    ReadField(cadence, "shadowStep", shadows.sun.cadence.shadowStep);
                }
            }
            if (sh.contains("local"))
            {
                const auto &local = sh.at("local");
                ReadField(local, "enabled", shadows.local.enabled);
                ReadField(local, "atlasResolution", shadows.local.atlasResolution);
                ReadMapped(local, "format", shadows.local.format, ShadowFormatFromString);
                ReadField(local, "faceResolution", shadows.local.faceResolution);
                ReadMapped(local, "filter", shadows.local.filter, ShadowFilterFromString);
                ReadField(local, "depthBiasTexels", shadows.local.depthBiasTexels);
                ReadField(local, "slopeBias", shadows.local.slopeBias);
                ReadField(local, "normalOffsetTexels", shadows.local.normalOffsetTexels);
                ReadField(local, "sourceRadius", shadows.local.sourceRadius);
                if (local.contains("cache"))
                {
                    const auto &cache = local.at("cache");
                    ReadField(cache, "enabled", shadows.local.cache.enabled);
                    ReadField(cache, "redrawMovingLightsEveryFrame", shadows.local.cache.redrawMovingLightsEveryFrame);
                    ReadField(cache, "updateBudgetFaces", shadows.local.cache.updateBudgetFaces);
                    ReadField(cache, "promoteStillSeconds", shadows.local.cache.promoteStillSeconds);
                    ReadField(cache, "movingLightUpdateDivisor", shadows.local.cache.movingLightUpdateDivisor);
                }
            }
            if (sh.contains("selection"))
            {
                const auto &selection = sh.at("selection");
                ReadField(selection, "capEnabled", shadows.selection.capEnabled);
                ReadField(selection, "capSpot", shadows.selection.capSpot);
                ReadField(selection, "capPoint", shadows.selection.capPoint);
                ReadField(selection, "capHysteresis", shadows.selection.capHysteresis);
                ReadField(selection, "classHysteresis", shadows.selection.classHysteresis);
            }
            // Whatever the file said, nothing downstream sees an out-of-range
            // value — and here that is a texture allocation, not only a shader.
            shadows = Render::Sanitized(shadows);
        }

        if (json.contains("environment"))
        {
            const auto &environment = json.at("environment");
            ReadField(environment, "enabled", cfg.environment.enabled);
            ReadField(environment, "resolution", cfg.environment.resolution);
            ReadField(environment, "samples", cfg.environment.sampleCount);
            ReadField(environment, "rebakeDegrees", cfg.environment.rebakeDegrees);
            cfg.environment = Render::Sanitized(cfg.environment);
        }

        if (json.contains("ambientOcclusion"))
        {
            const auto &occlusion = json.at("ambientOcclusion");
            ReadField(occlusion, "enabled", cfg.ambientOcclusion.enabled);
            ReadField(occlusion, "samples", cfg.ambientOcclusion.sampleCount);
            ReadField(occlusion, "radius", cfg.ambientOcclusion.radius);
            ReadField(occlusion, "strength", cfg.ambientOcclusion.strength);
            cfg.ambientOcclusion = Render::Sanitized(cfg.ambientOcclusion);
        }

        // Present means chosen, as with the tap interval.
        if (json.contains("fog") && json.at("fog").contains("enabled"))
        {
            cfg.fogEnabled = json.at("fog").at("enabled").get<bool>();
        }

        if (json.contains("impostors"))
        {
            ReadField(json.at("impostors"), "photoSize", cfg.impostors.photoSize);
            cfg.impostors = Render::Sanitized(cfg.impostors);
        }

        if (json.contains("sway"))
        {
            ReadField(json.at("sway"), "radius", cfg.sway.radius);
            cfg.sway = Render::Sanitized(cfg.sway);
        }

        if (json.contains("clouds"))
        {
            const auto &clouds = json.at("clouds");
            ReadField(clouds, "resolution", cfg.clouds.resolution);
            ReadField(clouds, "steps", cfg.clouds.steps);
            cfg.clouds = Render::Sanitized(cfg.clouds);
            // Present means chosen, as with the fog.
            if (clouds.contains("enabled"))
            {
                cfg.cloudsEnabled = clouds.at("enabled").get<bool>();
            }
        }

        // Present means chosen, as with the fog.
        if (json.contains("water") && json.at("water").contains("enabled"))
        {
            cfg.waterEnabled = json.at("water").at("enabled").get<bool>();
        }

        if (json.contains("window"))
        {
            const auto &window = json.at("window");
            // Present means chosen. A size absent here is not "0" or "default"
            // written out — it is the player never having picked one, which is
            // what lets the shipped default keep moving under them.
            if (window.contains("width"))
            {
                cfg.width = window.at("width").get<int32_t>();
            }
            if (window.contains("height"))
            {
                cfg.height = window.at("height").get<int32_t>();
            }
        }

        // Present means chosen, as with the window size.
        if (json.contains("controls") && json.at("controls").contains("multiTapSeconds"))
        {
            cfg.multiTapSeconds = json.at("controls").at("multiTapSeconds").get<double>();
        }

        if (json.contains("audio"))
        {
            ReadMapped(json.at("audio"), "speakers", cfg.speakers, SpeakerModeFromString);
        }

        // Present means chosen: a bus the file does not name plays at the game's volume.
        if (json.contains("audio") && json.at("audio").contains("volumes"))
        {
            const nlohmann::json &volumes = json.at("audio").at("volumes");
            for (nlohmann::json::const_iterator entry = volumes.begin(); entry != volumes.end(); ++entry)
            {
                cfg.busVolumes[entry.key()] = entry.value().get<float>();
            }
        }

        if (json.contains("input"))
        {
            // Through the registry rather than by hand: the bindings are a
            // reflected type, and a second reader here would be a second schema
            // to keep in step with config/input.json.
            const Core::Reflect::AssetTypeMeta *meta =
                Core::Reflect::AssetTypeRegistry::Instance().Find(std::type_index(typeid(Window::InputBindings)));
            if (meta != nullptr)
            {
                meta->deserialize(json.at("input"), &cfg.bindings);
            }
        }

        if (json.contains("frameSync"))
        {
            const auto &fs = json.at("frameSync");
            if (fs.contains("mode"))
            {
                cfg.frameSync =
                    (fs.at("mode").get<std::string>() == "fpsLimit") ? FrameSyncMode::FpsLimit : FrameSyncMode::VSync;
            }
            if (fs.contains("fpsLimit"))
            {
                // Accept only the -1 (unlimited) sentinel or a positive cap that
                // fits an int16 — reject 0 and out-of-range junk, keeping the default.
                const int32_t limit = fs.at("fpsLimit").get<int32_t>();
                if (limit == -1 || (limit > 0 && limit <= INT16_MAX))
                {
                    cfg.fpsLimit = static_cast<std::int16_t>(limit);
                }
            }
            if (fs.contains("snap"))
            {
                cfg.frameSnap = FrameSnapFromString(fs.at("snap").get<std::string>());
            }
        }
    }
    catch (const nlohmann::json::exception &e)
    {
        Core::Log::Warn("Failed to parse options.json: {} - using defaults.", e.what());
    }

    return cfg;
}

OptionsConfig OptionsConfig::LoadFromJson(const OptionsConfig &defaults)
{
    // options.json is per-user writable state, so it lives under the user root
    // (see SaveToJson), not the read-only asset root.
    const std::expected<std::string, Core::AssetError> text = Core::AssetSystem::ReadUserText("options.json");
    if (text && !nlohmann::json::accept(*text))
    {
        return FromJsonText(*text, defaults);
    }
    const OptionsConfig options = text ? FromJsonText(*text, defaults) : defaults;

    // Written back whenever it would read differently, so the file is there to
    // edit, with every setting in it, from the first launch on.
    if (!text || *text != options.ToJsonText())
    {
        options.SaveToJson();
    }
    return options;
}

namespace
{
/// @brief Every setting in @p options, defaults included.
nlohmann::json FullJson(const OptionsConfig &options);

/// Decimal places a saved float keeps. Finer than any slider can be set by hand,
/// and coarse enough that dragging one back to its default lands on it.
constexpr double kSavedFloatScale = 1e4;

/// @brief @p json with every floating-point number rounded to
/// kSavedFloatScale, recursively.
nlohmann::json RoundFloats(nlohmann::json json)
{
    if (json.is_number_float())
    {
        return std::round(json.get<double>() * kSavedFloatScale) / kSavedFloatScale;
    }
    if (json.is_structured())
    {
        for (nlohmann::json &child : json)
        {
            child = RoundFloats(std::move(child));
        }
    }
    return json;
}

} // namespace

std::string OptionsConfig::ToJsonText() const
{
    // Every setting, so the file shows each one there is to change.
    return RoundFloats(FullJson(*this)).dump(4);
}

namespace
{
nlohmann::json FullJson(const OptionsConfig &options)
{
    const Render::AaMode aaMode = options.aaMode;
    const int32_t msaaSamples = options.msaaSamples;
    const Render::TonemapSettings &tonemap = options.tonemap;
    const Render::ShadowSettings &shadows = options.shadows;
    const Render::EnvironmentSettings &environment = options.environment;
    const Render::SsaoSettings &ambientOcclusion = options.ambientOcclusion;
    const FrameSyncMode frameSync = options.frameSync;
    const std::int16_t fpsLimit = options.fpsLimit;

    nlohmann::json json;
    json["antiAliasing"]["mode"] = AaModeToString(aaMode);
    json["antiAliasing"]["msaaSamples"] = msaaSamples;
    json["toneMap"]["operator"] = TonemapOperatorToString(tonemap.op);
    json["toneMap"]["exposureStops"] = tonemap.exposureStops;
    json["toneMap"]["dither"] = tonemap.dither;
    json["bloom"]["enabled"] = options.bloomEnabled;

    json["shadows"]["pcss"] = ShadowPcssToString(shadows.pcss);

    nlohmann::json &sun = json["shadows"]["sun"];
    sun["enabled"] = shadows.sun.enabled;
    sun["cascades"] = shadows.sun.cascadeCount;
    sun["resolution"] = shadows.sun.resolution;
    sun["format"] = ShadowFormatToString(shadows.sun.format);
    sun["maxDistance"] = shadows.sun.maxDistance;
    sun["splitLambda"] = shadows.sun.splitLambda;
    sun["filter"] = ShadowFilterToString(shadows.sun.filter);
    sun["depthBiasTexels"] = shadows.sun.depthBiasTexels;
    sun["slopeBias"] = shadows.sun.slopeBias;
    sun["normalOffsetTexels"] = shadows.sun.normalOffsetTexels;
    sun["cascadeBlend"] = shadows.sun.cascadeBlend;
    sun["cadence"]["enabled"] = shadows.sun.cadence.enabled;
    sun["cadence"]["shadowStep"] = shadows.sun.cadence.shadowStep;

    nlohmann::json &local = json["shadows"]["local"];
    local["enabled"] = shadows.local.enabled;
    local["atlasResolution"] = shadows.local.atlasResolution;
    local["format"] = ShadowFormatToString(shadows.local.format);
    local["faceResolution"] = shadows.local.faceResolution;
    local["filter"] = ShadowFilterToString(shadows.local.filter);
    local["depthBiasTexels"] = shadows.local.depthBiasTexels;
    local["slopeBias"] = shadows.local.slopeBias;
    local["normalOffsetTexels"] = shadows.local.normalOffsetTexels;
    local["sourceRadius"] = shadows.local.sourceRadius;

    nlohmann::json &cache = json["shadows"]["local"]["cache"];
    cache["enabled"] = shadows.local.cache.enabled;
    cache["redrawMovingLightsEveryFrame"] = shadows.local.cache.redrawMovingLightsEveryFrame;
    cache["updateBudgetFaces"] = shadows.local.cache.updateBudgetFaces;
    cache["promoteStillSeconds"] = shadows.local.cache.promoteStillSeconds;
    cache["movingLightUpdateDivisor"] = shadows.local.cache.movingLightUpdateDivisor;

    nlohmann::json &selection = json["shadows"]["selection"];
    selection["capEnabled"] = shadows.selection.capEnabled;
    selection["capSpot"] = shadows.selection.capSpot;
    selection["capPoint"] = shadows.selection.capPoint;
    selection["capHysteresis"] = shadows.selection.capHysteresis;
    selection["classHysteresis"] = shadows.selection.classHysteresis;

    nlohmann::json &probe = json["environment"];
    probe["enabled"] = environment.enabled;
    probe["resolution"] = environment.resolution;
    probe["samples"] = environment.sampleCount;
    probe["rebakeDegrees"] = environment.rebakeDegrees;

    nlohmann::json &occlusion = json["ambientOcclusion"];
    occlusion["enabled"] = ambientOcclusion.enabled;
    occlusion["samples"] = ambientOcclusion.sampleCount;
    occlusion["radius"] = ambientOcclusion.radius;
    occlusion["strength"] = ambientOcclusion.strength;

    json["impostors"]["photoSize"] = options.impostors.photoSize;
    json["sway"]["radius"] = options.sway.radius;

    nlohmann::json &clouds = json["clouds"];
    clouds["resolution"] = options.clouds.resolution;
    clouds["steps"] = options.clouds.steps;
    if (options.cloudsEnabled)
    {
        clouds["enabled"] = *options.cloudsEnabled;
    }

    json["frameSync"]["mode"] = (frameSync == FrameSyncMode::FpsLimit) ? "fpsLimit" : "vsync";
    json["frameSync"]["fpsLimit"] = fpsLimit;

    // Written even when unset, as "game", so the file lists the setting for a
    // player to find.
    json["frameSync"]["snap"] = FrameSnapToString(options.frameSnap);

    // Guarded because there is nothing to write when the player has chosen no
    // size. Absence is the meaning here: no size stored is what lets the game's
    // own size keep moving under the player.
    if (options.width)
    {
        json["window"]["width"] = *options.width;
    }
    if (options.height)
    {
        json["window"]["height"] = *options.height;
    }

    if (options.multiTapSeconds)
    {
        json["controls"]["multiTapSeconds"] = *options.multiTapSeconds;
    }

    if (options.fogEnabled)
    {
        json["fog"]["enabled"] = *options.fogEnabled;
    }

    if (options.waterEnabled)
    {
        json["water"]["enabled"] = *options.waterEnabled;
    }

    json["audio"]["speakers"] = SpeakerModeToString(options.speakers);

    // Only a volume the player set: every other bus follows the game's own
    // volume for it.
    nlohmann::json &volumes = json["audio"]["volumes"];
    volumes = nlohmann::json::object();
    for (const std::pair<const std::string, float> &entry : options.busVolumes)
    {
        volumes[entry.first] = entry.second;
    }

    // Same: nothing rebound is nothing to write.
    if (!options.bindings.actions.empty())
    {
        const Core::Reflect::AssetTypeMeta *meta =
            Core::Reflect::AssetTypeRegistry::Instance().Find(std::type_index(typeid(Window::InputBindings)));
        if (meta != nullptr)
        {
            json["input"] = meta->serialize(&options.bindings);
        }
    }

    return json;
}
} // namespace

void OptionsConfig::SaveToJson() const
{
    const std::expected<void, Core::AssetError> result = Core::AssetSystem::WriteText("options.json", ToJsonText());
    if (!result)
    {
        Core::Log::Warn("Could not write options.json ({}).", Core::ToString(result.error()));
    }
}

} // namespace Assisi::App