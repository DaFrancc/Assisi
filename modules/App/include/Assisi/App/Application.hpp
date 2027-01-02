/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file Application.hpp
/// @brief Base class for all Assisi applications. Derive from Application,
///        override the hooks, and call Run() from main().

#include <Assisi/App/AppConfig.hpp>
#include <Assisi/App/AppPasses.hpp>
#include <Assisi/App/OptionsConfig.hpp>
#include <Assisi/App/PerfCapture.hpp>
#include <Assisi/App/PlayerSettings.hpp>
#include <Assisi/App/StartupProgress.hpp>
#include <Assisi/App/UiInputBridge.hpp>
#include <Assisi/App/UiMovies.hpp>
#include <Assisi/Audio/AudioContext.hpp>
#include <Assisi/Audio/AudioDevice.hpp>
#include <Assisi/Audio/Mixer.hpp>
#include <Assisi/Chiara/Chiara.hpp>
#include <Assisi/Core/AssetStore.hpp>
#include <Assisi/Core/DisplayedString.hpp>
#include <Assisi/Core/EventQueue.hpp>
#include <Assisi/Core/JobSystem.hpp>
#include <Assisi/Core/TaskGroup.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Mondrian/Engine/QuadPass.hpp>
#include <Assisi/Mondrian/Ui.hpp>
#include <Assisi/Mondrian/UiConfig.hpp>
#include <Assisi/Render/FrameCapture.hpp>
#include <Assisi/Render/GpuTelemetry.hpp>
#include <Assisi/Render/PostProcess.hpp>
#include <Assisi/Render/Vulkan/VulkanContext.hpp>
#include <Assisi/Steam/Client.hpp>
#include <Assisi/Window/ActionMap.hpp>
#include <Assisi/Window/InputContext.hpp>
#include <Assisi/Window/WindowContext.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Assisi::Render
{
class AssetCache;
}

namespace Assisi::App
{

namespace Passes
{
class AppPassGraph;
}

/// @brief Base class for all Assisi applications.
///
/// Required overrides:
///   - OnStart()
///   - OnFixedUpdate(float dt)   — called at physicsHz
///   - OnUpdate(float dt)        — called every render frame
///   - OnRender(Render::RenderFrame&) — color/depth targets are already
///     cleared, called between BeginFrame() and EndFrame(). When an
///     anti-aliasing mode is active (see F11 options), `frame` points at an
///     offscreen target instead of the swapchain — PostProcess resolves it
///     into the swapchain afterwards, transparently to this override.
///
/// Optional overrides (no-ops by default):
///   - OnPreUpdate(float dt)     — called every render frame, after input and
///     the UI's clicks and before the frame's fixed steps
///   - OnRenderUi(Render::RenderFrame&) — called after OnRender(), last in the
///     frame; draw whatever UI layer you own here, opening and closing it
///     yourself
///   - OnResize(int32_t, int32_t) — called when the framebuffer is resized
///   - OnRenderTargetsChanged(const nvrhi::FramebufferInfo&) — called whenever
///     the FramebufferInfo that OnRender()'s `frame` is compatible with changes
///     (e.g. its sample count) — rebuild any graphics pipelines built against
///     the old one (see Render::MeshPass::RebuildPipeline)
///   - OnShutdown()              — called after the loop exits
///
/// The frame itself is the declared passes of AppPasses.hpp; this class hosts
/// the hooks above in them.
class Application : private Passes::FrameHooks
{
public:
    Application();
    virtual ~Application();

    Application(const Application &) = delete;
    Application &operator=(const Application &) = delete;

    /// @brief Run with no window, renderer, input, or debug UI — the dedicated
    /// server mode. Must be called before Initialize(); after that the split has
    /// already happened.
    ///
    /// A flag on Application rather than a separate headless class: the simulation
    /// hooks, the SystemRegistry, and a listen server embedding a server inside a
    /// client process all want the two modes to be the *same* object with one of
    /// its halves not brought up.
    ///
    /// The caller decides, and nothing else does. A shipped config cannot ask for
    /// it: a game whose config file could suppress its own window has a way to
    /// start that a player can neither see nor undo.
    void SetHeadless(bool headless) { _headless = headless; }

    /// @brief Whether this process runs without presentation. Valid before
    /// Initialize() only if SetHeadless() was called; after Initialize() it also
    /// reflects the config file.
    [[nodiscard]] bool IsHeadless() const { return _headless; }

    /// @brief Run as a viewer that must not write anything a sibling process on
    /// this machine also owns. Must be called before Initialize().
    ///
    /// The play-in-editor client: a second window of the same executable,
    /// launched from the same directory, sharing one asset tree with the editor
    /// that spawned it. Here it means ImGui keeps no `imgui.ini` (that path is
    /// resolved against the working directory, so the two processes would fight
    /// over one file and the last to exit would rearrange the other's panels).
    /// Per-user state — options, logs, captures — is separated by pointing the
    /// child at its own user root instead, which needs no flag.
    void SetRestrictedViewer(bool restricted) { _restrictedViewer = restricted; }

    [[nodiscard]] bool IsRestrictedViewer() const { return _restrictedViewer; }

    /// @brief Run as a performance capture: measure a fixed number of frames,
    /// print the medians, write the report, and exit. Must be called before
    /// Initialize().
    ///
    /// This is what makes a performance gate one command rather than a person
    /// watching an ImGui graph and forming an impression. It also forces the
    /// pacing off — a capture under vsync measures the display, not the
    /// renderer — and turns per-pass timing on, since a capture is exactly the
    /// case where the render-pass splits those cost are worth paying.
    void SetPerfCapture(const PerfCaptureConfig &config);

    /// @brief Render at exactly @p width by @p height, whatever the options and
    /// the game config say, in an undecorated window so no title bar takes a
    /// row of it. For a run whose numbers have to be comparable with another
    /// machine's or another day's. Must be called before Initialize().
    void SetExactResolution(int32_t width, int32_t height);

