/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/App/StartupProgress.hpp>

#include <Assisi/Core/InternedString.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string>
#include <utility>

namespace Assisi::App
{
namespace
{

/// What a player knows a shader's work as. Several shaders can share a name.
struct KnownShader
{
    std::string_view shader;
    std::string_view name;
};

constexpr std::array kKnownShaders{
    KnownShader{"mesh-lit", "Object Lighting"},
    KnownShader{"mesh-blended", "Transparent Surfaces"},
    KnownShader{"mesh-depth", "Object Geometry"},
    KnownShader{"mesh-impostor", "Distant Object Detail"},
    KnownShader{"impostor-maker", "Distant Object Detail"},
    KnownShader{"mesh-cull", "Visibility Culling"},
    KnownShader{"placed-cull", "Visibility Culling"},
    KnownShader{"scene-distance", "Scene Depth"},
    KnownShader{"terrain", "Terrain Textures"},
    KnownShader{"terrain-lit", "Terrain Lighting"},
    KnownShader{"terrain-kept", "Terrain Lighting"},
    KnownShader{"terrain-depth", "Terrain Geometry"},
    KnownShader{"sky", "Sky and Atmosphere"},
    KnownShader{"clouds", "Volumetric Clouds"},
    KnownShader{"sky-probe", "Sky Reflections"},
    KnownShader{"water-waves", "Water Simulation"},
    KnownShader{"draw-water", "Water Surfaces"},
    KnownShader{"skin", "Character Animation"},
    KnownShader{"ssao", "Ambient Occlusion"},
    KnownShader{"shadow-cascades", "Sunlight Shadows"},
    KnownShader{"shadow-atlas", "Local Light Shadows"},
    KnownShader{"pp-bloom", "Bloom and Glow"},
    KnownShader{"pp-exposure", "Automatic Exposure"},
};

using KnownShaderEntry = decltype(kKnownShaders)::const_iterator;

/// What ShaderName::shader says for every shader that has no name of its own.
constexpr std::string_view kOtherShaders = "other";
constexpr std::string_view kOtherShadersName = "Visual Effects";

/// How much of the graphics is done when each GraphicsWork begins, and at the
/// end: their share of a first launch, when waiting matters most.
constexpr std::array<float, static_cast<std::size_t>(GraphicsWork::Count_) + 1> kGraphicsShares{0.f, 0.1f, 0.15f, 1.f};

/// The subject of the lines that are not about a shader. No shader's name is
/// written with a space at its start.
constexpr std::string_view kLevelSubject = " level";
constexpr std::string_view kCardSubject = " card";

constexpr float kPercent = 100.f;

/// How far outside the bar the sweep begins, in percent of it, so that what
/// moves with it comes in from its edge.
constexpr float kSweepBefore = -30.f;

void Replace(std::string &text, std::string_view what, std::string_view with)
{
    for (std::size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + with.size()))
    {
        text.replace(at, what.size(), with);
    }
}

/// @p words with its numbers, and the name of what it is about, filled in.
std::string Fill(std::string_view words, std::string_view part, std::size_t done, std::size_t total)
{
    std::string text{words};
    Replace(text, "{done}", std::to_string(done));
    Replace(text, "{total}", std::to_string(total));
    Replace(text, "{part}", part);
    return text;
}

} // namespace

StartupProgress::StartupProgress(const StartupMessages &messages, const std::vector<ShaderName> &names)
    : _messages(messages), _names(names)
{
}

void StartupProgress::NoteGraphics(GraphicsWork work, const Core::TaskGroup::Progress &tasks)
{
    _work = work;
    _tasks = tasks;
    const std::size_t index = static_cast<std::size_t>(work);
    const float share = kGraphicsShares[index + 1] - kGraphicsShares[index];
    const float done = tasks.total == 0 ? 0.f : static_cast<float>(tasks.finished) / static_cast<float>(tasks.total);
    _graphicsDone = std::max(_graphicsDone, kGraphicsShares[index] + share * done);
}

void StartupProgress::NoteGraphicsReady()
{
    _graphicsReady = true;
    _graphicsDone = 1.f;
}

