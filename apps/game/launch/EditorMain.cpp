/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
/// @file EditorMain.cpp
/// @brief The GameEditor entry point — a thin consumer of the editor library.
///
/// The editor itself lives in modules/Editor (Assisi::Editor::EditorApp); this
/// executable parses arguments, builds an EditorConfig, and runs it. It shares
/// GameLib — the game's systems, the headless ServerApp, the argument parsers —
/// with the Game target, and adds the editor on top.
///
/// Every authoring and development verb lives here rather than in the game: a
/// level path, the capture harness, the networking roles. The editor is a
/// library rather than its own executable because reflection registers per final
/// binary, so an editor that did not link the game's code could not inspect the
/// components that code declares.

#include "LaunchArgs.hpp"
#include "ServerApp.hpp"

#include <Assisi/Editor/EditorApp.hpp>
#include <Assisi/Editor/SourceAssets.hpp>

#include <Assisi/App/CrashReporter.hpp>
#include <Assisi/App/PerfCapture.hpp>
#include <Assisi/Core/AssetDatabase.hpp>
#include <Assisi/Core/AssetSystem.hpp>
#include <Assisi/Core/ConfigReader.hpp>
#include <Assisi/Core/EventCatalog.hpp>
#include <Assisi/Core/Logger.hpp>
#include <Assisi/Mondrian/FontReader.hpp>
#include <Assisi/Mondrian/Import/FontImport.hpp>
#include <Assisi/Mondrian/Import/ScreenCompiler.hpp>
#include <Assisi/Mondrian/Import/ScreenRules.hpp>
#include <Assisi/Mondrian/Import/SpriteSheetCompiler.hpp>
#include <Assisi/Mondrian/Import/StringTableCompiler.hpp>
#include <Assisi/Mondrian/Import/ThemeCompiler.hpp>
#include <Assisi/Mondrian/ScreenBlob.hpp>
#include <Assisi/Mondrian/ScreenReader.hpp>
#include <Assisi/Mondrian/Sprite.hpp>
#include <Assisi/Mondrian/SpriteSheetReader.hpp>
#include <Assisi/Mondrian/StringTable.hpp>
#include <Assisi/Mondrian/StringTableReader.hpp>
#include <Assisi/Mondrian/Theme.hpp>
#include <Assisi/Mondrian/ThemeReader.hpp>
#include <Assisi/Mondrian/UiConfig.hpp>
#include <Assisi/Runtime/SceneSerializer.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
constexpr const char *kUsage = "Usage: " EXECUTABLE_NAME " [options]\n"
                               "  -l, --load-level <lvl>  virtual path of a level to open at startup,\n"
                               "                          e.g. levels/Materials.alvl\n"
                               "  --no-editor-visuals     don't build the renderer's editor overlay passes\n"
                               "                          (selection outline, entity icons, wireframes) -\n"
                               "                          runs the render path a Game build gets\n"
                               "  --server                run headless: no window, renderer, input or debug\n"
                               "                          UI - just the fixed-step simulation (see ServerApp)\n"
                               "  --host [port]           --server + replicate to clients (default port 27015)\n"
                               "  --connect <addr[:port]> join a host and mirror its world. Headless by\n"
                               "                          default; with --pie-client it is a windowed editor\n"
                               "  --pie-client            play-in-editor client: a windowed editor that joins\n"
                               "                          --connect at startup and writes nothing the editor\n"
                               "                          that spawned it also owns. Launched by \"Host + N\"\n"
                               "  --name <text>           --host only: the session's name in a LAN browse\n"
                               "                          (default \"Assisi server\")\n"
                               "  --max-players <n>       --host only: the most players who can join\n"
                               "                          (default 8)\n"
                               "  --password <text>       --host: let in only those who send it;\n"
                               "                          --connect: send it to the host\n"
                               "  --spawn <n>             --host only: spawn n moving replicated entities\n"
                               "  --ticks <n>             --server only: stop after n fixed ticks (0 = run\n"
                               "                          until interrupted, the default)\n"
                               "  --verbosity <level>     lowest level to log: trace, debug, info, warn,\n"
                               "                          error, fatal (default trace; info in a shipping\n"
                               "                          build)\n"
                               "  --gpu-cull              start with the GPU-driven cull path on (off by\n"
                               "                          default; the CPU path is the reference)\n"
                               "  --vulkan-validation     check the device with the Vulkan validation layer,\n"
                               "                          synchronisation checks included, in any build;\n"
                               "                          exit with a failure on any error it reports\n"
                               "  -h, --help              show this help and exit\n"
                               "\n"
                               " performance capture - run a scene, print medians, exit:\n"
                               "  --capture [frames]      measure this many frames and exit (default 600;\n"
                               "                          the protocol asks for at least 500). Snaps to the\n"
                               "                          level's active Camera, turns pacing off and\n"
                               "                          per-pass GPU timers on, and renders undecorated\n"
                               "                          so the framebuffer is exactly the size asked for\n"
                               "  --capture-warmup <n>    frames to discard first (default 120), covering\n"
                               "                          pipeline compilation and first-use uploads\n"
                               "  --capture-size <WxH>    resolution to render at, e.g. 2560x1440 or\n"
                               "                          1920x1080. Defaults to the configured window size\n"
                               "  --capture-out <path>    write the JSON report here as well as the log\n"
                               "  --capture-image <path>  write a PNG of the frame after the last measured\n"
                               "                          one, without the debug UI. Alone, it measures one\n"
                               "                          frame after the warm-up\n"
                               "  --capture-camera <ex,ey,ez,tx,ty,tz>\n"
                               "                          stand the camera at e looking at t, instead of the\n"
                               "                          level's active Camera\n"
                               "  --capture-options <path> run with this options file instead of the\n"
                               "                          user's options.json, which is left untouched\n"
                               "  --capture-passes        also time each pass separately. OFF by default:\n"
                               "                          per-pass timers force render-pass breaks, so a\n"
                               "                          run with them on measures a frame that differs\n"
                               "                          from the one that ships. Publish the default;\n"
                               "                          use this to find which pass moved\n"
                               "  --capture-golden <dir>  compare --capture-image's picture with the one\n"
                               "                          accepted for this level on this GPU, in\n"
                               "                          <dir>/<GPU>/<level>.png, and fail if they differ;\n"
                               "                          a diff picture is written beside the image. With\n"
                               "                          none there yet, or ASSISI_ACCEPT_GOLDEN=1 set,\n"
                               "                          the picture is accepted instead\n"
                               "\n"
                               "  e.g. " EXECUTABLE_NAME " -l levels/PerfBlank.alvl --capture 600 \\\n"
                               "                         --capture-size 2560x1440 --capture-out blank-1440p.json\n";

