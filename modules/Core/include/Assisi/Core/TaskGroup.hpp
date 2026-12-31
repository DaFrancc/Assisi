/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file TaskGroup.hpp
/// @brief Independent pieces of work, run on the worker threads and waited for
///        together, with how long each one took.

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace Assisi::Core
{

class JobSystem;

/// @brief A set of tasks that all finish before Wait() returns.
///
/// A task may add more tasks to its own group, which is how work that depends
/// on it follows it. Tasks run at the same time in no fixed order, so each
/// writes only what no other one reads or writes.
class TaskGroup
{
public:
    /// @brief How long one task ran.
    struct Timing
    {
        double seconds = 0.0;
        std::string name;
    };

    /// @param jobs          Runs the tasks. Null runs each one inside Add.
    /// @param whileWaiting  Called over and over by the thread in Wait(), which
    ///                      then runs no tasks itself: one long task would keep
    ///                      it from calling this. Empty makes Wait() help.
    explicit TaskGroup(JobSystem *jobs, std::function<void()> whileWaiting = {});

    /// @brief Waits: the tasks write to objects that may go right after this one.
    ~TaskGroup();

    TaskGroup(const TaskGroup &) = delete;
    TaskGroup &operator=(const TaskGroup &) = delete;
    TaskGroup(TaskGroup &&) = delete;
    TaskGroup &operator=(TaskGroup &&) = delete;

    /// @brief Starts @p work, called @p name in Timings(). Safe from a task of
    /// this group.
    void Add(std::string name, std::function<void()> work);

    /// @brief Returns once every task, and every task those added, has finished.
    void Wait();

    /// @brief Every finished task, slowest first.
    [[nodiscard]] std::vector<Timing> Timings() const;

    /// @brief Logs how long @p what took from this group's creation until now,
    /// against the time its tasks took added up, and which were slowest.
    void LogTimings(std::string_view what) const;

private:
    void RunTask(std::string name, const std::function<void()> &work);
    [[nodiscard]] bool Finished() const;

    std::vector<Timing> _timings;
    std::function<void()> _whileWaiting;
    mutable std::mutex _mutex; ///< Guards _timings and _pending.
    std::condition_variable _finished;
    std::chrono::steady_clock::time_point _created = std::chrono::steady_clock::now();
    JobSystem *_jobs = nullptr;
    std::uint32_t _pending = 0;
};

} // namespace Assisi::Core
