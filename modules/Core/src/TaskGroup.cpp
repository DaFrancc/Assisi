/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Core/TaskGroup.hpp>

#include <Assisi/Core/Format.hpp>
#include <Assisi/Core/JobSystem.hpp>
#include <Assisi/Core/Logger.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <functional>
#include <utility>

namespace Assisi::Core
{
namespace
{
/// How often a waiting thread calls whileWaiting: often enough that a window
/// it keeps alive never looks frozen.
constexpr std::chrono::milliseconds kWaitInterval{8};

/// How many of the slowest tasks LogTimings names.
constexpr std::size_t kLoggedTasks = 5;

constexpr double kMillisecondsPerSecond = 1000.0;
} // namespace

TaskGroup::TaskGroup(JobSystem *jobs, WhileWaiting whileWaiting)
    : _whileWaiting(std::move(whileWaiting)), _jobs(jobs)
{
}

TaskGroup::~TaskGroup()
{
    Wait();
}

void TaskGroup::Add(std::string name, std::function<void()> work)
{
    {
        const std::lock_guard<std::mutex> lock(_mutex);
        _unfinished.push_back(name);
    }
    if (_jobs == nullptr)
    {
        RunTask(std::move(name), work);
        return;
    }
    _jobs->EnqueueTo(Pool::Worker, [this, name = std::move(name), work = std::move(work)]() mutable
                     { RunTask(std::move(name), work); });
}

void TaskGroup::RunTask(std::string name, const std::function<void()> &work)
{
    const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    work();
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

    // Notified under the lock: the waiting thread may destroy this group as soon
    // as it sees the last task finish.
    const std::lock_guard<std::mutex> lock(_mutex);
    _unfinished.erase(std::ranges::find(_unfinished, name));
    _timings.push_back(Timing{.seconds = seconds, .name = std::move(name)});
    _finished.notify_all();
}

bool TaskGroup::Finished() const
{
    const std::lock_guard<std::mutex> lock(_mutex);
    return _unfinished.empty();
}

void TaskGroup::Wait()
{
    if (_jobs == nullptr)
    {
        return;
    }
    if (!_whileWaiting)
    {
        _jobs->HelpUntil([this] { return Finished(); });
        return;
    }
    while (!Finished())
    {
        _whileWaiting(*this);
        std::unique_lock<std::mutex> lock(_mutex);
        _finished.wait_for(lock, kWaitInterval, [this] { return _unfinished.empty(); });
    }
}

std::vector<TaskGroup::Timing> TaskGroup::Timings() const
{
    std::vector<Timing> timings;
    {
        const std::lock_guard<std::mutex> lock(_mutex);
        timings = _timings;
    }
    std::ranges::stable_sort(timings, std::ranges::greater{}, &Timing::seconds);
    return timings;
}

TaskGroup::Progress TaskGroup::GetProgress() const
{
    const std::lock_guard<std::mutex> lock(_mutex);
    return Progress{.unfinished = _unfinished,
                    .finished = static_cast<std::uint32_t>(_timings.size()),
                    .total = static_cast<std::uint32_t>(_timings.size() + _unfinished.size())};
}

void TaskGroup::LogTimings(std::string_view what) const
{
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - _created).count();
    const std::vector<Timing> timings = Timings();
    double total = 0.0;
    std::string slowest;
    for (std::size_t i = 0; i < timings.size(); ++i)
    {
        total += timings[i].seconds;
        if (i < kLoggedTasks)
        {
            slowest += Format("{}{} {:.0f} ms", i == 0 ? "" : ", ", timings[i].name,
                              timings[i].seconds * kMillisecondsPerSecond);
        }
    }
    Log::Info("{}: {:.0f} ms, for {:.0f} ms of work in {} tasks. Slowest: {}.", what, elapsed * kMillisecondsPerSecond,
              total * kMillisecondsPerSecond, timings.size(), slowest);
}

} // namespace Assisi::Core
