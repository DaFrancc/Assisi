/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/App/StartupScreens.hpp>

#include <Assisi/App/LaunchBloom.hpp>
#include <Assisi/App/SplashTimeline.hpp>
#include <Assisi/Core/ConfigReader.hpp>
#include <Assisi/Core/EventCatalog.hpp>
#include <Assisi/Core/EventQueue.hpp>
#include <Assisi/Core/Logger.hpp>
#include <Assisi/Core/Reflect/StructMeta.hpp>
#include <Assisi/Core/Reflect/StructRegistry.hpp>
#include <Assisi/Mondrian/Engine/OpenGlQuads.hpp>
#include <Assisi/Mondrian/Engine/UiImages.hpp>
#include <Assisi/Mondrian/DrawList.hpp>
#include <Assisi/Mondrian/FontReader.hpp>
#include <Assisi/Mondrian/Layout.hpp>
#include <Assisi/Mondrian/Input.hpp>
#include <Assisi/Mondrian/Screen.hpp>
#include <Assisi/Mondrian/ScreenLoader.hpp>
#include <Assisi/Mondrian/ScreenReader.hpp>
#include <Assisi/Mondrian/SpriteSheetReader.hpp>
#include <Assisi/Mondrian/StringTableReader.hpp>
#include <Assisi/Mondrian/ThemeReader.hpp>
#include <Assisi/Mondrian/Ui.hpp>
#include <Assisi/Mondrian/UiConfig.hpp>
#include <Assisi/Window/LaunchWindow.hpp>
#include <Assisi/Window/WindowContext.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <expected>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

ASSISI_REFLECTED_STRUCT(Assisi::App::StartupStatus);

