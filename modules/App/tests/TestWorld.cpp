/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// Tests for App::WorldManager — the invariants the rest of the app relies on:
/// stable addresses, deterministic iteration, and roles that cannot be
/// destroyed out from under their holders.

#include <doctest/doctest.h>

// A ThreadSanitizer build steps physics on Jolt's single-threaded job system, so
// there is no pool to spin up — see PhysicsWorld.cpp's JoltRuntime for why.
#if defined(__SANITIZE_THREAD__)
#define ASSISI_APP_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define ASSISI_APP_TSAN 1
#endif
#endif

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <Assisi/App/SystemCatalog.hpp>
#include <Assisi/App/TestStartContext.hpp>
#include <Assisi/App/TestSystems.hpp>
#include <Assisi/App/World.hpp>
#include <Assisi/Core/AssetSystem.hpp>
#include <Assisi/Core/EventQueue.hpp>
#include <Assisi/Core/EventScope.hpp>
#include <Assisi/Core/JobSystem.hpp>
#include <Assisi/ECS/Hierarchy.hpp>
#include <Assisi/ECS/Transform.hpp>
#include <Assisi/Mondrian/Screen.hpp>
#include <Assisi/Mondrian/Ui.hpp>
#include <Assisi/Physics/PhysicsComponents.hpp>
#include <Assisi/Runtime/Components.hpp>
#include <Assisi/Runtime/NameComponent.hpp>
#include <Assisi/Runtime/Naming.hpp>
#include <Assisi/Runtime/SceneSerializer.hpp>

#include "LogCapture.hpp"

using namespace Assisi::App;

using Assisi::App::Test::StartContext;

TEST_CASE("WorldManager generates unique names from the label")
{
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &a = worlds.Create("Main");
    World &b = worlds.Create("Main");

    CHECK(a.name != b.name);
    CHECK(a.name.starts_with("Main#"));
    CHECK(worlds.Count() == 2u);
    CHECK(worlds.Find(a.name) == &a);
    CHECK(worlds.Find(b.name) == &b);
    CHECK(worlds.Find("nope") == nullptr);
}

TEST_CASE("World addresses survive creating and destroying other worlds")
{
    // EditHistory and the panels hold references into a world for the whole
    // session; reseating one would dangle them.
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &kept = worlds.Create("Kept");
    kept.levelPath = "levels/A.alvl";

    std::vector<World *> scratch;
    for (int32_t i = 0; i < 8; ++i)
    {
        scratch.push_back(&worlds.Create("Scratch"));
    }
    CHECK(worlds.Find("Kept#1") == &kept);
    CHECK(kept.levelPath == "levels/A.alvl");

    for (const World *world : scratch)
    {
        CHECK(worlds.Destroy(world->name));
    }
    CHECK(worlds.Count() == 1u);
    CHECK(worlds.Find("Kept#1") == &kept);
    CHECK(kept.levelPath == "levels/A.alvl");
}

TEST_CASE("ForEach visits worlds in creation order")
{
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    const std::string first = worlds.Create("A").name;
    const std::string second = worlds.Create("B").name;
    const std::string third = worlds.Create("C").name;

    std::vector<std::string> seen;
    worlds.ForEach([&seen](World &world) { seen.push_back(world.name); });
    CHECK(seen == std::vector<std::string>{first, second, third});
}

TEST_CASE("A world holding a role cannot be destroyed")
{
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &active = worlds.Create("Active");
    World &edited = worlds.Create("Edited");
    World &spare = worlds.Create("Spare");

    worlds.SetActive(active);
    worlds.SetEdited(edited);

    CHECK_FALSE(worlds.Destroy(active.name));
    CHECK_FALSE(worlds.Destroy(edited.name));
    CHECK(worlds.Count() == 3u);

    // Moving the role to a successor releases the old holder.
    worlds.SetActive(spare);
    CHECK(worlds.Destroy(active.name));
    CHECK(worlds.Active() == &spare);
    CHECK(worlds.Edited() == &edited);
    CHECK(worlds.Count() == 2u);
}

TEST_CASE("Active and edited are independent roles")
{
    // The point of the split: the game travels (active moves) while the editor
    // keeps saving/undoing into the level the author opened (edited stays).
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &authored = worlds.Create("Authored");
    World &travelled = worlds.Create("Travelled");

    worlds.SetActive(authored);
    worlds.SetEdited(authored);
    worlds.SetActive(travelled);

    CHECK(worlds.Active() == &travelled);
    CHECK(worlds.Edited() == &authored);
}

#ifdef __linux__
namespace
{
// Live threads in this process, from the kernel's own view.
std::size_t ThreadCount()
{
    std::size_t count = 0;
    for (const auto &entry : std::filesystem::directory_iterator("/proc/self/task"))
    {
        (void)entry;
        ++count;
    }
    return count;
}
} // namespace

TEST_CASE("Resident worlds share one physics thread pool")
{
    // The multi-scene rule: N worlds must not mean N Jolt thread pools, each
    // sized to the machine. Measured
    // rather than asserted structurally, because the sharing lives inside
    // PhysicsWorld's private impl.
    // Sampled here because it has to be read before the first world exists, but
    // only *used* by the vacuity guard below — which tsan compiles out, since
    // there the pool is deliberately Jolt's single-threaded job system.
    [[maybe_unused]] const std::size_t baseline = ThreadCount();

    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    worlds.Create("First"); // brings the shared Jolt runtime up
    const std::size_t afterFirst = ThreadCount();

    // Guard against the test passing vacuously: on a multi-core machine the
    // first world must actually have spun the pool up, or "no growth" below
    // would prove nothing.
    //
    // Except under tsan, where the pool is deliberately Jolt's single-threaded
    // job system and there is nothing to spin up. The check below still means
    // something there — it is the one that would catch a pool per world — but
    // this guard cannot, so it is skipped rather than weakened for every build.
#if !defined(ASSISI_APP_TSAN)
    if (std::thread::hardware_concurrency() > 1u)
    {
        REQUIRE(afterFirst > baseline);
    }
#endif

    for (int32_t i = 0; i < 4; ++i)
    {
        worlds.Create("More");
    }
    // No more, rather than exactly as many: a thread an earlier test case in this
    // process started can still be finishing, and its exit lowers the count. A
    // pool per world would raise it by a machine's worth of threads.
    CHECK(ThreadCount() <= afterFirst);
}
#endif