    /// @brief Checks the device with the Vulkan validation layer, synchronisation
    /// checks included, in any build, and fails Initialize() when the layer is
    /// not installed. Any error the layer reports makes the run exit with a
    /// failure. Must be called before Initialize().
    void RequireVulkanValidation() { _vulkanValidationRequired = true; }

    /// @brief Whether this process is a capture run.
    [[nodiscard]] bool IsCapturing() const { return _perfCapture != nullptr; }

    /// @brief Start Steam for @p app during Initialize(). Must be called before
    /// it. A headless process never starts Steam, whatever this says.
    ///
    /// With @p required, a Steam that will not start refuses the launch, with
    /// the reason logged: the shipped game of a Steam-only release. Without it,
    /// the game runs on and Steam reports itself unavailable.
    void UseSteam(Steam::AppId app, bool required)
    {
        _steamApp = app;
        _steamRequired = required;
    }

    /// @brief Brings up the engine (asset system, window, renderer, ImGui,
    /// input, post-process). Must be called once, after construction and before
    /// Run(). In headless mode only the simulation half is brought up.
    ///
    /// @return true on success; false if any bring-up step failed (the failing
    /// step logs the reason). On failure the object is safe to destroy — no
    /// std::exit — so callers should simply return from main().
    ///
    /// @note Error convention: the App/Render/Window layers report fallible
    /// operations as `bool` + a log at the failure site; Core uses
    /// std::expected. Bring-up failures are already logged in detail here, so a
    /// bare bool is enough for main() to decide to bail.
    [[nodiscard]] bool Initialize();

    /// @brief Runs until the app closes, then ends the process without running
    /// destructors.
    ///
    /// The exit code is EXIT_FAILURE when StartupFailed, EXIT_SUCCESS otherwise.
    /// systemd, Docker and CI all read a 0 exit as a clean shutdown and either
    /// ignore it or restart-loop in silence.
    [[noreturn]] void Run();

    /// @brief True when the app closed because it could not start, rather than
    /// because it finished.
    [[nodiscard]] bool StartupFailed() const { return _startupFailed; }

protected:
    /// @brief Selects the constructor an app reporting another one's crash uses.
    struct CrashReporterRole
    {
    };

    /// @brief An app that reports a crashed one's crash. It keeps no log file and
    /// handles no crash of its own: the crashed run's files are left as they are,
    /// and a crash in the reporter cannot start another reporter.
    explicit Application(CrashReporterRole role);

    /// @brief Open the window at @p width by @p height, whatever the options and
    /// the game config say, for an app that is not the game. Must be called
    /// before Initialize().
    void SetWindowSize(int32_t width, int32_t height)
    {
        _windowWidth = width;
        _windowHeight = height;
    }

    /// @brief Refuse the launch: close the app and make Run exit with failure.
    ///
    /// For OnStart to call once it has logged what is wrong. Every app that can
    /// refuse to start shares this rather than keeping its own flag, so a new one
    /// cannot exit 0 on a start it never made.
    void RefuseStart();

    /// @brief Make the shipped content readable, before the first config is read.
    ///
    /// The default opens the source asset root, which is what an app reading the
    /// files an author edits wants; it installs no readers, which that app's main()
    /// does. An app reading packaged content overrides this to open the package
    /// and install the readers over it. False, logged, refuses the launch.
    [[nodiscard]] virtual bool MountContent();

    /// @brief Load assets of every registered kind through @p provider from now
    ///        on: the package in a game, a Core::CookingProvider over the source
    ///        files in the editor. @p provider must outlive the app.
    void LoadAssetsFrom(const Core::AssetProvider &provider)
    {
        _content = &provider;
        _assets.Initialize(_jobs, provider);
    }

    /// @brief Called with the content and the configs readable, and before the
    /// window and the graphics device, which take the longest to make. Never
    /// called in a headless process.
    virtual void OnBeforePresentation() {}

    /// @brief Whether the window is made without being shown. Nothing is drawn
    /// until the app calls GetWindow().Show(). Asked after OnBeforePresentation.
    [[nodiscard]] virtual bool OpensWindowHidden() const { return false; }

    /// @brief Whether the hidden window is made so that the desktop can show
    /// through it, for OpeningPicture.
    [[nodiscard]] virtual bool OpensSeeThrough() const { return false; }

    /// @brief What a frame draws in place of the scene while the window opens.
    struct OpeningPicture
    {
        const Mondrian::DrawList *behindUi = nullptr;
        const Mondrian::DrawList *overUi = nullptr;
        /// The desktop shows wherever neither these nor the UI draw.
        bool seeThrough = false;
    };

    /// @brief What this frame draws while the window opens, or nothing for a
    /// frame like any other.
    [[nodiscard]] virtual std::optional<OpeningPicture> Opening() const { return std::nullopt; }

    /// @brief What the main thread calls over and over while it waits for
    /// pipelines to build, or empty to have it help build them. Asked when the
    /// audio is already open, for each @p work in turn.
    [[nodiscard]] virtual Core::TaskGroup::WhileWaiting WhileStarting(GraphicsWork /*work*/) { return {}; }

