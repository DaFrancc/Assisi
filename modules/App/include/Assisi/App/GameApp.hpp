/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file GameApp.hpp
/// @brief The application a player runs: boot, step the world, draw it, quit.
///
/// The counterpart of Editor::EditorApp over the same Application base, and
/// deliberately not that class with its panels switched off. A game has one
/// world on screen, no selection, no undo, no play state — it is simulating
/// from the moment it starts, which is the single largest difference and the
/// one that cannot be expressed as an editor with features disabled.
///
/// It boots the scene the shipped config names, and takes no level argument to
/// override it with: the one in AppConfig::startupScene is what a player gets.
/// A scene that is unnamed, unknown or unreadable refuses the launch by name —
/// there is no empty world to fall back to, because a game that opens a black
/// window has failed in a way nobody can act on.
///
/// It lives in App rather than beside a project's own sources because every
/// line of it is engine work — asset resolvers, the scene renderer, the fixed
/// step, the streaming pumps. What a game supplies is systems and content, and
/// neither is registered here: a system reaches the catalog by being declared
/// and linked, and a level names the ones it wants.
///
/// Derive from it to add game-specific frame work; call the base's hook from
/// any override, since each one does the engine half of its own job.

#include <Assisi/App/Application.hpp>
#include <Assisi/App/CameraBenchmark.hpp>
#include <Assisi/App/CookedAssets.hpp>
#include <Assisi/App/World.hpp>
#include <Assisi/App/WorldFrame.hpp>
#include <Assisi/Core/PakProvider.hpp>
#include <Assisi/Render/AssetCache.hpp>
#include <Assisi/Runtime/Camera.hpp>
#include <Assisi/Runtime/Components.hpp>
#include <Assisi/Window/ActionMap.hpp>

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace Assisi::Runtime
{
class SceneRenderer;
} // namespace Assisi::Runtime

namespace Assisi::NetSync
{
struct LevelIdentity;
} // namespace Assisi::NetSync

namespace Assisi::App
{

class SessionDriver;
class StartupScreens;
struct SessionHooks;

/// @brief The name of the content package a game reads, beside its executable.
inline constexpr const char *kDefaultPakName = "assets.pak";

/// @brief How many pictures a shots run takes along the route unless told
/// otherwise. Enough that a route which dips close to the geometry is caught
/// there as well as from afar.
inline constexpr std::int32_t kDefaultBenchmarkShotCount = 24;

/// @brief A benchmark run: the camera flies the level's route, a Chiara session
/// records it, and the game exits when the route ends.
///
/// Renders uncapped at 1920x1080 with 8x MSAA and FXAA and the Ultra shadow tier, with every
/// other graphics setting at its default, whatever the player's options say. So
/// runs on different machines and days measure the same settings. The options
/// are changed for the run only; a game never saves them.
struct GameBenchmark
{
    /// The level to fly. Empty flies the startup scene.
    std::string level;

    /// Where to write a picture at each of @ref shotCount points along the
    /// route, instead of flying it in time and recording a session. Empty flies
    /// and measures. The pictures are for comparing two builds' images, so the
    /// run that takes them measures nothing.
    std::string shotsDirectory;

    /// How long the route takes. The route is scaled to fit.
    double seconds = kDefaultBenchmarkSeconds;

    /// How many evenly spaced points a shots run stops at.
    std::int32_t shotCount = kDefaultBenchmarkShotCount;

    /// Time each render pass as well as the frame. Off by default: pass timers
    /// split render passes, so the frame they time is not the frame that ships.
    bool passTiming = false;
};

/// @brief What a game is launched with, as the command line resolved it.
struct GameLaunch
{
    /// Set for a benchmark run. Only a build with Chiara compiled in parses the
    /// flag, since a benchmark names a level and a shipped game takes none.
    std::optional<GameBenchmark> benchmark;

    /// The content package to read. Empty reads kDefaultPakName beside the
    /// executable, which is the only one a shipped build can name.
    std::filesystem::path pak;