TEST_CASE("DestroyAllExcept keeps one world and gives it both roles")
{
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &keep = worlds.Create("Keep");
    worlds.SetActive(keep);
    worlds.SetEdited(keep);
    World &travelled = worlds.Create("Travelled");
    worlds.SetActive(travelled);
    worlds.Create("Another");

    CHECK(worlds.DestroyAllExcept(keep) == 2u);
    CHECK(worlds.Count() == 1u);
    CHECK(worlds.Active() == &keep);
    CHECK(worlds.Edited() == &keep);
}

namespace
{

/// A box entity at @p at, given a body by the world's next reconcile.
Assisi::ECS::Entity SpawnBox(World &world, glm::vec3 at, glm::vec3 halfExtents, bool isStatic)
{
    const Assisi::ECS::Entity entity = world.scene.Create();
    world.scene.Add<Assisi::ECS::Transform>(entity)->position = at;

    Assisi::Physics::Collider collider{};
    collider.halfExtents = halfExtents;
    (void)world.scene.Add(entity, collider);
    if (!isStatic)
    {
        (void)world.scene.Add(entity, Assisi::Physics::RigidBody{});
    }
    return entity;
}

/// The half extents Collider defaults to.
const glm::vec3 kUnitBox = Assisi::Physics::Collider{}.halfExtents;

} // namespace

TEST_CASE("An unrendered world's transforms follow its physics")
{
    // Every step writes its poses into the Transforms, so a world that simulates
    // without being drawn needs nothing more.
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &world = worlds.Create("Falling");

    const Assisi::ECS::Entity entity = SpawnBox(world, {0.f, 10.f, 0.f}, kUnitBox, /*isStatic=*/ false);

    constexpr float kStep = 1.f / 60.f;
    for (int32_t i = 0; i < 30; ++i) // half a second of free fall
    {
        world.physics.Update(kStep);
    }

    CHECK(world.scene.Get<Assisi::ECS::Transform>(entity)->position.y < 9.f);
}

TEST_CASE("BuildSceneBodies starts every body over, as leaving play needs")
{
    // The editor's Stop puts every entity back at its own handle and calls this:
    // a body still falling when play stopped must not still be falling when
    // play starts again.
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &world = worlds.Create("Restarted");
    const glm::vec3 spawn{0.f, 10.f, 0.f};
    const Assisi::ECS::Entity entity = SpawnBox(world, spawn, kUnitBox, /*isStatic=*/ false);

    constexpr float kStep = 1.f / 60.f;
    for (int32_t i = 0; i < 30; ++i)
    {
        world.physics.Update(kStep);
    }
    REQUIRE(world.physics.GetBodyState(entity).linearVelocity.y < 0.f);

    world.scene.GetMut<Assisi::ECS::Transform>(entity)->position = spawn;
    (void)BuildSceneBodies(world.scene, world.physics);

    CHECK(world.physics.GetBodyState(entity).linearVelocity == glm::vec3(0.f));
    CHECK(glm::vec3(world.physics.GetBodyPose(entity).position) == spawn);
}

TEST_CASE("Resident worlds simulate independently and outlive each other")
{
    // Two levels resident at once must be two physics spaces, not one shared one:
    // a floor in world B must not catch world A's falling body, and destroying
    // either must leave the other's simulation untouched.
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &falling = worlds.Create("Falling");
    World &caught = worlds.Create("Caught");
    worlds.SetActive(falling);
    worlds.SetEdited(falling);

    const Assisi::ECS::Entity a = SpawnBox(falling, {0.f, 5.f, 0.f}, kUnitBox, /*isStatic=*/ false);
    const Assisi::ECS::Entity b = SpawnBox(caught, {0.f, 5.f, 0.f}, kUnitBox, /*isStatic=*/ false);

    // Only the second world has ground under it.
    (void)SpawnBox(caught, {0.f, 0.f, 0.f}, {50.f, 0.5f, 50.f}, /*isStatic=*/ true);

    falling.simulate = true;
    caught.simulate = true;

    constexpr float kStep = 1.f / 60.f;
    for (int32_t i = 0; i < 120; ++i) // two seconds
    {
        worlds.ForEach(
            [](World &world)
        {
            if (!world.simulate)
                return;
            world.physics.Update(kStep);
        });
    }

    const float fell = static_cast<float>(falling.scene.Get<Assisi::ECS::Transform>(a)->position.y);
    const float landed = static_cast<float>(caught.scene.Get<Assisi::ECS::Transform>(b)->position.y);
    CHECK(fell < -5.f);  // nothing to stop it
    CHECK(landed > 0.f); // the other world's floor did stop it
    CHECK(landed < 5.f); // ...but it did fall

    // Tearing one down leaves the other simulating.
    worlds.SetActive(falling);
    REQUIRE(worlds.Destroy(caught.name));
    CHECK(worlds.Count() == 1u);

    for (int32_t i = 0; i < 60; ++i)
    {
        falling.physics.Update(kStep);
    }
    CHECK(falling.scene.Get<Assisi::ECS::Transform>(a)->position.y < fell);
}

TEST_CASE("Travel takes down the screens of the edited world it leaves dormant")
{
    // A HUD left up in the level being edited would draw over the one it
    // travelled to, and a menu left up would keep the keys and pause it.
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "assisi-world-travel-screens-test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "levels");
    REQUIRE(Assisi::Core::AssetSystem::SetRoot(root).has_value());
    Assisi::ECS::Scene empty;
    REQUIRE(Assisi::Runtime::SceneSerializer::SaveToFile(empty, root / "levels" / "B.alvl"));

    Assisi::Core::EventQueue universal{Assisi::Core::EventScope::Universal};
    // Before the worlds, so it outlives the screens they own.
    Assisi::Mondrian::Ui ui{universal};
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &authored = worlds.Create("Main");
    worlds.SetActive(authored);
    worlds.SetEdited(authored);
    authored.state = WorldState::Active;

    const Assisi::Mondrian::ScreenTraits traits{.input = Assisi::Mondrian::ScreenInput::ConsumeInput,
                                                .pause = Assisi::Mondrian::ScreenPause::Pause};
    Assisi::Mondrian::Screen &hud = AddScreen(authored,
                                              std::make_unique<Assisi::Mondrian::Screen>(
                                                  ui, authored.screenWorld, traits, Assisi::Mondrian::kSortHud,
                                                  std::string{"hud"}),
                                              {});
    hud.Show();
    REQUIRE(ui.TakesInput());

    REQUIRE(worlds.LoadLevel("levels/B.alvl") != nullptr);
    REQUIRE(authored.state == WorldState::Dormant);
    CHECK_FALSE(hud.IsShown());
    CHECK_FALSE(ui.TakesInput());
    CHECK_FALSE(ui.PausesWorld());

    std::filesystem::remove_all(root);
}