    virtual void OnStart() = 0;
    /// @brief Called once a frame before any of its fixed steps, which a frame
    /// may run none of. Not pure: an app with no worlds has nothing to run here.
    virtual void OnPreUpdate(float /*dt*/) {}
    virtual void OnFixedUpdate(float dt) = 0;
    /// @brief How far the fixed-step simulation advances for a frame that took
    /// @p frameSeconds of real time. Real time, unless an app runs the
    /// simulation from a clock of its own — a benchmark, whose world must be in
    /// the same state wherever its camera is, whatever the machine did.
    [[nodiscard]] virtual double SimulationSeconds(double frameSeconds) { return frameSeconds; }
    virtual void OnUpdate(float dt) = 0;
    /// Not pure: a headless app never receives this call and should not have to
    /// write an empty override to say so.
    virtual void OnRender(Render::RenderFrame & /*frame*/) {}
    /// @brief Called after the tone map, into a display-encoded target that still
    /// carries the depth the scene wrote. For content whose colours are already
    /// what they should look like on screen — editor chrome — so the tone map
    /// does not restate them. Only called by apps that answer UsesOverlayStage().
    virtual void OnRenderOverlays(Render::RenderFrame & /*frame*/) {}
    /// @brief Whether this app draws display-referred content after the tone map.
    /// The seam costs a target and a copy, so it exists only where it is used.
    /// Read during Initialize(), so it must answer from constructor-set state.
    [[nodiscard]] virtual bool UsesOverlayStage() const { return false; }
    /// @brief Whether the game UI takes input and draws this frame. Asked once,
    /// at the start of the frame, so both of its steps agree. While it answers
    /// false the UI neither consumes input nor appears.
    [[nodiscard]] virtual bool ShowsGameUi() const { return true; }
    /// @brief Called last in the frame, after the overlays, to draw a UI layer.
    ///
    /// Whoever overrides this owns the layer entirely — opening it, drawing into
    /// it, and submitting it. That is why no UI toolkit is brought up or driven
    /// here: an application that draws no UI does not link one, which is what
    /// keeps a shipped game free of the editor's.
    virtual void OnRenderUi(Render::RenderFrame & /*frame*/) {}
    /// @brief Called once in any frame a system pushed QuitRequested.
    ///
    /// Closing is what a shipped game means by it. An editor means something
    /// else — the game asking to quit ends play, not the tool it is running in
    /// — so it overrides this rather than inheriting a closed window.
    virtual void OnQuitRequested() { RequestClose(); }

    virtual void OnShutdown() {}

    /// @brief Whether the level's assets are still arriving. A capture's warm-up
    /// waits for them, so its picture and its timings are of the level as it
    /// stands loaded, not of the stand-ins drawn while it streams in.
    [[nodiscard]] virtual bool AssetsStreaming() const { return false; }

    /// @brief Checks the picture a capture took, once it is written, on the GPU
    /// named @p deviceName. Returning false fails the run. The editor compares
    /// it with the picture accepted for the level; the image decoder that needs
    /// stays out of a shipped game.
    [[nodiscard]] virtual bool CheckCaptureImage(const Render::CapturedImage & /*image*/,
                                                 const std::string & /*deviceName*/)
    {
        return true;
    }

    /// @brief Called when the framebuffer is resized. Override to react to resolution changes.
    virtual void OnResize(int32_t /*width*/, int32_t /*height*/) {}
    /// @brief Called after the anti-aliasing mode/MSAA sample count changes
    /// (F11 options window), before the next OnRender(). Only fires when the
    /// new FramebufferInfo actually differs from the previous one — resizing
    /// the window alone never triggers this.
    virtual void OnRenderTargetsChanged(const nvrhi::FramebufferInfo & /*framebufferInfo*/) {}

    /// @brief Called once per frame at end of frame (after RenderFrame and the
    /// end of the universal events' frame) to apply deferred per-frame work.
    /// Override to end each world's events' frame (EndWorldFrame) and drain its
    /// scene — notably
    /// ECS::Scene::FlushDestroyed(), where queued entity destruction is applied
    /// so it never mutates pools mid-Query. Default is a no-op: Application owns
    /// no world, so the app must opt in.
    virtual void FlushDeferred() {}

    /// @brief Called once per frame at the main-thread safe point — after the
    /// marshalled work where deferred level loads land, before OnUpdate — to apply
    /// the system installs a blueprint spawn queued (App::DrainSystemInstalls, once
    /// per resident world). Default is a no-op, for the same reason FlushDeferred's
    /// is: Application owns no worlds, so the app must opt in.
    ///
    /// Ordering is the whole point. Spawning a blueprint usually happens *inside* a
    /// system, and SystemRegistry invalidates its cached execution order on every
    /// registration — so installing mid-walk mutates what is being iterated. Doing
    /// it here costs one frame: the car exists immediately and drives from the next.
    virtual void InstallQueuedSystems() {}

    /// @warning Both assert in a headless process, which has neither. Guard with
    /// IsHeadless() (or HasPresentation()) in code that runs in both modes.
    Window::WindowContext &GetWindow() const;
    Window::InputContext &GetInput() const;

    /// @brief The named actions, bound from the shipped file and the player's
    /// options at bring-up. Empty in a headless process, which has no devices.
    Window::ActionMap &GetActions() { return _actions; }
    const Window::ActionMap &GetActions() const { return _actions; }

    /// @brief What something drawn over the game UI has taken this frame, which
    /// neither the UI nor the game then sees. Asked once a frame, after the
    /// input poll; nothing is drawn over it unless an app says so.
    [[nodiscard]] virtual InputClaim ClaimedOverUi() const { return {}; }

    /// @brief The game UI, or null in a headless process, which has no window to
    /// show it in. Unlike GetInput this does not assert: null is how code that
    /// runs in both modes learns there is no UI.
    [[nodiscard]] Mondrian::Ui *GetUi() const { return _ui.get(); }

    /// @brief What sounds are started and stopped through, or null in a headless
    /// process, which has no audio. Bus volumes go through GetPlayerSettings.
    [[nodiscard]] Audio::SoundOutput *GetMixer() const { return _mixer.get(); }

    /// @brief What assets are read through, or null when only the engine's own
    /// readers are used. See LoadAssetsFrom.
    [[nodiscard]] const Core::AssetProvider *GetContent() const { return _content; }

    /// @brief The movies the UI shows, none of them in a headless process.
    [[nodiscard]] UiMovies &GetUiMovies() { return _uiMovies; }