    /// Stop after this many fixed ticks; 0 runs until the player quits.
    ///
    /// A test hook before it is anything else: a windowed run ends when someone
    /// closes the window, and nothing in a build machine is going to.
    std::uint64_t tickLimit = 0;
};

/// @brief The game application. See the file comment.
class GameApp : public Application
{
  public:
    explicit GameApp(GameLaunch launch);
    ~GameApp() override;

  protected:
    /// Opens the content package and installs the readers over it: the asset
    /// source, the level document reader and the config reader. A package that
    /// is missing or unreadable refuses the launch and names its path.
    [[nodiscard]] bool MountContent() override;

    /// Opens the launch screen, when the game lists one, and starts loading the
    /// first level.
    void OnBeforePresentation() override;
    [[nodiscard]] bool OpensWindowHidden() const override;
    [[nodiscard]] bool OpensSeeThrough() const override;
    [[nodiscard]] std::optional<OpeningPicture> Opening() const override;
    [[nodiscard]] Core::TaskGroup::WhileWaiting WhileStarting(GraphicsWork work) override;

    void OnStart() override;
    void OnPreUpdate(float dt) override;
    void OnFixedUpdate(float dt) override;
    /// During a benchmark, the benchmark's run clock: nothing is simulated
    /// through the load and the warm-up, and after that the world advances as
    /// the camera does. Real time otherwise.
    [[nodiscard]] double SimulationSeconds(double frameSeconds) override;
    void OnUpdate(float dt) override;
    void OnRender(Render::RenderFrame &frame) override;
    [[nodiscard]] bool AssetsStreaming() const override;
    void OnRenderTargetsChanged(const nvrhi::FramebufferInfo &framebufferInfo) override;
    void FlushDeferred() override;
    void InstallQueuedSystems() override;

    /// @brief Whether there is a world to play in. There is none while the
    /// start-up screens are up, nor after a refused start.
    [[nodiscard]] bool HasMainWorld() const { return _world != nullptr; }

    /// @brief The world the game plays in. Only to be called when HasMainWorld()
    /// says there is one.
    ///
    /// Exposed so a derived game can reach its scene without the manager. Travel
    /// replaces which world holds the role, so hold the reference for a frame,
    /// never across one.
    [[nodiscard]] World &MainWorld() { return *_world; }

    /// @brief Every resident world, for a game that keeps more than one.
    [[nodiscard]] WorldManager &Worlds() { return _worlds; }

  private:
    /// Brings up the asset cache and the scene renderer. Windowed runs only —
    /// there is no device in a headless process and nothing to draw with it.
    ///
    /// False when there is nothing to draw with, which refuses the launch rather
    /// than running a game whose window stays empty.
    [[nodiscard]] bool SetupRenderer();

    /// Gives the worlds what the shipped config says about them, which has to
    /// come before the first one is made.
    void ConfigureWorlds();

    /// The level the game starts in, or "" when it cannot start in one, which is
    /// logged. Worked out once.
    [[nodiscard]] const std::string &FirstLevel();

    /// Starts reading the first level and building its physics on a worker. That
    /// needs no graphics, so it is done by the time those are ready, or nearly.
    void BeginFirstLevel();

    /// Moves the level loading in the background on. Needs the asset cache.
    void PumpLevelLoad();

    /// Opens the first level: at once, or behind the start-up screens when there
    /// are any. False when it would not open.
    [[nodiscard]] bool OpenFirstLevel();

    /// Moves the start-up screens on by @p seconds and the level loading behind
    /// them with it, and enters the level when they are over.
    void AdvanceStartup(double seconds);

    /// The context every phase of @p world runs under. The one place a context is
    /// filled in, so no phase can be handed one with a service missing.
    [[nodiscard]] SystemContext WorldContext(World &world, float dt, std::uint64_t simTick);