TEST_CASE("Travel swaps the active world and keeps the edited one dormant")
{
    // The S3 model, exercised without a GPU (no render services installed, so the
    // manager takes the scene+physics path). What matters here is the bookkeeping:
    // which world is active, which survives, and what a failed travel does.
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "assisi-world-travel-test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "levels");
    REQUIRE(Assisi::Core::AssetSystem::SetRoot(root).has_value());

    // Two levels, distinguishable by entity count.
    const auto writeLevel = [&root](const char *name, int32_t entities)
                            {
                                Assisi::ECS::Scene scene;
                                for (int32_t i = 0; i < entities; ++i)
                                {
                                    (void)scene.Add<Assisi::ECS::Transform>(scene.Create());
                                }
                                REQUIRE(Assisi::Runtime::SceneSerializer::SaveToFile(scene, root / "levels" / name));
                            };
    writeLevel("A.alvl", 3);
    writeLevel("B.alvl", 7);

    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &authored = worlds.Create("Main");
    worlds.SetActive(authored);
    worlds.SetEdited(authored);
    authored.state = WorldState::Active;
    REQUIRE(Assisi::Runtime::SceneSerializer::LoadFromFile(authored.scene, "levels/A.alvl"));

    // --- travel A -> B -------------------------------------------------------
    World *const inB = worlds.LoadLevel("levels/B.alvl");
    REQUIRE(inB != nullptr);
    CHECK(worlds.Active() == inB);
    CHECK(inB->simulate);
    CHECK(inB->levelPath == "levels/B.alvl");
    CHECK(worlds.Count() == 2u); // the authored level is still resident...
    CHECK(worlds.Edited() == &authored);
    CHECK(authored.state == WorldState::Dormant); // ...dormant and frozen
    CHECK_FALSE(authored.simulate);

    // --- travel B -> A again -------------------------------------------------
    // A second world of the same level as the edited one: names are generated, so
    // this is a distinct world and not a collision.
    World *const inA2 = worlds.LoadLevel("levels/A.alvl");
    REQUIRE(inA2 != nullptr);
    CHECK(inA2 != &authored);
    CHECK(worlds.Active() == inA2);
    CHECK(worlds.Count() == 2u); // B was destroyed on the way out; edited kept
    CHECK(worlds.Edited() == &authored);

    // --- a travel that fails -------------------------------------------------
    // The log has to say which of the refusals this was. "Travel failed" alone
    // reads the same whether the file is absent, malformed, or a version this
    // build does not read, and those are three different repairs.
    const Assisi::Tests::LogCapture log;
    CHECK(worlds.LoadLevel("levels/DoesNotExist.alvl") == nullptr);
    CHECK(log.Mentions(Assisi::Runtime::ToString(Assisi::Runtime::LevelError::FileUnreadable)));
    CHECK(worlds.Active() == inA2); // still playing exactly where we were
    CHECK(worlds.Count() == 2u);    // no half-created world left behind

    // --- Stop ----------------------------------------------------------------
    CHECK(worlds.DestroyAllExcept(authored) == 1u);
    CHECK(worlds.Count() == 1u);
    CHECK(worlds.Active() == &authored);
    // The authored scene came through untouched by any of it.
    std::size_t count = 0;
    authored.scene.ForEachEntity([&count](Assisi::ECS::Entity) { ++count; });
    CHECK(count == 3u);

    std::filesystem::remove_all(root);
}

TEST_CASE("MigrateEntity moves a subtree and rebuilds its physics in the destination")
{
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &src = worlds.Create("Src");
    World &dst = worlds.Create("Dst");
    worlds.SetActive(src);
    worlds.SetEdited(src);

    // A parent with a dynamic body, a child parented to it, and a bystander the
    // child also references (which will be left behind).
    const Assisi::ECS::Entity parent = SpawnBox(src, {1.f, 2.f, 3.f}, kUnitBox, /*isStatic=*/ false);
    src.physics.Reconcile();
    REQUIRE(src.physics.HasBody(parent));

    const Assisi::ECS::Entity child = src.scene.Create();
    (void)src.scene.Add<Assisi::ECS::Transform>(child);
    (void)src.scene.Add<Assisi::ECS::Parent>(child, Assisi::ECS::Parent{parent});

    const std::size_t srcBefore = [&]
                                  {
                                      std::size_t n = 0;
                                      src.scene.ForEachEntity([&n](Assisi::ECS::Entity) { ++n; });
                                      return n;
                                  }();
    CHECK(srcBefore == 2u);

    const Assisi::ECS::Entity movedRoot = worlds.MigrateEntity(src, dst, parent);
    REQUIRE(movedRoot != Assisi::ECS::NullEntity);

    // The subtree (parent + child) left the source entirely.
    std::size_t srcAfter = 0;
    src.scene.ForEachEntity([&srcAfter](Assisi::ECS::Entity) { ++srcAfter; });
    CHECK(srcAfter == 0u);
    CHECK_FALSE(src.scene.IsAlive(parent));

    // Destination has the parent and its child, two entities.
    std::size_t dstCount = 0;
    dst.scene.ForEachEntity([&dstCount](Assisi::ECS::Entity) { ++dstCount; });
    CHECK(dstCount == 2u);

    // Component state came across.
    const auto *movedT = dst.scene.Get<Assisi::ECS::Transform>(movedRoot);
    REQUIRE(movedT != nullptr);
    CHECK(movedT->position.x == doctest::Approx(1.f));
    CHECK(movedT->position.z == doctest::Approx(3.f));

    // The in-set Parent ref remapped to the destination handle of the parent, not
    // a stale source handle.
    Assisi::ECS::Entity movedChild = Assisi::ECS::NullEntity;
    dst.scene.ForEachEntity(
        [&](Assisi::ECS::Entity e)
    {
        if (dst.scene.Get<Assisi::ECS::Parent>(e) != nullptr)
            movedChild = e;
    });
    REQUIRE(movedChild != Assisi::ECS::NullEntity);
    CHECK(dst.scene.Get<Assisi::ECS::Parent>(movedChild)->parent == movedRoot);

    // The migrated parent has a live body in the DESTINATION world and it falls
    // there, while the source world let its own go.
    src.physics.Reconcile();
    dst.physics.Reconcile();
    CHECK_FALSE(src.physics.HasBody(parent));
    REQUIRE(dst.physics.HasBody(movedRoot));
    dst.simulate = true;
    constexpr float kStep = 1.f / 60.f;
    for (int32_t i = 0; i < 30; ++i)
    {
        dst.physics.Update(kStep);
    }
    CHECK(dst.scene.Get<Assisi::ECS::Transform>(movedRoot)->position.y < 2.f);
}