    /// @brief Steam, or its stand-in that answers it is unavailable. Never null.
    [[nodiscard]] Steam::Services &GetSteam() { return *_steam; }

    /// @brief Assets of every kind a module registered, by id, loaded in the
    /// background. Every Resolve returns null until the app says where assets
    /// come from.
    [[nodiscard]] Core::AssetStore &GetAssets() { return _assets; }

    /// @brief Whether the window/renderer half of the engine was brought up.
    /// False in a headless process, and false before Initialize().
    [[nodiscard]] bool HasPresentation() const { return _presentationInitialized; }

    /// @brief The fixed-step tick counter — the engine's network clock.
    ///
    /// Incremented once per iteration of the fixed-step accumulator loop, i.e.
    /// once per OnFixedUpdate at exactly `physicsHz`, independent of frame rate.
    /// Snapshots are stamped with it and input commands target it, which is why
    /// it must never be derived from wall-clock time or frame count.
    [[nodiscard]] std::uint64_t GetSimTick() const { return _simTick; }

    /// @brief How much simulated time the ticks so far add up to, in seconds.
    /// The clock anything measuring how long the world has been doing something
    /// should read: it moves only when the world does, and the same way in
    /// every run of a benchmark.
    [[nodiscard]] double SimulatedSeconds() const
    {
        return _config.physicsHz > 0.0 ? static_cast<double>(_simTick) / _config.physicsHz : 0.0;
    }

    /// @brief The time this frame is drawn at when the last step was @p stepTick,
    /// in seconds: that tick's, and the share of the next step the render blend
    /// draws. What continuous motion that every machine must agree on, such as
    /// waves, is drawn from, smooth at any frame rate.
    ///
    /// @p stepTick is the session's tick in a networked game
    /// (SessionDriver::BeginStep), not GetSimTick(): a client's own count starts
    /// when its process does, so no two machines share it.
    [[nodiscard]] double PresentedSeconds(std::uint64_t stepTick) const
    {
        return _config.physicsHz > 0.0
                   ? (static_cast<double>(stepTick) + static_cast<double>(_interpolationAlpha)) / _config.physicsHz
                   : 0.0;
    }

    /// @brief Fraction of a fixed physics step left unconsumed by the current
    /// frame — in [0, 1). The render blend draws fixed-step motion this far
    /// between the last two steps (see ECS::SetBlendAlpha), so motion stays
    /// smooth when the display refreshes faster than physics steps. Recomputed
    /// every frame after the fixed-update loop and stable through
    /// OnUpdate/OnRender.
    float GetInterpolationAlpha() const { return _interpolationAlpha; }

    /// @brief The queue for the events declared `AEVENT(universal)`, which every
    /// world shares, whose frame Run() ends once a frame. Systems reach it through
    /// `ctx.events`; this accessor is for app code outside a system, which
    /// pushes only universal events here — each world's own events are in its
    /// World::events.
    Core::EventQueue &GetUniversalEvents() { return _universalEvents; }

    /// @brief The engine's shared task scheduler. Owned by Application; its main-thread
    /// queue is drained once per frame in Run() just before OnUpdate. Use
    /// Jobs().RunOnMain(...) to marshal background results back to a safe point,
    /// ParallelFor(...) to fan work out, or Run(pool, fn) for async chains.
    Core::JobSystem &Jobs() { return _jobs; }

    /// @brief Cap on main-thread tasks drained per frame (0 = unbounded, the
    /// default). Async results publish on the main queue, and a streaming asset
    /// publish does real GPU work — createTexture + writeTexture + a blocking
    /// executeCommandList per texture/mesh. Draining a whole burst in one frame
    /// spikes it; lowering this budget spreads those publishes across frames so a
    /// background load doesn't hitch the running frame, at the cost of the results
    /// landing a few frames later. Clear it (0) when the burst is over.
    void SetMainThreadTaskBudget(uint32_t perFrame) { _mainThreadTaskBudget = perFrame; }
    [[nodiscard]] uint32_t GetMainThreadTaskBudget() const { return _mainThreadTaskBudget; }

    void RequestClose();

    /// @brief Write the next finished frame to @p path as a PNG, taken after the
    /// game UI and before any debug UI. Waits for the GPU that frame, so it is
    /// for the frames a test compares and never for a measured one. A second
    /// request before that frame replaces the first.
    void CaptureNextFrame(std::string path) { _frameImagePath = std::move(path); }

    /// @brief Write the frame being drawn to @p path as a PNG, exactly as it
    /// reaches the screen: debug UI included. Asked for during the UI, it is
    /// that same frame. Waits for the GPU that frame. A second request before it
    /// replaces the first.
    void ScreenshotNextFrame(std::string path) { _screenshotPath = std::move(path); }

    /// @brief Feed one frame to the running capture, and close the app once it
    /// has the frames it asked for.
    void RecordCaptureFrame(double cpuMs, double gpuMs, double rawDt, Render::Vulkan::VulkanContext *context);
    int32_t GetFps() const { return _fps; }

    /// @brief Averaged CPU main-thread work per frame, in milliseconds —
    /// excluding the FPS-limit pacing sleep and time spent blocked on the GPU.
    /// Compare against GetGpuFrameMs() to see which side is the bottleneck.
    double GetCpuFrameMs() const { return _cpuFrameMs; }

    /// @brief Averaged GPU execution time per frame, in milliseconds, from a
    /// timer query spanning the whole command list.
    double GetGpuFrameMs() const { return _gpuFrameMs; }

    /// @brief The FramebufferInfo OnRender()'s `frame` is (or will be, at the
    /// next OnRender()) compatible with. Build scene pipelines against this,
    /// not the swapchain's own FramebufferInfo directly, so they're already
    /// correct if an anti-aliasing mode is active from a saved options.json.
    nvrhi::FramebufferInfo GetSceneFramebufferInfo() const { return _postProcess.SceneFramebufferInfo(); }