namespace Assisi::App
{
namespace
{

using Clock = std::chrono::steady_clock;

/// What a file of a UI screen ends in; every other file is a picture.
constexpr std::string_view kScreenExtension = ".amdn";

/// Where the splash screens' background is drawn: below every screen a game
/// could name, whichever layer it asks for.
constexpr int32_t kBackdropSort = Mondrian::kSortHud - Mondrian::kSortLayerSpacing;

/// The side of the space a launch screen is laid out in to find its own size,
/// before the window that will be that size exists.
constexpr uint32_t kMeasuringSide = 4096;

/// How long a launch window goes undrawn when nothing in it changes. Desktops
/// may drop what a covered window showed, so it is drawn again now and then.
constexpr double kRedrawSeconds = 0.1;

/// What ends the level that a line of the log starts with.
constexpr std::string_view kLevelEnd = "] ";

/// How long the launch window stays under the game's window, which shows the
/// same: a desktop fades a new window in, and nothing may show between the two.
constexpr double kOverlapSeconds = 0.25;

/// The most one frame moves the growth on, so that a slow one, which loading a
/// level makes, holds it up rather than skipping some of it.
constexpr double kLongestGrowStep = 1.0 / 30.0;

/// All of an axis, in hundredths of the window.
constexpr float kWholeWindow = 100.f;

/// The world a start-up screen belongs to: one with nothing in it, there being
/// no level yet. Its screens can still read a source and push events.
class NoWorld final : public Mondrian::ScreenWorld
{
public:
    [[nodiscard]] Core::EventQueue &Events() override { return _events; }
    [[nodiscard]] bool IsAlive(Mondrian::EntityId /*entity*/) const override { return false; }
    [[nodiscard]] const Core::Reflect::ComponentMeta *FindComponent(std::string_view /*name*/) const override
    {
        return nullptr;
    }
    [[nodiscard]] const Core::Reflect::StructSpec *FindStruct(std::string_view name) const override
    {
        return Core::Reflect::StructRegistry::Instance().Find(name);
    }
    [[nodiscard]] const void *Read(const Core::Reflect::ComponentMeta & /*component*/,
                                   Mondrian::EntityId /*entity*/) const override
    {
        return nullptr;
    }
    [[nodiscard]] void *Write(const Core::Reflect::ComponentMeta & /*component*/,
                              Mondrian::EntityId /*entity*/) override
    {
        return nullptr;
    }

private:
    Core::EventQueue _events;
};

/// The screen at @p file, or null, logged.
std::unique_ptr<Mondrian::Screen> LoadScreenFile(Mondrian::Ui &ui, NoWorld &world, std::string_view file)
{
    const std::expected<Mondrian::ScreenDocument, Mondrian::ScreenReadError> document =
        Mondrian::LoadScreenDocument(file);
    if (!document)
    {
        Core::Log::Error("Start-up: the screen '{}' did not load ({}), so it is passed over.", file,
                         Mondrian::ToString(document.error()));
        return nullptr;
    }
    std::expected<Mondrian::LoadedScreen, Mondrian::ScreenLoadError> loaded =
        Mondrian::InstantiateScreen(ui, world, file, *document, Core::EventCatalog::Instance());
    if (!loaded)
    {
        Core::Log::Error("Start-up: the screen '{}' {}, so it is passed over.", file,
                         Mondrian::ToString(loaded.error()));
        return nullptr;
    }
    if (!loaded->systems.empty())
    {
        Core::Log::Warn("Start-up: the screen '{}' needs systems, and none run before the level is up.", file);
    }
    return std::move(loaded->screen);
}

/// A screen of the picture at @p file in the middle, at its own size or as large
/// as fits; null when it cannot be loaded, which the loader has logged.
std::unique_ptr<Mondrian::Screen> MakePictureScreen(Mondrian::Ui &ui, NoWorld &world, std::string_view file)
{
    const Mondrian::Sprite picture = ui.TextureSprite(file);
    if (picture.width == 0 || picture.height == 0)
    {
        return nullptr;
    }
    std::unique_ptr<Mondrian::Screen> screen = std::make_unique<Mondrian::Screen>(
        ui, world, Mondrian::ScreenTraits{}, Mondrian::kSortMenu, std::string{file});
    Mondrian::Style root;
    root.childAlign = {Mondrian::Alignment::Center, Mondrian::Alignment::Center};
    screen->Tree().SetStyle(screen->Root(), root);

    Mondrian::Style style;
    style.sizing[static_cast<std::size_t>(Mondrian::Axis::X)].max = Mondrian::Vw(kWholeWindow);
    style.sizing[static_cast<std::size_t>(Mondrian::Axis::Y)].max = Mondrian::Vh(kWholeWindow);
    style.fit = Mondrian::ImageFit::Contain;
    screen->Tree().SetImage(screen->Add(screen->Root(), style), picture);
    return screen;
}

bool IsScreenFile(std::string_view file)
{
    return file.ends_with(kScreenExtension);
}

/// The screen @p entry names, or null, logged.
std::unique_ptr<Mondrian::Screen> LoadEntry(Mondrian::Ui &ui, NoWorld &world, const SplashEntry &entry)
{
    const std::string_view file = entry.file.View();
    return IsScreenFile(file) ? LoadScreenFile(ui, world, file) : MakePictureScreen(ui, world, file);
}

/// A list of screens and when each is up. An entry that does not load is left
/// out of both.
struct Sequence
{
    std::vector<std::unique_ptr<Mondrian::Screen>> screens;
    SplashTimeline timeline{{}};
};

Sequence LoadSequence(Mondrian::Ui &ui, NoWorld &world, const std::vector<SplashEntry> &entries)
{
    Sequence sequence;
    std::vector<double> seconds;
    for (const SplashEntry &entry : entries)
    {
        std::unique_ptr<Mondrian::Screen> screen = LoadEntry(ui, world, entry);
        if (screen != nullptr)
        {
            sequence.screens.push_back(std::move(screen));
            seconds.push_back(entry.seconds);
        }
    }
    sequence.timeline = SplashTimeline{std::move(seconds)};
    return sequence;
}

} // namespace

// ---------------------------------------------------------------------------
// The latest log line
// ---------------------------------------------------------------------------

/// Keeps the last line the game logged. The logger holds it until the game
/// ends, so it stops listening rather than going away.
class StartupScreens::LastLogLine final : public Core::Sink
{
public:
    void Write(Core::LogLevel level, std::string_view message) override
    {
        const std::lock_guard<std::mutex> lock(_mutex);
        if (_listening && level >= Core::LogLevel::Info)
        {
            // Without the level it is written with in front, as "[INFO ] ".
            const std::size_t levelEnd = message.find(kLevelEnd);
            _line = levelEnd == std::string_view::npos ? message : message.substr(levelEnd + kLevelEnd.size());
            _changed = true;
        }
    }