/// The default frame count for --capture, which is the measurement protocol's
/// own figure rather than a number picked here.
constexpr int32_t kDefaultCaptureFrames = 600;

/// The port --host binds when the flag names none.
constexpr std::uint16_t kDefaultHostPort = 27015;

/// What argv resolved to, plus whether main should stop before starting.
///
/// Ordered widest member first, so the aggregate carries no interior padding.
struct EditorArgs
{
    Assisi::App::PerfCaptureConfig capture;
    Game::ServerOptions serverOptions;
    std::string startupLevel;
    bool editorVisuals = true;
    bool server = false;
    bool pieClient = false;
    bool gpuCulling = false;
    bool vulkanValidation = false;
    bool shouldExit = false;
};

/// Reads the value that follows @p flag, reporting a missing one by name.
bool TakeValue(int32_t argc, char **argv, int32_t &i, const char *flag, std::string_view &out)
{
    if (i + 1 >= argc)
    {
        std::fprintf(stderr, "%s requires a value\n\n%s", flag, kUsage);
        return false;
    }
    out = argv[++i];
    return true;
}

/// Reports a value the parser refused, naming the flag it belonged to.
void ReportBadValue(const char *flag, std::string_view value, const char *expected)
{
    std::fprintf(stderr, "%s expects %s, got '%.*s'\n\n%s", flag, expected, static_cast<int>(value.size()),
                 value.data(), kUsage);
}

