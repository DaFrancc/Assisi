/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/App/StartupScreens.hpp>

#include <Assisi/App/LaunchBloom.hpp>
#include <Assisi/App/SplashTimeline.hpp>
#include <Assisi/App/UiMovies.hpp>
#include <Assisi/Core/AssetProvider.hpp>
#include <Assisi/Core/ConfigReader.hpp>
#include <Assisi/Core/EventCatalog.hpp>
#include <Assisi/Core/EventQueue.hpp>
#include <Assisi/Core/EventScope.hpp>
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
#include <Assisi/Movie/Movie.hpp>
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

/// What a file of a UI screen ends in; every other file is a picture or a movie.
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

/// How long a transition's first picture is waited for before the game goes on
/// without it.
constexpr double kLongestMovieWait = 2.0;

/// How often what the game is doing is put in the status: smooth enough for what
/// moves with it, and no more drawing than that takes.
constexpr double kStatusSeconds = 1.0 / 30.0;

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

/// How large a video is shown. A GIF, a WebP and a still picture are their own
/// size either way.
enum class VideoSize : std::uint8_t
{
    Own,
    Window, ///< As large as fits in the window.
    Count_
};

/// A screen of @p picture, the file @p name, in the middle, at its own size or as
/// large as fits.
std::unique_ptr<Mondrian::Screen> MakePictureScreen(Mondrian::Ui &ui, NoWorld &world, const Mondrian::Sprite &picture,
                                                    std::string_view name, VideoSize size)
{
    std::unique_ptr<Mondrian::Screen> screen = std::make_unique<Mondrian::Screen>(
        ui, world, Mondrian::ScreenTraits{}, Mondrian::kSortMenu, std::string{name});
    Mondrian::Style root;
    root.childAlign = {Mondrian::Alignment::Center, Mondrian::Alignment::Center};
    screen->Tree().SetStyle(screen->Root(), root);

    Mondrian::Style style;
    Mondrian::Sizing &across = style.sizing[static_cast<std::size_t>(Mondrian::Axis::X)];
    Mondrian::Sizing &down = style.sizing[static_cast<std::size_t>(Mondrian::Axis::Y)];
    if (size == VideoSize::Window)
    {
        across = Mondrian::Sizing::Fixed(Mondrian::Vw(kWholeWindow));
        down = Mondrian::Sizing::Fixed(Mondrian::Vh(kWholeWindow));
    }
    else
    {
        across.max = Mondrian::Vw(kWholeWindow);
        down.max = Mondrian::Vh(kWholeWindow);
    }
    style.fit = Mondrian::ImageFit::Contain;
    screen->Tree().SetImage(screen->Add(screen->Root(), style), picture);
    return screen;
}

bool IsScreenFile(std::string_view file)
{
    return file.ends_with(kScreenExtension);
}

/// An entry of the list, ready to be shown.
struct LoadedEntry
{
    std::unique_ptr<Mondrian::Screen> screen; ///< Null, logged, when it did not load.
    double seconds = 0.0;
    /// The movie that is to play once each time the screen is shown.
    std::optional<Mondrian::TextureId> playsOnce;

    void Show(UiMovies &movies) const
    {
        if (playsOnce)
        {
            movies.PlayOnceNext(*playsOnce);
        }
        screen->Show();
    }
};

LoadedEntry LoadEntry(Mondrian::Ui &ui, NoWorld &world, const UiMovies &movies, const SplashEntry &entry,
                      VideoSize videoSize)
{
    const std::string_view file = entry.file.View();
    if (IsScreenFile(file))
    {
        return {.screen = LoadScreenFile(ui, world, file), .seconds = SecondsShown(entry, 0.0), .playsOnce = {}};
    }
    // The loader has logged one that does not load.
    const Mondrian::Sprite picture = ui.TextureSprite(file);
    if (picture.width == 0 || picture.height == 0)
    {
        return {};
    }
    const Movie::MovieFile *const movie = movies.MovieIn(picture.texture);
    const bool isVideo = movie != nullptr && movie->format == Movie::MovieFormat::Mpeg;
    LoadedEntry loaded{
        .screen = MakePictureScreen(ui, world, picture, file, isVideo ? videoSize : VideoSize::Own),
        .seconds = SecondsShown(entry, movie != nullptr ? movie->seconds : 0.0),
        .playsOnce = {}};
    if (movie != nullptr && !entry.loop)
    {
        loaded.playsOnce = picture.texture;
    }
    return loaded;
}