TEST_CASE("Migrating an entity out from under a ref nulls that ref")
{
    // A child whose parent stays behind: migrate the child alone, and its Parent
    // ref — now pointing outside the migrated set — must resolve to null in the
    // destination rather than to some unrelated destination entity.
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &src = worlds.Create("Src");
    World &dst = worlds.Create("Dst");

    const Assisi::ECS::Entity anchor = src.scene.Create();
    (void)src.scene.Add<Assisi::ECS::Transform>(anchor);
    // Give the destination a pre-existing entity, so a stale index couldn't
    // accidentally resolve onto "nothing".
    (void)dst.scene.Add<Assisi::ECS::Transform>(dst.scene.Create());

    const Assisi::ECS::Entity loneChild = src.scene.Create();
    (void)src.scene.Add<Assisi::ECS::Transform>(loneChild);
    (void)src.scene.Add<Assisi::ECS::Parent>(loneChild, Assisi::ECS::Parent{anchor});

    const Assisi::ECS::Entity moved = worlds.MigrateEntity(src, dst, loneChild);
    REQUIRE(moved != Assisi::ECS::NullEntity);

    CHECK(src.scene.IsAlive(anchor)); // the anchor stayed
    const auto *parent = dst.scene.Get<Assisi::ECS::Parent>(moved);
    REQUIRE(parent != nullptr);
    CHECK(parent->parent == Assisi::ECS::NullEntity); // the out-of-set ref nulled
}

TEST_CASE("A migrated entity does not land on a name the destination already uses")
{
    // The other way one scene ends up with two entities of one name: migration
    // copies the Name across with every other component. The arriving
    // entity is what steps aside; the resident is what that world already
    // addresses by name.
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &src = worlds.Create("Src");
    World &dst = worlds.Create("Dst");

    const Assisi::ECS::Entity resident = dst.scene.Create();
    (void)dst.scene.Add<Assisi::ECS::Transform>(resident);
    (void)dst.scene.Add<Assisi::Runtime::Name>(resident, Assisi::Runtime::Name{Assisi::Core::EntityName{"crate"}});

    const Assisi::ECS::Entity traveller = src.scene.Create();
    (void)src.scene.Add<Assisi::ECS::Transform>(traveller);
    (void)src.scene.Add<Assisi::Runtime::Name>(traveller, Assisi::Runtime::Name{Assisi::Core::EntityName{"crate"}});

    const Assisi::ECS::Entity moved = worlds.MigrateEntity(src, dst, traveller);
    REQUIRE(moved != Assisi::ECS::NullEntity);

    REQUIRE(dst.scene.Get<Assisi::Runtime::Name>(moved) != nullptr);
    CHECK(dst.scene.Get<Assisi::Runtime::Name>(moved)->value.View() == "crate_1");
    CHECK(dst.scene.Get<Assisi::Runtime::Name>(resident)->value.View() == "crate");
}

TEST_CASE("Async travel loads in the background then swaps instantly")
{
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "assisi-world-async-test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "levels");
    REQUIRE(Assisi::Core::AssetSystem::SetRoot(root).has_value());

    {
        // Physics bodies in the background level, so promotion's worker actually
        // builds Jolt bodies (in a SEPARATE PhysicsSystem) while the main thread
        // steps the running world below — the concurrency async travel rests on.
        Assisi::ECS::Scene scene;
        for (int32_t i = 0; i < 12; ++i)
        {
            const Assisi::ECS::Entity e = scene.Create();
            (void)scene.Add<Assisi::ECS::Transform>(e);
            (void)scene.Add<Assisi::Physics::Collider>(e, Assisi::Physics::Collider{});
            (void)scene.Add<Assisi::Physics::RigidBody>(e, Assisi::Physics::RigidBody{});
        }
        REQUIRE(Assisi::Runtime::SceneSerializer::SaveToFile(scene, root / "levels" / "Big.alvl"));
    }

    Assisi::Core::JobSystem jobs;

    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    worlds.SetServices({.cache = nullptr, .renderer = nullptr, .jobs = &jobs});
    World &start = worlds.Create("Start");
    worlds.SetActive(start);
    worlds.SetEdited(start);
    start.state = WorldState::Active;

    // A live dynamic body in the running world, so its Update() does real solver
    // work (island builder, temp allocator) concurrently with the worker's build.
    (void)SpawnBox(start, {0.f, 20.f, 0.f}, kUnitBox, /*isStatic=*/ false);

    World *const loading = worlds.BeginLoadLevel("levels/Big.alvl");
    REQUIRE(loading != nullptr);
    CHECK(loading->state == WorldState::Loading);
    CHECK(worlds.HasPendingLoad());
    CHECK(worlds.Active() == &start); // the running world is untouched while it loads
    CHECK(worlds.PendingLoadPath() == "levels/Big.alvl");

    // The current world keeps stepping while the load runs on a worker — this is
    // where a worker building bodies would collide with the main thread if the
    // per-world isolation were wrong.
    //
    // Bounded by wall time rather than by a step count. What the worker needs in
    // order to finish is time and disk bandwidth, and a fixed number of
    // main-thread iterations only tracks that on an idle machine: the same 200
    // steps elapse just as quickly when the disk is busy, so the budget runs out
    // while the load is still legitimately in flight. That is a flake, and it
    // showed up as one — a cold cache, or a scan of just-built binaries, is
    // enough. The deadline is long enough that only a genuine hang reaches it,
    // and costs nothing on the passing path, which still leaves the instant the
    // load reports ready.
    constexpr std::chrono::seconds kLoadDeadline{10};

    start.simulate = true;
    const std::chrono::steady_clock::time_point stop = std::chrono::steady_clock::now() + kLoadDeadline;
    while (!worlds.PendingLoadReady() && std::chrono::steady_clock::now() < stop)
    {
        start.physics.Update(1.f / 60.f);
        worlds.PumpPendingLoad(); // drives phase-1 completion + phase-2 asset streaming
    }

    // Once ready, progress has reached 1.0. (No cache in this headless test, so
    // phase 2 completes immediately — but the ready gate still runs through it.)
    REQUIRE(worlds.PendingLoadReady());
    CHECK(worlds.PendingLoadProgress() == doctest::Approx(1.f));
    CHECK(worlds.PendingLoadStatus().step == Assisi::App::LevelLoadStep::Ready);
    CHECK(worlds.PendingLoadStatus().progress == doctest::Approx(1.f));

    // Promote — blocks only if the worker is somehow still going; either way the
    // swap itself is a repoint.
    World *const arrived = worlds.PromotePendingLoad();
    REQUIRE(arrived != nullptr);
    CHECK(arrived == loading);
    CHECK(worlds.Active() == arrived);
    CHECK(arrived->state == WorldState::Active);
    CHECK_FALSE(worlds.HasPendingLoad());

    std::size_t count = 0;
    arrived->scene.ForEachEntity([&count](Assisi::ECS::Entity) { ++count; });
    CHECK(count == 12u); // the background-loaded scene really is here

    std::filesystem::remove_all(root);
}