/// The capture flags. Split from the rest so neither half is a wall: this one is
/// the measurement harness, and everything in it is inert in an ordinary run.
///
/// @return true when @p arg was a capture flag and was handled; @p ok carries
/// whether it parsed.
bool ParseCaptureArg(std::string_view arg, int32_t argc, char **argv, int32_t &i,
                     Assisi::App::PerfCaptureConfig &capture, bool &ok)
{
    ok = true;
    std::string_view value;

    if (arg == "--capture")
    {
        // The frame count is optional, like --host's port, so the common case is
        // just "--capture".
        capture.frames = kDefaultCaptureFrames;
        if (i + 1 < argc && argv[i + 1][0] != '-')
        {
            value = argv[++i];
            if (!Game::ParsePositive(value, capture.frames))
            {
                ReportBadValue("--capture", value, "a positive integer");
                ok = false;
            }
        }
        return true;
    }
    if (arg == "--capture-warmup")
    {
        ok = TakeValue(argc, argv, i, "--capture-warmup", value) && Game::ParsePositive(value, capture.warmupFrames);
        if (!ok && !value.empty())
        {
            ReportBadValue("--capture-warmup", value, "a positive integer");
        }
        return true;
    }
    if (arg == "--capture-size")
    {
        ok = TakeValue(argc, argv, i, "--capture-size", value) &&
             Game::ParseResolution(value, capture.width, capture.height);
        if (!ok && !value.empty())
        {
            ReportBadValue("--capture-size", value, "<width>x<height>, e.g. 2560x1440");
        }
        return true;
    }
    if (arg == "--capture-camera")
    {
        ok = TakeValue(argc, argv, i, "--capture-camera", value) &&
             Game::ParseCameraPose(value, capture.cameraEye, capture.cameraTarget);
        if (!ok && !value.empty())
        {
            ReportBadValue("--capture-camera", value, "ex,ey,ez,tx,ty,tz");
        }
        capture.hasCameraPose = ok;
        return true;
    }
    if (arg == "--capture-passes")
    {
        capture.perPassTiming = true;
        return true;
    }
    if (arg == "--capture-out")
    {
        ok = TakeValue(argc, argv, i, "--capture-out", value);
        if (ok)
        {
            capture.outputPath = std::string(value);
        }
        return true;
    }
    if (arg == "--capture-image")
    {
        ok = TakeValue(argc, argv, i, "--capture-image", value);
        if (ok)
        {
            capture.imagePath = std::string(value);
        }
        return true;
    }
    if (arg == "--capture-options")
    {
        ok = TakeValue(argc, argv, i, "--capture-options", value);
        if (ok)
        {
            capture.optionsPath = std::string(value);
        }
        return true;
    }
    if (arg == "--capture-golden")
    {
        ok = TakeValue(argc, argv, i, "--capture-golden", value);
        if (ok)
        {
            capture.goldenDirectory = std::string(value);
        }
        return true;
    }

    return false;
}

/// The networking and headless roles, for the same reason the captures are
/// separate: they are one subject, and a reader after the host port does not
/// want to walk past the capture harness to reach it.
bool ParseSessionArg(std::string_view arg, int32_t argc, char **argv, int32_t &i, EditorArgs &out, bool &ok)
{
    ok = true;
    std::string_view value;

    if (arg == "--server")
    {
        out.server = true;
        return true;
    }
    if (arg == "--pie-client")
    {
        out.pieClient = true;
        return true;
    }
    if (arg == "--host")
    {
        out.server = true;
        out.serverOptions.role = Game::ServerRole::Host;
        // The port is optional, so only consume the next argument when it does
        // not look like another flag.
        if (i + 1 < argc && argv[i + 1][0] != '-')
        {
            value = argv[++i];
            std::string address;
            std::uint16_t port = kDefaultHostPort;
            if (!Game::ParseAddress(std::string(":").append(value), address, port))
            {
                ReportBadValue("--host", value, "a port in 1-65535");
                ok = false;
                return true;
            }
            out.serverOptions.port = port;
        }
        return true;
    }
    if (arg == "--connect")
    {
        out.serverOptions.role = Game::ServerRole::Client;
        ok = TakeValue(argc, argv, i, "--connect", value) &&
             Game::ParseAddress(value, out.serverOptions.address, out.serverOptions.port);
        if (!ok && !value.empty())
        {
            ReportBadValue("--connect", value, "addr, addr:port or :port");
        }
        return true;
    }
    if (arg == "--name")
    {
        ok = TakeValue(argc, argv, i, "--name", value);
        out.serverOptions.name = std::string(value);
        return true;
    }
    if (arg == "--password")
    {
        ok = TakeValue(argc, argv, i, "--password", value);
        out.serverOptions.password = std::string(value);
        return true;
    }
    if (arg == "--max-players")
    {
        int32_t players = 0;
        ok = TakeValue(argc, argv, i, "--max-players", value) && Game::ParsePositive(value, players);
        if (!ok && !value.empty())
        {
            ReportBadValue("--max-players", value, "a positive integer");
        }
        out.serverOptions.maxPlayers = static_cast<std::uint32_t>(players);
        return true;
    }
    if (arg == "--spawn")
    {
        int32_t count = 0;
        ok = TakeValue(argc, argv, i, "--spawn", value) && Game::ParsePositive(value, count);
        if (!ok && !value.empty())
        {
            ReportBadValue("--spawn", value, "a positive integer");
        }
        out.serverOptions.spawnCount = static_cast<std::uint32_t>(count);
        return true;
    }
    if (arg == "--ticks")
    {
        int32_t ticks = 0;
        ok = TakeValue(argc, argv, i, "--ticks", value) && Game::ParsePositive(value, ticks);
        if (!ok && !value.empty())
        {
            ReportBadValue("--ticks", value, "a positive integer");
        }
        out.serverOptions.tickLimit = static_cast<std::uint64_t>(ticks);
        return true;
    }

    return false;
}

