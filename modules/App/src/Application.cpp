/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
/// @file Application.cpp

// --- Platform timer (must come before other Windows headers) ----------------
#ifdef _WIN32
#include <windows.h>
#include <timeapi.h> // after windows.h, whose types it uses
#pragma comment(lib, "winmm.lib")
#endif

// --- Engine headers ---------------------------------------------------------
#include <Assisi/App/AppPasses.generated.hpp>
#include <Assisi/App/Application.hpp>
#include <Assisi/App/CrashReport.hpp>
#include <Assisi/App/CrashReporter.hpp>
#include <Assisi/App/FixedStepClock.hpp>
#include <Assisi/App/InputSetup.hpp>
#include <Assisi/App/SystemRegistry.hpp>
#include <Assisi/Core/Diagnostics.hpp>

#include <Assisi/Chiara/Profile.hpp>
#include <Assisi/Chiara/Serializer.hpp>
#include <Assisi/Core/AssetProvider.hpp>
#include <Assisi/Core/AssetSystem.hpp>
#include <Assisi/Core/EventQueue.hpp>
#include <Assisi/Core/Logger.hpp>
#include <Assisi/Core/Platform.hpp>
#include <Assisi/Core/Sinks.hpp>
#include <Assisi/Core/TaskGroup.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Mondrian/FontReader.hpp>
#include <Assisi/Mondrian/SampleScreen.hpp>
#include <Assisi/Mondrian/StringTableReader.hpp>
#include <Assisi/Mondrian/SpriteSheetReader.hpp>
#include <Assisi/Mondrian/ThemeReader.hpp>
#include <Assisi/Mondrian/UiConfig.hpp>

#include <Assisi/Core/ConfigReader.hpp>
#include <Assisi/Physics/PhysicsWorld.hpp>
#include <Assisi/Render/AssetCache.hpp>
#include <Assisi/Render/FrameCapture.hpp>
#include <Assisi/Render/GpuMarker.hpp>
#include <Assisi/Render/RenderSystem.hpp>
#include <Assisi/Runtime/ScenePasses.generated.hpp>
#include <Assisi/Core/Format.hpp>

// --- Standard ---------------------------------------------------------------
#include <algorithm>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>

