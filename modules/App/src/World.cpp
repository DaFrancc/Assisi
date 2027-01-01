/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/App/World.hpp>

#include <Assisi/App/LevelRuntime.hpp>
#include <Assisi/App/PlayerComponents.hpp>
#include <Assisi/App/SystemCatalog.hpp>
#include <Assisi/Core/EventCatalog.hpp>
#include <Assisi/Core/Logger.hpp>
#include <Assisi/ECS/Hierarchy.hpp>
#include <Assisi/Mondrian/ScreenLoader.hpp>
#include <Assisi/Mondrian/ScreenReader.hpp>
#include <Assisi/Mondrian/Ui.hpp>
#include <Assisi/Runtime/AssetResolve.hpp>
#include <Assisi/Runtime/Components.hpp>
#include <Assisi/Runtime/SceneRenderer.hpp>
#include <Assisi/Runtime/SceneSerializer.hpp>
#include <Assisi/Runtime/TerrainGather.hpp>

#include <algorithm>
#include <vector>

namespace Assisi::App
{

WorldManager::~WorldManager()
{
    // A background load must never outlive the worlds it writes into. This waits
    // the worker out (there is no cancellation token) before _worlds is destroyed.
    CancelPendingLoad();
}

bool WorldManager::RefuseWhileIterating(std::string_view what) const
{
    if (_iterationDepth == 0)
        return false;

    Core::Log::Error("WorldManager: {} was called while iterating the resident worlds - refusing, "
                     "because it would invalidate the walk and can destroy the world whose code is "
                     "running. Game logic changes level with RequestTravel(); the host applies it "
                     "at the next frame safe point.",
                     what);
    return true;
}

void WorldManager::RequestTravel(std::string_view levelPath)
{
    // Deliberately allowed mid-iteration — this is the call a system makes
    // instead of LoadLevel. Last request of the frame wins.
    _travelRequest.emplace(levelPath);
}

World *WorldManager::ProcessTravelRequest()
{
    if (!_travelRequest)
        return nullptr;

    // Take the request before travelling: LoadLevel can run game code, and a
    // request it makes belongs to the next frame, not this one.
    const std::string path = *std::exchange(_travelRequest, std::nullopt);
    return LoadLevel(path);
}

Core::EventQueue &WorldEvents(World &world)
{
    return world.events;
}

Network &WorldNetwork(World &world)
{
    return world.net;
}

const void *SceneScreenWorld::Read(const Core::Reflect::ComponentMeta &component, Mondrian::EntityId entity) const
{
    // A tag registered for its id alone has nothing to read.
    if (!component.getByEntity)
    {
        return nullptr;
    }
    return component.getByEntity(&_scene, entity.index, entity.generation);
}

void *SceneScreenWorld::Write(const Core::Reflect::ComponentMeta &component, Mondrian::EntityId entity)
{
    // As for reading: a tag has nothing to write.
    if (!component.getMutable)
    {
        return nullptr;
    }
    return component.getMutable(&_scene, entity.index, entity.generation);
}

Mondrian::Screen &AddScreen(World &world, std::unique_ptr<Mondrian::Screen> screen,
                            std::span<const std::string> systems)
{
    ASSISI_ASSERT(screen != nullptr, "a world was given a screen that is not there");
    // Its controls push into the queue of the world it was built for, which
    // only that world's systems read, and its contexts are that world's
    // entities.
    ASSISI_ASSERT(&screen->Events() == &world.events, "a world was given a screen built for another world");

    // Named in the install error if one of them is undeclared: the screen that
    // asked is what a programmer has to go and fix.
    const std::string context(screen->Name());
    world.screenStack.push_back(World::Screen{.systems = std::vector<std::string>(systems.begin(), systems.end()),
                                              .target = {},
                                              .screen = std::move(screen),
                                              .id = ScreenId{++world.lastScreenId}});
    if (!world.screenStack.back().systems.empty())
    {
        QueueSystemInstall(world, world.screenStack.back().systems, context);
    }
    return *world.screenStack.back().screen;
}

namespace
{

/// @p document, read for the screen called @p name, built into @p world.
Mondrian::Screen *BuildScreen(World &world, Mondrian::Ui &ui, std::string_view name,
                              const std::expected<Mondrian::ScreenDocument, Mondrian::ScreenReadError> &document)
{
    if (!document)
    {
        Core::Log::Error("World: the screen '{}' did not load ({}).", name, Mondrian::ToString(document.error()));
        return nullptr;
    }

    // The catalog the generated registrations filled, which is the one the cook
    // checked this file against. Reached for here rather than inside Mondrian,
    // which knows nothing of game types and should not start.
    std::expected<Mondrian::LoadedScreen, Mondrian::ScreenLoadError> loaded =
        Mondrian::InstantiateScreen(ui, world.screenWorld, name, *document, Core::EventCatalog::Instance());
    if (!loaded)
    {
        Core::Log::Error("World: the screen '{}' {}. The package is older than this build.", name,
                         Mondrian::ToString(loaded.error()));
        return nullptr;
    }

    return &AddScreen(world, std::move(loaded->screen), loaded->systems);
}

} // namespace

Mondrian::Screen *LoadScreen(World &world, Mondrian::Ui &ui, std::string_view vpath)
{
    return BuildScreen(world, ui, vpath, Mondrian::LoadScreenDocument(vpath));
}

Mondrian::Screen *LoadScreen(World &world, Mondrian::Ui &ui, Core::AssetId id)
{
    return BuildScreen(world, ui, id.ToString(), Mondrian::LoadScreenDocument(id));
}

void RemoveScreen(World &world, Mondrian::Screen &screen)
{
    std::erase_if(world.screenStack, [&screen](const World::Screen &held) { return held.screen.get() == &screen; });
}

void SetScreenOwner(World &world, ScreenId id, ECS::Entity owner)
{
    const std::vector<World::Screen>::iterator at = std::ranges::find(world.screenStack, id, &World::Screen::id);
    if (at != world.screenStack.end())
    {
        at->owner = owner;
    }
}

void RemoveOrphanedScreens(World &world)
{
    std::erase_if(world.screenStack, [&world](const World::Screen &held)
                  { return held.owner != ECS::NullEntity && !world.scene.IsAlive(held.owner); });
}

Mondrian::TargetId DrawScreenInto(World &world, Mondrian::Ui &ui, ScreenId id, Mondrian::Extent size)
{
    const std::vector<World::Screen>::iterator at = std::ranges::find(world.screenStack, id, &World::Screen::id);
    if (at == world.screenStack.end() || at->screen == nullptr)
    {
        return Mondrian::kWindowTarget;
    }
    const Mondrian::TargetId target = ui.AddTarget(size);
    at->screen->SetTarget(target);
    at->target = OwnedTarget{ui, target};
    return target;
}

OwnedTarget &OwnedTarget::operator=(OwnedTarget &&other) noexcept
{
    if (this != &other)
    {
        if (_ui != nullptr)
        {
            _ui->RemoveTarget(_target);
        }
        _ui = std::exchange(other._ui, nullptr);
        _target = std::exchange(other._target, Mondrian::kWindowTarget);
    }
    return *this;
}

OwnedTarget::~OwnedTarget()
{
    if (_ui != nullptr)
    {
        _ui->RemoveTarget(_target);
    }
}

Mondrian::Screen *FindScreen(World &world, std::string_view name)
{
    const std::vector<World::Screen>::iterator at =
        std::ranges::find_if(world.screenStack, [name](const World::Screen &held)
                             { return held.screen != nullptr && held.screen->Name() == name; });
    return at == world.screenStack.end() ? nullptr : at->screen.get();
}

Mondrian::Screen *FindScreen(World &world, ScreenId id)
{
    const std::vector<World::Screen>::iterator at = std::ranges::find(world.screenStack, id, &World::Screen::id);
    return at == world.screenStack.end() ? nullptr : at->screen.get();
}

ScreenId IdOf(const World &world, const Mondrian::Screen &screen)
{
    const std::vector<World::Screen>::const_iterator at = std::ranges::find_if(
        world.screenStack, [&screen](const World::Screen &held) { return held.screen.get() == &screen; });
    return at == world.screenStack.end() ? ScreenId{} : at->id;
}

World &WorldManager::Create(std::string_view label)
{
    // Not refusable: Create returns a reference, so there is no failure value.
    // The mutators above are the ones a system could plausibly reach for, and
    // LoadLevel (which calls this) is already guarded at its own entry.
    std::unique_ptr<World> world = std::make_unique<World>(*_collision, _maxPhysicsBodies);
    world->name.assign(label).append("#").append(std::to_string(_nextId++));
    world->manager = this;

    World &ref = *world;
    _worlds.push_back(std::move(world));
    return ref;
}

bool WorldManager::ApplySystems(World &world, std::span<const std::string> names, std::string_view context,
                                IfUndeclared undeclared)
{
    // The level's request is recorded whether or not it could be honoured — it is
    // what a save round-trips, and a failed install must not rewrite the file.
    // **Before** the resolve guard below for exactly that reason: it records what
    // the file asked for, which stays true no matter what could be installed.
    //
    // Only the level's own names are recorded. What the blueprints in it need is
    // theirs to declare, and writing their names into this file would make the
    // level claim systems it never asked for — and keep claiming them after the
    // instance was deleted.
    world.systemNames.assign(names.begin(), names.end());

    // Install the union of what the level names and what the blueprints placed in
    // it need. A blueprint's behaviour travels with it, which is the whole point
    // of a blueprint declaring systems — and this call clears the registry, so an
    // instance's systems would otherwise be dropped by the next load and never
    // reinstated. Only App::SpawnBlueprint queued them, so a level *loaded* with
    // instances in it, or one placed in the editor, ran none of their behaviour.
    const bool skip = undeclared == IfUndeclared::Skip;
    std::vector<std::string> required;
    for (const std::string &name : names)
    {
        if (skip && SystemCatalog::Instance().Find(name) == nullptr)
        {
            Core::Log::Error("'{}' names system '{}', which this build does not declare. It is left out.", context,
                             name);
            continue;
        }
        required.push_back(name);
    }
    for (const auto &[name, count] : RequiredSystemCounts(world))
    {
        (void)count;
        if (std::ranges::find(names, name) != names.end() || std::ranges::find(required, name) != required.end())
        {
            continue;
        }
        if (skip && SystemCatalog::Instance().Find(name) == nullptr)
        {
            Core::Log::Error("'{}': system '{}', needed by {}, is not declared by this build. It is left out.",
                             context, name, QuotedNames(SourcesRequiring(world, name)));
            continue;
        }
        required.push_back(name);
    }

    // Resolve before destroying anything: a refused list leaves the world running
    // exactly what it was, rather than nothing at all.
    std::vector<const SystemDefinition *> resolved;
    if (!SystemCatalog::Instance().Resolve(required, resolved, context))
        return false;

    // The queue belongs to the content being replaced, so it goes with it. A
    // blueprint spawned into the outgoing level has already asked for its systems;
    // drained after this, they would install into a level that never named them, a
    // frame later, with nothing left to connect them to the load. Deliberately
    // after the Resolve guard above: a refused list keeps the outgoing content, so
    // its installs are still owed.
    world.pendingSystems = {};

    // Never stack one list on another: Register is append-only and a repeated
    // name binds every After()/Before() edge to the first entry, so re-targeting a
    // world (the editor opening another level into the one it edits) must start
    // from empty.
    world.systems.Clear();

    // The run marks went with the entries, so this world has not begun as far as
    // its systems are concerned — and the progress has to agree, or a world whose
    // systems were replaced would never begin again while still counting as
    // settled. This is what makes the editor's Stop → Play run Begin a second
    // time: Stop re-applies the pre-play list, which lands here.
    world.start = StartProgress::NotBegun;

    // An empty list is the normal case, not a warning: the clear above is the
    // whole job.
    SystemCatalog::Instance().ApplyResolved(world, resolved);
    return true;
}

void WorldManager::EraseWorld(World &world)
{
    const std::string name = world.name;
    std::erase_if(_worlds, [&name](const std::unique_ptr<World> &w) { return w->name == name; });
}

World *WorldManager::SwapToActive(World &incoming, std::string levelPath)
{
    World *const outgoing = (_active == &incoming) ? nullptr : _active;

    incoming.levelPath = std::move(levelPath);
    incoming.state = WorldState::Active;
    _active = &incoming;

    // The one place a world stops being merely resident and becomes the one being
    // run, which is why starting it belongs here rather than at each caller:
    // travel, a promoted preload and the game's first load all arrive through
    // this function, and a fourth route added later cannot forget.
    //
    // It is also why the editor's authoring load is untouched by any of this —
    // opening a level to edit replaces the scene in the world it already has and
    // never comes through here, so level-start logic cannot run over a scene
    // somebody is composing.
    if (_services.universalEvents != nullptr)
    {
        // dt and the tick are zero because no frame has run yet; everything else
        // is what any other phase would get.
        BeginWorld({.world = incoming,
                    .dt = 0.f,
                    .simTick = 0,
                    .input = _services.input,
                    .actions = _services.actions,
                    .universalEvents = *_services.universalEvents,
                    .isActiveWorld = true,
                    .worldManager = this,
                    .ui = _services.ui,
                    .mixer = _services.mixer,
                    .settings = _services.settings,
                    .assets = _services.assets,
                    .steam = _services.steam},
                   _simulateFrom);
    }
    else
    {
        // No queue to publish into, so nothing begins — but the world still has to
        // run, or a host without events (a test) would load a level that never
        // ticks. The phases are what is skipped, not the simulation.
        incoming.simulate = true;
    }

    if (outgoing != nullptr)
    {
        // Anything the outgoing world queued for destruction is applied now — the
        // world may be about to disappear, and if it is the edited one those
        // destroys must not surface later as a surprise on Stop.
        outgoing->scene.FlushDestroyed();
        outgoing->simulate = false;

        if (outgoing == _edited)
        {
            // The authored level stays resident so Stop can restore it, but none
            // of its screens stays up: a world nobody is playing shows no HUD,
            // takes no keys and pauses nothing. Stop throws them away, so
            // nothing needs them shown again.
            outgoing->state = WorldState::Dormant;
            for (const World::Screen &held : outgoing->screenStack)
            {
                held.screen->Hide();
            }
        }
        else
        {
            outgoing->state = WorldState::Unloading;
            EraseWorld(*outgoing);
        }
    }
    return &incoming;
}

bool WorldManager::AnyStreaming() const
{
    return std::ranges::any_of(_worlds, [](const std::unique_ptr<World> &world)
                               { return world->state == WorldState::Loading || world->streamingPending; });
}

bool WorldManager::Destroy(std::string_view name)
{
    if (RefuseWhileIterating("Destroy"))
        return false;

    const auto it = std::ranges::find_if(_worlds, [name](const std::unique_ptr<World> &w) { return w->name == name; });
    if (it == _worlds.end())
    {
        Core::Log::Warn("WorldManager: Destroy('{}') - no such world.", name);
        return false;
    }

    // The app dereferences both roles unconditionally every frame, so a world
    // holding one may only be destroyed after the role has moved to a successor.
    if (it->get() == _active)
    {
        Core::Log::Error("WorldManager: refusing to destroy '{}' - it is the active world. "
                         "Activate a successor first.",
                         name);
        return false;
    }
    if (it->get() == _edited)
    {
        Core::Log::Error("WorldManager: refusing to destroy '{}' - it is the edited world.", name);
        return false;
    }

    _worlds.erase(it);
    return true;
}

World *WorldManager::Find(std::string_view name)
{
    const auto it = std::ranges::find_if(_worlds, [name](const std::unique_ptr<World> &w) { return w->name == name; });
    return it == _worlds.end() ? nullptr : it->get();
}

const World *WorldManager::Find(std::string_view name) const
{
    const auto it = std::ranges::find_if(_worlds, [name](const std::unique_ptr<World> &w) { return w->name == name; });
    return it == _worlds.end() ? nullptr : it->get();
}

World *WorldManager::LoadLevel(std::string_view levelPath)
{
    if (RefuseWhileIterating("LoadLevel"))
        return nullptr;

    // A synchronous travel supersedes any background preload — wait it out and
    // drop it rather than racing two loads.
    CancelPendingLoad();

    World *const outgoing = _active;

    World &incoming = Create("Level");
    incoming.state = WorldState::Loading;

    Runtime::LevelHeader header;
    Runtime::LevelResult loaded;
    if (_services.cache != nullptr && _services.renderer != nullptr)
    {
        // Keep, never ClearFirst: the outgoing world is still alive (and still
        // being drawn) until the swap below.
        loaded = App::LoadLevel(incoming, levelPath, {*_services.cache, *_services.renderer},
                                {.reset = AssetCacheReset::Keep, .header = &header});
    }
    else
    {
        // No render services (a headless server): the scene and its bodies are
        // all that matter.
        loaded = Runtime::SceneSerializer::LoadFromFile(incoming.scene, levelPath,
                                                        {.header = &header, .instances = &incoming.instances});
        if (loaded)
            incoming.propagationTick = BuildSceneBodies(incoming.scene, incoming.physics);
    }

    if (!loaded)
    {
        // A failed travel must never strand the game between worlds: drop the
        // half-built one and leave everything else exactly as it was.
        //
        // Which refusal it was, not just that there was one: absent, malformed,
        // and a version this build does not read are three different repairs and
        // read identically without it.
        Core::Log::Error("Travel to '{}' failed ({}); staying in '{}'.", levelPath, Runtime::ToString(loaded.error()),
                         outgoing != nullptr ? outgoing->name : std::string_view{"(none)"});
        EraseWorld(incoming);
        return nullptr;
    }

    // Content is committed, so the world can be given its systems. Before the
    // swap: the moment it goes Active the frame loop will dispatch it.
    //
    // **A failed install fails the travel.** An unknown system name is a hard
    // error by design: a level that loads
    // anyway looks fine and simply has no behaviour.
    if (!ApplySystems(incoming, header.systems, levelPath))
    {
        Core::Log::Error("Travel to '{}' failed: it names a system this build does not declare. Staying "
                         "in '{}'.",
                         levelPath, outgoing != nullptr ? outgoing->name : std::string_view{"(none)"});
        EraseWorld(incoming);
        return nullptr;
    }

    World *const result = SwapToActive(incoming, std::string(levelPath));
    Core::Log::Info("Travel: now in '{}' ({}), {} world(s) resident.", result->name, levelPath, _worlds.size());
    return result;
}

// ---------------------------------------------------------------------------
// Async travel (S5)
// ---------------------------------------------------------------------------

World *WorldManager::BeginLoadLevel(std::string_view levelPath)
{
    if (RefuseWhileIterating("BeginLoadLevel"))
        return nullptr;

    if (_pending)
    {
        Core::Log::Warn("BeginLoadLevel('{}') ignored: a background load ('{}') is already pending.", levelPath,
                        _pending->path);
        return nullptr;
    }

    World &incoming = Create("Level");
    incoming.state = WorldState::Loading;

    const std::string path(levelPath);

    const std::shared_ptr<WorkerProgress> progress = std::make_shared<WorkerProgress>();

    if (_services.jobs == nullptr)
    {
        // No scheduler: do the worker half inline. Still correct — just the hitch
        // async travel exists to avoid. Asset streaming (phase 2) still happens
        // across frames via PumpPendingLoad.
        Runtime::LevelHeader header;
        const bool ok = Runtime::SceneSerializer::LoadFromFile(incoming.scene, path,
                                                               {.header = &header, .instances = &incoming.instances})
                        .has_value();
        if (ok)
        {
            incoming.propagationTick = BuildSceneBodies(incoming.scene, incoming.physics);
            incoming.systemNames = std::move(header.systems);
        }
        progress->fraction.store(1.f);
        _pending = PendingLoad{.world = &incoming, .task = {}, .path = path, .syncResult = ok};
        _pending->worker = progress;
        _pending->workerDone = true;
        _pending->workerOk = ok;
        return &incoming;
    }

    // The worker touches ONLY this world's scene and physics — both untouched by
    // anything else while Loading — plus a copied path and the shared progress
    // atomic. No renderer, no manager state (asset resolution is GPU work and stays
    // on the main thread, in PumpPendingLoad). The world address is stable, so
    // capturing it is safe across any _worlds reallocation the main thread may do
    // meanwhile.
    //
    // The one shared thing it *does* reach is the blueprint definition cache:
    // staging an instance asks for a definition, and the editor asks for the same
    // ones per frame on the main thread. That cache is synchronised and hands out
    // shared ownership for exactly this reason — see Runtime::GetBlueprintDefinition.
    World *const w = &incoming;
    Core::Task<bool> task =
        _services.jobs->Run(Core::Pool::Worker,
                            [w, path, progress]() -> bool
        {
            // Deserialize drives phase-1 progress 0 -> ~0.9 (the entity-scaling
            // cost); building bodies is the cheap tail to 1.0.
            Runtime::LevelHeader header;
            const Runtime::LevelResult loaded = Runtime::SceneSerializer::LoadFromFile(
                w->scene, path,
                {.onProgress = [progress](float f) { progress->fraction.store(f * 0.9f); },
                 .header = &header,
                 .instances = &w->instances});
            if (!loaded)
            {
                // The only place that knows why: what is kept is that it failed.
                Core::Log::Error("Preload of '{}' did not load ({}).", path, Runtime::ToString(loaded.error()));
                return false;
            }
            progress->buildingPhysics.store(true);
            w->propagationTick = BuildSceneBodies(w->scene, w->physics);
            // Park the level's choice on the world itself; installing it is main-
            // thread work (an installer may touch anything) and happens at
            // promotion, after this task is joined.
            w->systemNames = std::move(header.systems);
            progress->fraction.store(1.f);
            return true;
        });

    _pending = PendingLoad{.world = &incoming, .task = std::move(task), .path = path};
    _pending->worker = progress;
    Core::Log::Info("Preload: '{}' loading in the background (world '{}').", path, incoming.name);
    return &incoming;
}

void WorldManager::PumpPendingLoad()
{
    if (!_pending || _pending->ready)
        return;

    // Phase 1: wait for the worker. Its scene is off-limits until it completes.
    if (!_pending->workerDone)
    {
        if (!_pending->task.IsValid() || !_pending->task.IsComplete())
            return; // still deserializing on the worker
        _pending->workerDone = true;
        _pending->workerOk = _pending->task.Get();
    }

    // A failed deserialize has nothing to stream — it is "ready" so Promote can
    // run and discard it.
    if (!_pending->workerOk)
    {
        _pending->ready = true;
        return;
    }

    // No render services (headless): there are no GPU assets to stream.
    if (_services.cache == nullptr)
    {
        _pending->ready = true;
        return;
    }

    World &world = *_pending->world;

    // Phase 2: resolve the world's assets once, then let them stream in across
    // frames. This is the half the worker could not do (GPU); the world is not
    // rendered yet, so streaming placeholders are invisible.
    if (!_pending->resolveStarted)
    {
        Runtime::ResolveSceneAssets(world.scene, *_services.cache);
        _pending->resolveStarted = true;
        world.streamingPending = true;
    }
    else
    {
        App::UpgradeStreamingAssets(world.scene, *_services.cache, _services.renderer, world.streamingPending);
    }

    // Progress across the streams. Cache-wide count, but during a preload the
    // active world is normally settled, so it tracks this world's loads.
    _pending->assets.Note(_services.cache->PendingLoadCount());

    // Ready only when every stream has landed — no pop-in after the swap.
    if (!_services.cache->HasPendingLoads() && (_services.renderer == nullptr || !_services.renderer->GroundLoading(world.scene)))
    {
        _pending->ready = true;
    }
}

bool WorldManager::PendingLoadReady() const
{
    return _pending && _pending->ready;
}

std::string_view WorldManager::PendingLoadPath() const
{
    return _pending ? std::string_view{_pending->path} : std::string_view{};
}

float WorldManager::PendingLoadProgress() const
{
    if (!_pending)
        return 0.f;
    if (_pending->ready)
        return 1.f;
    // Deserialize is the first half of the bar, asset streaming the second.
    if (!_pending->workerDone)
        return _pending->worker->fraction.load() * 0.5f;
    return 0.5f + _pending->assets.Fraction() * 0.5f;
}

LevelLoadStatus WorldManager::PendingLoadStatus() const
{
    if (!_pending)
    {
        return {};
    }
    LevelLoadStatus status{
        .loaded = _pending->assets.Loaded(), .asked = _pending->assets.Asked(), .progress = PendingLoadProgress()};
    if (_pending->ready)
    {
        status.step = LevelLoadStep::Ready;
    }
    else if (_pending->resolveStarted)
    {
        status.step = status.loaded < status.asked ? LevelLoadStep::Assets : LevelLoadStep::Ground;
    }
    else if (_pending->worker->buildingPhysics.load())
    {
        status.step = LevelLoadStep::Physics;
    }
    return status;
}

World *WorldManager::PromotePendingLoad()
{
    if (RefuseWhileIterating("PromotePendingLoad"))
        return nullptr;

    if (!_pending)
        return nullptr;

    // Bring the load to a promotable point. Normally the caller waited for
    // PendingLoadReady(), so this is immediate; if promotion is forced early, block
    // on the worker (help-waiting) and resolve assets inline — accepting the
    // streaming pop-in the ready-gate exists to avoid.
    if (!_pending->workerDone)
    {
        if (_pending->task.IsValid())
            _pending->task.Wait();
        PumpPendingLoad(); // latches workerDone/workerOk, and kicks off resolve
    }

    const bool ok = _pending->workerOk;
    World *const incoming = _pending->world;
    const std::string path = _pending->path;
    const bool resolved = _pending->resolveStarted;
    _pending.reset();

    if (!ok)
    {
        Core::Log::Error("Preload of '{}' failed; discarding it, active world unchanged.", path);
        EraseWorld(*incoming);
        return nullptr;
    }

    // Assets were resolved by PumpPendingLoad while the world was still hidden, so
    // a ready promotion has no pop-in. Only a forced early promote (before the pump
    // ever resolved) needs the fallback resolve here.
    if (!resolved && _services.cache != nullptr)
    {
        Runtime::ResolveSceneAssets(incoming->scene, *_services.cache);
        incoming->streamingPending = true;
    }

    // The worker parked the level's requested systems here; install them now that we
    // are back on the main thread and the task is joined. The explicit copy is
    // required: ApplySystems assigns @p names into `world.systemNames`, so handing
    // it that very field would be assigning a container from its own iterators.
    //
    // Hard error, as on the synchronous path: a level naming a system this build
    // does not declare must not be promoted to Active running none of it.
    // The path from the load, not the world's: SwapToActive sets levelPath and runs
    // below, so the field is still empty here and the catalog's refusal would name
    // no file — the one thing that refusal exists to say.
    if (!ApplySystems(*incoming, std::vector<std::string>(incoming->systemNames), path))
    {
        Core::Log::Error("Preload of '{}' names a system this build does not declare; discarding it.", path);
        EraseWorld(*incoming);
        return nullptr;
    }

    World *const result = SwapToActive(*incoming, path);
    Core::Log::Info("Preload promoted: now in '{}' ({}), {} world(s) resident.", result->name, path, _worlds.size());
    return result;
}

void WorldManager::CancelPendingLoad()
{
    if (!_pending)
        return;

    // No cancellation token exists yet, so "cancel" means wait the worker out and
    // throw the result away — the worker is writing into this world's scene, and
    // freeing it from under a live worker would be a use-after-free.
    if (!_pending->syncResult.has_value() && _pending->task.IsValid())
        _pending->task.Wait();

    World *const incoming = _pending->world;
    const std::string path = _pending->path;
    _pending.reset();
    EraseWorld(*incoming);
    Core::Log::Info("Preload of '{}' cancelled and discarded.", path);
}

ECS::Entity WorldManager::MigrateEntity(World &src, World &dst, ECS::Entity root)
{
    if (Find(src.name) == nullptr || Find(dst.name) == nullptr)
    {
        Core::Log::Error("MigrateEntity: source or destination world is not managed here.");
        return ECS::NullEntity;
    }
    if (&src == &dst || !src.scene.IsAlive(root))
    {
        Core::Log::Error("MigrateEntity: root is not alive in the source world (or src == dst).");
        return ECS::NullEntity;
    }

    // The whole subtree travels with the root — a player carries whatever is
    // parented to it. The set is closed under Parent, so TransferEntities never
    // has to null an in-subtree child ref.
    const std::vector<ECS::Entity> subtree = ECS::GatherSubtree(src.scene, root);

    // Move the component data. This creates the destination entities, remaps
    // in-set EntityRefs, and destroys the source entities (deferred). Each world's
    // physics follows its own scene: the source's bodies go with the entities, and
    // the destination builds bodies for the arrivals on its next step.
    const std::vector<ECS::Entity> arrived = Runtime::SceneSerializer::TransferEntities(src.scene, dst.scene, subtree);
    src.scene.FlushDestroyed();

    // A migrated subtree is parented by definition, and its bodies are placed in
    // world space from parent matrices the destination has not computed for these
    // entities yet.
    dst.propagationTick = ECS::PropagateTransforms(dst.scene, dst.propagationTick);

    // MeshRenderer pointers are transient (never serialized), so the arrived
    // entities have their mesh ids but no resolved GPU pointers yet. Through the
    // shared path: dst is one of this manager's worlds (checked above), so its
    // back-pointer reaches these same services.
    ResolveEntityAssets(dst, arrived);

    // arrived is parallel to subtree, and subtree[0] is the root (GatherSubtree is
    // root-first), so arrived[0] is the destination handle of the root.
    Core::Log::Info("Migrate: moved {} entit{} from '{}' to '{}'.", arrived.size(), arrived.size() == 1 ? "y" : "ies",
                    src.name, dst.name);
    return arrived.empty() ? ECS::NullEntity : arrived.front();
}

bool WorldManager::SweepAssetCache()
{
    if (_services.cache == nullptr || _services.renderer == nullptr)
        return false;

    // The sweep condition, stated as the code sees it: exactly one world that is
    // still drawable, plus at most the edited world sitting dormant. In a game
    // build that is "one world left after travel"; in the editor the edited world
    // is resident for the whole session, so demanding literally one world would
    // mean the sweep never ran there.
    World *dormantEdited = nullptr;
    World *live = nullptr;
    for (const std::unique_ptr<World> &world : _worlds)
    {
        if (world.get() == _edited && world->state == WorldState::Dormant)
        {
            dormantEdited = world.get();
            continue;
        }
        if (live != nullptr)
        {
            Core::Log::Debug("AssetCache sweep skipped: {} live worlds resident.", _worlds.size());
            return false;
        }
        live = world.get();
    }
    if (live == nullptr)
        return false;

    // The dormant world's MeshRenderers point into what is about to be freed. It
    // is not drawn, so dropping the pointers is enough; Stop's rebind rebuilds
    // them. Do it BEFORE the Clear so nothing holds a stale pointer at any point.
    if (dormantEdited != nullptr)
        Runtime::ClearSceneAssetBindings(dormantEdited->scene);

    _services.cache->Clear();
    _services.renderer->InvalidateAssetBindings();

    // Re-resolve re-imports from disk asynchronously — the survivor will show
    // placeholders for a moment, exactly as on a normal level load.
    Runtime::ResolveSceneAssets(live->scene, *_services.cache);
    live->streamingPending = true;

    Core::Log::Info("AssetCache swept after travel (survivor '{}'{}).", live->name,
                    dormantEdited != nullptr ? ", edited world's bindings dropped" : "");
    return true;
}

std::size_t WorldManager::DestroyAllExcept(World &keep)
{
    if (RefuseWhileIterating("DestroyAllExcept"))
        return 0;

    // A background load in flight would be writing into a world this is about to
    // free (or into `keep` if that is the pending world — it never is, since the
    // pending world holds no role). Wait it out and drop it first.
    CancelPendingLoad();

    _active = &keep;
    _edited = &keep;

    const std::size_t before = _worlds.size();
    std::erase_if(_worlds, [&keep](const std::unique_ptr<World> &w) { return w.get() != &keep; });
    return before - _worlds.size();
}

void WorldManager::SetActive(World &world)
{
    _active = &world;
}

void WorldManager::SetEdited(World &world)
{
    _edited = &world;
}

void ResolveEntityAssets(World &world, std::span<const ECS::Entity> entities)
{
    // Both halves are needed and neither is guaranteed: a world built standalone
    // has no manager at all, and a manager in a headless process has services
    // whose render members are null. Either way there is nothing to resolve onto,
    // which is why this is a quiet return rather than a complaint.
    if (world.manager == nullptr)
        return;

    const WorldManager::Services &services = world.manager->GetServices();
    if (services.cache == nullptr)
        return;

    for (const ECS::Entity entity : entities)
    {
        if (Runtime::MeshRenderer *mesh = world.scene.Get<Runtime::MeshRenderer>(entity))
            Runtime::ResolveMeshRendererAssets(*mesh, *services.cache,
                                               world.scene.Get<Runtime::SurfaceTexture>(entity));
    }
}

void BlendWorld(World &world, bool stepping, float alpha)
{
    if (stepping)
    {
        ECS::SetBlendAlpha(world.scene, alpha);
    }
    else
    {
        ECS::SettleTransforms(world.scene);
    }
}

uint64_t BuildSceneBodies(ECS::Scene &scene, Physics::PhysicsWorld &physics, uint64_t propagationTick)
{
    const uint64_t tick = ECS::PropagateTransforms(scene, propagationTick);
    physics.Rebuild();
    return tick;
}

void BeginWorld(SystemContext ctx, SimulateFrom policy)
{
    World &world = ctx.world;
    if (world.start != StartProgress::NotBegun)
    {
        return;
    }

    world.start = StartProgress::Begun;
    world.resources.Get<SpawnPlayerState>() = SpawnPlayerState{};
    world.systems.RunOnce(SystemPhase::Begin, ctx);

    // Under Loaded the clock stays stopped until SettleWorld releases it. The
    // world is still Active throughout — it renders, so a loading screen drawn
    // over it has something behind it, and the streaming pumps keep working
    // because those run off the frame rather than off the simulation.
    world.simulate = policy == SimulateFrom::Begin;

    // A Begin system may have spawned content whose meshes nobody has asked for
    // yet. Marking the world as streaming forces one more resolve pass, so what
    // Begin created is requested before anything samples whether the world has
    // settled — otherwise a world could report itself loaded without ever having
    // looked at the entities its own start logic made.
    world.streamingPending = true;
}

void SettleWorld(SystemContext ctx, bool assetsPending)
{
    World &world = ctx.world;
    if (world.start != StartProgress::Begun || assetsPending)
    {
        return;
    }

    world.start = StartProgress::Loaded;
    world.systems.RunOnce(SystemPhase::Loaded, ctx);

    // Unconditional, not `policy == Loaded`: a world that waited is released
    // here, and one that has been simulating since Begin is already true. Reading
    // the policy again would mean carrying it to a second call site for no
    // difference in outcome.
    world.simulate = true;
}

} // namespace Assisi::App