/// Parses argv into @p out. Returns false with a message printed when the
/// arguments are malformed; sets shouldExit when --help was handled, which is a
/// clean early exit rather than an error.
bool ParseArgs(int32_t argc, char **argv, EditorArgs &out)
{
    for (int32_t i = 1; i < argc; ++i)
    {
        const std::string_view arg = argv[i];
        std::string_view value;
        bool ok = true;

        if (arg == "-h" || arg == "--help")
        {
            std::fputs(kUsage, stdout);
            out.shouldExit = true;
            return true;
        }

        if (ParseCaptureArg(arg, argc, argv, i, out.capture, ok) || ParseSessionArg(arg, argc, argv, i, out, ok))
        {
            if (!ok)
            {
                return false;
            }
            continue;
        }

        if (arg == "-l" || arg == "--load-level")
        {
            if (!TakeValue(argc, argv, i, "--load-level", value))
            {
                return false;
            }
            out.startupLevel = std::string(value);
        }
        else if (arg == "--no-editor-visuals")
        {
            out.editorVisuals = false;
        }
        else if (arg == "--gpu-cull")
        {
            out.gpuCulling = true;
        }
        else if (arg == "--vulkan-validation")
        {
            out.vulkanValidation = true;
        }
        else if (arg == "--verbosity")
        {
            if (!TakeValue(argc, argv, i, "--verbosity", value))
            {
                return false;
            }
            const std::optional<Assisi::Core::LogLevel> level = Assisi::Core::ParseLogLevel(value);
            if (!level)
            {
                std::fprintf(stderr, "--verbosity: '%.*s' is not a level name. Valid names are:",
                             static_cast<int>(value.size()), value.data());
                for (const std::string_view name : Assisi::Core::LogLevelNames())
                {
                    std::fprintf(stderr, " %.*s", static_cast<int>(name.size()), name.data());
                }
                std::fprintf(stderr, "\n\n%s", kUsage);
                return false;
            }
            // Applied here rather than stored: this runs before the Application
            // exists, so it takes effect for every line the engine emits,
            // including the ones from bring-up.
            Assisi::Core::GetLogger().SetMinLevel(*level);
        }
        else
        {
            std::fprintf(stderr, "Unknown argument '%.*s'\n\n%s", static_cast<int>(arg.size()), arg.data(), kUsage);
            return false;
        }
    }
    return true;
}

/// A source file's text, by asset path: the libraries a screen imports, the
/// string tables and the UI settings.
std::expected<std::string, std::string> ReadSourceText(std::string_view vpath)
{
    std::expected<std::string, Assisi::Core::AssetError> source = Assisi::Core::AssetSystem::ReadText(vpath);
    if (!source)
    {
        return std::unexpected(std::string{"there is no such file in the asset tree"});
    }
    return std::move(*source);
}