    /// @brief The FramebufferInfo OnRenderOverlays()'s `frame` is compatible
    /// with. Build overlay pipelines against this: it differs from the scene's,
    /// which is HDR.
    nvrhi::FramebufferInfo GetOverlayFramebufferInfo() const { return _postProcess.OverlayFramebufferInfo(); }

    /// @brief Tells the post chain that this frame's scene target holds display
    /// values rather than radiance, so the tone map must copy it through. For the
    /// material debug views, which show a channel raw.
    void SetTonemapPassthrough(bool passthrough) { _tonemapPassthrough = passthrough; }

    /// @brief How the scene is finished from this frame on: its exposure,
    /// grade, white balance and glow, as its PostProcessVolumes set them at the
    /// camera. The app calls this after drawing its scene; the player's own
    /// settings go on top. Until it does, the defaults.
    void SetScenePostProcess(const Render::PostProcessSettings &settings) { _scenePostProcess = settings; }

    /// @brief The persisted user options (AA mode, MSAA samples, frame-sync
    /// mode, FPS cap) the engine consumes each frame in Run(). Exposed mutable
    /// so an app-side options overlay can edit them; after changing aaMode or
    /// msaaSamples, call ApplyDisplayOptions() to rebuild the render targets,
    /// and OptionsConfig::SaveToJson() to persist. Frame-sync/FPS changes are
    /// picked up by Run() on the next iteration with no extra call.
    OptionsConfig &GetOptions() { return _options; }

    /// @brief The engine config loaded at Initialize(): window title/size,
    /// physics rate. The size here is what the window was actually created at,
    /// so it already carries the player's choice and a capture's override.
    /// Read-only — it reflects bring-up, and editing it after the fact would
    /// change nothing.
    const AppConfig &GetConfig() const { return _config; }

    /// @brief Rebuilds the post-process render targets from the current
    /// _options.aaMode / msaaSamples (and fires OnRenderTargetsChanged if the
    /// FramebufferInfo actually changed). Call after editing those options.
    void ApplyDisplayOptions() { ConfigurePostProcess(); }

    /// @brief The player's options with ways to apply and save them, as systems
    /// reach them through `ctx.settings`. Null before Initialize().
    [[nodiscard]] PlayerSettings *GetPlayerSettings()
    {
        return _playerSettings.has_value() ? &*_playerSettings : nullptr;
    }

    /// @brief A read-only view of the rolling per-frame timing history, for an
    /// app-side debug overlay. Each array is a ring buffer of FrameHistory()
    /// samples; `offset` is the oldest sample / next slot to overwrite, and
    /// `sampleCount` saturates at the capacity once the buffer has filled.
    struct FrameStatsView
    {
        std::span<const float> cpuMs;
        std::span<const float> gpuMs;
        std::span<const float> frameDeltaMs;
        int32_t offset;
        int32_t sampleCount;
    };
    FrameStatsView GetFrameStats() const
    {
        return {_cpuHistory, _gpuHistory, _frameTimeHistory, _frameHistoryOffset, _frameSampleCount};
    }
    static constexpr int32_t FrameHistory() { return kFrameHistory; }

    /// @brief Shows the UI's targets, the pictures screens on surfaces in the
    /// world draw into, through @p cache: each is made a texture with a slot
    /// of the cache's own, which a material reads, and drawn before the scene
    /// whenever its screens changed. Called once the cache is initialized;
    /// null, from the derived app's destructor, before the cache goes.
    void ShowUiSurfacesThrough(Render::AssetCache *cache);

private:
    /// Everything a dedicated server needs: assets, config, options, jobs.
    [[nodiscard]] bool InitializeCore();
    /// Everything only a windowed process needs: window, renderer, debug UI,
    /// input, post-process. Skipped entirely when headless.
    [[nodiscard]] bool InitializePresentation();
    /// Brings up the graphics device and what it shows in the window, keeping
    /// whatever WhileStarting names going meanwhile.
    [[nodiscard]] bool InitializeGraphics();

    /// Starts Steam for the app UseSteam named. False when it is required and
    /// would not start, which refuses the launch; the reason is logged either way.
    [[nodiscard]] bool ConnectSteam();

    void HandleFramebufferResize(int32_t width, int32_t height);
    void RenderFrame();
    void ConfigurePostProcess();