    /// The last line, once for each time there is a new one.
    [[nodiscard]] std::optional<std::string> TakeNew()
    {
        const std::lock_guard<std::mutex> lock(_mutex);
        if (!_changed)
        {
            return std::nullopt;
        }
        _changed = false;
        return _line;
    }

    void Stop()
    {
        const std::lock_guard<std::mutex> lock(_mutex);
        _listening = false;
    }

private:
    std::string _line;
    std::mutex _mutex; ///< Any thread logs.
    bool _changed = false;
    bool _listening = true;
};

// ---------------------------------------------------------------------------
// The launch window
// ---------------------------------------------------------------------------

/// The launch window, and a UI of its own to draw the launch screens in it.
class StartupScreens::LaunchScreens
{
public:
    /// Null when this machine cannot show such a window or no entry loads.
    [[nodiscard]] static std::unique_ptr<LaunchScreens> Open(const std::vector<SplashEntry> &entries,
                                                             const std::string &title, StartupStatus &status)
    {
        std::unique_ptr<LaunchScreens> launch = std::make_unique<LaunchScreens>(title);
        if (!launch->_window.IsValid() || !launch->_quads.Initialize(Window::LaunchWindow::FindProcedure))
        {
            Core::Log::Warn("Start-up: this machine cannot show a launch screen, so the game starts without one.");
            return nullptr;
        }
        launch->LoadUi(std::ranges::any_of(entries, [](const SplashEntry &entry)
                                           { return IsScreenFile(entry.file.View()); }));
        launch->_ui.RegisterSource(status);
        launch->_sequence = LoadSequence(launch->_ui, launch->_world, entries);
        if (launch->_sequence.screens.empty())
        {
            return nullptr;
        }
        launch->ShowCurrent();
        return launch;
    }

    explicit LaunchScreens(const std::string &title)
        : _window(title.c_str(), Mondrian::Engine::OpenGlQuads::kMajorVersion,
                  Mondrian::Engine::OpenGlQuads::kMinorVersion)
    {
    }

    /// Whether every screen has had its time. The last one is still up.
    [[nodiscard]] bool IsDone() const { return _sequence.timeline.IsDone(); }
    [[nodiscard]] bool CloseRequested() const { return _window.ShouldClose(); }

    /// Draws the window again on the next Update, for text that changed.
    void Invalidate() { _stale = true; }

    void Update()
    {
        Window::WindowContext::PollEvents();
        const Clock::time_point now = Clock::now();
        _sequence.timeline.Advance(std::chrono::duration<double>(now - _lastUpdate).count());
        _lastUpdate = now;
        if (_sequence.timeline.Current() != _shown)
        {
            ShowCurrent();
        }
        const Window::WindowSize size = _window.FramebufferSize();
        const bool resized = size != _drawnSize;
        if (_stale || resized || std::chrono::duration<double>(now - _lastDraw).count() >= kRedrawSeconds)
        {
            Draw();
        }
    }

private:
    /// Fonts and colours, and what only a screen can ask for when
    /// @p forScreens. Anything missing is logged and left out.
    void LoadUi(bool forScreens)
    {
        _ui.SetPlaceholderTexture(_quads.AddTexture(Mondrian::Engine::PlaceholderImage()));
        _ui.SetTextureLoader([this](std::string_view vpath)
                             { return Keep(Mondrian::Engine::LoadUiImage(vpath)); });
        _ui.SetAssetTextureLoader([this](Core::AssetId id) { return Keep(Mondrian::Engine::LoadUiImage(id)); });
        if (!forScreens)
        {
            return;
        }
        if (std::expected<Mondrian::Font, Mondrian::FontLoadError> font = Mondrian::LoadFont(Mondrian::kUiFontPath))
        {
            _font = std::move(*font);
            if (const std::optional<Image::DecodedImage> atlas = Mondrian::Engine::FontAtlasImage(_font))
            {
                _ui.SetFont(&_font, _quads.AddTexture(*atlas));
            }
        }
        Mondrian::UiConfig settings;
        if (!Core::ReadConfig(Mondrian::kUiConfigPath, settings))
        {
            return;
        }
        if (std::expected<Mondrian::StringTables, Mondrian::StringTableLoadError> strings =
                Mondrian::LoadStringTables(settings))
        {
            _strings = std::move(*strings);
            _ui.SetStringTables(&_strings);
        }
        if (std::expected<Mondrian::Themes, Mondrian::ThemeLoadError> themes = Mondrian::LoadThemes(settings))
        {
            _themes = std::move(*themes);
            _ui.SetThemes(&_themes);
        }
        LoadSprites(settings);
    }