/// Compiles the string table at @p vpath and reads the bytes back, as the cook
/// would, so a table that would fail the cook fails here too.
std::expected<Assisi::Mondrian::StringTable, Assisi::Mondrian::StringTableReadError> CompileSourceStringTable(
    std::string_view vpath)
{
    const std::expected<std::string, Assisi::Core::AssetError> text = Assisi::Core::AssetSystem::ReadText(vpath);
    if (!text)
    {
        return std::unexpected(Assisi::Mondrian::StringTableReadError::Missing);
    }
    const std::expected<Assisi::Mondrian::UiConfig, Assisi::Mondrian::Import::MarkupError> settings =
        Assisi::Mondrian::Import::LoadUiConfig(&ReadSourceText);
    const std::expected<std::vector<std::byte>, Assisi::Mondrian::Import::MarkupError> cooked =
        Assisi::Mondrian::Import::CompileStringTableText(
            *text, Assisi::Mondrian::Import::EmptyTextFor(settings.value_or(Assisi::Mondrian::UiConfig{})));
    if (!cooked)
    {
        Assisi::Core::Log::Error("Editor: '{}' {}:{}: {}", vpath, cooked.error().line, cooked.error().column,
                                 cooked.error().message);
        return std::unexpected(Assisi::Mondrian::StringTableReadError::Invalid);
    }
    std::expected<Assisi::Mondrian::StringTable, Assisi::Mondrian::CookedStringTableError> table =
        Assisi::Mondrian::ReadCookedStringTable(*cooked);
    if (!table)
    {
        return std::unexpected(Assisi::Mondrian::StringTableReadError::Invalid);
    }
    return std::move(*table);
}

/// Compiles the screen file at @p vpath and reads the bytes back.
///
/// The compile and the read are the same two calls the cook makes, in the same
/// order, which is what stops the editor from becoming a second, more forgiving
/// way to load a screen.
std::expected<Assisi::Mondrian::ScreenDocument, Assisi::Mondrian::ScreenReadError> CompileSourceScreen(
    std::string_view vpath)
{
    const std::expected<std::string, Assisi::Core::AssetError> text = Assisi::Core::AssetSystem::ReadText(vpath);
    if (!text)
    {
        return std::unexpected(Assisi::Mondrian::ScreenReadError::Missing);
    }

    const Assisi::Mondrian::Import::SourceReader read = &ReadSourceText;
    const std::expected<Assisi::Mondrian::Import::ScreenRules, Assisi::Mondrian::Import::MarkupError> rules =
        Assisi::Mondrian::Import::LoadScreenRules(read);
    if (!rules)
    {
        Assisi::Core::Log::Error("Editor: '{}' {}:{}: {}", rules.error().file, rules.error().line, rules.error().column,
                                 rules.error().message);
        return std::unexpected(Assisi::Mondrian::ScreenReadError::Invalid);
    }
    const std::expected<std::vector<std::byte>, Assisi::Mondrian::Import::MarkupError> cooked =
        Assisi::Mondrian::Import::CompileScreenText(*text, Assisi::Core::EventCatalog::Instance(), read, *rules);
    if (!cooked)
    {
        // An error inside a library the screen imports names that file.
        const std::string_view file = cooked.error().file.empty() ? vpath : std::string_view{cooked.error().file};
        Assisi::Core::Log::Error("Editor: '{}' {}:{}: {}", file, cooked.error().line, cooked.error().column,
                                 cooked.error().message);
        return std::unexpected(Assisi::Mondrian::ScreenReadError::Invalid);
    }

    std::expected<Assisi::Mondrian::ScreenDocument, Assisi::Mondrian::CookedScreenError> document =
        Assisi::Mondrian::ReadCookedScreen(*cooked);
    if (!document)
    {
        return std::unexpected(Assisi::Mondrian::ScreenReadError::Invalid);
    }
    return std::move(*document);
}