    /// The hooks above, hosted in the frame's passes. Final, so an app keeps
    /// overriding OnRender and its siblings rather than these.
    void DrawScene(Render::RenderFrame &frame, Passes::SceneLook &look) final;
    void DrawOverlays(Render::RenderFrame &frame) final;
    void DrawUi(Render::RenderFrame &frame) final;
    void CaptureFrame(nvrhi::ICommandList *commandList, nvrhi::ITexture *screen) final;
    /// Reads the UI settings, loads the string tables and themes they list,
    /// and keeps them for the sprite sheets, which load once OnStart has run.
    void LoadUiSettings();
    /// Loads every string table @p settings list and hands them to the UI. A
    /// game whose tables do not load still runs, showing keys where the text
    /// would be.
    void LoadUiStrings(const Mondrian::UiConfig &settings);
    /// Loads every theme @p settings list and hands them to the UI, which puts
    /// the first on. A game whose themes do not load still runs, each node
    /// wearing only its own look.
    void LoadUiThemes(const Mondrian::UiConfig &settings);
    /// Loads every sprite sheet @p settings list, uploads each one's texture
    /// and hands its sprites to the UI. A sprite of a sheet that does not load
    /// shows the placeholder.
    void LoadUiSprites(const Mondrian::UiConfig &settings);
    /// Uploads the image at @p vpath for the UI and registers it: all of it as
    /// one picture of its size, or nullopt, logged, when it cannot be loaded.
    [[nodiscard]] std::optional<Mondrian::Sprite> LoadUiTexture(std::string_view vpath);
    /// The same for the image @p id names.
    [[nodiscard]] std::optional<Mondrian::Sprite> LoadUiTexture(Core::AssetId id);
    /// Registers @p texture, uploaded at @p size, and keeps it for as long as
    /// the UI may draw it: all of it as one picture, or nullopt when the upload
    /// failed and there is no size.
    [[nodiscard]] std::optional<Mondrian::Sprite> KeepUiTexture(Render::Texture texture,
                                                                std::optional<Mondrian::Extent> size);
    /// Whether @p id is an asset of the movie kind.
    [[nodiscard]] bool IsMovie(Core::AssetId id) const;
    /// Registers a texture for the movie @p id names and has it play there
    /// whenever it is drawn; nullopt, logged calling it @p name, when it cannot.
    /// One loaded before gives the texture it has, so that a movie shown by its
    /// path here and by its id there plays, and is heard, once.
    [[nodiscard]] std::optional<Mondrian::Sprite> LoadUiMovie(Core::AssetId id, std::string_view name);
    /// Puts @p picture in the movie texture registered as @p texture.
    void SetUiMoviePicture(Mondrian::TextureId texture, const Image::DecodedImage &picture);
    /// Moves on every movie the UI shows. Straight after each sync, which is
    /// what says which those are.
    void UpdateUiMovies();
    /// Makes the texture a UI target of @p size draws into, and lends it a slot
    /// a material reads; nullopt, logged, when it cannot.
    [[nodiscard]] std::optional<Mondrian::TargetTexture> MakeUiSurface(Mondrian::TargetId target,
                                                                       Mondrian::Extent size);
    /// Gives @p target's slot back, and keeps its texture until no frame still
    /// on the GPU can read it.
    void ReleaseUiSurface(Mondrian::TargetId target);
    /// Marks every picture whose screens the sync just drew again as waiting to
    /// be drawn. Straight after each sync, so a frame that renders nothing, as
    /// while minimised, does not lose the mark when the next sync draws nothing.
    void NoteRedrawnUiSurfaces();
    /// The pictures to draw this frame, those waiting to be drawn, and the
    /// retired textures no frame can read any more let go.
    void GatherUiSurfaces();
    /// Whether a picture released at frame @p releasedAt can be let go, giving
    /// its @p slot back when it can: no frame still on the GPU reads it.
    [[nodiscard]] bool FreeRetiredUiSurface(uint64_t releasedAt, uint32_t slot);
    /// Builds the mixer from the game's bus declarations and starts a device on
    /// it. A game that cannot open a sound device still runs, silently, with
    /// sounds starting and finishing as they would.
    void InitializeAudio();
    /// Puts the window in the menu mode while a screen is taking input, and
    /// takes it out again when none is.
    ///
    /// After the sync rather than before it, so a screen shown by a system this
    /// frame is already laid out when the mode it asks for arrives. The cursor
    /// therefore follows the screens by one frame, which is the frame the
    /// player spends looking at a menu that has only just appeared.
    void SyncUiInputMode();
    [[nodiscard]] bool ShouldClose() const;

    /// The refresh interval frame times snap to, or 0 when they do not snap:
    /// the display's under VSync, the cap's under a frame rate limit, none when
    /// unlimited, headless, or snapping is off. @p refreshHz is the display's
    /// rate, 0 when unknown.
    [[nodiscard]] double SnapIntervalSeconds(int32_t refreshHz) const;

    /// Declared first so the capture runtime is up before anything else exists —
    /// in particular before _jobs spawns its workers, which register themselves
    /// with it — and so it is torn down last. Inert and empty unless built with
    /// -c.
    Chiara::InitGuard _chiara;

    AppConfig _config;
    OptionsConfig _options;

    std::unique_ptr<Window::WindowContext> _window;
    std::unique_ptr<Window::InputContext> _input;
    Window::ActionMap _actions;

    /// The UI's font, string tables and themes. Declared before the UI, which
    /// points at them, so they are destroyed after.
    Mondrian::Font _uiFont;
    Mondrian::StringTables _uiStrings;
    Mondrian::Themes _uiThemes;
    /// The UI settings, read with the window and kept for the sheets they list.
    Mondrian::UiConfig _uiSettings;
    /// The DisplayedString resolver installed before this app's own, put back
    /// when the app goes: the one it installs points at _uiStrings.
    Core::DisplayedStringResolver _previousStringResolver;

    /// The game UI and the pass that draws it. Created with the window, so a
    /// headless process has neither. Driven by Run, not by the ECS: it has to
    /// run with no world loaded, and before the fixed update reads input.
    std::unique_ptr<Mondrian::Ui> _ui;
    Mondrian::Engine::QuadPass _uiPass;
    Render::Texture _uiPlaceholderTexture;
    Render::Texture _uiFontAtlas;
    /// Every image the UI has asked for, sheets' and screens', each kept until
    /// the app goes: the pass draws from them by the ids it gave them.
    std::vector<Render::Texture> _uiTextures;

    /// A movie's texture and what the UI draws it by.
    struct UiMovieTexture
    {
        Render::Texture texture;
        Core::AssetId movie;
        Mondrian::Sprite sprite;
    };
    std::vector<UiMovieTexture> _uiMovieTextures;
    /// What the movies' pictures are written with, kept so that its memory is
    /// used again from frame to frame. Null until a movie is first loaded.
    nvrhi::CommandListHandle _uiMovieUploads;
    UiMovies _uiMovies{[this](Mondrian::TextureId texture, const Image::DecodedImage &picture)
                       { SetUiMoviePicture(texture, picture); }};