    void LoadSprites(const Mondrian::UiConfig &settings)
    {
        const std::expected<Mondrian::SpriteSheets, Mondrian::SpriteSheetLoadError> sheets =
            Mondrian::LoadSpriteSheets(settings);
        if (!sheets)
        {
            return;
        }
        for (const Mondrian::ListedSheet &sheet : sheets->listed)
        {
            if (const std::optional<Mondrian::Sprite> texture =
                    Keep(Mondrian::Engine::LoadUiImage(sheet.document.texture.View())))
            {
                _ui.AddSpriteSheet(sheet.vpath, sheet.document, texture->texture);
            }
        }
    }

    [[nodiscard]] std::optional<Mondrian::Sprite> Keep(const std::optional<Image::DecodedImage> &image)
    {
        if (!image)
        {
            return std::nullopt;
        }
        return Mondrian::WholeTexture(_quads.AddTexture(*image), image->width, image->height);
    }

    /// Puts the screen that is due in the window, made as large as it is.
    void ShowCurrent()
    {
        _shown = _sequence.timeline.Current();
        for (std::size_t i = 0; i < _sequence.screens.size(); ++i)
        {
            if (i != _shown)
            {
                _sequence.screens[i]->Hide();
            }
        }
        Mondrian::Screen &screen = *_sequence.screens[_shown];
        screen.SetAttach({Mondrian::Alignment::Start, Mondrian::Alignment::Start});
        screen.SetAnchor({}, /*keepOnScreen=*/ false);
        screen.Show();

        LayOut({.width = kMeasuringSide, .height = kMeasuringSide}, 1.f);
        const Mondrian::LayoutNode *const root = screen.GetLayout().Get(screen.Root());
        _width  = root == nullptr ? 1 : std::max(static_cast<int32_t>(std::ceil(root->rect.width)), 1);
        _height = root == nullptr ? 1 : std::max(static_cast<int32_t>(std::ceil(root->rect.height)), 1);
        screen.SetAttach({Mondrian::Alignment::Center, Mondrian::Alignment::Center});
        _window.ShowAt(_width, _height);
        if (_window.FramebufferSize() != _drawnSize)
        {
            // The first picture after a change of size can still have the old
            // one, which the desktop would stretch, so nothing is in it.
            _quads.Clear();
            _window.Swap();
        }
        Draw();
    }

    /// Lays the screen out in @p area with a UI pixel @p pixels wide, rather
    /// than the share of a whole display it is in the game's window.
    void LayOut(Mondrian::Extent area, float pixels)
    {
        const float shorter = static_cast<float>(std::min(area.width, area.height));
        _ui.SetUserScale(pixels * Mondrian::kReferenceHeight / std::max(shorter, 1.f));
        (void)_ui.ProcessInput({});
        _ui.Sync(area);
    }