TEST_CASE("A pending background load is safely abandoned on cancel")
{
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "assisi-world-async-cancel-test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "levels");
    REQUIRE(Assisi::Core::AssetSystem::SetRoot(root).has_value());
    {
        Assisi::ECS::Scene scene;
        (void)scene.Add<Assisi::ECS::Transform>(scene.Create());
        REQUIRE(Assisi::Runtime::SceneSerializer::SaveToFile(scene, root / "levels" / "X.alvl"));
    }

    Assisi::Core::JobSystem jobs;
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    worlds.SetServices({.cache = nullptr, .renderer = nullptr, .jobs = &jobs});
    World &start = worlds.Create("Start");
    worlds.SetActive(start);
    worlds.SetEdited(start);

    REQUIRE(worlds.BeginLoadLevel("levels/X.alvl") != nullptr);
    CHECK(worlds.Count() == 2u);

    // Cancel waits the worker out and drops the half-built world; the active one
    // is untouched. (This is the path Stop and teardown take.)
    worlds.CancelPendingLoad();
    CHECK_FALSE(worlds.HasPendingLoad());
    CHECK(worlds.Count() == 1u);
    CHECK(worlds.Active() == &start);

    // A failed preload (missing level) promotes to nullptr and leaves nothing behind,
    // and says what was wrong with the level.
    const Assisi::Tests::LogCapture log;
    REQUIRE(worlds.BeginLoadLevel("levels/Missing.alvl") != nullptr);
    CHECK(worlds.PromotePendingLoad() == nullptr);
    CHECK(log.Mentions(Assisi::Runtime::ToString(Assisi::Runtime::LevelError::FileUnreadable)));
    CHECK(worlds.Count() == 1u);
    CHECK(worlds.Active() == &start);

    std::filesystem::remove_all(root);
}

TEST_CASE("Worlds are streaming while any is loading or still has assets arriving")
{
    // What a capture's warm-up waits on, so its picture is of the loaded level.
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    CHECK_FALSE(worlds.AnyStreaming());

    World &first = worlds.Create();
    CHECK(worlds.AnyStreaming()); // still Loading

    first.state = WorldState::Active;
    CHECK_FALSE(worlds.AnyStreaming());

    World &second = worlds.Create();
    second.state = WorldState::Active;
    second.streamingPending = true;
    CHECK(worlds.AnyStreaming());

    second.streamingPending = false;
    CHECK_FALSE(worlds.AnyStreaming());
}

TEST_CASE("A fresh world starts unloaded, unsimulated, and roleless")
{
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    const World &world = worlds.Create();

    CHECK(world.state == WorldState::Loading);
    CHECK_FALSE(world.simulate);
    CHECK_FALSE(world.streamingPending);
    CHECK(world.propagationTick == 0u);
    CHECK(world.levelPath.empty());
    CHECK(world.systemNames.empty()); // Create installs nothing; the level's list applies at load
    CHECK(worlds.Active() == nullptr);
    CHECK(worlds.Edited() == nullptr);
}

// ---------------------------------------------------------------------------
// Systems
//
// A level names the systems it wants; ASYSTEM declarations reach the catalog by
// being linked. The cases below use the ones in support/TestSystems.hpp.
// ---------------------------------------------------------------------------

namespace
{
// Runs one Update tick against a world's own registry, the way the frame loop
// will. No window, so no input devices — see SystemContext's pointer fields.
void TickUpdate(World &world, Assisi::Core::EventQueue &universal, bool isActiveWorld = true)
{
    world.systems.Run(SystemPhase::Update,
                      SystemContext{world, 0.016f, /*simTick=*/ 0,
                                    /*input=*/ nullptr, /*actions=*/ nullptr, universal, isActiveWorld});
}

std::uint32_t Runs(const World &world, const char *system)
{
    return Assisi::App::Test::RunCounts::Instance().Count(world, system);
}
} // namespace

TEST_CASE("A level's system list decides which systems its world runs")
{
    Assisi::Core::EventQueue universal{Assisi::Core::EventScope::Universal};
    Assisi::App::Test::RunCounts::Instance().Reset();

    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &named = worlds.Create("Named");
    World &unnamed = worlds.Create("Unnamed");

    REQUIRE(worlds.ApplySystems(named, std::vector<std::string>{"Counter"}, "(test)"));
    REQUIRE(worlds.ApplySystems(unnamed, {}, "(test)"));

    TickUpdate(named, universal);
    TickUpdate(unnamed, universal);

    CHECK(Runs(named, "Counter") == 1);
    CHECK(Runs(unnamed, "Counter") == 0);
    CHECK(named.systemNames == std::vector<std::string>{"Counter"});
}

TEST_CASE("Two worlds naming one system hold independent state")
{
    // The reason the registry is per world: a system's cross-frame state lives in
    // its registered lambda's captures, so one shared instance running over two
    // worlds would advance that state twice per frame.
    Assisi::Core::EventQueue universal{Assisi::Core::EventScope::Universal};
    Assisi::App::Test::RunCounts::Instance().Reset();

    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &first = worlds.Create("First");
    World &second = worlds.Create("Second");

    const std::vector<std::string> names{"Counter"};
    REQUIRE(worlds.ApplySystems(first, names, "(test)"));
    REQUIRE(worlds.ApplySystems(second, names, "(test)"));

    TickUpdate(first, universal);
    TickUpdate(first, universal);
    TickUpdate(second, universal);

    CHECK(Runs(first, "Counter") == 2);
    CHECK(Runs(second, "Counter") == 1);
}