    /// A UI target's picture: what it draws into and the slot it is read from.
    struct UiSurface
    {
        nvrhi::TextureHandle texture;
        nvrhi::FramebufferHandle framebuffer;
        Mondrian::TargetId target;
        uint32_t slot = 0;
        /// Whether it waits to be drawn: from when it is made, holding nothing
        /// yet, and from each sync that drew its screens again, until a frame
        /// records it. A frame that is skipped, as while minimised, keeps it.
        bool needsDraw = true;
    };
    /// A released picture, kept with its slot until the frame it was released
    /// in has left the GPU, so nothing still drawing reads a slot rewritten.
    struct RetiredUiSurface
    {
        nvrhi::TextureHandle texture;
        nvrhi::FramebufferHandle framebuffer;
        uint64_t releasedAt = 0;
        uint32_t slot = 0;
    };
    /// The cache the pictures borrow slots from; null until the derived app
    /// has one, and again once it is going.
    Render::AssetCache *_surfaceCache = nullptr;
    std::vector<UiSurface> _uiSurfaces;
    std::vector<RetiredUiSurface> _retiredUiSurfaces;
    /// What the surfaces pass draws this frame.
    std::vector<Passes::UiSurfaceDraw> _uiSurfaceDraws;
    /// Frames rendered, which says when a retired picture is safe to free.
    uint64_t _renderedFrames = 0;

    /// Audio, created with the window, so a headless process has none. The
    /// device is declared after the mixer it plays, so it is destroyed first and
    /// never calls a mixer that is gone.
    std::optional<Audio::AudioContext> _audioContext;
    std::unique_ptr<Audio::Mixer> _mixer;
    std::optional<Audio::AudioDevice> _audioDevice;

    /// Steam once Initialize() has started it, and until then — or for good, in
    /// a process that does not use it — the stand-in. Reset after OnShutdown, the
    /// only place Steam is shut down, since Run ends without destructors.
    std::unique_ptr<Steam::Client> _steam = std::make_unique<Steam::Unavailable>(Steam::SteamError::NotRequested);
    std::optional<Steam::AppId> _steamApp;

    /// Built at the end of Initialize(), over _options and the audio members above.
    std::optional<PlayerSettings> _playerSettings;

    /// ShowsGameUi's answer for the current frame.
    bool _uiShown = false;
    /// Set by UseSteam: whether a Steam that will not start refuses the launch.
    bool _steamRequired = false;
    /// Whether this app installed a DisplayedString resolver, and so owes the
    /// previous one back.
    bool _stringResolverInstalled = false;
    /// Seconds the UI has run, for timing held directions. Its own clock rather
    /// than the frame's clamped step, so a long frame still counts in full.
    double _uiTime = 0.0;
    /// The menu mode held while a screen is taking input; null while none is.
    Window::InputModeHandle _uiInputMode;
    /// The screen F4 shows, which is one of everything the UI can draw.

    // Declared before the subsystems (post-process, and the derived app's caches)
    // so it is destroyed last: workers join only after everything that might have
    // scheduled work is already gone. Derived-class members are destroyed before
    // this base's, so the app's AssetCache etc. can safely use it up to teardown.
    Core::JobSystem _jobs;

    /// Assets of every kind a module registered. Declared after the job system,
    /// so it is destroyed first.
    Core::AssetStore _assets;
    /// What LoadAssetsFrom was given; null until then.
    const Core::AssetProvider *_content = nullptr;

    Render::PostProcess _postProcess;
    /// The frame's passes, built with the renderer: a headless process has none.
    std::unique_ptr<Passes::AppPassGraph> _passes;
    Render::PostProcessSettings _scenePostProcess;
    /// When the last frame was drawn, which the automatic exposure adapts over.
    std::chrono::steady_clock::time_point _lastPostProcess{};
    /// See SetTonemapPassthrough.
    bool _tonemapPassthrough = false;
    Core::EventQueue _universalEvents{Core::EventScope::Universal};
    bool _initialized = false;

    bool _headless = false;
    bool _restrictedViewer = false;
    /// False for a crash reporter, which starts no reporter for itself.
    bool _reportsOwnCrashes = true;
    /// Tracks the presentation half specifically: teardown of PostProcess and
    /// RenderSystem must be gated on *that* having been brought up, not on
    /// Initialize() having succeeded — headless satisfies the latter without any
    /// of the former existing.
    bool _presentationInitialized = false;
    /// Set by RequestClose(). The headless loop has no window to ask, and even
    /// the windowed loop is cleaner asking one flag than dereferencing a pointer
    /// that may not exist.
    bool _closeRequested = false;

    /// Set by RefuseStart(). Distinct from _closeRequested, which a clean quit
    /// also sets: what separates a game a player closed from one that never
    /// opened is this flag alone.
    bool _startupFailed = false;

    /// Null unless this process is a capture run — see SetPerfCapture. Held by
    /// pointer so a normal run carries no sample buffers at all, which is the
    /// same pay-for-what-you-place rule the thing exists to check.
    std::unique_ptr<PerfCapture> _perfCapture;

    /// See PerfCaptureConfig::imagePath and optionsPath. The options path is read
    /// in Initialize, which is what loads the options.
    std::string _captureImagePath;
    std::string _captureOptionsPath;
    /// The capture's picture could not be written or CheckCaptureImage refused
    /// it, which fails the run.
    bool _captureFailed = false;
    /// See RequireVulkanValidation.
    bool _vulkanValidationRequired = false;

    /// See CaptureNextFrame. Empty when no picture is asked for.
    std::string _frameImagePath;

    /// The finished frame, read back by CaptureFrame and written once the frame
    /// is submitted: the capture's picture, and the one CaptureNextFrame asked for.
    struct FrameReadback
    {
        Render::FrameCapture capture;
        Render::FrameCapture requested;
        std::string requestedPath;
        bool captured = false;
        bool requestedTaken = false;
    };
    FrameReadback _readback;

    /// See ScreenshotNextFrame. Empty when none is asked for.
    std::string _screenshotPath;

    /// A screenshot copied on the GPU, waiting for the GPU to finish the copy.
    struct PendingScreenshot
    {
        Render::FrameCapture capture;
        std::string path;
    };
    std::vector<PendingScreenshot> _pendingScreenshots;
    /// PNG encodes running on workers. Waited for at shutdown, which ends the
    /// process without waiting for workers, so none is lost half-written.
    std::vector<Core::Task<bool>> _screenshotWrites;