    void Draw()
    {
        _stale = false;
        _lastDraw = Clock::now();
        _drawnSize = _window.FramebufferSize();
        if (_drawnSize.Width <= 0 || _drawnSize.Height <= 0)
        {
            return;
        }
        const Mondrian::Extent area{.width = static_cast<uint32_t>(_drawnSize.Width),
                                    .height = static_cast<uint32_t>(_drawnSize.Height)};
        const float width = static_cast<float>(area.width);
        const float height = static_cast<float>(area.height);
        _sequence.screens[_shown]->SetAnchor({.x = width / 2.f, .y = height / 2.f}, /*keepOnScreen=*/ false);
        // Smaller only where all of the window is too small for it.
        LayOut(area, std::min({_window.ContentScale(), width / static_cast<float>(_width),
                               height / static_cast<float>(_height)}));
        _quads.Draw(_ui.GetDrawList(), area);
        _window.Swap();
    }

    // The window first and so last to go: the quads release into its context.
    Window::LaunchWindow _window;
    Mondrian::Engine::OpenGlQuads _quads;
    Mondrian::Font _font;
    Mondrian::StringTables _strings;
    Mondrian::Themes _themes;
    Core::EventQueue _universalEvents;
    NoWorld _world;
    Mondrian::Ui _ui{_universalEvents};
    Sequence _sequence;
    Clock::time_point _lastUpdate = Clock::now();
    Clock::time_point _lastDraw = _lastUpdate;
    std::size_t _shown = 0;
    Window::WindowSize _drawnSize;
    /// The size of the screen that is up, in UI pixels.
    int32_t _width = 1;
    int32_t _height = 1;
    bool _stale = false;
};

// ---------------------------------------------------------------------------
// The game's window
// ---------------------------------------------------------------------------

/// The splash screens and the loading screen, in the game's own UI.
class StartupScreens::GameScreens
{
public:
    GameScreens(const SplashConfig &config, Mondrian::Ui &ui, Window::WindowContext &window)
        : _backdrop(ui, _world, Mondrian::ScreenTraits{}, kBackdropSort, "start-up background"),
          _sequence(LoadSequence(ui, _world, config.splashScreens))
    {
        if (!config.loadingScreen.View().empty())
        {
            _loading = LoadScreenFile(ui, _world, config.loadingScreen.View());
        }
        Mondrian::Style style;
        style.background = config.background;
        _backdrop.Tree().SetStyle(_backdrop.Root(), style);
        // The window keeps what it calls for good, so it is given something
        // that may outlive this.
        window.OnKey([pressed = _pressed](const Window::KeyEvent &event)
                     { *pressed = *pressed || event.action == Window::KeyAction::Press; });
        window.OnMouseButton([pressed = _pressed](const Window::MouseButtonEvent &event)
                             { *pressed = *pressed || event.action == Window::KeyAction::Press; });
    }

    /// Whether there is nothing to show in the game's window but the game.
    [[nodiscard]] bool IsEmpty() const { return _sequence.screens.empty() && _loading == nullptr; }

    /// Puts the background up. What was pressed before that skips nothing.
    void Open()
    {
        *_pressed = false;
        if (!IsEmpty())
        {
            _backdrop.Show();
        }
    }

    /// Moves on by @p seconds. True while something here should stay up.
    [[nodiscard]] bool Update(double seconds, bool levelReady)
    {
        _world.Events().EndFrame(/*keepPending=*/ false);
        _sequence.timeline.Advance(seconds);
        if (std::exchange(*_pressed, false))
        {
            _sequence.timeline.Skip();
        }
        const bool playing = !_sequence.timeline.IsDone();
        for (std::size_t i = 0; i < _sequence.screens.size(); ++i)
        {
            Mondrian::Screen &screen = *_sequence.screens[i];
            const bool current = playing && i == _sequence.timeline.Current();
            screen.SetOpacity(current ? _sequence.timeline.Opacity() : 0.f);
            if (current && !screen.IsShown())
            {
                screen.Show();
            }
            else if (!current && screen.IsShown())
            {
                screen.Hide();
            }
        }
        if (playing)
        {
            return true;
        }
        if (_loading == nullptr || levelReady)
        {
            return false;
        }
        if (!_loading->IsShown())
        {
            _loading->Show();
        }
        return true;
    }