    /// The context the one-shot phases (Begin, Loaded) run under: everything a
    /// per-frame phase gets, with dt and the tick zero because no frame has run.
    [[nodiscard]] SystemContext WorldStartContext(World &world);

    /// Steps every world that is Active and simulating: its FixedUpdate systems,
    /// its physics, then its PostFixedUpdate systems. Worlds step sequentially,
    /// which is what lets them share one Jolt thread pool.
    void StepWorlds(float dt);

    /// Overrides the display options for a benchmark run. See GameBenchmark.
    void ApplyBenchmarkSettings(const GameBenchmark &benchmark);

    /// Moves the benchmark on by one frame, starting the Chiara session when
    /// the run starts and ending it, and the game, when the run ends.
    void AdvanceBenchmark();

    /// Whether this frame is part of a benchmark's measured run.
    [[nodiscard]] bool MeasuringBenchmark() const;

    /// Logs what each animation step cost per frame over the measured run.
    void ReportAnimationCost() const;

    /// What the session driver does the game's way: host the level being
    /// played, build the host's level into the main world, and go back to the
    /// level played before a join.
    [[nodiscard]] SessionHooks MakeSessionHooks();
    [[nodiscard]] NetSync::LevelIdentity HostedLevel() const;
    [[nodiscard]] std::expected<void, std::string> BuildJoinedLevel(const NetSync::LevelIdentity &level);
    void PlayAloneAgain();

    // Largest first, so the object carries no interior padding.

    /// GPU-side meshes, materials and textures, and the bindless table the mesh
    /// pipeline binds. Declared before the renderer, which holds its layout.
    Render::AssetCache _assetCache;

    /// The content package, open from MountContent until the process ends.
    std::optional<Core::PakProvider> _pak;

    /// What the renderer loads through, over the package above. Installed by
    /// MountContent, before the post-process shaders load.
    std::optional<CookedAssetSource> _assetSource;

    /// Held by pointer so a game's own files need not include the renderer.
    std::unique_ptr<Runtime::SceneRenderer> _sceneRenderer;

    /// What every world's physics reads collision models through, over the
    /// package above. Declared before the worlds, which hold it.
    CookedCollisionSource _collisionSource;

    WorldManager _worlds{_collisionSource};

    /// Hosting, joining and browsing, and the session every fixed step runs
    /// inside. After the worlds, so it goes first: a session holds the world it plays.
    std::unique_ptr<SessionDriver> _sessions;

    /// What is shown until the level is up. Null for a game that lists nothing,
    /// for a run that measures or takes pictures, and once the level is up.
    std::unique_ptr<StartupScreens> _startup;

    /// See FirstLevel. Unset until it is first asked for.
    std::optional<std::string> _firstLevel;

    /// The level played before a join, travelled back to when the session ends.
    std::string _aloneLevel;

    /// Where the game looks from when the scene nominates no camera. A level
    /// that has not composed one renders from the origin rather than not at all,
    /// which is the difference between a scene that looks wrong and a window
    /// that looks broken.
    ECS::WorldMatrix _fallbackWorld;
    Runtime::Camera _fallbackCamera;

    GameLaunch _launch;

    /// Set for a benchmark run once its level has loaded.
    std::optional<CameraBenchmark> _benchmark;

    /// The benchmark run clock the simulation has been advanced to.
    double _simulatedRunSeconds = 0.0;

    /// The tick the last fixed step was, which every phase is told: the
    /// process's own count, or a session's, which is the same on every machine.
    std::uint64_t _stepTick = 0;

    /// Where a measured run's pose stage spent its time: steps the game calls
    /// itself rather than through a system.
    PoseTimes _benchmarkPoseTimes;

    /// The world being played. Points into the manager, which keeps world
    /// addresses stable for their lifetime.
    World *_world = nullptr;

    /// Frames drawn in a measured run, which the benchmark times are divided by.
    uint32_t _benchmarkFrames = 0;
};

} // namespace Assisi::App