    /// Hands each screenshot whose copy the GPU has finished to a worker to
    /// encode and write. Never waits for the GPU.
    void CollectScreenshots(nvrhi::IDevice *device);

    /// Writes every screenshot still pending and waits for those being written.
    /// Called at shutdown with the GPU idle.
    void FinishScreenshots(nvrhi::IDevice *device);

    /// Writes the capture's picture recorded in @p capture and hands it to
    /// CheckCaptureImage. Either failing fails the run.
    void FinishCaptureImage(Render::Vulkan::VulkanContext &context, Render::FrameCapture &capture);

    /// Resolution a capture or SetExactResolution asked to render at, 0 when
    /// nothing asked. Applied in InitializePresentation rather than when set,
    /// because Initialize() reloads _config from the game config in between.
    int32_t _captureWidth = 0;
    int32_t _captureHeight = 0;

    /// The window size SetWindowSize asked for, 0 when nothing asked. Applied in
    /// InitializePresentation, for the same reason.
    int32_t _windowWidth = 0;
    int32_t _windowHeight = 0;

    /// Whether the capture asked for per-pass timers. Off by default because
    /// they change the frame's render-pass structure — see PerfCaptureConfig.
    bool _capturePerPassTiming = false;

    /// Whether the next frame is the one to write to _captureImagePath. Armed once
    /// the measured frames are done: the image is taken from inside a frame,
    /// before the debug UI draws, so it has to be the next one.
    bool _captureImagePending = false;

    /// NVML readings taken alongside a capture's frame times. Its worker spins
    /// up on the first Poll(), so a non-capture run never initialises NVML —
    /// the F11 overlay keeps its own for the same reason.
    Render::GpuTelemetry _captureTelemetry;

    /// See GetSimTick(). Monotonic for the process's lifetime; never reset.
    std::uint64_t _simTick = 0;

    int32_t _fps = 0;
    double _cpuFrameMs = 0.0;
    double _gpuFrameMs = 0.0;

    // Leftover accumulator as a fraction of a physics step, in [0, 1). Set once
    // per frame after the fixed-update loop; read via GetInterpolationAlpha()
    // to blend fixed-step motion for display.
    float _interpolationAlpha = 0.0f;

    // Per-frame cap passed to JobSystem::DrainMain (0 = unbounded). See
    // SetMainThreadTaskBudget: throttles streaming asset publishes so a burst of
    // GPU uploads spreads across frames instead of hitching one.
    uint32_t _mainThreadTaskBudget = 0;

    // Rolling per-frame samples (milliseconds) for the ImGui plots and the
    // percentile stats, kept as ring buffers: _frameHistoryOffset is the next
    // slot to overwrite, which is also the oldest sample — the values_offset
    // ImGui::PlotLines() wants. _frameSampleCount saturates at kFrameHistory so
    // the stats ignore the zero-filled slots before the buffer first fills.
    static constexpr int32_t kFrameHistory = 360;
    std::array<float, kFrameHistory> _cpuHistory{};
    std::array<float, kFrameHistory> _gpuHistory{};
    std::array<float, kFrameHistory> _frameTimeHistory{}; // full frame delta, for 1%-low etc.
    int32_t _frameHistoryOffset = 0;
    int32_t _frameSampleCount = 0;

    /// @brief Samples the once-a-frame memory and subsystem counters into the
    /// capture. Cheap by construction — everything here is an atomic read or a
    /// scheduled syscall, never a walk of anything.
    void PumpChiaraCounters();

public:
    /// @brief What the last capture written to disk did, and whether one is
    /// being written right now.
    ///
    /// Flat rather than the serializer's own result type, so reading a capture's
    /// outcome does not oblige a caller to compile against the serializer. Empty
    /// in a build without the capture system.
    struct ChiaraDumpReport
    {
        /// Where the last completed dump landed. Empty until one has.
        std::string path;
        /// Why it failed. Empty when it succeeded, and when none has run.
        std::string error;
        double windowSeconds = 0.0;
        std::uint64_t bytesWritten = 0;
        std::uint64_t eventsWritten = 0;
        /// Args written with no enclosing scope to attach them to; they are
        /// dropped, and a count that is not zero means the trace is incomplete.
        std::uint64_t orphanedArgs = 0;
        bool success = false;
        /// A dump is in flight. Asking for another until it finishes does
        /// nothing, so a caller offering the choice should not offer it now.
        bool running = false;
    };

    /// @brief The outcome of the last dump, read consistently.
    [[nodiscard]] ChiaraDumpReport LastChiaraDump() const;

    /// @brief Writes the last @p lastSeconds of capture to a timestamped file
    /// under the user root (0 = everything the rings hold).
    ///
    /// Runs on a worker, so the calling frame never waits on it, and ignores the
    /// request if a dump is already in flight. Does nothing without the capture
    /// system compiled in.
    void DumpChiaraCapture(double lastSeconds = 0.0);

    /// @brief Starts streaming a capture to disk and keeps going until stopped.
    ///
    /// The counterpart to DumpChiaraCapture: that one reaches backwards into the
    /// ring for what already happened and is bounded by it; this one records
    /// forwards for as long as you like, bounded by free disk space instead. Use
    /// it when you know in advance what you want to capture and it is longer
    /// than the buffer holds — a level load, a whole play session.
    void StartChiaraSession();

    /// @brief Ends the session and closes its file. Harmless if none is running.
    void StopChiaraSession();

private:
    /// Running Jolt allocation totals as of the previous frame, so the counters
    /// can report a per-frame rate rather than an ever-climbing total.
    uint64_t _lastJoltAllocCount = 0;
    uint64_t _lastJoltAllocBytes = 0;
};

} // namespace Assisi::App