    /// Takes everything off the screen.
    void Hide()
    {
        _backdrop.Hide();
        if (_loading != nullptr)
        {
            _loading->Hide();
        }
    }

private:
    NoWorld _world;
    Mondrian::Screen _backdrop;
    Sequence _sequence;
    std::unique_ptr<Mondrian::Screen> _loading;
    /// Whether a key or a mouse button went down since the last Update.
    std::shared_ptr<bool> _pressed = std::make_shared<bool>(false);
};

// ---------------------------------------------------------------------------
// From one to the other
// ---------------------------------------------------------------------------

/// The last launch screen in the game's window, where the launch window has it,
/// and the flower that opens behind it until it covers the window.
class StartupScreens::Growth
{
public:
    Growth(const SplashConfig &config, Mondrian::Ui &ui, Window::WindowContext &window)
        : _ui(ui), _window(window), _colors{.petal = config.background, .edge = config.growEdge},
          _length(config.growSeconds)
    {
        // The last that loads, as in the launch window.
        for (std::size_t i = config.launchScreens.size(); i > 0 && _card == nullptr; --i)
        {
            _card = LoadEntry(ui, _world, config.launchScreens[i - 1]);
        }
    }

    [[nodiscard]] bool IsValid() const { return _card != nullptr; }
    [[nodiscard]] bool IsDone() const { return Progress() >= kBloomEnd; }
    [[nodiscard]] bool CoversWindow() const { return Progress() >= 1.0; }
    /// Whether the game's window has long been showing what the launch window does.
    [[nodiscard]] bool CoversLaunchWindow() const { return _shownFor >= kOverlapSeconds; }
    [[nodiscard]] const Mondrian::DrawList &Petals() const { return _petals; }
    [[nodiscard]] const Mondrian::DrawList &Lines() const { return _lines; }

    void Advance(double seconds)
    {
        _shownFor += std::min(seconds, kLongestGrowStep);
        const Window::WindowSize size = _window.GetFramebufferSize();
        const Mondrian::Extent area{.width = static_cast<uint32_t>(std::max(size.Width, 1)),
                                    .height = static_cast<uint32_t>(std::max(size.Height, 1))};
        PlaceCard(area);
        _petals.Clear();
        DrawPetals(_petals, area, _colors, Progress());
        _petals.Finalize();
        _lines.Clear();
        DrawPetalLines(_lines, area, _colors, Progress());
        _lines.Finalize();
    }

private:
    [[nodiscard]] double Progress() const
    {
        return std::clamp((_shownFor - kOverlapSeconds) / _length, 0.0, kBloomEnd);
    }

    /// In the middle, a UI pixel being one of the desktop's, as in the launch
    /// window, rather than the share of the window's height it is in the game.
    void PlaceCard(Mondrian::Extent area)
    {
        const float uiPixel = Mondrian::UiScale(area, _ui.GetUserScale(), _ui.GetScaleMatch());
        _card->SetAttach({Mondrian::Alignment::Center, Mondrian::Alignment::Center});
        _card->SetAnchor({.x = static_cast<float>(area.width) / 2.f, .y = static_cast<float>(area.height) / 2.f},
                         /*keepOnScreen=*/ false);
        _card->SetScale(_window.ContentScale() / uiPixel * BloomCardScale(Progress()));
        _card->SetOpacity(BloomCardOpacity(Progress()));
        if (!_card->IsShown())
        {
            _card->Show();
        }
    }