void StartupProgress::NoteLevel(const LevelLoadStatus &level)
{
    if (_level.step == LevelLoadStep::Ready)
    {
        return;
    }
    _level = level;
    _levelDone = std::max(_levelDone, level.step == LevelLoadStep::Ready ? 1.f : level.progress);
}

std::string_view StartupProgress::NameOf(std::string_view shader) const
{
    for (const std::string_view wanted : {shader, kOtherShaders})
    {
        const std::vector<ShaderName>::const_iterator own =
            std::ranges::find_if(_names, [wanted](const ShaderName &entry) { return entry.shader.View() == wanted; });
        if (own != _names.end())
        {
            return own->name.View();
        }
        const KnownShaderEntry known = std::ranges::find(kKnownShaders, wanted, &KnownShader::shader);
        if (known != kKnownShaders.end())
        {
            return known->name;
        }
    }
    return kOtherShadersName;
}

void StartupProgress::AddGraphicsLines(std::vector<Line> &lines) const
{
    if (_graphicsReady)
    {
        return;
    }
    if (_work == GraphicsWork::Device)
    {
        lines.push_back({.subject = std::string{kCardSubject}, .text = std::string{_messages.graphicsCard.View()}});
        return;
    }
    for (const std::string &shader : _tasks.unfinished)
    {
        const std::string_view name = NameOf(shader);
        if (std::ranges::find(lines, name, &Line::subject) == lines.end())
        {
            lines.push_back({.subject = std::string{name},
                             .text = Fill(_messages.shaders.View(), name, _tasks.finished, _tasks.total)});
        }
    }
}

void StartupProgress::AddLevelLine(std::vector<Line> &lines) const
{
    std::string_view words;
    switch (_level.step)
    {
    case LevelLoadStep::Reading:
        words = _messages.levelFile.View();
        break;
    case LevelLoadStep::Physics:
        words = _messages.levelPhysics.View();
        break;
    case LevelLoadStep::Assets:
        words = _messages.levelAssets.View();
        break;
    case LevelLoadStep::Ground:
        words = _messages.levelGround.View();
        break;
    case LevelLoadStep::Ready:
    case LevelLoadStep::Count_:
        return;
    }
    lines.push_back({.subject = std::string{kLevelSubject}, .text = Fill(words, {}, _level.loaded, _level.asked)});
}

std::string StartupProgress::TakeLine(double seconds)
{
    std::vector<Line> lines;
    AddGraphicsLines(lines);
    AddLevelLine(lines);
    if (lines.empty())
    {
        const bool ready = _graphicsReady && _level.step == LevelLoadStep::Ready;
        return ready ? std::string{_messages.ready.View()} : std::string{};
    }

    _lineShownFor += seconds;
    const std::vector<Line>::const_iterator current = std::ranges::find(lines, _subject, &Line::subject);
    if (current != lines.end() && _lineShownFor < kLineSeconds)
    {
        _turn = static_cast<std::size_t>(current - lines.begin());
        return current->text;
    }
    // One that is finished leaves its place to the one that came after it.
    const std::size_t next = current == lines.end() ? _turn : static_cast<std::size_t>(current - lines.begin()) + 1;
    _turn = next % lines.size();
    _lineShownFor = 0.0;
    _subject = lines[_turn].subject;
    return lines[_turn].text;
}

void StartupProgress::Update(double seconds, StartupStatus &status)
{
    const std::string line = TakeLine(seconds);
    if (status.detail.View() != line)
    {
        status.detail = Core::InternedString{line};
    }
    status.graphicsProgress = _graphicsDone * kPercent;
    status.levelProgress = _levelDone * kPercent;
    status.progress = (status.graphicsProgress + status.levelProgress) / 2.f;

    _sweptFor = std::fmod(_sweptFor + seconds, kSweepSeconds);
    const float along = static_cast<float>(_sweptFor / kSweepSeconds);
    status.sweep = {kSweepBefore + (kPercent - kSweepBefore) * along, 0.f};
}

} // namespace Assisi::App