/// Compiles the theme at @p vpath and reads the bytes back, as the cook would,
/// so a theme that would fail the cook fails here too.
std::expected<Assisi::Mondrian::ThemeDocument, Assisi::Mondrian::ThemeReadError> CompileSourceTheme(
    std::string_view vpath)
{
    const std::expected<std::string, Assisi::Core::AssetError> text = Assisi::Core::AssetSystem::ReadText(vpath);
    if (!text)
    {
        return std::unexpected(Assisi::Mondrian::ThemeReadError::Missing);
    }
    const std::expected<std::vector<std::byte>, Assisi::Mondrian::Import::MarkupError> cooked =
        Assisi::Mondrian::Import::CompileThemeText(*text);
    if (!cooked)
    {
        Assisi::Core::Log::Error("Editor: '{}' {}:{}: {}", vpath, cooked.error().line, cooked.error().column,
                                 cooked.error().message);
        return std::unexpected(Assisi::Mondrian::ThemeReadError::Invalid);
    }
    std::expected<Assisi::Mondrian::ThemeDocument, Assisi::Mondrian::CookedThemeError> theme =
        Assisi::Mondrian::ReadCookedTheme(*cooked);
    if (!theme)
    {
        return std::unexpected(Assisi::Mondrian::ThemeReadError::Invalid);
    }
    return std::move(*theme);
}

/// Compiles the sprite sheet at @p vpath and reads the bytes back, as the cook
/// would, so a sheet that would fail the cook fails here too.
std::expected<Assisi::Mondrian::SpriteSheetDocument, Assisi::Mondrian::SpriteSheetReadError>
CompileSourceSpriteSheet(std::string_view vpath)
{
    const std::expected<std::string, Assisi::Core::AssetError> text = Assisi::Core::AssetSystem::ReadText(vpath);
    if (!text)
    {
        return std::unexpected(Assisi::Mondrian::SpriteSheetReadError::Missing);
    }
    const std::expected<std::vector<std::byte>, Assisi::Mondrian::Import::MarkupError> cooked =
        Assisi::Mondrian::Import::CompileSpriteSheetText(*text, &ReadSourceText);
    if (!cooked)
    {
        Assisi::Core::Log::Error("Editor: '{}' {}:{}: {}", vpath, cooked.error().line, cooked.error().column,
                                 cooked.error().message);
        return std::unexpected(Assisi::Mondrian::SpriteSheetReadError::Invalid);
    }
    std::expected<Assisi::Mondrian::SpriteSheetDocument, Assisi::Mondrian::CookedSpriteSheetError> sheet =
        Assisi::Mondrian::ReadCookedSpriteSheet(*cooked);
    if (!sheet)
    {
        return std::unexpected(Assisi::Mondrian::SpriteSheetReadError::Invalid);
    }
    return std::move(*sheet);
}

/// The source file an asset id names: what the dedicated server reads a
/// collision model from, and where a screen a component names is compiled
/// from. Its asset index is built on the first read, since the asset root is
/// only known once the process has initialised, and read-only, since the
/// editor may share the tree.
std::optional<std::string> SourceAssetPath(Assisi::Core::AssetId id)
{
    static Assisi::Core::AssetDatabase database;
    static std::once_flag built;
    std::call_once(built, [] { (void)database.Rebuild(Assisi::Core::RebuildMode::ReadOnly); });
    return database.PathFor(id);
}

/// The screen @p id names, compiled from its source file as one named by its
/// path is.
std::expected<Assisi::Mondrian::ScreenDocument, Assisi::Mondrian::ScreenReadError> CompileSourceScreenById(
    Assisi::Core::AssetId id)
{
    const std::optional<std::string> vpath = SourceAssetPath(id);
    if (!vpath)
    {
        Assisi::Core::Log::Error("Editor: no file in the asset tree is the screen {}.", id.ToString());
        return std::unexpected(Assisi::Mondrian::ScreenReadError::Missing);
    }
    return CompileSourceScreen(*vpath);
}

} // namespace

