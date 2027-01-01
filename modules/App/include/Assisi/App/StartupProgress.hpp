/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file StartupProgress.hpp
/// @brief Turns what a starting game is working on into words and numbers for a
/// player.

#include <Assisi/App/LevelLoadStatus.hpp>
#include <Assisi/App/SplashConfig.hpp>
#include <Assisi/Core/TaskGroup.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Assisi::App
{

/// @brief The groups of work that make the graphics ready, in order.
enum class GraphicsWork : std::uint8_t
{
    Device, ///< Opening the graphics card, which may have to wake up.
    Screen, ///< Pipelines for what is done to a finished picture.
    Scene,  ///< Pipelines for everything in a level. Nearly all of a first launch.
    Count_
};

/// @brief Keeps what the graphics and the level are doing, and puts it in a
/// StartupStatus. The two go on at the same time, so their lines take turns.
class StartupProgress
{
  public:
    /// How long one line is shown before the next one, when there are several.
    static constexpr double kLineSeconds = 0.7;

    /// How long StartupStatus::sweep takes from one end to the other.
    static constexpr double kSweepSeconds = 1.4;

    /// @param names  Taken before the engine's own names for the same shaders.
    StartupProgress(const StartupMessages &messages, const std::vector<ShaderName> &names);

    /// @brief @p work has got as far as @p tasks.
    void NoteGraphics(GraphicsWork work, const Core::TaskGroup::Progress &tasks);

    /// @brief There is nothing left to do for the graphics.
    void NoteGraphicsReady();

    /// @brief The level has got as far as @p level. Nothing changes once it is
    /// ready: entering it leaves no load to tell of.
    void NoteLevel(const LevelLoadStatus &level);

    /// @brief Moves on by @p seconds and writes all but the message and the log
    /// to @p status.
    void Update(double seconds, StartupStatus &status);

  private:
    /// Something being worked on.
    struct Line
    {
        std::string subject; ///< What tells it from the others as its numbers change.
        std::string text;
    };

    [[nodiscard]] std::string_view NameOf(std::string_view shader) const;
    void AddGraphicsLines(std::vector<Line> &lines) const;
    void AddLevelLine(std::vector<Line> &lines) const;
    /// The line whose turn it is.
    [[nodiscard]] std::string TakeLine(double seconds);

    StartupMessages _messages;
    std::vector<ShaderName> _names;
    Core::TaskGroup::Progress _tasks;
    /// Whose turn it is among the lines, and where it was among them.
    std::string _subject;
    std::size_t _turn = 0;
    double _lineShownFor = 0.0;
    double _sweptFor = 0.0;
    LevelLoadStatus _level;
    /// From 0 to 1, and never less than they were.
    float _graphicsDone = 0.f;
    float _levelDone = 0.f;
    GraphicsWork _work = GraphicsWork::Device;
    bool _graphicsReady = false;
};

} // namespace Assisi::App