/// A list of screens and when each is up. An entry that does not load is left
/// out of both.
struct Sequence
{
    std::vector<LoadedEntry> entries;
    SplashTimeline timeline{{}};
};

Sequence LoadSequence(Mondrian::Ui &ui, NoWorld &world, const UiMovies &movies,
                      const std::vector<SplashEntry> &entries, VideoSize videoSize)
{
    Sequence sequence;
    std::vector<double> seconds;
    for (const SplashEntry &entry : entries)
    {
        LoadedEntry loaded = LoadEntry(ui, world, movies, entry, videoSize);
        if (loaded.screen != nullptr)
        {
            seconds.push_back(loaded.seconds);
            sequence.entries.push_back(std::move(loaded));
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
                                                             const std::string &title, StartupStatus &status,
                                                             const Core::AssetProvider *content)
    {
        std::unique_ptr<LaunchScreens> launch = std::make_unique<LaunchScreens>(title, content);
        if (!launch->_window.IsValid() || !launch->_quads.Initialize(Window::LaunchWindow::FindProcedure))
        {
            Core::Log::Warn("Start-up: this machine cannot show a launch screen, so the game starts without one.");
            return nullptr;
        }
        launch->LoadUi(std::ranges::any_of(entries, [](const SplashEntry &entry)
                                           { return IsScreenFile(entry.file.View()); }));
        launch->_ui.RegisterSource(status);
        launch->_sequence = LoadSequence(launch->_ui, launch->_world, launch->_movies, entries, VideoSize::Own);
        if (launch->_sequence.entries.empty())
        {
            return nullptr;
        }
        launch->ShowCurrent();
        return launch;
    }

    LaunchScreens(const std::string &title, const Core::AssetProvider *content)
        : _window(title.c_str(), Mondrian::Engine::OpenGlQuads::kMajorVersion,
                  Mondrian::Engine::OpenGlQuads::kMinorVersion),
          _content(content)
    {
    }

    /// Whether every screen has had its time. The last one is still up.
    [[nodiscard]] bool IsDone() const { return _sequence.timeline.IsDone(); }
    [[nodiscard]] bool CloseRequested() const { return _window.ShouldClose(); }

    /// Draws the window again on the next Update, for text that changed.
    void Invalidate() { _stale = true; }

    /// Has its movies heard on @p sounds from here on.
    void UseSounds(Audio::SoundOutput *sounds) { _sounds = sounds; }

    /// Hands what is playing to @p movies, which must outlive this. The window
    /// goes on showing the same, since the one that comes over it may be
    /// see-through.
    void HandMoviesTo(UiMovies &movies)
    {
        movies.TakeOver(_movies);
        _playing = &movies;
    }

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
        UpdateMovies(now);
        const Window::WindowSize size = _window.FramebufferSize();
        const bool resized = size != _drawnSize;
        if (_stale || resized || std::chrono::duration<double>(now - _lastDraw).count() >= kRedrawSeconds)
        {
            Draw();
        }
    }

private:
    void UpdateMovies(Clock::time_point now)
    {
        if (_playing != nullptr)
        {
            _movies.Mirror(*_playing);
        }
        else
        {
            _movies.NoteDrawn(_ui.GetDrawList());
            _movies.Update(now, _sounds);
        }
        _stale = _stale || _movies.ChangedIn(_ui.GetDrawList());
    }

    /// Fonts and colours, and what only a screen can ask for when
    /// @p forScreens. Anything missing is logged and left out.
    void LoadUi(bool forScreens)
    {
        _ui.SetPlaceholderTexture(_quads.AddTexture(Mondrian::Engine::PlaceholderImage()));
        _ui.SetTextureLoader([this](std::string_view vpath) { return LoadTexture(vpath); });
        _ui.SetAssetTextureLoader([this](Core::AssetId id) { return LoadTexture(id); });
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
                    LoadTexture(sheet.document.texture.View()))
            {
                _ui.AddSpriteSheet(sheet.vpath, sheet.document, texture->texture);
            }
        }
    }

    [[nodiscard]] std::optional<Mondrian::Sprite> LoadTexture(std::string_view vpath)
    {
        if (_content != nullptr)
        {
            const std::expected<Core::AssetId, Core::AssetError> id = _content->Resolve(vpath);
            if (id && _content->KindOf(*id) == Movie::kMovieKind)
            {
                return LoadMovie(*id, vpath);
            }
        }
        return Keep(Mondrian::Engine::LoadUiImage(vpath));
    }

    [[nodiscard]] std::optional<Mondrian::Sprite> LoadTexture(Core::AssetId id)
    {
        if (_content != nullptr && _content->KindOf(id) == Movie::kMovieKind)
        {
            return LoadMovie(id, id.ToString());
        }
        return Keep(Mondrian::Engine::LoadUiImage(id));
    }

    [[nodiscard]] std::optional<Mondrian::Sprite> LoadMovie(Core::AssetId id, std::string_view name)
    {
        std::expected<std::shared_ptr<const Movie::MovieFile>, Core::AssetError> movie =
            Movie::LoadMovie(*_content, id);
        if (!movie)
        {
            Core::Log::Error("Start-up: the movie '{}' could not be loaded: {}.", name,
                             Core::ToString(movie.error()));
            return std::nullopt;
        }
        // Stands in until Add gives the texture a picture of its own.
        const Mondrian::TextureId texture = _quads.AddTexture(Mondrian::Engine::PlaceholderImage());
        const Mondrian::Sprite sprite = Mondrian::WholeTexture(texture, (*movie)->width, (*movie)->height);
        _movies.Add(texture, id, std::move(*movie));
        return sprite;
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
        for (std::size_t i = 0; i < _sequence.entries.size(); ++i)
        {
            if (i != _shown)
            {
                _sequence.entries[i].screen->Hide();
            }
        }
        Mondrian::Screen &screen = *_sequence.entries[_shown].screen;
        screen.SetAttach({Mondrian::Alignment::Start, Mondrian::Alignment::Start});
        screen.SetAnchor({}, /*keepOnScreen=*/ false);
        _sequence.entries[_shown].Show(_movies);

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
        _sequence.entries[_shown].screen->SetAnchor({.x = width / 2.f, .y = height / 2.f}, /*keepOnScreen=*/ false);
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
    Core::EventQueue _universalEvents{Core::EventScope::Universal};
    NoWorld _world;
    Mondrian::Ui _ui{_universalEvents};
    UiMovies _movies{[this](Mondrian::TextureId texture, const Image::DecodedImage &picture)
                     { _quads.SetTexture(texture, picture); }};
    const Core::AssetProvider *_content;
    /// What its movies were handed to. Null until then.
    const UiMovies *_playing = nullptr;
    /// Null until the game has any.
    Audio::SoundOutput *_sounds = nullptr;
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
    GameScreens(const SplashConfig &config, Mondrian::Ui &ui, UiMovies &movies, Window::WindowContext &window)
        : _movies(movies), _backdrop(ui, _world, Mondrian::ScreenTraits{}, kBackdropSort, "start-up background"),
          _sequence(LoadSequence(ui, _world, movies, config.splashScreens, VideoSize::Window))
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
    [[nodiscard]] bool IsEmpty() const { return _sequence.entries.empty() && _loading == nullptr; }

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
        for (std::size_t i = 0; i < _sequence.entries.size(); ++i)
        {
            Mondrian::Screen &screen = *_sequence.entries[i].screen;
            const bool current = playing && i == _sequence.timeline.Current();
            screen.SetOpacity(current ? _sequence.timeline.Opacity() : 0.f);
            if (current && !screen.IsShown())
            {
                _sequence.entries[i].Show(_movies);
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
    UiMovies &_movies;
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

namespace
{

/// A movie that plays once over the whole window, then fades out on its last
/// picture.
class Curtain
{
public:
    /// Empty, logged, when @p file is no movie that loads.
    [[nodiscard]] static std::optional<Curtain> Load(Mondrian::Ui &ui, UiMovies &movies, std::string_view file)
    {
        const Mondrian::Sprite sprite = ui.TextureSprite(file);
        const Movie::MovieFile *const movie = movies.MovieIn(sprite.texture);
        if (movie == nullptr)
        {
            Core::Log::Error("Start-up: the transition '{}' is no movie that loads, so petals grow instead.", file);
            return std::nullopt;
        }
        return Curtain{movies, *movie, sprite};
    }

    [[nodiscard]] bool HasEnded() const { return _position >= _seconds; }
    [[nodiscard]] bool IsGone() const { return Opacity() <= 0.f; }
    /// Whether nothing behind it shows.
    [[nodiscard]] bool HidesAll() const
    {
        return HasEnded() || (_start == CurtainStart::FadeIn && _position >= SplashTimeline::kFadeSeconds);
    }

    /// Moves on by a frame of @p seconds, and starts it the first time.
    void Advance(double seconds)
    {
        if (!_started)
        {
            _started = true;
            _movies->PlayOnceNext(_sprite.texture);
        }
        if (const std::optional<double> position = _movies->PositionIn(_sprite.texture, Clock::now()))
        {
            _position = *position;
            return;
        }
        _waited += seconds;
        if (_waited >= kLongestMovieWait)
        {
            _position = _seconds + SplashTimeline::kFadeSeconds;
        }
    }

    /// Adds it to @p list, which is finalized with it, over all of @p area.
    void Draw(Mondrian::DrawList &list, Mondrian::Extent area)
    {
        if (_started && !IsGone())
        {
            const float width = static_cast<float>(_sprite.width);
            const float height = static_cast<float>(_sprite.height);
            const float across = static_cast<float>(area.width);
            const float down = static_cast<float>(area.height);
            const float scale = std::max(across / width, down / height);
            list.SetOpacity(Opacity());
            list.Quad({.x = (across - width * scale) / 2.f,
                       .y = (down - height * scale) / 2.f,
                       .width = width * scale,
                       .height = height * scale})
                .Texture(_sprite.texture, {.x = 0.f, .y = 0.f, .width = 1.f, .height = 1.f});
        }
        list.Finalize();
        _movies->NoteDrawn(list);
    }

private:
    Curtain(UiMovies &movies, const Movie::MovieFile &movie, const Mondrian::Sprite &sprite)
        : _movies(&movies), _sprite(sprite), _seconds(movie.seconds),
          _start(movie.format == Movie::MovieFormat::Mpeg ? CurtainStart::FadeIn : CurtainStart::AtOnce)
    {
    }

    [[nodiscard]] float Opacity() const { return CurtainOpacity(_position, _seconds, _start); }

    UiMovies *_movies;
    Mondrian::Sprite _sprite;
    double _seconds;
    double _position = 0.0;
    double _waited = 0.0; ///< For its first picture.
    CurtainStart _start;
    bool _started = false;
};

} // namespace

/// The last launch screen in the game's window, where the launch window has it,
/// and what comes to cover the window: a flower that opens behind it, or the
/// game's own movie over it.
class StartupScreens::Growth
{
public:
    Growth(const SplashConfig &config, Mondrian::Ui &ui, UiMovies &movies, Window::WindowContext &window)
        : _ui(ui), _window(window), _colors{.petal = config.background, .edge = config.growEdge},
          _length(config.growSeconds)
    {
        if (!config.transition.View().empty())
        {
            _curtain = Curtain::Load(ui, movies, config.transition.View());
        }
        // The last that loads, as in the launch window, whose movie goes on here.
        for (std::size_t i = config.launchScreens.size(); i > 0 && _card == nullptr; --i)
        {
            _card = LoadEntry(ui, _world, movies, config.launchScreens[i - 1], VideoSize::Own).screen;
        }
    }

    [[nodiscard]] bool IsValid() const { return _card != nullptr && (_curtain || _length > 0.0); }
    [[nodiscard]] bool IsDone() const { return _curtain ? _curtain->IsGone() : Progress() >= kBloomEnd; }
    [[nodiscard]] bool CoversWindow() const { return _curtain ? _curtain->HasEnded() : Progress() >= 1.0; }
    /// Whether the game's window has long been showing what the launch window does.
    [[nodiscard]] bool CoversLaunchWindow() const { return _shownFor >= kOverlapSeconds; }
    [[nodiscard]] const Mondrian::DrawList &BehindUi() const { return _behind; }
    [[nodiscard]] const Mondrian::DrawList &OverUi() const { return _over; }

    void Advance(double seconds)
    {
        const double step = std::min(seconds, kLongestGrowStep);
        _shownFor += step;
        const Window::WindowSize size = _window.GetFramebufferSize();
        const Mondrian::Extent area{.width = static_cast<uint32_t>(std::max(size.Width, 1)),
                                    .height = static_cast<uint32_t>(std::max(size.Height, 1))};
        _behind.Clear();
        _over.Clear();
        if (_curtain)
        {
            DrawCurtain(area, step);
            return;
        }
        PlaceCard(area, BloomCardScale(Progress()), BloomCardOpacity(Progress()));
        DrawPetals(_behind, area, _colors, Progress());
        _behind.Finalize();
        DrawPetalLines(_over, area, _colors, Progress());
        _over.Finalize();
    }

private:
    void DrawCurtain(Mondrian::Extent area, double step)
    {
        if (CoversLaunchWindow())
        {
            _curtain->Advance(step);
        }
        PlaceCard(area, 1.f, _curtain->HidesAll() ? 0.f : 1.f);
        if (_curtain->HasEnded())
        {
            // What it fades out over where there is no splash screen.
            _behind
                .Quad({.x = 0.f,
                       .y = 0.f,
                       .width = static_cast<float>(area.width),
                       .height = static_cast<float>(area.height)})
                .Fill(_colors.petal);
        }
        _behind.Finalize();
        _curtain->Draw(_over, area);
    }

    [[nodiscard]] double Progress() const
    {
        return std::clamp((_shownFor - kOverlapSeconds) / _length, 0.0, kBloomEnd);
    }

    /// In the middle, a UI pixel being one of the desktop's, as in the launch
    /// window, rather than the share of the window's height it is in the game.
    void PlaceCard(Mondrian::Extent area, float scale, float opacity)
    {
        const float uiPixel = Mondrian::UiScale(area, _ui.GetUserScale(), _ui.GetScaleMatch());
        _card->SetAttach({Mondrian::Alignment::Center, Mondrian::Alignment::Center});
        _card->SetAnchor({.x = static_cast<float>(area.width) / 2.f, .y = static_cast<float>(area.height) / 2.f},
                         /*keepOnScreen=*/ false);
        _card->SetScale(_window.ContentScale() / uiPixel * scale);
        _card->SetOpacity(opacity);
        if (!_card->IsShown())
        {
            _card->Show();
        }
    }

    Mondrian::Ui &_ui;
    Window::WindowContext &_window;
    NoWorld _world;
    std::unique_ptr<Mondrian::Screen> _card;
    /// Empty when the flower grows.
    std::optional<Curtain> _curtain;
    Mondrian::DrawList _behind;
    Mondrian::DrawList _over;
    BloomColors _colors;
    double _length;
    double _shownFor = 0.0;
};

// ---------------------------------------------------------------------------

StartupScreens::StartupScreens(SplashConfig config, const std::string &title, const Core::AssetProvider *content)
    : _config(std::move(config)), _progress(_config.messages, _config.shaderNames),
      _log(std::make_shared<LastLogLine>())
{
    _status.message = Core::InternedString{_config.messages.starting.View()};
    Core::GetLogger().AddSink(_log);
    if (!_config.launchScreens.empty())
    {
        _launch = LaunchScreens::Open(_config.launchScreens, title, _status, content);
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
        _progress.NoteGraphicsReady();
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

void StartupScreens::NoteGraphics(GraphicsWork work, const Core::TaskGroup::Progress &tasks)
{
    _progress.NoteGraphics(work, tasks);
}

void StartupScreens::NoteLevel(const LevelLoadStatus &level)
{
    _progress.NoteLevel(level);
}

void StartupScreens::RefreshStatus()
{
    const Clock::time_point now = Clock::now();
    const double seconds = std::chrono::duration<double>(now - _statusTime).count();
    if (seconds < kStatusSeconds)
    {
        return;
    }
    _statusTime = now;
    _progress.Update(seconds, _status);
    if (_launch != nullptr)
    {
        _launch->Invalidate();
    }
}

void StartupScreens::KeepAlive()
{
    RefreshLog();
    RefreshStatus();
    if (_launch != nullptr)
    {
        _launch->Update();
    }
}

void StartupScreens::UseSounds(Audio::SoundOutput *sounds)
{
    if (_launch != nullptr)
    {
        _launch->UseSounds(sounds);
    }
}

void StartupScreens::UseGameWindow(Window::WindowContext &window, Mondrian::Ui &ui, UiMovies &movies)
{
    _window = &window;
    _ui = &ui;
    _movies = &movies;
    ui.RegisterSource(_status);
    _screens = std::make_unique<GameScreens>(_config, ui, movies, window);
}

bool StartupScreens::WantsToGrow() const
{
    return _launch != nullptr && (_config.growSeconds > 0.f || !_config.transition.View().empty());
}

void StartupScreens::GrowIntoWindow()
{
    if (!WantsToGrow())
    {
        return;
    }
    _growth = std::make_unique<Growth>(_config, *_ui, *_movies, *_window);
    if (!_growth->IsValid())
    {
        _growth.reset();
    }
}

bool StartupScreens::CoversWindow() const
{
    return _growth->CoversWindow();
}

const Mondrian::DrawList &StartupScreens::BehindUi() const
{
    return _growth->BehindUi();
}

const Mondrian::DrawList &StartupScreens::OverUi() const
{
    return _growth->OverUi();
}

void StartupScreens::OpenWindow()
{
    if (_growth == nullptr)
    {
        _window->Show();
        _screens->Open();
        return;
    }
    _launch->HandMoviesTo(*_movies);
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