int main(int argc, char **argv)
{
    // The editor works on the source tree, so levels, blueprints and configs are
    // read as the JSON an author saves, and fonts are rasterised from the
    // description and font file an author edits. Installed before anything could
    // load one.
    (void)Assisi::Runtime::SceneSerializer::SetDocumentReader(&Assisi::Runtime::SceneSerializer::ReadTextDocument);
    (void)Assisi::Core::SetConfigReader(&Assisi::Core::ReadTextConfig);
    (void)Assisi::Mondrian::SetFontReader(&Assisi::Mondrian::Import::ReadSourceFont);
    // Screens are the one asset the editor does not read a second way. It
    // compiles the source to the same bytes the cook would write and reads
    // those, so what an author sees is what a player gets, and a file that
    // would fail the cook fails here too.
    (void)Assisi::Mondrian::SetScreenReader(&CompileSourceScreen);
    (void)Assisi::Mondrian::SetScreenIdReader(&CompileSourceScreenById);
    // String tables the same way: compiled from the file an author edits into
    // the bytes the cook would write, and read back.
    (void)Assisi::Mondrian::SetStringTableReader(&CompileSourceStringTable);
    // Themes and sprite sheets the same way.
    (void)Assisi::Mondrian::SetThemeReader(&CompileSourceTheme);
    (void)Assisi::Mondrian::SetSpriteSheetReader(&CompileSourceSpriteSheet);

    // Started by a crash, as the crashed run's reporter, reading its window from
    // the source tree like everything else here.
    if (const std::optional<Assisi::App::CrashReportLaunch> report =
            Assisi::App::CrashReportLaunchFrom({argv, static_cast<std::size_t>(argc)}))
    {
        return Assisi::App::RunCrashReporter(*report);
    }

    EditorArgs args;
    args.capture.frames = 0; // 0 means "not a capture run"; --capture sets it

    if (!ParseArgs(static_cast<int32_t>(argc), argv, args))
    {
        return EXIT_FAILURE;
    }
    if (args.shouldExit)
    {
        return EXIT_SUCCESS;
    }

    // A picture on its own needs a run to take it from; one measured frame is the
    // shortest there is.
    if (!args.capture.imagePath.empty() && args.capture.frames == 0)
    {
        args.capture.frames = 1;
    }
    if (!args.capture.goldenDirectory.empty() && args.capture.imagePath.empty())
    {
        std::fprintf(stderr, "--capture-golden compares the picture --capture-image takes; give both\n\n%s", kUsage);
        return EXIT_FAILURE;
    }
    // From the environment rather than a flag, so a test runner accepts new
    // pictures without the tests' command lines changing.
    if (const char *accept = std::getenv("ASSISI_ACCEPT_GOLDEN"); accept != nullptr && std::string_view(accept) == "1")
    {
        args.capture.acceptGolden = true;
    }

    // --connect on its own means the headless test client; --connect with
    // --pie-client means a windowed editor that joins. The flag rather than a
    // separate verb, because everything else about a PIE client is an ordinary
    // editor, and giving it its own entry point would make it a different
    // program that only resembles the one it is meant to exercise.
    std::string autoJoinEndpoint;
    if (args.pieClient)
    {
        if (args.serverOptions.role != Game::ServerRole::Client)
        {
            std::fprintf(stderr, "--pie-client requires --connect <addr[:port]>\n\n%s", kUsage);
            return EXIT_FAILURE;
        }
        autoJoinEndpoint = args.serverOptions.address + ":" + std::to_string(args.serverOptions.port);
    }
    else if (args.serverOptions.role == Game::ServerRole::Client)
    {
        args.server = true;
    }

    // The dedicated server is a different program, not the editor with its
    // window hidden: it brings up only the simulation half of Application and
    // never constructs an editor, a renderer, or a window.
    if (args.server)
    {
        args.serverOptions.level = args.startupLevel;
        const Assisi::Editor::SourceCollisionSource collision{SourceAssetPath};
        Game::ServerApp serverApp(args.serverOptions, collision);
        if (!serverApp.Initialize())
        {
            return EXIT_FAILURE;
        }
        serverApp.Run();
    }

    args.capture.levelPath = args.startupLevel;
    Assisi::Editor::EditorApp app({.startupLevel = args.startupLevel,
                                   .autoJoinEndpoint = autoJoinEndpoint,
                                   .restrictedViewer = args.pieClient,
                                   .enableEditorVisuals = args.editorVisuals,
                                   .perfCapture = args.capture,
                                   .gpuCulling = args.gpuCulling,
                                   .vulkanValidation = args.vulkanValidation});
    if (!app.Initialize())
    {
        return EXIT_FAILURE;
    }
    app.Run();
}