namespace Assisi::App
{

void Application::HandleFramebufferResize(int32_t width, int32_t height)
{
    // GLFW can fire this during window creation/show (e.g. a DPI-driven WM_SIZE
    // on Windows). Bail on a zero-size (minimized) framebuffer, and no-op safely
    // if the render backend isn't up yet (GetVulkanContext() returns null).
    if (width <= 0 || height <= 0)
    {
        return;
    }

    if (auto *vulkanContext = Render::RenderSystem::GetVulkanContext())
    {
        vulkanContext->Resize(static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    }

    OnResize(width, height);
    ConfigurePostProcess();
}

#ifdef _WIN32
struct TimerResolutionScope
{
    TimerResolutionScope() { timeBeginPeriod(1); }
    ~TimerResolutionScope() { timeEndPeriod(1); }
    TimerResolutionScope(const TimerResolutionScope &) = delete;
    TimerResolutionScope &operator=(const TimerResolutionScope &) = delete;
};
#endif

// ---------------------------------------------------------------------------

/// How long a frame lasts while the window is still hidden: no display paces it,
/// and nothing in it is seen.
constexpr std::chrono::milliseconds kHiddenFrame{8};

// Ceiling applied before the game config is available. High enough that it can never
// trim below a configured keepLogs/keepDumps, low enough to bound a directory
// on a build that never reaches InitializeCore.
constexpr uint32_t kRetentionBackstop = 50;

Application::Application()
{
    // Only infallible setup belongs in the constructor. Logging is wired up first
    // so log lines from derived-class member constructors (which run after this
    // base ctor) are captured; all fallible bring-up lives in Initialize(), so a
    // failure unwinds normally instead of std::exit()-ing past every destructor.
    //
    // Log and crash report are writable runtime outputs, resolved under the user
    // root (defaults to the exe dir) so they don't depend on the CWD the process
    // was launched from. The user root initializes lazily here, before
    // AssetSystem::Initialize() discovers the read-only asset root.
    //
    // A console sink only when there is somewhere for it to go: a shipped GUI
    // build has no console, and an unconditional one would format every line and
    // write it to a handle nothing can read. The file sink below is the log's real
    // destination there.
    if (Core::HasConsoleOutput())
    {
        Core::GetLogger().AddSink(std::make_shared<Core::ConsoleSink>());
    }
    // One file per launch, named for when the process started: a single truncated
    // log is destroyed by the relaunch after the crash it explains.
    const std::string logName = Core::Format("assisi-{}.log", Core::LaunchStamp());
    const std::filesystem::path logPath = Core::AssetSystem::ResolveUser(logName).value_or(logName);

    // Backstop retention, deliberately *before* this run's log exists — the one
    // file that must never be deleted cannot be, because there is nothing to
    // delete yet. The config has not been read (it needs the asset system), so
    // this cannot use keepLogs; the cap is fixed and generous precisely so it
    // can never cut below anyone's configured value. InitializeCore prunes to
    // the real counts once they are known.
    //
    // Here as well as there because this runs on every launch whatever fails
    // afterwards: an install that fails asset init would otherwise write a log
    // every launch and prune none, growing without bound.
    const std::filesystem::path userRoot = logPath.parent_path();
    Core::PruneOldFiles(userRoot, "assisi-", ".log", kRetentionBackstop);
    Core::PruneOldFiles(userRoot, "crash-", kCrashLogExtension, kRetentionBackstop);
    Core::PruneOldFiles(userRoot, "crash-", kCrashDumpExtension, kRetentionBackstop);

    Core::GetLogger().AddSink(std::make_shared<Core::FileSink>(logPath));

    // Named with the same launch stamp as the log, so a report and the log that
    // led up to it pair by name. Resolved now, before anything can crash: doing
    // filesystem resolution inside a handler, on a possibly-corrupt heap, is
    // exactly what the handler cannot afford.
    InstallCrashHandlers(userRoot / CrashFileStem(Core::LaunchStamp()), userRoot / kCrashDumpFolderName);
}

Application::Application(CrashReporterRole /*role*/) : _reportsOwnCrashes(false)
{
    if (Core::HasConsoleOutput())
    {
        Core::GetLogger().AddSink(std::make_shared<Core::ConsoleSink>());
    }
}

bool Application::Initialize()
{
    if (_initialized)
    {
        return true;
    }

    if (!InitializeCore())
    {
        return false;
    }

    // Before the window and the device: Steam's overlay hooks the renderer as it
    // is created, and cannot hook one that already exists.
    if (!_headless && _steamApp.has_value() && !ConnectSteam())
    {
        return false;
    }

    // Headless stops here: no window is created, RenderSystem::Initialize is
    // never called, and nothing below this line touches a GPU.
    if (!_headless)
    {
        OnBeforePresentation();
        // Before the graphics, which can take many seconds, so that what a player
        // sees meanwhile can be heard.
        InitializeAudio();
    }

    // After the mixer exists, so the saved volumes reach it; a headless process
    // still gets settings, with no mixer behind them.
    _playerSettings.emplace(_options, _mixer.get(), _audioContext ? &*_audioContext : nullptr,
                            _audioDevice ? &*_audioDevice : nullptr);
    _playerSettings->ApplyAudio();

    if (!_headless && !InitializePresentation())
    {
        return false;
    }

    _initialized = true;
    return true;
}

bool Application::ConnectSteam()
{
    std::expected<std::unique_ptr<Steam::Client>, Steam::SteamError> client = Steam::Connect(*_steamApp);
    if (client.has_value())
    {
        _steam = std::move(*client);
        const std::expected<std::string, Steam::SteamError> name = _steam->PersonaName();
        Core::Log::Info("Steam: running as {} for app {}", name.value_or("an unnamed player"), _steamApp->value);
        return true;
    }
    _steam = std::make_unique<Steam::Unavailable>(client.error());
    if (_steamRequired)
    {
        Core::Log::Fatal("Steam: {}. This game runs through Steam: start it from your Steam library.",
                         Steam::ToString(client.error()));
        return false;
    }
    Core::Log::Warn("Steam: {}; running without it.", Steam::ToString(client.error()));
    return true;
}

bool Application::MountContent()
{
    if (auto result = Core::AssetSystem::Initialize(); !result)
    {
        Core::Log::Fatal("Failed to initialize asset system.");
        return false;
    }
    return true;
}

bool Application::InitializeCore()
{
    if (!MountContent())
    {
        return false;
    }

    _config = AppConfig::Load();
    _options = OptionsConfig::LoadFromJson(OptionsConfig::Defaults(_config));
    if (!_captureOptionsPath.empty())
    {
        std::ifstream file(_captureOptionsPath);
        if (!file)
        {
            Core::Log::Error("PerfCapture: could not open options '{}'.", _captureOptionsPath);
            return false;
        }
        std::stringstream text;
        text << file.rdbuf();
        _options = OptionsConfig::FromJsonText(text.str());
    }

    // A capture must not be paced. Under vsync the frame time is the display's
    // refresh interval and the GPU idles between presents — which both hides the
    // renderer's real cost and lets the driver drop the core clock, so the
    // measurement is taken on hardware that is no longer at speed.
    if (_perfCapture)
    {
        _options.frameSync = FrameSyncMode::FpsLimit;
        _options.fpsLimit = -1;
    }

    // A crash reporter's window changes no faster than the display shows it,
    // whatever the player chose for the game: unpaced, it spins a core.
    if (!_reportsOwnCrashes)
    {
        _options.frameSync = FrameSyncMode::VSync;
    }

    // Retention runs here rather than in the constructor because it is the game
    // config that says how many to keep. The counts are totals including this run.
    //
    // Both calls name this run's own artifact as protected. Relying on it
    // sorting newest is not enough: LaunchStamp() is local time, so a DST
    // fall-back or an NTP step backwards makes it sort oldest and it is deleted
    // first — the log while its descriptor is still open.
    //
    // Crash reports are pruned at startup, not at crash time — the crash handler
    // has no business enumerating a directory. This run's report does not exist
    // yet, so a run that does crash ends with keepDumps + 1 on disk until the
    // next launch trims it. Overshooting by one beats doing directory work with
    // a corrupt heap.
    //
    // A crash reporter keeps nothing of its own, and prunes nothing: the files it
    // reports are the newest there are.
    if (!_reportsOwnCrashes)
    {
        return true;
    }
    const std::filesystem::path &userRoot = Core::AssetSystem::GetUserRoot();
    const std::string logName = Core::Format("assisi-{}.log", Core::LaunchStamp());
    const std::string crashStem = CrashFileStem(Core::LaunchStamp());
    Core::PruneOldFiles(userRoot, "assisi-", ".log", _config.keepLogs, logName);
    Core::PruneOldFiles(userRoot, "crash-", kCrashLogExtension, _config.keepDumps,
                        crashStem + std::string(kCrashLogExtension));
    Core::PruneOldFiles(userRoot, "crash-", kCrashDumpExtension, _config.keepDumps,
                        crashStem + std::string(kCrashDumpExtension));

    // After the configs, so a reporter for a headless run is started headless.
    SetCrashReporter(CrashReporterCommand(_headless));
    return true;
}

bool Application::InitializeGraphics()
{
    const Window::WindowSize size = _window->GetFramebufferSize();
    const Render::Vulkan::Validation validation = _vulkanValidationRequired ? Render::Vulkan::Validation::Required
                                                                            : Render::Vulkan::Validation::BuildDefault;
    Core::TaskGroup::WhileWaiting whileWaiting = WhileStarting(GraphicsWork::Device);
    if (!whileWaiting)
    {
        return Render::RenderSystem::Initialize(*_window, size, validation);
    }
    // A laptop's graphics card may be asleep, and waking it takes over a second
    // in one call to the driver.
    bool initialized = false;
    Core::TaskGroup task(&_jobs, std::move(whileWaiting));
    task.Add("graphics-device", [this, size, validation, &initialized]
             { initialized = Render::RenderSystem::Initialize(*_window, size, validation); });
    task.Wait();
    return initialized;
}

bool Application::InitializePresentation()
{
    // The player's chosen size over the shipped default, the app's own
    // SetWindowSize over both, and the capture's over everything. Order matters
    // in one direction only: a capture must render exactly
    // what it was asked for, so whatever the options say, it is overwritten
    // below rather than consulted.
    if (_options.width)
    {
        _config.width = *_options.width;
    }
    if (_options.height)
    {
        _config.height = *_options.height;
    }
    if (_windowWidth > 0 && _windowHeight > 0)
    {
        _config.width = _windowWidth;
        _config.height = _windowHeight;
    }

    // A capture's requested resolution wins over both — the ledger needs both
    // 1440p and 1080p from the same committed config.
    if (_captureWidth > 0 && _captureHeight > 0)
    {
        _config.width = _captureWidth;
        _config.height = _captureHeight;
    }

    // GLFW wants a null-terminated string and an inline one carries no
    // terminator, so the window holds the only copy that has one.
    const std::string title(_config.title.View());

    Window::WindowConfiguration winCfg;
    winCfg.Width = _config.width;
    winCfg.Height = _config.height;
    winCfg.Title = title.c_str();
    // Undecorated for a capture, so the framebuffer is exactly the size asked
    // for: 1440p on a 1440p display does not fit once a title bar is added, and
    // a report labelled 1440p that rendered 2560x1400 is quoting a workload
    // nobody ran.
    winCfg.Undecorated = _perfCapture != nullptr || (_captureWidth > 0 && _captureHeight > 0);
    winCfg.Hidden = OpensWindowHidden();
    winCfg.SeeThrough = OpensSeeThrough();

    _window = std::make_unique<Window::WindowContext>(winCfg);
    if (!_window->IsValid())
    {
        Core::Log::Fatal("Failed to create window.");
        return false;
    }

    // Subscribe through WindowContext (the sole owner of GLFW callbacks) rather
    // than registering GLFW callbacks directly. WindowContext installs its own
    // in its constructor, so anything that installs GLFW callbacks after this
    // point must chain to them rather than replace them — a UI toolkit's backend
    // is the usual case, and the two both receiving input is the whole point.
    _window->OnFramebufferSize([this](int32_t width, int32_t height) { HandleFramebufferResize(width, height); });
    _window->OnWindowRefresh([this]() { RenderFrame(); });

    if (!InitializeGraphics())
    {
        Core::Log::Fatal("Failed to initialize render system.");
        return false;
    }

    _input = std::make_unique<Window::InputContext>(*_window);
    _input->SetMultiTapInterval(_options.MultiTapSeconds(_config));

    // The shipped bindings, then whatever the player rebound over the top.
    // Windowed only: a headless process has no devices to bind.
    LoadActionMap(_actions, _options.bindings);

    if (auto *vulkanContext = Render::RenderSystem::GetVulkanContext())
    {
        if (!_postProcess.Initialize({.device = vulkanContext->GetDevice(),
                                      .swapchainFramebufferInfo = vulkanContext->GetFramebufferInfo(),
                                      .vertexShaderSpvPath = "shaders/fullscreen.vert.spv",
                                      .tonemapShaderSpvPath = "shaders/tonemap.frag.spv",
                                      .fxaaShaderSpvPath = "shaders/fxaa.frag.spv"}))
        {
            Core::Log::Fatal("Failed to initialize post-process pipeline.");
            return false;
        }
        ConfigurePostProcess();
        // A pass that fails to build stays off and has said why; the tone map,
        // which every frame needs, failed fatally above.
        _passes = std::make_unique<Passes::AppPassGraph>();
        Core::TaskGroup tasks(&_jobs, WhileStarting(GraphicsWork::Screen));
        _passes->Initialize(Passes::AppPassInit{.device = vulkanContext->GetDevice(),
                                                .fullscreenVertexShader = _postProcess.FullscreenVertexShader()},
                            vulkanContext->GetFramebufferInfo(), tasks);

        // Built against the swapchain, which the UI draws onto after the post
        // chain has finished with it.
        if (!_uiPass.Initialize(vulkanContext->GetDevice(), vulkanContext->GetFramebufferInfo()))
        {
            Core::Log::Fatal("Failed to initialize the UI pass.");
            return false;
        }
        tasks.Wait();
        tasks.LogTimings("Application: built the post-process pipelines");
        _ui = std::make_unique<Mondrian::Ui>(_universalEvents);
        _ui->SetHoverFocuses(_config.uiHoverFocuses);
        _ui->SetScaleMatch(_config.uiScaleMatch);
        // The window outlives the UI: both belong to this Application, and the
        // UI is torn down first.
        Window::WindowContext *window = _window.get();
        _ui->SetClipboard(
            Mondrian::Clipboard{.read = [window] { return window->GetClipboardText(); },
                                .write = [window](std::string_view text) { window->SetClipboardText(text); }});
        Mondrian::Engine::UploadPlaceholderTexture(_uiPlaceholderTexture, vulkanContext->GetDevice());
        // Handed to the UI rather than kept here: game code has no route to the
        // pass that registered it, and an image whose asset has not arrived
        // wants exactly this texture.
        _ui->SetPlaceholderTexture(_uiPass.RegisterTexture(_uiPlaceholderTexture.NativeTexture()));
        // The UI and the pass are both this Application's, and the UI goes
        // first.
        _ui->SetTextureLoader([this](std::string_view vpath) { return LoadUiTexture(vpath); });
        _ui->SetAssetTextureLoader([this](Core::AssetId id) { return LoadUiTexture(id); });

        // A game with no font still runs, with no text: the UI is not what a
        // missing font should take down.
        if (std::expected<Mondrian::Font, Mondrian::FontLoadError> font = Mondrian::LoadFont(Mondrian::kUiFontPath);
            !font)
        {
            Core::Log::Error("UI: the font '{}' did not load ({}); the UI draws no text.", Mondrian::kUiFontPath,
                             Mondrian::ToString(font.error()));
        }
        else if (_uiFont = std::move(*font);
                 Mondrian::Engine::UploadFontAtlas(_uiFontAtlas, vulkanContext->GetDevice(), _uiFont))
        {
            _ui->SetFont(&_uiFont, _uiPass.RegisterTexture(_uiFontAtlas.NativeTexture()));
        }
        LoadUiSettings();

        // A capture is exactly the case the per-pass render-pass splits are
        // worth paying for: nobody is looking at this frame, and the whole point
        // of the run is to find out where the time went. An interactive run
        // starts with them off and turns them on from the Chiara panel, once it
        // is showing the thing worth measuring.
        if (_perfCapture && _capturePerPassTiming)
        {
            vulkanContext->SetPassTimingEnabled(true);
        }
    }

    _presentationInitialized = true;
    return true;
}

Window::WindowContext &Application::GetWindow() const
{
    ASSISI_ASSERT(_window != nullptr, "GetWindow() in a headless process - there is no window. Guard with "
                  "IsHeadless()/HasPresentation().");
    return *_window;
}

void Application::SyncUiInputMode()
{
    const bool wanted = _uiShown && _ui != nullptr && _ui->TakesInput();
    if (wanted == static_cast<bool>(_uiInputMode))
    {
        return;
    }
    if (wanted)
    {
        _uiInputMode = _input->PushInputMode(Window::InputMode::Ui);
        return;
    }
    _input->PopInputMode(_uiInputMode);
    _uiInputMode = {};
}

Window::InputContext &Application::GetInput() const
{
    ASSISI_ASSERT(_input != nullptr, "GetInput() in a headless process - there are no input devices. Guard with "
                  "IsHeadless()/HasPresentation().");
    return *_input;
}

Application::~Application()
{
    if (_stringResolverInstalled)
    {
        (void)Core::SetDisplayedStringResolver(std::move(_previousStringResolver));
    }

    // Render teardown only ran meaningful bring-up if the presentation
    // half was brought up — which a headless process skips entirely, while still
    // reporting a successful Initialize(). Tear the GPU stack down in order and
    // — crucially — here, before main() returns: the device lives in
    // RenderSystem's static, so leaving it to static destruction races the
    // dynamic loader that owns vulkan-1.dll (freeing the device through an
    // unloaded DLL is a crash). The GPU was already drained at the end of Run();
    // this only orders the releases: our own resources first, then the device last.
    if (_presentationInitialized)
    {
        // The pictures before the device; the UI, which outlives this, is
        // told there is nothing left to release them to.
        if (_ui != nullptr)
        {
            _ui->SetTargetHost({}, {});
        }
        _uiSurfaceDraws.clear();
        _uiSurfaces.clear();
        _retiredUiSurfaces.clear();
        _uiPass.Shutdown();
        _uiPlaceholderTexture = Render::Texture{};
        _uiFontAtlas = Render::Texture{};
        _uiTextures.clear();
        _uiMovieTextures.clear();
        _uiMovieUploads = nullptr;
        _readback = FrameReadback{};
        _passes.reset();
        _postProcess.Shutdown();
        Render::RenderSystem::Shutdown();
    }
}

void Application::RequestClose()
{
    _closeRequested = true;
    // Still forward it: the window is what a windowed process's OS-level close
    // path observes, and leaving the two out of sync would make an
    // externally-closed window and a programmatic close behave differently.
    if (_window)
    {
        _window->RequestClose();
    }
}

void Application::RefuseStart()
{
    _startupFailed = true;
    RequestClose();
}

bool Application::ShouldClose() const
{
    return _closeRequested || (_window && _window->ShouldClose());
}

double Application::SnapIntervalSeconds(int32_t refreshHz) const
{
    if (_headless || _options.FrameSnapping(_config) == FrameSnap::Unsnapped)
    {
        return 0.0;
    }
    if (_options.frameSync == FrameSyncMode::VSync)
    {
        return refreshHz > 0 ? 1.0 / static_cast<double>(refreshHz) : 0.0;
    }
    return _options.fpsLimit > 0 ? 1.0 / static_cast<double>(_options.fpsLimit) : 0.0;
}

void Application::SetPerfCapture(const PerfCaptureConfig &config)
{
    _perfCapture = std::make_unique<PerfCapture>(config);

    // A capture under vsync measures the display's refresh, not the renderer, so
    // the pacing comes off here rather than being left to whatever options.json
    // happens to say. Written into _options so the rest of the loop and the
    // vsync reconcile above both see one answer.
    // Neither the pacing nor the resolution is applied here, and for the same
    // reason: Initialize() replaces _options from options.json and _config from
    // the game config, both of which run after this. Setting them now looks right and
    // is silently undone — which is exactly what happened, and is why every
    // early capture ran vsync-locked to the display and reported frame times
    // taken while the GPU sat idle between presents. They are applied after
    // those loads instead.
    _captureWidth = config.width;
    _captureHeight = config.height;
    _capturePerPassTiming = config.perPassTiming;
    _captureImagePath = config.imagePath;
    _captureOptionsPath = config.optionsPath;
}

void Application::FinishCaptureImage(Render::Vulkan::VulkanContext &context, Render::FrameCapture &capture)
{
    nvrhi::IDevice *device = context.GetDevice();
    device->waitForIdle();
    const std::optional<Render::CapturedImage> image = capture.Read(device);
    if (!image || !Render::FrameCapture::WritePng(*image, _captureImagePath))
    {
        Core::Log::Error("PerfCapture: the picture could not be written to '{}'.", _captureImagePath);
        _captureFailed = true;
        return;
    }
    if (!CheckCaptureImage(*image, context.GetDeviceName()))
    {
        _captureFailed = true;
    }
}

void Application::SetExactResolution(int32_t width, int32_t height)
{
    _captureWidth = width;
    _captureHeight = height;
}

void Application::RecordCaptureFrame(double cpuMs, double gpuMs, double rawDt, Render::Vulkan::VulkanContext *context)
{
    PerfSample sample;
    sample.cpuMs = cpuMs;
    sample.gpuMs = gpuMs;
    sample.frameDeltaMs = rawDt * 1000.0;

    // Polled every frame rather than once: the clock guard's whole job is to
    // notice the hardware moving mid-run, and a single reading at either end
    // could not. Poll() returns the background worker's latest published sample
    // and never touches the driver, so this costs a copy.
    const Render::GpuTelemetrySample &telemetry = _captureTelemetry.Poll();
    sample.telemetryValid = telemetry.valid;
    sample.coreClockMhz = telemetry.coreClockMhz;
    sample.temperatureC = telemetry.temperatureC;
    sample.telemetrySequence = telemetry.sequence;

    _perfCapture->AddSample(sample);

    // After AddSample, which is what decides whether this frame counts.
    if (context != nullptr)
    {
        for (const Render::Vulkan::VulkanContext::PassTiming &pass : context->GetPassTimings())
        {
            _perfCapture->AddPassTiming(pass.name, static_cast<double>(pass.milliseconds));
        }
    }

    if (!_perfCapture->IsComplete() || _captureImagePending)
    {
        return;
    }

    _perfCapture->SetDeviceName(telemetry.valid ? telemetry.name : std::string{});

    // The extent actually rendered, read off the framebuffer rather than the
    // size that was requested: a window manager is free to hand back something
    // else, and a report quoting the request would be quoting a resolution that
    // was never drawn.
    if (_window)
    {
        const Window::WindowSize size = _window->GetFramebufferSize();
        _perfCapture->SetRenderExtent(static_cast<uint32_t>(size.Width), static_cast<uint32_t>(size.Height));
    }
    Core::Log::Info("{}", _perfCapture->FormatReport());
    if (!_perfCapture->WriteReport())
    {
        Core::Log::Error("PerfCapture: the report could not be written.");
    }
    if (_captureImagePath.empty())
    {
        RequestClose();
        return;
    }
    // RenderFrame takes the image on the next frame and closes after it.
    _captureImagePending = true;
}

namespace
{
using Clock = std::chrono::steady_clock;
/// Duration in fractional seconds — shared by the frame loop, SleepUntil, and the
/// slow-frame diagnostic, so the timing helpers agree on one representation.
using Seconds = std::chrono::duration<double>;

/// CPU frame time above which the main loop logs a per-phase breakdown (see the
/// slow-frame diagnostic in Run). Half a 60 Hz frame: high enough to stay quiet
/// in normal play, low enough that a streaming hitch is always reported.
constexpr double kSlowFrameMs = 8.0;

/// The longest frame the automatic exposure adapts over in one go, so a hitch
/// or the first frame does not jump it as far as a long pause would.
constexpr double kMaxExposureFrameSeconds = 0.25;

/// The GPU timers opened inside the app's hooks rather than by a declared pass:
/// the editor's three overlay passes.
constexpr std::uint32_t kHookPassTimers = 3;
static_assert(Passes::kAppPassTimerCount + Runtime::Passes::kScenePassTimerCount + kHookPassTimers <=
              Render::kMaxTimedPasses,
              "the frame opens more GPU timers than the timer pool holds");

/// Waits until `target` while wasting as little CPU as possible. sleep_for()
/// overshoots its request by a scheduler-dependent amount, so we can't sleep the
/// whole way (we'd overshoot `target`) nor spin the whole way (that pins a core).
/// We sleep to `target` minus a small self-tuning margin, then busy-spin only the
/// sub-margin residual. The margin tracks the recently observed sleep overshoot:
/// it ratchets up fast when a sleep runs long and decays slowly otherwise, so it
/// stays just big enough to avoid overshooting without over-reserving spin time.
///
/// On Linux (hi-res timers) the real overshoot is ~60us, so the margin converges
/// there and the spin all but vanishes; on Windows (even with a 1ms timer period)
/// it settles nearer 1ms. Static (not thread_local) is fine — only the main loop
/// calls this.
void SleepUntil(Clock::time_point target)
{
    static double marginSec = 1e-3; // conservative seed; converges within a few frames

    const double remainingSec = Seconds(target - Clock::now()).count();
    if (remainingSec > marginSec)
    {
        const double requestSec = remainingSec - marginSec;
        const Clock::time_point before = Clock::now();
        std::this_thread::sleep_for(Seconds(requestSec));
        const double overshootSec = std::max(0.0, Seconds(Clock::now() - before).count() - requestSec);

        // Ratchet up on a long sleep (with headroom), decay slowly otherwise;
        // clamp so one scheduling hiccup can't inflate the margin unboundedly and
        // so we never reserve more than a couple ms of spin.
        marginSec = std::clamp(std::max(overshootSec * 1.25, marginSec * 0.98), 50e-6, 3e-3);
    }

    while (Clock::now() < target)
    {
    } // spin the sub-margin residual (nothing at all if the sleep already reached target)
}
} // namespace

void Application::Run()
{
    if (!_initialized)
    {
        Core::Log::Error("Application::Run() called without a successful Initialize(); aborting.");
        std::fflush(nullptr);
        std::_Exit(EXIT_FAILURE);
    }

#ifdef _WIN32
    TimerResolutionScope timerResolution;
#endif

    const double physicsStep = 1.0 / _config.physicsHz;

    OnStart();

    // After OnStart and before the first frame: a sheet's texture is found by
    // its path through the asset index, which an editor builds in OnStart, and
    // the screens naming its sprites load during frames.
    if (_ui != nullptr)
    {
        LoadUiSprites(_uiSettings);
    }

    Clock::time_point prevTime = Clock::now();
    Clock::time_point nextRenderTime = Clock::now();
    FrameTimeSnapper snapper;
    FixedStepClock fixedClock(physicsStep, _config.maxFixedStepsPerFrame);

    // Read again with the frame stats, not every frame: the query is a round
    // trip to the display server on some platforms.
    int32_t refreshHz = _headless ? 0 : _window->RefreshRateHz();

    double fpsAccum = 0.0;
    int32_t fpsFrameCount = 0;
    double cpuMsAccum = 0.0;
    double gpuMsAccum = 0.0;

    // Headless pacing target: the next fixed tick. A windowed process paces on
    // frames (vsync or the FPS cap); a server has no frames, so without this it
    // would spin a core running an accumulator loop that mostly does nothing.
    Clock::time_point nextTickTime = Clock::now();

    while (!ShouldClose())
    {
        ASSISI_PROFILE_SCOPE("Frame");
        ASSISI_PROFILE_FRAME();

        // Frame pacing happens *first*, before input is polled and before the
        // frame clock starts.
        //
        // Two reasons, and the second is why it is here rather than just before
        // the render it paces. Input polled after the sleep is acted on
        // immediately, where sleeping mid-frame leaves every input up to a whole
        // pacing interval stale by the time it reaches the screen — 5 ms of the
        // 7 ms frame, on a 144 cap. And sitting above `now` puts the sleep outside
        // the measured window entirely, so cpuMs does not have to subtract it back
        // out; one less term to keep in sync with the rest of the loop.
        //
        // The cost is that render start jitters with however long input,
        // fixed-update and update took: ~0.16 ms against ~5 ms of latency saved.
        //
        // Pacing is exclusive with vsync: only cap in FpsLimit mode with a
        // finite limit. In VSync mode FIFO present paces us; with an unlimited
        // cap (fpsLimit < 0) we run as fast as the GPU allows.
        //
        // A headless process has no render to pace, so it paces the *tick*
        // instead — same placement, same reasoning, a different target.
        double sleepMs = 0.0;
        if (_headless)
        {
            ASSISI_PROFILE_SCOPE("pacing-sleep");

            // Pace to the next fixed tick with the same self-tuning sleep the
            // FPS cap uses. Advancing the target by exactly one step (rather
            // than from "now") keeps the tick rate honest across a long run: a
            // step that overruns is absorbed by the next one being shorter,
            // instead of every step drifting later by the overshoot.
            const Clock::time_point sleepStart = Clock::now();
            nextTickTime += std::chrono::duration_cast<Clock::duration>(Seconds(physicsStep));
            if (nextTickTime < sleepStart)
            {
                // Fell far enough behind that catching up tick-by-tick would
                // spiral. Give up the lost time rather than chase it.
                nextTickTime = sleepStart;
            }
            SleepUntil(nextTickTime);
            sleepMs = Seconds(Clock::now() - sleepStart).count() * 1000.0;
        }
        else if (!_window->IsShown())
        {
            ASSISI_PROFILE_SCOPE("pacing-sleep");
            const Clock::time_point sleepStart = Clock::now();
            std::this_thread::sleep_for(kHiddenFrame);
            sleepMs = Seconds(Clock::now() - sleepStart).count() * 1000.0;
        }
        else if (_options.frameSync == FrameSyncMode::FpsLimit && _options.fpsLimit > 0)
        {
            ASSISI_PROFILE_SCOPE("pacing-sleep");
            const Clock::time_point sleepStart = Clock::now();
            SleepUntil(nextRenderTime);
            sleepMs = Seconds(Clock::now() - sleepStart).count() * 1000.0;

            // Advance the target rather than restarting it from now. SleepUntil
            // can only overshoot, so `= now + period` absorbs every overshoot
            // permanently and runs a hair under the cap forever — 6.999 ms against
            // a 6.944 ms period, 142.9 fps instead of 144. Accumulating the period
            // corrects the overshoot on the next frame instead.
            const Clock::duration period =
                std::chrono::duration_cast<Clock::duration>(Seconds(1.0 / _options.fpsLimit));
            nextRenderTime += period;

            // Unless we have fallen more than a frame behind — after a hitch or
            // a breakpoint, a target in the past would make the next several
            // frames skip their sleep entirely to "catch up", which is a burst
            // of unpaced frames rather than a recovery. Resnap instead.
            const Clock::time_point resumed = Clock::now();
            if (nextRenderTime < resumed)
            {
                nextRenderTime = resumed + period;
            }
        }

        const Clock::time_point now = Clock::now();
        const double rawDt = Seconds(now - prevTime).count();
        const double dt = std::min(rawDt, 0.25);
        prevTime = now;

        // Per-phase stopwatches for the slow-frame diagnostic below. Cheap
        // (steady_clock reads), and only reported when a frame actually spikes.
        const auto phaseMs = [](Clock::time_point from, Clock::time_point to)
                             { return Seconds(to - from).count() * 1000.0; };

        const Clock::time_point inputStart = Clock::now();
        {
            ASSISI_PROFILE_SCOPE("input");

            // A headless process has neither window nor input devices; the whole
            // phase is skipped rather than null-guarded per call, so the profile
            // slice reads as an empty phase instead of a fictitious one.
            if (!_headless)
            {
                Window::WindowContext::PollEvents();
                _input->Poll();

                // Before the fixed update, so the UI takes what it consumes
                // before any system can read it.
                _uiShown = ShowsGameUi();
                if (_uiShown)
                {
                    ASSISI_PROFILE_SCOPE("ui-input");
                    _uiTime += rawDt;

                    const InputClaim claim = ClaimedOverUi();
                    const Mondrian::Point pointer = ToDevicePixels(_input->MousePosition(), _window->GetWindowSize(),
                                                                   _window->GetFramebufferSize());
                    const Mondrian::InputResult used =
                        _ui->ProcessInput(GatherUiInput(*_input, _actions, _uiTime, pointer, claim));
                    ApplyUiResult(*_input, used, claim);

                    // Not while something over the UI has the pointer — the
                    // editor's panels set their own shapes — and not while the
                    // game has it captured, where the only shape is none.
                    if (!claim.pointer && !_input->IsMouseCaptured())
                    {
                        _window->SetCursorShape(used.cursor);
                    }
                }
            }
        }
        const Clock::time_point inputEnd = Clock::now();

        {
            // After the UI has taken its clicks and before any tick, so what
            // PreUpdate gets ready is in place for the first one.
            ASSISI_PROFILE_SCOPE("pre-update");
            OnPreUpdate(static_cast<float>(dt));
            _universalEvents.MarkTicks();
        }
        const Clock::time_point preUpdateEnd = Clock::now();

        // Whether this frame runs no fixed step, which is when what was pushed
        // before the steps waits for the next one.
        bool ranNoSteps = false;

        {
            // One scope for the whole substep loop rather than one per substep:
            // what matters is the total the frame paid, and N nested identical
            // slices would bury it.
            ASSISI_PROFILE_SCOPE("fixed-update");

            // Snapped before the hook, which a benchmark uses to replace the
            // frame's time with its own run clock's.
            const double snapped = snapper.Snap(dt, SnapIntervalSeconds(refreshHz));
            const uint32_t steps = fixedClock.Advance(SimulationSeconds(snapped));
            ranNoSteps = steps == 0;
            for (uint32_t step = 0; step < steps; ++step)
            {
                // The network clock. Incremented with the step, before the hook,
                // so OnFixedUpdate and every system it runs sees the tick they
                // are simulating rather than the one they just finished.
                ++_simTick;
                OnFixedUpdate(static_cast<float>(physicsStep));
            }
        }
        const Clock::time_point fixedEnd = Clock::now();

        // How far we are into the *next* physics step — the blend factor
        // OnRender uses to interpolate physics-driven state between the last
        // two fixed steps.
        _interpolationAlpha = static_cast<float>(fixedClock.Alpha());

        // Run work marshalled back to the main thread (Jobs().RunOnMain) at this
        // safe point — before OnUpdate's systems run and before any render command
        // list is open. This is where deferred level loads land (see GameApp);
        // background async results (streaming) publish here too. The budget (0 =
        // unbounded by default) lets an app spread a burst of streaming asset
        // publishes across frames — see SetMainThreadTaskBudget.
        {
            ASSISI_PROFILE_SCOPE("drain-main");
            _jobs.DrainMain(_mainThreadTaskBudget);

            // System installs queued by a blueprint spawn land here too, and for
            // the same reason the loads above do: spawning usually happens inside
            // a system, and SystemRegistry invalidates its cached execution order
            // on every registration — so registering mid-walk mutates what is
            // being iterated. Before OnUpdate, so a spawn made last frame is
            // running this one. Through the app, which is what owns the worlds the
            // queues live on.
            InstallQueuedSystems();
        }
        if (_audioDevice.has_value())
        {
            ASSISI_PROFILE_SCOPE("audio");
            // A device unplugged since last frame moves to the default one here,
            // and sounds that finished give their slots back.
            _audioDevice->Update();
            _mixer->Update();
        }
        {
            ASSISI_PROFILE_SCOPE("steam");
            // What Steam queued since last frame, such as the overlay opening,
            // before any system reads it.
            _steam->Update();
        }
        const Clock::time_point drainEnd = Clock::now();

        {
            ASSISI_PROFILE_SCOPE("update");
            OnUpdate(static_cast<float>(dt));
        }
        const Clock::time_point updateEnd = Clock::now();

        // After OnUpdate and directly before the render, so what the UI shows is
        // this frame's state rather than the last one's.
        if (_uiShown)
        {
            ASSISI_PROFILE_SCOPE("ui-sync");
            const Window::WindowSize size = _window->GetFramebufferSize();
            _ui->Sync({.width = static_cast<uint32_t>(std::max(size.Width, 0)),
                       .height = static_cast<uint32_t>(std::max(size.Height, 0))});
            NoteRedrawnUiSurfaces();
        }
        UpdateUiMovies();
        if (!_headless)
        {
            SyncUiInputMode();
        }
        const Clock::time_point uiSyncEnd = Clock::now();

        // Reconcile the swapchain's present mode with the frame-sync option HERE,
        // between frames — never inside RenderFrame(), which recreates the
        // swapchain mid command-list and destroys resources the frame still uses.
        // SetVSync() no-ops when already in the requested state, so this is a cheap
        // compare every frame and only recreates when the user actually changed it.
        // Applies the persisted option on the first iteration too.
        Render::Vulkan::VulkanContext *vulkanContext = _headless ? nullptr : Render::RenderSystem::GetVulkanContext();
        if (vulkanContext)
        {
            // Scoped so it cannot show as a blank gap between two slices. Normally
            // a compare and nothing else; when the user does flip the option it
            // rebuilds the swapchain, and a multi-millisecond stall with no slice
            // under it is exactly the kind of hole that sends you hunting in the
            // wrong place.
            ASSISI_PROFILE_SCOPE("vsync-reconcile");
            vulkanContext->SetVSync(_options.frameSync == FrameSyncMode::VSync);
        }

        // The brackets stay taken in headless too: renderMs then measures the
        // empty phase rather than going stale, so `unaccounted` below keeps
        // meaning the same thing on a server as it does in a window.
        const Clock::time_point renderStart = Clock::now();
        if (!_headless)
        {
            RenderFrame();
        }
        const Clock::time_point renderEnd = Clock::now();
        // Before the flush, which is what ends the frame's events. Once per
        // frame however many systems asked, since the answer is the same.
        if (!_universalEvents.Read<QuitRequested>().empty())
        {
            OnQuitRequested();
        }
        {
            ASSISI_PROFILE_SCOPE("flush");
            // What waits for the next step is kept only on a frame that ran
            // none. After a step, every ticking world has read it, and a world
            // that is not ticking keeps nothing, so a long pause piles nothing up.
            _universalEvents.EndFrame(/*keepPending=*/ ranNoSteps);
            FlushDeferred();
        }
        const Clock::time_point flushEnd = Clock::now();

        // Frame-time accounting. CPU frame time is this loop iteration's
        // wall-clock minus the one interval the CPU is deliberately idle inside
        // it: the frames-in-flight throttle where BeginFrame() blocks on the GPU
        // (reported by the context). What's left is the real CPU cost, so
        // comparing it against the GPU timer-query time shows which side is
        // bound. The pacing sleep happens above `now`, outside the window this
        // measures, so it needs no correction here.
        const double gpuWaitMs = vulkanContext ? vulkanContext->GetLastGpuWaitMs() : 0.0;
        const double cpuMs = std::max(0.0, Seconds(Clock::now() - now).count() * 1000.0 - gpuWaitMs);
        const double gpuMs = vulkanContext ? static_cast<double>(vulkanContext->GetLastGpuFrameTimeMs()) : 0.0;

        // Slow-frame diagnostic. A spike is only actionable if you know which phase
        // ate it — and, crucially, whether ANY phase did. `unaccounted` is the gap
        // between the frame's measured CPU time and the sum of its phases: when the
        // phases are all small but the frame is long, the main thread was not doing
        // work, it was descheduled (the streaming/physics pools oversubscribing the
        // CPU). That distinction picks the fix, so it is reported explicitly.
        const double inputMs = phaseMs(inputStart, inputEnd);
        const double preUpdateMs = phaseMs(inputEnd, preUpdateEnd);
        const double fixedMs = phaseMs(preUpdateEnd, fixedEnd);
        const double drainMs = phaseMs(fixedEnd, drainEnd);
        const double updateMs = phaseMs(drainEnd, updateEnd);
        const double uiSyncMs = phaseMs(updateEnd, uiSyncEnd);
        const double renderMs = phaseMs(renderStart, renderEnd);
        const double flushMs = phaseMs(renderEnd, flushEnd);

        // The render bracket contains the GPU wait (every accumulation site sits
        // inside RenderFrame's callees) but cpuMs already had it subtracted, so
        // summing the raw phases would bias `unaccounted` low by the whole wait.
        // Under VSync, where that wait is most of the frame, the figure would sit
        // pinned at zero and hide exactly the descheduling it exists to reveal.
        const double renderCpuMs = std::max(0.0, renderMs - gpuWaitMs);
        const double accounted =
            inputMs + preUpdateMs + fixedMs + drainMs + updateMs + uiSyncMs + renderCpuMs + flushMs;

        // Deliberately not clamped. A persistently negative value means the
        // accounting itself is wrong — a phase double-counted, or a new one added
        // without a bracket — and that is worth seeing rather than flooring away.
        const double unaccountedMs = cpuMs - accounted;

        ASSISI_PROFILE_COUNTER("frame/cpu-ms", cpuMs);
        ASSISI_PROFILE_COUNTER("frame/gpu-ms", gpuMs);
        ASSISI_PROFILE_COUNTER("frame/gpu-wait-ms", gpuWaitMs);
        ASSISI_PROFILE_COUNTER("frame/sleep-ms", sleepMs);
        ASSISI_PROFILE_COUNTER("frame/unaccounted-ms", unaccountedMs);
        ASSISI_PROFILE_COUNTER("jobs/worker-queue-depth", static_cast<double>(_jobs.WorkerQueueDepth()));
        ASSISI_PROFILE_COUNTER("jobs/main-queue-depth", static_cast<double>(_jobs.MainQueueDepth()));
        PumpChiaraCounters();

        // A pointer to the capture rather than the breakdown itself: a spike you
        // can see in the log but not explain is worse than useless, and the
        // explanation is one dump away.
        if (cpuMs >= kSlowFrameMs)
        {
            Core::Log::Info("Slow frame {} - {:.2f} ms cpu (gpu {:.2f}, wait {:.2f}, unaccounted {:.2f}); "
                            "dump a capture for the breakdown",
                            Chiara::CurrentFrame(), cpuMs, gpuMs, gpuWaitMs, unaccountedMs);
        }

        // Record raw (un-averaged) per-frame samples for the plots so spikes stay
        // visible; the numeric readout uses the smoothed averages below. The full
        // frame delta (rawDt, including any vsync/pacing wait) drives the 1%-low
        // and min/max stats — that's the pacing the player actually feels.
        _cpuHistory[static_cast<std::size_t>(_frameHistoryOffset)] = static_cast<float>(cpuMs);
        _gpuHistory[static_cast<std::size_t>(_frameHistoryOffset)] = static_cast<float>(gpuMs);
        _frameTimeHistory[static_cast<std::size_t>(_frameHistoryOffset)] = static_cast<float>(rawDt * 1000.0);
        _frameHistoryOffset = (_frameHistoryOffset + 1) % kFrameHistory;
        if (_frameSampleCount < kFrameHistory)
        {
            ++_frameSampleCount;
        }

        if (_perfCapture && !AssetsStreaming())
        {
            RecordCaptureFrame(cpuMs, gpuMs, rawDt, vulkanContext);
        }

        fpsAccum += rawDt;
        cpuMsAccum += cpuMs;
        gpuMsAccum += gpuMs;
        ++fpsFrameCount;
        if (fpsAccum >= 0.5)
        {
            _fps = static_cast<int32_t>(static_cast<double>(fpsFrameCount) / fpsAccum);
            _cpuFrameMs = cpuMsAccum / fpsFrameCount;
            _gpuFrameMs = gpuMsAccum / fpsFrameCount;
            fpsAccum = 0.0;
            cpuMsAccum = 0.0;
            gpuMsAccum = 0.0;
            fpsFrameCount = 0;

            // The window may have moved to another display since.
            if (!_headless)
            {
                refreshHz = _window->RefreshRateHz();
            }
        }
    }

    // Drain the GPU before any teardown begins. Render resources are owned all
    // over (OnShutdown below, then _postProcess/DebugUI in ~Application), but
    // the device itself lives in RenderSystem's static and isn't destroyed
    // until after main() returns — so without this, resources are freed while
    // the last frame's command buffer is still in flight (validation:
    // "destroy ... currently in use by VkCommandBuffer", then a crash).
    if (_presentationInitialized)
    {
        if (Render::Vulkan::VulkanContext *vulkanContext = Render::RenderSystem::GetVulkanContext())
        {
            vulkanContext->GetDevice()->waitForIdle();
            // Before the process ends without waiting for workers: a screenshot
            // taken just before quitting is still written in full.
            FinishScreenshots(vulkanContext->GetDevice());
        }
    }

    OnShutdown();

    // Shuts Steam down, which the destructors skipped below never would.
    _steam.reset();

    // A run the validation layer found errors in fails, so a test that drives it
    // cannot pass on a log nobody read.
    const uint32_t validationErrors = Render::Vulkan::VulkanContext::ValidationErrorCount();
    if (validationErrors > 0u)
    {
        Core::Log::Error("Application: this run raised {} Vulkan validation errors.", validationErrors);
    }

    // The process ends here instead of unwinding. Workers may be mid-way through a
    // texture encode that takes seconds, and waiting for it makes a closed window
    // hang; tearing down around it instead has workers call into objects already
    // destroyed. Nothing left needs a destructor to reach disk: log sinks flush
    // every line and a capture report is written during the frame loop, so only
    // the stdio buffers remain.
    std::cout.flush();
    std::cerr.flush();
    std::fflush(nullptr);
    std::_Exit(_startupFailed || _captureFailed || validationErrors > 0u ? EXIT_FAILURE : EXIT_SUCCESS);
}

namespace
{
/// @brief `gpu/<pass>` for a pass name, kept alive for the process.
///
/// A counter's name is stored by pointer and read long after the emit, so it
/// must outlive the frame. Pass names are literals and there are a handful, so
/// keying the table by the literal's address makes a repeat lookup a pointer
/// compare and never builds the same string twice.
[[nodiscard]] const char *GpuPassCounterName(const char *pass)
{
    static std::unordered_map<const char *, std::string> names;
    auto [entry, inserted] = names.try_emplace(pass);
    if (inserted)
    {
        entry->second = std::string("gpu/") + pass;
    }
    return entry->second.c_str();
}
} // namespace

void Application::PumpChiaraCounters()
{
    ASSISI_PROFILE_SCOPE("chiara-counters");

    // Resident set is a syscall, so it is sampled on a schedule rather than every
    // frame. A quarter-second cadence is far finer than any memory trend worth
    // seeing and stays invisible in the frame budget.
    static constexpr uint64_t kRssSampleInterval = 15;
    if (Chiara::CurrentFrame() % kRssSampleInterval == 0)
    {
        ASSISI_PROFILE_COUNTER("mem/process-rss-bytes", static_cast<double>(Core::ProcessResidentBytes()));

        // Render resolution, on the same schedule. GPU cost is dominated by
        // fragment work, so it scales with pixel count — which makes every
        // frame/gpu-ms number meaningless unless you know the size it was
        // measured at. A window the compositor sized differently between two
        // runs is invisible in the numbers and silently invalidates the
        // comparison; recording it makes a capture self-describing.
        if (_window != nullptr)
        {
            const Window::WindowSize fb = _window->GetFramebufferSize();
            ASSISI_PROFILE_COUNTER("render/framebuffer-width", static_cast<double>(fb.Width));
            ASSISI_PROFILE_COUNTER("render/framebuffer-height", static_cast<double>(fb.Height));
        }
    }

    // Per-pass GPU time, when the panel has asked for it. Empty otherwise, so
    // this costs a load and a branch on a normal frame. These are the only
    // numbers in a capture that describe the device rather than the thread that
    // fed it, which is the half of a frame no scope tree can reach.
    if (Render::Vulkan::VulkanContext *context = Render::RenderSystem::GetVulkanContext())
    {
        for (const Render::Vulkan::VulkanContext::PassTiming &pass : context->GetPassTimings())
        {
            ASSISI_PROFILE_COUNTER(GpuPassCounterName(pass.name), static_cast<double>(pass.milliseconds));
        }
    }

    // Streams a running session's events to disk before the rings can wrap over
    // them. Returns immediately unless one is running, and even then only does
    // real work when a buffer is filling — so the cost of asking every frame is
    // a couple of atomic loads.
    Chiara::PumpSession();

    // Physics allocation *churn* per frame, differenced from running totals —
    // Jolt's free hook takes no size, so residency is not knowable without a
    // header on every block. Churn is the perf-relevant signal anyway: a frame
    // that allocates is a frame that will pay to free.
    const Physics::JoltAllocationStats jolt = Physics::GetJoltAllocationStats();
    ASSISI_PROFILE_COUNTER("physics/alloc-count-per-frame", static_cast<double>(jolt.count - _lastJoltAllocCount));
    ASSISI_PROFILE_COUNTER("physics/alloc-bytes-per-frame", static_cast<double>(jolt.bytes - _lastJoltAllocBytes));
    _lastJoltAllocCount = jolt.count;
    _lastJoltAllocBytes = jolt.bytes;
}

void Application::RenderFrame()
{
    auto *vulkanContext = Render::RenderSystem::GetVulkanContext();
    if (!vulkanContext)
    {
        return;
    }
    // Nothing may be presented to a window that was never shown.
    if (!_window->IsShown())
    {
        return;
    }

    ASSISI_PROFILE_SCOPE("render");

    const std::optional<OpeningPicture> opening = Opening();
    vulkanContext->SetSeeThrough(opening && opening->seeThrough);

    std::optional<Render::RenderFrame> frame;
    {
        ASSISI_PROFILE_SCOPE("begin-frame");
        frame = vulkanContext->BeginFrame();
    }
    if (!frame.has_value())
    {
        // Minimized, or the swapchain is stale and about to be resized. Uploads
        // go on without frames, such as a movie's pictures, and ending a frame
        // is what lets go of the memory they used.
        vulkanContext->GetDevice()->runGarbageCollection();
        return;
    }
    if (opening)
    {
        frame->commandList->clearTextureFloat(frame->colorTexture, nvrhi::AllSubresources,
                                              nvrhi::Color(0.f, 0.f, 0.f, 0.f));
        _uiPass.BeginFrame();
        _uiPass.Draw(frame->commandList, frame->framebuffer, *opening->behindUi);
        _uiPass.Draw(frame->commandList, frame->framebuffer, _ui->GetDrawList());
        _uiPass.Draw(frame->commandList, frame->framebuffer, *opening->overUi);
        vulkanContext->EndFrame();
        return;
    }

    // Each image the passes name, at the surface this frame's route puts it on.
    // The scene always draws offscreen, in HDR: the swapchain cannot hold
    // radiance.
    const Render::RenderTarget swapchain{.framebuffer = frame->framebuffer,
                                         .colorTexture = frame->colorTexture,
                                         .depthTexture = frame->depthTexture,
                                         .width = frame->width,
                                         .height = frame->height};
    const Render::ChainRoute &route = _postProcess.Route();
    Passes::SceneTarget sceneTarget{_postProcess.Target(route.sceneTarget, swapchain)};
    Passes::SceneHdr sceneHdr{_postProcess.Target(route.sceneHdr, swapchain)};
    Passes::ToneMapped toneMapped{_postProcess.Target(route.toneMapped, swapchain)};
    Passes::Display display{_postProcess.Target(route.display, swapchain)};
    Passes::Screen screen{swapchain};
    Passes::AppImports imports{.frameHooks = *this,
                               .postProcess = _postProcess,
                               .quadPass = _uiPass,
                               .sceneTarget = sceneTarget,
                               .sceneHdr = sceneHdr,
                               .toneMapped = toneMapped,
                               .display = display,
                               .screen = screen};

    // The window-refresh callback also draws, so the time between draws is
    // measured here rather than taken from the loop.
    const Clock::time_point now = Clock::now();
    const float frameSeconds =
        static_cast<float>(std::min(Seconds(now - _lastPostProcess).count(), kMaxExposureFrameSeconds));
    _lastPostProcess = now;

    // The game UI is part of the finished frame, so it draws before the capture.
    // A redraw from the window-refresh callback shows the last frame's list,
    // which is still current. Null only if that callback fires during bring-up,
    // before the UI exists.
    GatherUiSurfaces();
    _uiPass.BeginFrame();
    const Passes::AppFrame appFrame{.tonemap = _options.tonemap,
                                    .gameUi = _ui && _uiShown ? &_ui->GetDrawList() : nullptr,
                                    .uiSurfaces = _uiSurfaceDraws,
                                    .clearColor = Math::ToLinear(_config.clearColor),
                                    .frameSeconds = frameSeconds,
                                    .route = route,
                                    .bloomEnabled = _options.bloomEnabled,
                                    .captureFrame = (_captureImagePending && !_closeRequested) ||
                                                    !_frameImagePath.empty()};
    if (_passes)
    {
        _passes->Run(imports, frame->commandList, appFrame);
    }

    // What reaches the screen, debug UI and all. After the UI, which is also
    // where a request for one is made, so the shot is of the frame that asked.
    Render::FrameCapture screenshot;
    std::string screenshotPath;
    screenshotPath.swap(_screenshotPath);
    const bool screenshotRecorded =
        !screenshotPath.empty() && screenshot.Record(vulkanContext->GetDevice(), frame->commandList, frame->colorTexture);

    {
        ASSISI_PROFILE_SCOPE("end-frame");
        vulkanContext->EndFrame();
    }

    // After EndFrame, which submits the list the copy was recorded on. The flag
    // stays set so the capture's report is not written a second time.
    if (_readback.captured)
    {
        FinishCaptureImage(*vulkanContext, _readback.capture);
        RequestClose();
    }
    if (_readback.requestedTaken)
    {
        (void)_readback.requested.Write(vulkanContext->GetDevice(), _readback.requestedPath);
    }
    _readback = FrameReadback{};
    // Read back frames later rather than now: waiting here would stall this
    // frame on the GPU, and the PNG encode is a worker's job.
    if (screenshotRecorded)
    {
        if (screenshot.MarkSubmitted(vulkanContext->GetDevice()))
        {
            _pendingScreenshots.push_back(
                PendingScreenshot{.capture = std::move(screenshot), .path = std::move(screenshotPath)});
        }
        else
        {
            (void)screenshot.Write(vulkanContext->GetDevice(), screenshotPath);
        }
    }
    CollectScreenshots(vulkanContext->GetDevice());
}

void Application::DrawScene(Render::RenderFrame &frame, Passes::SceneLook &look)
{
    OnRender(frame);
    // The app sets both while it draws, so they are read after.
    look = Passes::SceneLook{.settings = Render::Sanitized(_scenePostProcess), .passthrough = _tonemapPassthrough};
}

void Application::DrawOverlays(Render::RenderFrame &frame)
{
    OnRenderOverlays(frame);
}

void Application::DrawUi(Render::RenderFrame &frame)
{
    // What happens inside belongs to whoever overrode this: bringing a UI
    // toolkit up, drawing into it and submitting it are that layer's business,
    // and an application that draws no UI spends nothing here.
    OnRenderUi(frame);
}

void Application::CaptureFrame(nvrhi::ICommandList *commandList, nvrhi::ITexture *screen)
{
    nvrhi::IDevice *device = Render::RenderSystem::GetVulkanContext()->GetDevice();
    if (_captureImagePending && !_closeRequested)
    {
        _readback.captured = _readback.capture.Record(device, commandList, screen);
        if (!_readback.captured)
        {
            RequestClose();
        }
    }

    // A picture an app asked for, which unlike the capture's does not end the run.
    _readback.requestedPath.swap(_frameImagePath);
    _readback.requestedTaken =
        !_readback.requestedPath.empty() && _readback.requested.Record(device, commandList, screen);
}

void Application::CollectScreenshots(nvrhi::IDevice *device)
{
    std::erase_if(_screenshotWrites, [](const Core::Task<bool> &write) { return write.IsComplete(); });
    for (std::size_t i = 0; i < _pendingScreenshots.size();)
    {
        PendingScreenshot &pending = _pendingScreenshots[i];
        if (!pending.capture.Ready(device))
        {
            ++i;
            continue;
        }
        if (std::optional<Render::CapturedImage> image = pending.capture.Read(device))
        {
            _screenshotWrites.push_back(
                _jobs.Run(Core::Pool::Worker, [image = std::move(*image), path = std::move(pending.path)]
                          { return Render::FrameCapture::WritePng(image, path); }));
        }
        _pendingScreenshots.erase(_pendingScreenshots.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

void Application::FinishScreenshots(nvrhi::IDevice *device)
{
    for (PendingScreenshot &pending : _pendingScreenshots)
    {
        if (const std::optional<Render::CapturedImage> image = pending.capture.Read(device))
        {
            (void)Render::FrameCapture::WritePng(*image, pending.path);
        }
    }
    _pendingScreenshots.clear();
    for (Core::Task<bool> &write : _screenshotWrites)
    {
        write.Wait();
    }
    _screenshotWrites.clear();
}

void Application::InitializeAudio()
{
    // A game that declares no buses of its own has the defaults, which is not an error.
    Audio::BusLayout layout = Audio::BusLayout::Defaults();
    Audio::BusConfig declared;
    if (const std::expected<void, Core::ConfigError> read = Core::ReadConfig(Audio::kBusConfigPath, declared); !read)
    {
        Core::Log::Info("Audio: no bus declarations at '{}' ({}); only the default buses exist.",
                        Audio::kBusConfigPath, Core::ToString(read.error()));
    }
    else if (std::expected<Audio::BusLayout, Audio::AudioError> fromConfig = Audio::BusLayout::FromConfig(declared);
             !fromConfig)
    {
        Core::Log::Warn("Audio: the buses in '{}' were refused ({}); only the default buses exist.",
                        Audio::kBusConfigPath, Audio::ToString(fromConfig.error()));
    }
    else
    {
        layout = std::move(*fromConfig);
    }

    std::expected<std::unique_ptr<Audio::Mixer>, Audio::AudioError> mixer = Audio::Mixer::Create(layout);
    if (!mixer)
    {
        Core::Log::Error("Audio: the mixer could not be built ({}); the game has no audio.",
                         Audio::ToString(mixer.error()));
        return;
    }
    _mixer = std::move(*mixer);

    // Silence on the null backend rather than no device at all, so sounds still
    // start and finish and nothing that waits on one waits forever.
    for (const Audio::AudioBackend backend : {Audio::AudioBackend::Default, Audio::AudioBackend::Null})
    {
        std::expected<Audio::AudioContext, Audio::AudioError> context = Audio::AudioContext::Create(backend);
        if (!context)
        {
            Core::Log::Warn("Audio: no backend ({}).", Audio::ToString(context.error()));
            continue;
        }
        std::expected<Audio::AudioDevice, Audio::AudioError> device =
            Audio::AudioDevice::Open(*context, std::nullopt, _options.speakers);
        if (!device)
        {
            Core::Log::Warn("Audio: {} would not open a device ({}).", context->BackendName(),
                            Audio::ToString(device.error()));
            continue;
        }
        if (const std::expected<void, Audio::AudioError> started = device->Start(*_mixer); !started)
        {
            Core::Log::Warn("Audio: {} would not start ({}).", context->BackendName(),
                            Audio::ToString(started.error()));
            continue;
        }
        Core::Log::Info("Audio: playing on {} through {}, in {}.", device->CurrentDeviceName(), context->BackendName(),
                        Audio::ToString(device->Layout()));
        _audioContext = std::move(*context);
        _audioDevice  = std::move(*device);
        break;
    }
    if (!_audioDevice.has_value())
    {
        Core::Log::Error("Audio: no device would open, not even a silent one; the game has no audio.");
        _mixer.reset();
    }
}

void Application::LoadUiSettings()
{
    // A project with no UI settings has no tables, themes or sheets, which is
    // not an error.
    Mondrian::UiConfig settings;
    if (const std::expected<void, Core::ConfigError> read = Core::ReadConfig(Mondrian::kUiConfigPath, settings); !read)
    {
        Core::Log::Info("UI: no UI settings at '{}' ({}); the UI has no string tables, themes or sprite sheets.",
                        Mondrian::kUiConfigPath, Core::ToString(read.error()));
        return;
    }
    LoadUiStrings(settings);
    LoadUiThemes(settings);
    _uiSettings = std::move(settings);
}

void Application::LoadUiSprites(const Mondrian::UiConfig &settings)
{
    const std::expected<Mondrian::SpriteSheets, Mondrian::SpriteSheetLoadError> sheets =
        Mondrian::LoadSpriteSheets(settings);
    if (!sheets)
    {
        Core::Log::Error("UI: the sprite sheet '{}' did not load ({}); every sprite shows the placeholder.",
                         sheets.error().vpath, Mondrian::ToString(sheets.error().error));
        return;
    }
    for (const Mondrian::ListedSheet &sheet : sheets->listed)
    {
        // A sheet whose texture did not load, which LoadUiTexture has said,
        // leaves its sprites out, and a screen naming one shows the
        // placeholder.
        if (const std::optional<Mondrian::Sprite> texture = LoadUiTexture(sheet.document.texture.View()))
        {
            _ui->AddSpriteSheet(sheet.vpath, sheet.document, texture->texture);
        }
    }
}

std::optional<Mondrian::Sprite> Application::LoadUiTexture(std::string_view vpath)
{
    Render::Vulkan::VulkanContext *vulkanContext = Render::RenderSystem::GetVulkanContext();
    if (vulkanContext == nullptr)
    {
        return std::nullopt;
    }
    if (_content != nullptr)
    {
        const std::expected<Core::AssetId, Core::AssetError> id = _content->Resolve(vpath);
        if (id && IsMovie(*id))
        {
            return LoadUiMovie(*id, vpath);
        }
    }
    Render::Texture texture;
    const std::optional<Mondrian::Extent> size =
        Mondrian::Engine::UploadUiTexture(texture, vulkanContext->GetDevice(), vpath);
    return KeepUiTexture(std::move(texture), size);
}

std::optional<Mondrian::Sprite> Application::LoadUiTexture(Core::AssetId id)
{
    Render::Vulkan::VulkanContext *vulkanContext = Render::RenderSystem::GetVulkanContext();
    if (vulkanContext == nullptr)
    {
        return std::nullopt;
    }
    if (IsMovie(id))
    {
        return LoadUiMovie(id, id.ToString());
    }
    Render::Texture texture;
    const std::optional<Mondrian::Extent> size =
        Mondrian::Engine::UploadUiTexture(texture, vulkanContext->GetDevice(), id);
    return KeepUiTexture(std::move(texture), size);
}

std::optional<Mondrian::Sprite> Application::KeepUiTexture(Render::Texture texture,
                                                           std::optional<Mondrian::Extent> size)
{
    if (!size)
    {
        return std::nullopt;
    }
    const Mondrian::TextureId id = _uiPass.RegisterTexture(texture.NativeTexture());
    _uiTextures.push_back(std::move(texture));
    return Mondrian::WholeTexture(id, size->width, size->height);
}

bool Application::IsMovie(Core::AssetId id) const
{
    return _content != nullptr && _content->KindOf(id) == Movie::kMovieKind;
}

std::optional<Mondrian::Sprite> Application::LoadUiMovie(Core::AssetId id, std::string_view name)
{
    const std::vector<UiMovieTexture>::const_iterator loaded =
        std::ranges::find(_uiMovieTextures, id, &UiMovieTexture::movie);
    if (loaded != _uiMovieTextures.end())
    {
        return loaded->sprite;
    }
    std::expected<std::shared_ptr<const Movie::MovieFile>, Core::AssetError> movie = Movie::LoadMovie(*_content, id);
    if (!movie)
    {
        Core::Log::Error("UI: the movie '{}' could not be loaded: {}.", name, Core::ToString(movie.error()));
        return std::nullopt;
    }
    nvrhi::IDevice *device = Render::RenderSystem::GetVulkanContext()->GetDevice();
    if (_uiMovieUploads == nullptr)
    {
        _uiMovieUploads = device->createCommandList();
    }
    // Stands in until Add, below, gives it a picture of its own.
    const Mondrian::TextureId texture = _uiPass.RegisterTexture(_uiPlaceholderTexture.NativeTexture());
    const Mondrian::Sprite sprite = Mondrian::WholeTexture(texture, (*movie)->width, (*movie)->height);
    _uiMovieTextures.push_back(UiMovieTexture{.texture = {}, .movie = id, .sprite = sprite});
    _uiMovies.Add(texture, id, std::move(*movie));
    return sprite;
}

void Application::SetUiMoviePicture(Mondrian::TextureId texture, const Image::DecodedImage &picture)
{
    ASSISI_PROFILE_SCOPE("ui-movie-upload");
    Render::Texture &shown =
        std::ranges::find(_uiMovieTextures, texture, [](const UiMovieTexture &movie) { return movie.sprite.texture; })
            ->texture;
    nvrhi::IDevice *device = Render::RenderSystem::GetVulkanContext()->GetDevice();
    nvrhi::ITexture *current = shown.NativeTexture();
    if (current == nullptr || current->getDesc().width != picture.width || current->getDesc().height != picture.height)
    {
        nvrhi::TextureHandle made = Render::Texture::CreateImage(device, picture, "UiMovie");
        if (made == nullptr)
        {
            return;
        }
        shown.Adopt(std::move(made));
        _uiPass.ReplaceTexture(texture, shown.NativeTexture());
    }
    _uiMovieUploads->open();
    Render::Texture::RecordMips(_uiMovieUploads, shown.NativeTexture(), picture);
    _uiMovieUploads->close();
    device->executeCommandList(_uiMovieUploads);
}

void Application::UpdateUiMovies()
{
    ASSISI_PROFILE_SCOPE("ui-movies");
    // With the UI hidden nothing is noted, and every movie stops.
    if (_uiShown)
    {
        _uiMovies.NoteDrawn(_ui->GetDrawList());
        for (const UiSurface &surface : _uiSurfaces)
        {
            if (const Mondrian::DrawList *drawList = _ui->TargetDrawList(surface.target))
            {
                _uiMovies.NoteDrawn(*drawList);
            }
        }
    }
    _uiMovies.Update(Movie::MoviePlayer::Clock::now(), _mixer.get());
    if (!_uiShown)
    {
        return;
    }
    // The sync sees no change in a screen whose movie moved on, but the surface
    // it is drawn on shows the old picture until it is drawn again.
    for (UiSurface &surface : _uiSurfaces)
    {
        const Mondrian::DrawList *drawList = _ui->TargetDrawList(surface.target);
        surface.needsDraw = surface.needsDraw || (drawList != nullptr && _uiMovies.ChangedIn(*drawList));
    }
}

void Application::ShowUiSurfacesThrough(Render::AssetCache *cache)
{
    _surfaceCache = cache;
    if (_ui == nullptr)
    {
        return;
    }
    if (cache == nullptr)
    {
        // What is left is let go of when the device is, and released without
        // a cache to give a slot back to.
        return;
    }
    // The UI and these pictures are both this Application's, and the UI is
    // told to stop calling before either goes.
    _ui->SetTargetHost([this](Mondrian::TargetId target, Mondrian::Extent size)
                       { return MakeUiSurface(target, size); },
                       [this](Mondrian::TargetId target) { ReleaseUiSurface(target); });
}

std::optional<Mondrian::TargetTexture> Application::MakeUiSurface(Mondrian::TargetId target, Mondrian::Extent size)
{
    Render::Vulkan::VulkanContext *vulkanContext = Render::RenderSystem::GetVulkanContext();
    if (_surfaceCache == nullptr || vulkanContext == nullptr)
    {
        return std::nullopt;
    }
    nvrhi::IDevice *device = vulkanContext->GetDevice();
    // Written as the display values the UI blends in, exactly as it blends
    // them on the window, and read by the scene through an sRGB view, which
    // turns them into light. Typeless is what lets one texture be both.
    nvrhi::TextureDesc desc;
    desc.width = size.width;
    desc.height = size.height;
    desc.format = nvrhi::Format::RGBA8_UNORM;
    desc.isRenderTarget = true;
    desc.isTypeless = true;
    desc.initialState = nvrhi::ResourceStates::ShaderResource;
    desc.keepInitialState = true;
    desc.debugName = "Mondrian::Surface";
    nvrhi::TextureHandle texture = device->createTexture(desc);
    nvrhi::FramebufferHandle framebuffer =
        texture ? device->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(texture)) : nullptr;
    if (!framebuffer)
    {
        Core::Log::Error("UI: a {}x{} picture for a screen on a surface could not be made; it shows nothing.",
                         size.width, size.height);
        return std::nullopt;
    }
    const std::optional<uint32_t> slot = _surfaceCache->LendTextureSlot(texture, nvrhi::Format::SRGBA8_UNORM);
    if (!slot)
    {
        return std::nullopt;
    }
    _uiSurfaces.push_back(UiSurface{.texture = texture, .framebuffer = framebuffer, .target = target, .slot = *slot});
    return Mondrian::TargetTexture{*slot};
}

void Application::ReleaseUiSurface(Mondrian::TargetId target)
{
    const std::vector<UiSurface>::iterator found = std::ranges::find(_uiSurfaces, target, &UiSurface::target);
    if (found == _uiSurfaces.end())
    {
        return;
    }
    _retiredUiSurfaces.push_back(RetiredUiSurface{.texture = std::move(found->texture),
                                                  .framebuffer = std::move(found->framebuffer),
                                                  .releasedAt = _renderedFrames,
                                                  .slot = found->slot});
    _uiSurfaces.erase(found);
}

void Application::GatherUiSurfaces()
{
    ++_renderedFrames;
    std::erase_if(_retiredUiSurfaces, [this](const RetiredUiSurface &retired)
                  { return FreeRetiredUiSurface(retired.releasedAt, retired.slot); });

    _uiSurfaceDraws.clear();
    if (_ui == nullptr)
    {
        return;
    }
    for (UiSurface &surface : _uiSurfaces)
    {
        const Mondrian::DrawList *drawList = _ui->TargetDrawList(surface.target);
        if (!surface.needsDraw)
        {
            continue;
        }
        // Until its screens have been drawn once, as while the game UI is
        // hidden, it is only cleared, so the scene never reads what a new
        // texture held; and it still waits for them.
        const bool drawn = drawList != nullptr && drawList->IsFinalized();
        _uiSurfaceDraws.push_back(Passes::UiSurfaceDraw{.texture = surface.texture,
                                                        .framebuffer = surface.framebuffer,
                                                        .drawList = drawn ? drawList : nullptr});
        surface.needsDraw = !drawn;
    }
}

void Application::NoteRedrawnUiSurfaces()
{
    for (UiSurface &surface : _uiSurfaces)
    {
        surface.needsDraw = surface.needsDraw || _ui->TargetRedrawn(surface.target);
    }
}

bool Application::FreeRetiredUiSurface(uint64_t releasedAt, uint32_t slot)
{
    // A frame recorded this many frames ago has left the GPU: the context keeps
    // two in flight, and one more covers a redraw between frames.
    constexpr uint64_t kFramesInFlight = 3;

    if (_renderedFrames - releasedAt <= kFramesInFlight)
    {
        return false;
    }
    if (_surfaceCache != nullptr)
    {
        _surfaceCache->ReturnTextureSlot(slot);
    }
    return true;
}

void Application::LoadUiThemes(const Mondrian::UiConfig &settings)
{
    std::expected<Mondrian::Themes, Mondrian::ThemeLoadError> themes = Mondrian::LoadThemes(settings);
    if (!themes)
    {
        Core::Log::Error("UI: the theme '{}' did not load ({}); every node wears only its own look.",
                         themes.error().vpath, Mondrian::ToString(themes.error().error));
        return;
    }
    _uiThemes = std::move(*themes);
    _ui->SetThemes(&_uiThemes);
}

void Application::LoadUiStrings(const Mondrian::UiConfig &settings)
{
    std::expected<Mondrian::StringTables, Mondrian::StringTableLoadError> tables = Mondrian::LoadStringTables(settings);
    if (!tables)
    {
        Core::Log::Error("UI: the string table '{}' did not load ({}); keyed text shows its key.", tables.error().vpath,
                         Mondrian::ToString(tables.error().error));
        return;
    }
    _uiStrings = std::move(*tables);
    _ui->SetStringTables(&_uiStrings);

    const Core::DisplayedStringResolver resolver =
        [this](std::string_view table, std::string_view key) -> std::optional<std::string_view>
        {
            if (const std::string *const words = _uiStrings.Find(table, key))
            {
                return *words;
            }
            return std::nullopt;
        };
    Core::DisplayedStringResolver previous = Core::SetDisplayedStringResolver(resolver);
    if (!_stringResolverInstalled)
    {
        _previousStringResolver  = std::move(previous);
        _stringResolverInstalled = true;
    }
}

void Application::ConfigurePostProcess()
{
    const Window::WindowSize fb = _window->GetFramebufferSize();
    if (fb.Width <= 0 || fb.Height <= 0)
    {
        return;
    }

    // msaaSamples comes from user-editable JSON, which only whitelists {2,4,8} —
    // it says nothing about what this GPU can actually do. Requesting an
    // unsupported count fails texture creation, so clamp to the device limit.
    const auto *vulkanContext = Render::RenderSystem::GetVulkanContext();
    const uint32_t requestedSamples = static_cast<uint32_t>(_options.msaaSamples);
    const uint32_t maxSamples = vulkanContext != nullptr ? vulkanContext->GetMaxUsableSampleCount() : 1u;
    const uint32_t msaaSamples = std::min(requestedSamples, maxSamples);
    if (msaaSamples != requestedSamples)
    {
        Core::Log::Warn("MSAA: {}x requested but this device supports at most {}x for colour+depth targets; "
                        "using {}x.",
                        requestedSamples, maxSamples, msaaSamples);
    }

    const nvrhi::FramebufferInfo before = _postProcess.SceneFramebufferInfo();
    _postProcess.Configure(static_cast<uint32_t>(fb.Width), static_cast<uint32_t>(fb.Height), _options.aaMode,
                           msaaSamples, {.overlays = UsesOverlayStage()});
    const nvrhi::FramebufferInfo after = _postProcess.SceneFramebufferInfo();

    // Only fires for an actual sample-count change (F11 toggling into/out of
    // MSAA) — resizing alone never changes FramebufferInfo. When called during
    // Initialize() (before OnStart()), the derived OnRenderTargetsChanged runs
    // but no-ops because the derived render resources aren't built yet
    // (Runtime::SceneRenderer::OnRenderTargetsChanged returns true untouched
    // until its own Initialize has run).
    if (!(before == after))
    {
        OnRenderTargetsChanged(after);
    }
}

} // namespace Assisi::App