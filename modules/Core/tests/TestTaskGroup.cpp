/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <doctest/doctest.h>

#include <Assisi/Core/JobSystem.hpp>
#include <Assisi/Core/TaskGroup.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

using Assisi::Core::JobSystem;
using Assisi::Core::TaskGroup;

namespace
{
constexpr std::uint32_t kWorkers = 4;
constexpr std::chrono::milliseconds kSlowTask{40};
constexpr std::chrono::seconds kGiveUp{10};

/// Waits for @p flag, giving up rather than hanging the suite.
bool WaitFor(const std::atomic<bool> &flag)
{
    const std::chrono::steady_clock::time_point end = std::chrono::steady_clock::now() + kGiveUp;
    while (!flag.load() && std::chrono::steady_clock::now() < end)
    {
        std::this_thread::yield();
    }
    return flag.load();
}
} // namespace

TEST_CASE("TaskGroup: Wait returns after every task has run")
{
    JobSystem jobs(kWorkers);
    std::array<std::atomic<bool>, 32> ran{};
    TaskGroup group(&jobs);
    for (std::atomic<bool> &flag : ran)
    {
        group.Add("task", [&flag]
                  {
                      std::this_thread::sleep_for(std::chrono::milliseconds(1));
                      flag = true;
                  });
    }
    group.Wait();
    for (const std::atomic<bool> &flag : ran)
    {
        CHECK(flag.load());
    }
}

TEST_CASE("TaskGroup: Wait covers the tasks a task adds")
{
    JobSystem jobs(kWorkers);
    std::atomic<bool> followed = false;
    TaskGroup group(&jobs);
    group.Add("first", [&]
              {
                  group.Add("second", [&]
                            {
                                std::this_thread::sleep_for(kSlowTask);
                                followed = true;
                            });
              });
    group.Wait();
    CHECK(followed.load());
    CHECK(group.Timings().size() == 2);
}

TEST_CASE("TaskGroup: tasks run at the same time")
{
    JobSystem jobs(kWorkers);
    std::atomic<bool> firstStarted = false;
    std::atomic<bool> secondStarted = false;
    std::atomic<bool> firstSawSecond = false;
    std::atomic<bool> secondSawFirst = false;
    TaskGroup group(&jobs);
    group.Add("first", [&]
              {
                  firstStarted = true;
                  firstSawSecond = WaitFor(secondStarted);
              });
    group.Add("second", [&]
              {
                  secondStarted = true;
                  secondSawFirst = WaitFor(firstStarted);
              });
    group.Wait();
    CHECK(firstSawSecond.load());
    CHECK(secondSawFirst.load());
}

TEST_CASE("TaskGroup: the waiting thread calls whileWaiting and runs no task")
{
    JobSystem jobs(1);
    const std::thread::id waiting = std::this_thread::get_id();
    std::atomic<bool> called = false;
    std::atomic<bool> taskSawCall = false;
    bool calledElsewhere = false;
    std::atomic<bool> ranOnWaiting = false;
    TaskGroup group(&jobs, [&](const TaskGroup &)
                    {
                        calledElsewhere |= std::this_thread::get_id() != waiting;
                        called = true;
                    });
    // More tasks than workers, so a waiting thread that helped would take one.
    for (std::uint32_t i = 0; i < kWorkers; ++i)
    {
        group.Add("task", [&]
                  {
                      ranOnWaiting = ranOnWaiting || std::this_thread::get_id() == waiting;
                      taskSawCall = WaitFor(called);
                  });
    }
    group.Wait();
    CHECK(taskSawCall.load());
    CHECK_FALSE(calledElsewhere);
    CHECK_FALSE(ranOnWaiting.load());
}

TEST_CASE("TaskGroup: its progress names what is unfinished and counts the rest")
{
    JobSystem jobs(kWorkers);
    std::atomic<bool> letGo = false;
    std::uint32_t seenWhileWaiting = 0;
    TaskGroup group(&jobs, [&](const TaskGroup &waitedFor)
                    {
                        seenWhileWaiting = waitedFor.GetProgress().total;
                        letGo = true;
                    });
    group.Add("quick", [] {});
    group.Add("slow", [&letGo] { (void)WaitFor(letGo); });
    group.Add("parent", [&group] { group.Add("child", [] {}); });
    while (group.GetProgress().finished < 3)
    {
        std::this_thread::yield();
    }
    const TaskGroup::Progress most = group.GetProgress();
    CHECK(most.unfinished == std::vector<std::string>{"slow"});
    CHECK(most.finished == 3);
    CHECK(most.total == 4);

    group.Wait();
    CHECK(seenWhileWaiting == 4);
    CHECK(group.GetProgress().unfinished.empty());
    CHECK(group.GetProgress().finished == 4);
    CHECK(group.GetProgress().total == 4);
}

TEST_CASE("TaskGroup: with no job system each task runs inside Add")
{
    TaskGroup group(nullptr);
    std::vector<std::string> order;
    group.Add("outer", [&]
              {
                  order.emplace_back("outer");
                  group.Add("inner", [&] { order.emplace_back("inner"); });
              });
    CHECK(order == std::vector<std::string>{"outer", "inner"});
    group.Wait();
}

TEST_CASE("TaskGroup: timings come slowest first, under the names given")
{
    JobSystem jobs(kWorkers);
    TaskGroup group(&jobs);
    group.Add("quick", [] {});
    group.Add("slow", [] { std::this_thread::sleep_for(kSlowTask); });
    group.Wait();
    const std::vector<TaskGroup::Timing> timings = group.Timings();
    REQUIRE(timings.size() == 2);
    CHECK(timings[0].name == "slow");
    CHECK(timings[1].name == "quick");
    CHECK(timings[0].seconds >= std::chrono::duration<double>(kSlowTask).count());
}

TEST_CASE("TaskGroup: destroying a group waits for its tasks")
{
    JobSystem jobs(kWorkers);
    std::atomic<bool> finished = false;
    {
        TaskGroup group(&jobs);
        group.Add("slow", [&]
                  {
                      std::this_thread::sleep_for(kSlowTask);
                      finished = true;
                  });
    }
    CHECK(finished.load());
}