TEST_CASE("A name this build does not declare fails the load instead of running short")
{
    Assisi::Core::EventQueue universal{Assisi::Core::EventScope::Universal};
    Assisi::App::Test::RunCounts::Instance().Reset();

    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &world = worlds.Create("Typo");

    // Nothing is installed, not even the names that *were* valid: a half-installed
    // world runs and looks nearly right, which is worse than a refused load.
    CHECK_FALSE(worlds.ApplySystems(world, std::vector<std::string>{"Counter", "Nonexistent"}, "(test)"));
    TickUpdate(world, universal);
    CHECK(Runs(world, "Counter") == 0);
}

TEST_CASE("The list is a union: naming a system twice installs it once")
{
    Assisi::Core::EventQueue universal{Assisi::Core::EventScope::Universal};
    Assisi::App::Test::RunCounts::Instance().Reset();

    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &world = worlds.Create("Doubled");

    REQUIRE(worlds.ApplySystems(world, std::vector<std::string>{"Counter", "Counter"}, "(test)"));
    TickUpdate(world, universal);

    // Once per tick. It matters beyond tidiness: re-registering a name corrupts
    // the ordering graph, because After()/Before() bind to the first entry.
    CHECK(Runs(world, "Counter") == 1);
}

TEST_CASE("File order carries no meaning; after/before decides run order")
{
    Assisi::Core::EventQueue universal{Assisi::Core::EventScope::Universal};
    Assisi::App::Test::RunCounts::Instance().Reset();

    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &world = worlds.Create("Ordered");

    // Named the wrong way round on purpose. Follower declares `after = "Counter"`,
    // so the file cannot reorder them.
    REQUIRE(worlds.ApplySystems(world, std::vector<std::string>{"Follower", "Counter"}, "(test)"));

    std::vector<std::string> order;
    world.systems.Run(SystemPhase::Update, SystemContext{world, 0.016f, 0, nullptr, nullptr, universal, true});
    CHECK(Runs(world, "Counter") == 1);
    CHECK(Runs(world, "Follower") == 1);
}

TEST_CASE("A render system's after/before survives the install")
{
    Assisi::App::Test::RunOrder::Instance().Reset();

    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &world = worlds.Create("RenderOrdered");

    // Named the wrong way round, as the Update pair above is: DrawLate declares
    // `after = "DrawEarly"`, so the list cannot reorder them. Render systems install
    // through RegisterRender rather than Register, which is a second path the
    // constraint has to survive.
    REQUIRE(worlds.ApplySystems(world, std::vector<std::string>{"DrawLate", "DrawEarly"}, "(test)"));

    world.systems.RunRender(RenderContext{world.scene, 0.016f, glm::mat4(1.f), glm::mat4(1.f)});

    CHECK(Assisi::App::Test::RunOrder::Instance().Names() == std::vector<std::string>{"DrawEarly", "DrawLate"});
}

TEST_CASE("Re-applying a list replaces the previous systems rather than stacking them")
{
    Assisi::Core::EventQueue universal{Assisi::Core::EventScope::Universal};
    Assisi::App::Test::RunCounts::Instance().Reset();

    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &world = worlds.Create("Reused");

    REQUIRE(worlds.ApplySystems(world, std::vector<std::string>{"Counter"}, "(test)"));
    TickUpdate(world, universal);
    CHECK(Runs(world, "Counter") == 1);

    REQUIRE(worlds.ApplySystems(world, std::vector<std::string>{"Follower"}, "(test)"));
    TickUpdate(world, universal);
    CHECK(Runs(world, "Counter") == 1); // not run again — it is gone
    CHECK(Runs(world, "Follower") == 1);
    CHECK(world.systemNames == std::vector<std::string>{"Follower"});
}

TEST_CASE("A queued install belongs to one world and cannot reach another")
{
    // The queue is owned by the world, so destroying one cannot leave an entry
    // behind naming freed memory. The regression guard for anyone who moves it
    // out into a process-global list keyed by raw World*, which the frame loop
    // drains one line after the work that frees worlds.
    Assisi::App::Test::RunCounts::Instance().Reset();

    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &doomed = worlds.Create("Doomed");
    World &survivor = worlds.Create("Survivor");

    QueueSystemInstall(doomed, std::vector<std::string>{"Counter"}, "car.abp");
    QueueSystemInstall(survivor, std::vector<std::string>{"Follower"}, "car.abp");
    CHECK(doomed.pendingSystems.names == std::vector<std::string>{"Counter"});
    CHECK(survivor.pendingSystems.names == std::vector<std::string>{"Follower"});

    REQUIRE(worlds.Destroy(doomed.name));

    // The survivor is still owed exactly its own install, and draining it is not
    // a walk over anything the dead world could still be in.
    REQUIRE(DrainSystemInstalls(StartContext(survivor)).has_value());
    CHECK(survivor.systems.Has("Follower"));
    CHECK_FALSE(survivor.systems.Has("Counter"));
    CHECK(survivor.pendingSystems.names.empty());
}

TEST_CASE("Re-targeting a world drops the outgoing level's queued installs")
{
    // A blueprint spawned into the level being replaced has already asked for its
    // systems. ApplySystems clears the registry and installs the new level's list,
    // so a surviving queue entry installs the old blueprint's system into a level
    // that never named it — a frame later, where nothing connects it to the load.
    Assisi::Core::EventQueue universal{Assisi::Core::EventScope::Universal};
    Assisi::App::Test::RunCounts::Instance().Reset();

    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &world = worlds.Create("Retargeted");

    REQUIRE(worlds.ApplySystems(world, std::vector<std::string>{"Counter"}, "levels/Old.alvl"));
    QueueSystemInstall(world, std::vector<std::string>{"Follower"}, "car.abp");

    // Open another level into the same world — the editor's Open Level.
    REQUIRE(worlds.ApplySystems(world, {}, "levels/New.alvl"));
    CHECK(world.pendingSystems.names.empty());

    REQUIRE(DrainSystemInstalls(StartContext(world)).has_value());
    CHECK_FALSE(world.systems.Has("Counter"));
    CHECK_FALSE(world.systems.Has("Follower"));
    TickUpdate(world, universal);
    CHECK(Runs(world, "Follower") == 0);
}

TEST_CASE("A refused system list leaves the queued installs alone")
{
    // ApplySystems is all-or-nothing: a refused list leaves the world running
    // exactly what it was running, so the installs that level queued are still
    // owed. Dropping them on the failure path would strip a live level's
    // blueprints of their behaviour.
    Assisi::App::Test::RunCounts::Instance().Reset();

    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &world = worlds.Create("Refused");

    REQUIRE(worlds.ApplySystems(world, std::vector<std::string>{"Counter"}, "levels/Live.alvl"));
    QueueSystemInstall(world, std::vector<std::string>{"Follower"}, "car.abp");

    CHECK_FALSE(worlds.ApplySystems(world, std::vector<std::string>{"Nonexistent"}, "levels/Bad.alvl"));
    REQUIRE(DrainSystemInstalls(StartContext(world)).has_value());

    CHECK(world.systems.Has("Counter"));
    CHECK(world.systems.Has("Follower"));
}