    Mondrian::Ui &_ui;
    Window::WindowContext &_window;
    NoWorld _world;
    std::unique_ptr<Mondrian::Screen> _card;
    Mondrian::DrawList _petals;
    Mondrian::DrawList _lines;
    BloomColors _colors;
    double _length;
    double _shownFor = 0.0;
};

// ---------------------------------------------------------------------------

StartupScreens::StartupScreens(SplashConfig config, const std::string &title)
    : _config(std::move(config)), _log(std::make_shared<LastLogLine>())
{
    _status.message = Core::InternedString{_config.messages.starting.View()};
    Core::GetLogger().AddSink(_log);
    if (!_config.launchScreens.empty())
    {
        _launch = LaunchScreens::Open(_config.launchScreens, title, _status);
    }
}

StartupScreens::~StartupScreens()
{
    _log->Stop();
    // The screens read the source, so they go before it does.
    _growth.reset();
    _screens.reset();
    if (_ui != nullptr)
    {
        _ui->UnregisterSource<StartupStatus>();
    }
}

void StartupScreens::SetStage(StartupStage stage)
{
    switch (stage)
    {
    case StartupStage::Starting:
        _status.message = Core::InternedString{_config.messages.starting.View()};
        break;
    case StartupStage::Graphics:
        _status.message = Core::InternedString{_config.messages.graphics.View()};
        break;
    case StartupStage::Level:
        _status.message = Core::InternedString{_config.messages.level.View()};
        break;
    case StartupStage::Count_:
        break;
    }
    if (_launch != nullptr)
    {
        _launch->Invalidate();
    }
    KeepAlive();
}

void StartupScreens::RefreshLog()
{
    if (const std::optional<std::string> line = _log->TakeNew())
    {
        _status.log = Core::InternedString{*line};
        if (_launch != nullptr)
        {
            _launch->Invalidate();
        }
    }
}

void StartupScreens::KeepAlive()
{
    RefreshLog();
    if (_launch != nullptr)
    {
        _launch->Update();
    }
}

void StartupScreens::UseGameWindow(Window::WindowContext &window, Mondrian::Ui &ui)
{
    _window = &window;
    _ui = &ui;
    ui.RegisterSource(_status);
    _screens = std::make_unique<GameScreens>(_config, ui, window);
}

void StartupScreens::GrowIntoWindow()
{
    if (!WantsToGrow())
    {
        return;
    }
    _growth = std::make_unique<Growth>(_config, *_ui, *_window);
    if (!_growth->IsValid())
    {
        _growth.reset();
    }
}

bool StartupScreens::CoversWindow() const
{
    return _growth->CoversWindow();
}

const Mondrian::DrawList &StartupScreens::Petals() const
{
    return _growth->Petals();
}

const Mondrian::DrawList &StartupScreens::PetalLines() const
{
    return _growth->Lines();
}

void StartupScreens::OpenWindow()
{
    if (_growth == nullptr)
    {
        _window->Show();
        _screens->Open();
        return;
    }
    _window->ShowBare();
}

void StartupScreens::Grow(double seconds)
{
    if (_growth->IsDone())
    {
        _growth.reset();
        return;
    }
    const bool covered = _growth->CoversWindow();
    _growth->Advance(seconds);
    if (_growth->CoversLaunchWindow())
    {
        _launch.reset();
    }
    if (!covered && _growth->CoversWindow())
    {
        // The title bar takes some of the window's height, so it comes before
        // the splash screen, which would move.
        _window->GiveFrame();
        _screens->Open();
    }
}

bool StartupScreens::WindowIsDue(bool levelReady) const
{
    if (_launch == nullptr)
    {
        return true;
    }
    return _launch->IsDone() && (levelReady || !_screens->IsEmpty());
}

StartupStep StartupScreens::Update(double seconds, bool levelReady)
{
    if (_entered)
    {
        return StartupStep::Over;
    }
    KeepAlive();
    if (!_window->IsShown())
    {
        if (!WindowIsDue(levelReady))
        {
            return StartupStep::Wait;
        }
        OpenWindow();
        // The first frame in it starts the first splash screen, whatever time
        // the launch screens took.
        seconds = 0.0;
    }
    else if (_growth == nullptr)
    {
        // The game's window has drawn a frame, so nothing is uncovered.
        _launch.reset();
    }
    if (_growth != nullptr)
    {
        Grow(seconds);
    }
    if (_growth != nullptr && !_growth->CoversWindow())
    {
        return StartupStep::Wait;
    }
    if (_screens->Update(seconds, levelReady) || _growth != nullptr)
    {
        return StartupStep::Wait;
    }
    _screens->Hide();
    _entered = true;
    return StartupStep::EnterLevel;
}

bool StartupScreens::CloseRequested() const
{
    return _launch != nullptr && _launch->CloseRequested();
}

} // namespace Assisi::App