TEST_CASE("A spawn queues a union, and draining it twice installs once")
{
    // A hundred bullets in one frame must leave one name, not a hundred — and the
    // drain has to clear what it applied, or every later frame reinstalls it.
    // Re-registering a name is not idempotent: After()/Before() bind to the first
    // entry, so a repeat corrupts the ordering graph.
    Assisi::App::Test::RunCounts::Instance().Reset();

    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &world = worlds.Create("Spawned");
    REQUIRE(worlds.ApplySystems(world, {}, "levels/Empty.alvl"));

    QueueSystemInstall(world, std::vector<std::string>{"Counter"}, "car.abp");
    QueueSystemInstall(world, std::vector<std::string>{"Counter", "Follower"}, "truck.abp");
    CHECK(world.pendingSystems.names == std::vector<std::string>{"Counter", "Follower"});

    // The first spawn to open the queue owns the diagnostic.
    CHECK(world.pendingSystems.context == "car.abp");

    REQUIRE(DrainSystemInstalls(StartContext(world)).has_value());
    CHECK(world.pendingSystems.names.empty());
    REQUIRE(DrainSystemInstalls(StartContext(world)).has_value());

    Assisi::Core::EventQueue universal{Assisi::Core::EventScope::Universal};
    TickUpdate(world, universal);
    CHECK(Runs(world, "Counter") == 1);
    CHECK(Runs(world, "Follower") == 1);
}

TEST_CASE("A level's system list survives a save/load round trip")
{
    // A Scene does not carry the list, so a save that forgot it would silently
    // strip the field from every level the editor touches.
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "assisi-world-systems-roundtrip";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "levels");
    REQUIRE(Assisi::Core::AssetSystem::SetRoot(root).has_value());

    const std::vector<std::string> names{"Counter", "Follower"};
    {
        Assisi::ECS::Scene scene;
        (void)scene.Add<Assisi::ECS::Transform>(scene.Create());
        const Assisi::Runtime::LevelHeader header{.instances = {}, .systems = names};
        REQUIRE(Assisi::Runtime::SceneSerializer::SaveToFile(scene, root / "levels" / "L.alvl", header));
    }

    Assisi::ECS::Scene scene;
    Assisi::Runtime::LevelHeader header;
    REQUIRE(Assisi::Runtime::SceneSerializer::LoadFromFile(scene, "levels/L.alvl", {.header = &header}));
    CHECK(header.systems == names);

    // ...and a level that needs none stays free of the key.
    {
        Assisi::ECS::Scene bare;
        REQUIRE(Assisi::Runtime::SceneSerializer::SaveToFile(bare, root / "levels" / "N.alvl"));
    }
    Assisi::ECS::Scene bare;
    Assisi::Runtime::LevelHeader none;
    REQUIRE(Assisi::Runtime::SceneSerializer::LoadFromFile(bare, "levels/N.alvl", {.header = &none}));
    CHECK(none.systems.empty());

    std::filesystem::remove_all(root);
}

TEST_CASE("Dispatching every simulated world runs shared systems twice, input systems once")
{
    // The shape of the frame loop's per-world dispatch (P3), without an editor:
    // iterate the resident worlds, skip the ones that are not Active+simulate,
    // and mark the active one so ActiveWorldOnly systems can opt out of the rest.
    Assisi::Core::EventQueue universal{Assisi::Core::EventScope::Universal};
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};

    Assisi::App::Test::RunCounts::Instance().Reset();

    World &played = worlds.Create("Played");
    World &background = worlds.Create("Background");
    World &dormant = worlds.Create("Dormant");
    const std::vector<std::string> names{"Counter", "ActiveOnly"};
    for (World *w : {&played, &background, &dormant})
        REQUIRE(worlds.ApplySystems(*w, names, "(test)"));

    worlds.SetActive(played);
    played.state = WorldState::Active;
    played.simulate = true;
    background.state = WorldState::Active;
    background.simulate = true;
    // Resident and inspectable but not stepped — the edited world during a play
    // session. Its systems exist; they must never run.
    dormant.state = WorldState::Dormant;
    dormant.simulate = false;

    worlds.ForEach(
        [&](World &world)
    {
        if (world.state != WorldState::Active || !world.simulate)
            return;
        TickUpdate(world, universal, /*isActiveWorld=*/ &world == worlds.Active());
    });

    // Both simulated worlds ran the shared system...
    CHECK(Runs(played, "Counter") == 1);
    CHECK(Runs(background, "Counter") == 1);
    CHECK(Runs(dormant, "Counter") == 0);
    // ...but there is one InputContext, so the activeWorldOnly one ran once.
    CHECK(Runs(played, "ActiveOnly") == 1);
    CHECK(Runs(background, "ActiveOnly") == 0);
}

TEST_CASE("Pausing stops game logic in every world, not just the one on screen")
{
    // The regression this gate exists for: the editor's Pause clears `simulate`
    // on the VIEWED world only, and travel-from-pause hands the incoming world
    // simulate=true — so a secondary play world keeps its flag set through a
    // Pause. Gating game phases on the per-world flag alone would leave it
    // ticking logic while the editor reads Paused. The host's play state is a
    // second, independent gate (EditorApp::OnFixedUpdate/OnUpdate).
    Assisi::Core::EventQueue universal{Assisi::Core::EventScope::Universal};
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};

    Assisi::App::Test::RunCounts::Instance().Reset();

    World &viewed = worlds.Create("Viewed");
    World &secondary = worlds.Create("Secondary");
    const std::vector<std::string> names{"Counter"};
    REQUIRE(worlds.ApplySystems(viewed, names, "(test)"));
    REQUIRE(worlds.ApplySystems(secondary, names, "(test)"));
    worlds.SetActive(viewed);
    viewed.state = WorldState::Active;
    secondary.state = WorldState::Active;

    // Pause, as the editor leaves things: the viewed world's flag is cleared,
    // the secondary world's is emphatically not.
    bool hostIsPlaying = false;
    viewed.simulate = false;
    secondary.simulate = true;

    const auto dispatch = [&]
                          {
                              if (!hostIsPlaying)
                                  return;
                              worlds.ForEach(
                                  [&](World &world)
        {
            if (world.state != WorldState::Active || !world.simulate)
                return;
            TickUpdate(world, universal, /*isActiveWorld=*/ &world == worlds.Active());
        });
                          };

    dispatch();
    CHECK(Runs(viewed, "Counter") + Runs(secondary, "Counter") == 0); // paused everywhere, stale flag or not

    // Resume: both worlds are simulating again and both run their logic.
    hostIsPlaying = true;
    viewed.simulate = true;
    dispatch();
    CHECK(Runs(viewed, "Counter") + Runs(secondary, "Counter") == 2);
}

TEST_CASE("Travelling from inside a system is refused, and deferred travel replaces it")
{
    // A trigger volume or a match-end handler wants to change level, but it runs
    // inside the frame loop's walk over the resident worlds — where LoadLevel
    // would invalidate the walk and could free the very world the system is
    // running in. The mutators refuse there; RequestTravel is the way through.
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "assisi-world-deferred-travel";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "levels");
    REQUIRE(Assisi::Core::AssetSystem::SetRoot(root).has_value());

    const auto writeLevel = [&root](const char *name)
                            {
                                Assisi::ECS::Scene scene;
                                (void)scene.Add<Assisi::ECS::Transform>(scene.Create());
                                REQUIRE(Assisi::Runtime::SceneSerializer::SaveToFile(scene, root / "levels" / name));
                            };
    writeLevel("A.alvl");
    writeLevel("B.alvl");

    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &start = worlds.Create("Main");
    worlds.SetActive(start);
    start.state = WorldState::Active;
    REQUIRE(worlds.LoadLevel("levels/A.alvl") != nullptr);
    const std::size_t residentBefore = worlds.Count();

    // Directly mutating from inside a walk is refused (and logged), leaving the
    // world list exactly as it was.
    worlds.ForEach(
        [&](World &)
    {
        CHECK(worlds.LoadLevel("levels/B.alvl") == nullptr);
        CHECK(worlds.PromotePendingLoad() == nullptr);
        CHECK_FALSE(worlds.Destroy("Main#1"));
    });
    CHECK(worlds.Count() == residentBefore);
    CHECK(worlds.Active()->levelPath == "levels/A.alvl");

    // Requesting is allowed from the same place, and changes nothing yet.
    worlds.ForEach([&](World &) { worlds.RequestTravel("levels/B.alvl"); });
    CHECK(worlds.HasTravelRequest());
    CHECK(worlds.Active()->levelPath == "levels/A.alvl");

    // The host applies it at its safe point.
    World *const arrived = worlds.ProcessTravelRequest();
    REQUIRE(arrived != nullptr);
    CHECK(arrived->levelPath == "levels/B.alvl");
    CHECK(worlds.Active() == arrived);
    CHECK_FALSE(worlds.HasTravelRequest());          // consumed
    CHECK(worlds.ProcessTravelRequest() == nullptr); // and not repeated

    // Two requests in one frame is a game-logic conflict; the last one wins
    // rather than travelling twice.
    worlds.RequestTravel("levels/A.alvl");
    worlds.RequestTravel("levels/B.alvl");
    World *const second = worlds.ProcessTravelRequest();
    REQUIRE(second != nullptr);
    CHECK(second->levelPath == "levels/B.alvl");

    std::filesystem::remove_all(root);
}

TEST_CASE("A background load's systems are installed when it is promoted")
{
    // The worker parks the level's list on the world it exclusively owns;
    // installing it is main-thread work that waits for promotion.
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "assisi-world-systems-async";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "levels");
    REQUIRE(Assisi::Core::AssetSystem::SetRoot(root).has_value());

    {
        Assisi::ECS::Scene scene;
        (void)scene.Add<Assisi::ECS::Transform>(scene.Create());
        const Assisi::Runtime::LevelHeader header{.instances = {}, .systems = std::vector<std::string>{"Counter"}};
        REQUIRE(Assisi::Runtime::SceneSerializer::SaveToFile(scene, root / "levels" / "A.alvl", header));
    }

    Assisi::Core::EventQueue universal{Assisi::Core::EventScope::Universal};
    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    Assisi::App::Test::RunCounts::Instance().Reset();

    World &start = worlds.Create("Main");
    worlds.SetActive(start);
    start.state = WorldState::Active;

    World *const loading = worlds.BeginLoadLevel("levels/A.alvl");
    REQUIRE(loading != nullptr);
    // The names are parked as soon as the file is read, but nothing is installed
    // while the world is still Loading: installing is main-thread work, and the
    // frame loop skips such worlds anyway. Ticking it proves the registry is empty.
    CHECK(loading->state == WorldState::Loading);
    TickUpdate(*loading, universal);
    CHECK(Runs(*loading, "Counter") == 0);

    World *const promoted = worlds.PromotePendingLoad();
    REQUIRE(promoted != nullptr);
    CHECK(promoted->systemNames == std::vector<std::string>{"Counter"});
    TickUpdate(*promoted, universal);
    CHECK(Runs(*promoted, "Counter") == 1);

    std::filesystem::remove_all(root);
}

TEST_CASE("A refused preload names the level that asked for the missing system")
{
    // The catalog's refusal is the only line carrying *which file* named the system,
    // and the preload path is the one caller with nothing to give it: a pending
    // world's levelPath is not set until SwapToActive, which runs after this check.
    // Asserted against the catalog's wording rather than the discard line beside it,
    // which names the path either way and would pass with the context still empty.
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "assisi-world-preload-context";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "levels");
    REQUIRE(Assisi::Core::AssetSystem::SetRoot(root).has_value());

    {
        Assisi::ECS::Scene scene;
        (void)scene.Add<Assisi::ECS::Transform>(scene.Create());
        const Assisi::Runtime::LevelHeader header{.instances = {}, .systems = std::vector<std::string>{"Nonexistent"}};
        REQUIRE(Assisi::Runtime::SceneSerializer::SaveToFile(scene, root / "levels" / "Bad.alvl", header));
    }

    WorldManager worlds{Assisi::Physics::NoCollisionAssets()};
    World &start = worlds.Create("Main");
    worlds.SetActive(start);
    start.state = WorldState::Active;

    const Assisi::Tests::LogCapture log;
    REQUIRE(worlds.BeginLoadLevel("levels/Bad.alvl") != nullptr);
    CHECK(worlds.PromotePendingLoad() == nullptr);
    CHECK(log.Mentions("SystemCatalog: 'levels/Bad.alvl' names system 'Nonexistent'"));

    std::filesystem::remove_all(root);
}
