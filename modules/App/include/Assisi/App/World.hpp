/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file World.hpp
/// @brief A level at runtime — scene + physics + the state that is per-level
///        rather than per-app — and the manager that owns every resident one.
///
/// Several worlds can be resident at once, because one "the scene" plus one
/// "the physics world" only carries a host that never has two levels alive: a
/// game changing level mid-play needs the outgoing and incoming levels alive at
/// the same time, and a game running two levels at once (different players in
/// different places) needs both simulating.

#include <Assisi/App/AppConfig.hpp>
#include <Assisi/App/LevelLoadStatus.hpp>
#include <Assisi/App/Network.hpp>
#include <Assisi/App/ResourceStore.hpp>
#include <Assisi/App/SystemRegistry.hpp>
#include <Assisi/Core/AssetId.hpp>
#include <Assisi/Core/JobSystem.hpp>
#include <Assisi/Core/Reflect/StructRegistry.hpp>
#include <Assisi/ECS/Scene.hpp>
// Complete, not forward-declared: a World holds its screens by unique_ptr, so
// its destructor needs to know how to destroy one. The edge runs App to
// Mondrian and never back — Mondrian's own link guard refuses the reverse.
#include <Assisi/Mondrian/Screen.hpp>
#include <Assisi/Physics/PhysicsWorld.hpp>
#include <Assisi/Runtime/Blueprint.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Assisi::Core
{
class AssetDatabase;
class AssetStore;
} // namespace Assisi::Core
namespace Assisi::Render
{
class AssetCache;
}
namespace Assisi::Runtime
{
class SceneRenderer;
}

namespace Assisi::App
{

/// @brief A UI target that is taken away with whatever holds it: a screen's own
/// target, which goes with the screen.
class OwnedTarget
{
public:
    OwnedTarget() = default;
    /// @brief Holds @p target, made on @p ui, which must outlive this.
    OwnedTarget(Mondrian::Ui &ui, Mondrian::TargetId target) : _ui(&ui), _target(target) {}
    OwnedTarget(const OwnedTarget &) = delete;
    OwnedTarget &operator=(const OwnedTarget &) = delete;
    OwnedTarget(OwnedTarget &&other) noexcept
        : _ui(std::exchange(other._ui, nullptr)), _target(std::exchange(other._target, Mondrian::kWindowTarget))
    {
    }
    OwnedTarget &operator=(OwnedTarget &&other) noexcept;
    ~OwnedTarget();

    /// @brief The target held, or the window for none.
    [[nodiscard]] Mondrian::TargetId Id() const { return _target; }

private:
    Mondrian::Ui *_ui = nullptr;
    Mondrian::TargetId _target = Mondrian::kWindowTarget;
};

/// @brief Where a world is in its lifecycle. Only worlds that are Active or
/// Dormant are usable; the other two states are transitions.
enum class WorldState : std::uint8_t
{
    Loading,   ///< Being filled in; not yet steppable or renderable.
    Active,    ///< Live: simulated (if `simulate`) and eligible to be rendered.
    Dormant,   ///< Resident and inspectable, but not stepped — e.g. the edited
               ///< world while the game has travelled elsewhere.
    Unloading, ///< Scheduled for destruction at the next safe point.
};

/// @brief How far through starting a world is, as the one-shot phases fire.
///
/// Monotonic within one start, and reset to NotBegun when the world's systems
/// are re-applied — which is what lets the editor's Stop and the next Play run
/// Begin again over the same world.
enum class StartProgress : std::uint8_t
{
    /// Resident, possibly Active, but not being run: nothing has begun. Where
    /// the editor's authored world sits for a whole session.
    NotBegun,

    /// Begin has run. The world works as data; its assets may still be streaming.
    Begun,

    /// Loaded has run: every asset the world references has settled.
    Loaded,

    Count_
};

/// @brief What WorldManager::ApplySystems does with a system this build does not
/// declare, whether the level names it or something in the world needs it.
enum class IfUndeclared : std::uint8_t
{
    /// The whole list is refused and the world keeps what it had: a game, which
    /// must not run content with its behaviour missing.
    Refuse,

    /// Left out, with the rest installed: the editor, which opens the file so the
    /// author can see what is missing and refuses to save or play it.
    Skip,

    Count_
};

/// @brief Which of a world's screens: what a component keeps to reach a screen
/// its entity owns, since a system cannot keep a pointer from one frame to the
/// next. Never reused within a world, so one kept after its screen has gone
/// finds nothing rather than another screen.
struct ScreenId
{
    uint32_t value = 0;

    [[nodiscard]] friend constexpr bool operator==(const ScreenId &, const ScreenId &) = default;

    /// @brief Whether this names a screen at all.
    [[nodiscard]] explicit constexpr operator bool() const { return value != 0; }
};

static_assert(ECS::InvalidEntityIndex == Mondrian::kNoEntityIndex,
              "a null entity must cross to the UI and back as a null entity");

/// @brief @p entity as a screen holds it.
[[nodiscard]] constexpr Mondrian::EntityId ScreenEntity(ECS::Entity entity)
{
    return {.index = entity.index, .generation = entity.generation};
}

/// @brief The entity a screen holds as @p entity.
[[nodiscard]] constexpr ECS::Entity SceneEntity(Mondrian::EntityId entity)
{
    return {.index = entity.index, .generation = entity.generation};
}

/// @brief A world as its screens see it: the queue they push its events into,
/// which of its entities are still alive, and their components.
class SceneScreenWorld final : public Mondrian::ScreenWorld
{
public:
    /// @p scene and @p events must outlive it, which a world's own members do.
    SceneScreenWorld(ECS::Scene &scene, Core::EventQueue &events) : _scene(scene), _events(events) {}

    [[nodiscard]] Core::EventQueue &Events() override { return _events; }
    [[nodiscard]] bool IsAlive(Mondrian::EntityId entity) const override
    {
        return _scene.IsAlive(SceneEntity(entity));
    }
    [[nodiscard]] const Core::Reflect::ComponentMeta *FindComponent(std::string_view name) const override
    {
        return Core::Reflect::ComponentRegistry::Instance().Find(name);
    }
    [[nodiscard]] const Core::Reflect::StructSpec *FindStruct(std::string_view name) const override
    {
        return Core::Reflect::StructRegistry::Instance().Find(name);
    }
    [[nodiscard]] const void *Read(const Core::Reflect::ComponentMeta &component,
                                   Mondrian::EntityId entity) const override;
    [[nodiscard]] void *Write(const Core::Reflect::ComponentMeta &component, Mondrian::EntityId entity) override;

private:
    ECS::Scene &_scene;
    Core::EventQueue &_events;
};

/// @brief One resident level: its entities, its physics, and the bookkeeping
/// that is per-level rather than per-app.
///
/// Addresses are stable for the world's lifetime — the edit history, the
/// panels, and (after the networking merge) a replication session all hold
/// references into a world, so WorldManager must never reseat one. That is why
/// worlds are heap-allocated behind unique_ptr rather than stored by value.
///
/// Non-copyable and non-movable: PhysicsWorld holds a reference to the scene it
/// keeps in step with, and ECS::Scene is pinned.
struct World
{
    /// @param collision  Where the world's physics reads collision models from.
    ///                   Must outlive the world.
    /// @param maxBodies  The most physics bodies the world holds.
    explicit World(const Physics::CollisionSource &collision, uint32_t maxBodies = Physics::kDefaultMaxBodies)
        : physics(scene, collision, maxBodies)
    {
    }
    ~World() = default;

    World(const World &) = delete;
    World &operator=(const World &) = delete;
    World(World &&) = delete;
    World &operator=(World &&) = delete;

    /// Declared before `physics`, which is bound to it: constructed first and
    /// destroyed last.
    ECS::Scene scene;
    Physics::PhysicsWorld physics;

    /// One row per live blueprint instance in this world: which file it is of,
    /// where it was placed, and where the level file put it.
    ///
    /// The world owns it, not the scene, because it is not entity data — the only
    /// thing a blueprint leaves on the entities is the ECS::BlueprintMember tag,
    /// which says *which* instance an entity belongs to and never *what* that
    /// instance is. Ids are per world and restart at 1 on every load, because the
    /// table is discarded with the world.
    Runtime::InstanceTable instances;

    /// What the world has one of and no entity carries, such as which network
    /// client this machine is. Discarded with the world.
    ResourceStore resources;

    /// The events pushed by this world's systems and screens, and read only by
    /// them: an event naming an entity means nothing in another world. A system
    /// reaches it through `ctx.events`; the host ends its frame once a frame
    /// (EndWorldFrame).
    Core::EventQueue events;

    /// How far this world's ticks have read its own events and the universal
    /// ones, which StepWorld moves at the end of each live tick.
    Core::EventRoute::TickMarks eventTicks;

    /// What this world's systems know of the network and say to it, through
    /// `ctx.net`. Played alone until NetworkedPlay attaches a session; what
    /// arrives reaches `events` at the start of each live tick (StepWorld).
    Network net;

    /// This world's game systems, installed once from its level's list (see
    /// WorldManager::ApplySystems). Per world rather than per app because a
    /// system's cross-frame state lives in its registered lambda's captures: one
    /// shared instance running over several worlds would advance that state N×
    /// too fast. Empty until the level's
    /// list is applied, which is deliberate — Create() installs nothing.
    SystemRegistry systems;

    /// The system names the **level asked for**, in file order. What a save
    /// writes back, so it is preserved verbatim: rewriting it with whatever was
    /// actually installed would silently destroy the author's choice in a host
    /// that happens not to declare one of them.
    ///
    /// A blueprint spawned into this world adds its own names to the registry
    /// without touching this list — those belong to the blueprint's file, not to
    /// the level's.
    std::vector<std::string> systemNames;

    /// What this world's screens are built with to reach it. Declared after
    /// `scene` and `events`, which it reads, and before `screenStack`, whose
    /// screens hold it, so it is made after the one and destroyed after the
    /// other.
    SceneScreenWorld screenWorld{scene, events};

    /// A screen this world shows, and the systems it asked for when it was
    /// added.
    ///
    /// The names are kept beside the screen rather than only queued, because a
    /// re-apply clears the registry and has to be able to ask again what is
    /// resident here — the same reason a blueprint's names are read back off
    /// the instance table.
    struct Screen
    {
        std::vector<std::string> systems;
        /// The target the screen draws into when it has one of its own. Before
        /// the screen, so the screen goes first.
        OwnedTarget target;
        std::unique_ptr<Mondrian::Screen> screen;
        ScreenId id;
        /// The entity the screen belongs to, such as the character a nameplate
        /// hangs over, which takes it away when it goes; NullEntity for a
        /// screen that lasts as long as its world.
        ECS::Entity owner = ECS::NullEntity;
    };

    /// The screens this world owns, destroyed with it.
    ///
    /// Here rather than in the scene for the reason @ref instances is: a screen
    /// is not entity data. Nothing queries it, nothing serialises it, nothing
    /// replicates it; the world decides only how long it lasts. A screen that
    /// outlived its world would be a menu for a level that has gone.
    ///
    /// Not the back-stack, which is the UI's and is ordered by sort key and
    /// show order across every world. This is only what this world owns.
    std::vector<Screen> screenStack;

    /// Systems a blueprint spawned into this world has asked for, waiting for the
    /// frame's safe point (App::QueueSystemInstall / App::DrainSystemInstalls).
    ///
    /// **A member, not a process-global list keyed by `World*`.** The frame loop
    /// drains one line after the marshalled work where deferred level loads land,
    /// which is exactly what frees worlds — so an entry held outside the world
    /// could name freed memory. Owned by the world, the queue cannot outlive it,
    /// and replacing the world's content (ApplySystems) drops it with the rest of
    /// what that content owned.
    struct PendingSystems
    {
        /// A union, not a concatenation — a hundred bullets spawned in one frame
        /// leave one name, not a hundred.
        std::vector<std::string> names;
        /// Named in the error if one of them turns out to be undeclared: the
        /// blueprint that asked first. Whichever spawn opened the queue owns the
        /// message, which is arbitrary only when several are equally to blame.
        std::string context;
    };
    PendingSystems pendingSystems;

    /// Unique key within the manager. Deliberately NOT the level path: travel
    /// A→B→A leaves two worlds of one path resident, so names are generated.
    std::string name;

    /// Virtual path of the level loaded into this world ("" = never loaded, or
    /// built in memory). What the level handshake and the title bar report.
    std::string levelPath;

    /// The id the last screen added was given; the next is one more.
    uint32_t lastScreenId = 0;

    WorldState state = WorldState::Loading;

    /// How far through starting this world is — which one-shot phases have had
    /// their moment. Separate from @ref state because a world can be Active
    /// without having started: the editor's authored world is Active the whole
    /// session and begins only when Play is pressed.
    StartProgress start = StartProgress::NotBegun;

    /// Stepped by the fixed-update loop? Whether a world with nobody in it
    /// ticks is game policy, not engine policy — the engine only exposes the
    /// flag.
    bool simulate = false;

    /// Held still while true: the fixed update skips this world, so neither its
    /// FixedUpdate systems nor its physics run. The per-frame walk goes on —
    /// the menu that paused the world has to stay workable, and the camera has
    /// to keep drawing it — so what pausing stops is the simulation, which is
    /// what the fixed step is. A system that animates the world and must stop
    /// with it belongs in FixedUpdate for that reason.
    ///
    /// Separate from @ref simulate, which says whether this world ever ticks;
    /// this says whether it is ticking now, and the host sets it on the active
    /// world each frame from the screens the UI has up. The network clock keeps
    /// counting either way, so nothing bursts to catch up on resuming.
    bool paused = false;

    /// UpgradeStreamingAssets' per-scene "loads were in flight last tick" flag,
    /// which drives the one-tick tail that picks up the final resolve.
    bool streamingPending = false;

    /// Whether PoseWorld has run this frame; EndWorldFrame clears it.
    bool posed = false;

    /// Change-detection bookmark for ECS::PropagateTransforms — the scene
    /// tick at the end of this world's last propagation. Per world, not per
    /// renderer: one renderer serving two worlds would skip propagation in
    /// whichever it drew second.
    std::uint64_t propagationTick = 0;

    /// The manager that created this world, or null for one built standalone (a
    /// test, or a headless process with no manager). Set by WorldManager::Create
    /// and never by anything else — a world belongs to exactly one manager for
    /// its whole life.
    ///
    /// It exists so a call that has only a World can still reach the engine
    /// services a spawn needs: App::SpawnBlueprint resolves the new members'
    /// assets through them, which is what keeps a spawned car from arriving with
    /// unresolved meshes. Null simply means no asset resolve, which is correct for
    /// a headless host and for a test.
    class WorldManager *manager = nullptr;
};

/// @brief Gives @p screen to @p world and asks for the @p systems it needs,
/// returning it for building on.
///
/// The screen is destroyed with the world, and the systems are queued for the
/// frame's safe point exactly as a blueprint's are — so a screen works in a
/// level whose file never mentions what drives it, and a level lists only what
/// is particular to itself.
///
/// Only for the behaviour that reaches the world. What a screen does to itself
/// — closing, opening a child — is carried on the node through
/// Mondrian::Screen::OnActivate and needs nothing named here.
Mondrian::Screen &AddScreen(World &world, std::unique_ptr<Mondrian::Screen> screen,
                            std::span<const std::string> systems);

/// @brief Loads the screen file at @p vpath into @p world, hidden, asking for
/// the systems the file names.
///
/// The whole of what a screen written as a file costs a game: one call in place
/// of a builder. The bytes come from wherever this executable installed its
/// screen reader — a package in a shipped game, a compile in the editor — and
/// the systems the file declares reach AddScreen without the level knowing them.
///
/// @return the screen, or null when it did not load, in which case the reason
///         is logged. A world without it keeps running: a screen that failed to
///         load is not what should take a game down.
Mondrian::Screen *LoadScreen(World &world, Mondrian::Ui &ui, std::string_view vpath);

/// @brief The same for the screen @p id names, as a component naming one holds
/// it, so a renamed file still loads. The screen is called by the id's text.
Mondrian::Screen *LoadScreen(World &world, Mondrian::Ui &ui, Core::AssetId id);

/// @brief Makes @p owner the entity the screen @p id belongs to, so it is taken
/// away by RemoveOrphanedScreens once @p owner has gone: a nameplate with its
/// character, however the character goes. No screen of that id changes nothing.
void SetScreenOwner(World &world, ScreenId id, ECS::Entity owner);

/// @brief Takes away every screen whose owner is no longer alive. Run each
/// frame before the Ui systems, and by WorldWidgets.
void RemoveOrphanedScreens(World &world);

/// @brief Draws the screen @p id into a new target of @p size made on @p ui,
/// which the world takes away with the screen: a monitor's screen and the
/// picture it draws into go together. A target it already had goes. The
/// target, or the window when there is no screen of that id.
Mondrian::TargetId DrawScreenInto(World &world, Mondrian::Ui &ui, ScreenId id, Mondrian::Extent size);

/// @brief Destroys @p screen and takes its claim on the systems it asked for.
/// Nothing is uninstalled: a system already running costs almost nothing idle,
/// and the next load clears the registry anyway.
void RemoveScreen(World &world, Mondrian::Screen &screen);

/// @brief The screen on @p world called @p name, or null. A screen loaded from a
/// file is called by the path LoadScreen was given, such as "ui/Pause.amdn"; one
/// built in C++ by the name its constructor was given. A scan, which is what
/// a system with nowhere to keep a pointer uses; anything touching the same
/// nodes every frame keeps the pointer and the ids it writes to instead.
///
/// For a screen a world has one of, such as its pause menu: with several of one
/// name, it is the first added. A screen an entity owns, such as its health
/// bar, is kept by its ScreenId in a component on that entity.
[[nodiscard]] Mondrian::Screen *FindScreen(World &world, std::string_view name);

/// @brief The screen @p world holds as @p id, or null once it has gone.
[[nodiscard]] Mondrian::Screen *FindScreen(World &world, ScreenId id);

/// @brief The id @p world holds @p screen by, or a null id when it does not
/// hold it. What a component keeps to reach the screen again.
[[nodiscard]] ScreenId IdOf(const World &world, const Mondrian::Screen &screen);

/// @brief Owns every resident world and tracks the two roles the app cares
/// about: which world is *active* and which is *edited*.
///
/// The roles are distinct on purpose. The **active** world is the one being
/// rendered and driven by input — it changes when the game travels to another
/// level. The **edited** world is the one the editor saves, marks dirty, and
/// undoes into; it stays put across a play session no matter where the game
/// travels, which is what lets Stop restore the level the author was working on
/// with its undo history intact. In a game build nothing is edited and the role
/// is simply unset.
class WorldManager
{
public:
    /// @param collision  Where every world it creates reads collision models
    ///                   from. Must outlive the manager.
    explicit WorldManager(const Physics::CollisionSource &collision) : _collision(&collision) {}

    /// Waits out any in-flight background load before the worlds are destroyed —
    /// a worker must never be left writing into freed scene/physics.
    ~WorldManager();

    WorldManager(const WorldManager &) = delete;
    WorldManager &operator=(const WorldManager &) = delete;
    // Every world it owns holds a `manager` back-pointer to it, so relocating one
    // dangles all of them.
    WorldManager(WorldManager &&) = delete;
    WorldManager &operator=(WorldManager &&) = delete;

    /// @brief Creates a world and returns it. The name is generated from
    /// @p label plus a monotonic counter, so callers never collide and two
    /// worlds of the same level are distinguishable.
    ///
    /// The new world starts Loading, unsimulated, holds no role, and has an
    /// **empty system registry** — the level's list is applied at the commit
    /// points below, never here, so a world is never at risk of being installed
    /// into twice (see ApplySystems).
    World &Create(std::string_view label = "World");

    // --- Systems -------------------------------------------------------------
    //
    // Which systems a world runs is decided once, when its content is committed,
    // by the *list of names* its file carries. Code defines the systems — they
    // are C++ functions, so data cannot create them — and declares them with
    // ASYSTEM, which is what puts them in the catalog; a file merely names them.

    /// @brief Installs @p names into @p world, replacing whatever it had.
    ///
    /// Resolves every name first, then clears (see SystemRegistry::Clear —
    /// re-registering over an existing set corrupts the ordering graph, because
    /// After()/Before() bind to the first entry of a name) and installs from
    /// SystemCatalog. The clear also takes @p world's **queued** installs
    /// (`World::pendingSystems`): systems asked for by a blueprint the outgoing
    /// level spawned belong to content this call is replacing, and draining them
    /// afterwards would install them into the incoming level.
    ///
    /// @param context Named in the error when a name is unknown — the level path.
    /// @return false if any name is unknown, in which case **nothing changed** —
    ///         not the registry, not the queue. A half-installed world runs and
    ///         looks nearly right, which is the failure mode worth avoiding; the
    ///         caller refuses the load. (`world.systemNames` is the exception: it
    ///         records what the file asked for either way, since that is what a
    ///         save round-trips.)
    /// `[[nodiscard]]`: silently discarding the result loads a level that runs
    /// none of its systems. Write the discard down where it is genuinely
    /// meaningless (an empty list).
    ///
    /// Static: it needs nothing of a manager, and a host that keeps a lone
    /// world, such as a dedicated server, installs through it too.
    ///
    /// @param undeclared What becomes of a name this build does not declare. Under
    ///        Skip, `world.systemNames` still records every name the level gave,
    ///        so the editor can show the missing ones and refuse to save.
    [[nodiscard]] static bool ApplySystems(World &world, std::span<const std::string> names,
                                           std::string_view context,
                                           IfUndeclared undeclared = IfUndeclared::Refuse);

    /// @brief Destroys the named world.
    ///
    /// @return false (nothing destroyed) if @p name is unknown, or if it is the
    /// active or the edited world — those roles must be moved to a successor
    /// first, since the app dereferences them unconditionally.
    bool Destroy(std::string_view name);

    [[nodiscard]] World *Find(std::string_view name);
    [[nodiscard]] const World *Find(std::string_view name) const;

    /// @brief The world being rendered and driven by input. Null only before
    /// the app creates its first world.
    [[nodiscard]] World *Active() { return _active; }
    [[nodiscard]] const World *Active() const { return _active; }
    void SetActive(World &world);

    /// @brief The world the editor saves/dirties/undoes into, or null in a game
    /// build. See the class comment for why this is not just Active().
    [[nodiscard]] World *Edited() { return _edited; }
    [[nodiscard]] const World *Edited() const { return _edited; }
    void SetEdited(World &world);

    [[nodiscard]] std::size_t Count() const { return _worlds.size(); }

    /// @brief Whether any resident world is still loading, or still streaming in
    /// the meshes and materials its level names.
    [[nodiscard]] bool AnyStreaming() const;

    /// @brief Calls @p fn(World&) for each resident world in **creation
    /// order** — deterministic, so stepping several worlds is reproducible.
    template <typename F> void ForEach(F &&fn)
    {
        // The guard makes the mutating operations refuse while this is running.
        // The frame loop dispatches game systems from inside a ForEach, and a
        // system calling LoadLevel would erase/append to _worlds under this loop
        // and could destroy the very world whose system is executing. Systems
        // travel through RequestTravel instead; this turns the mistake into an
        // error message rather than a use-after-free.
        ++_iterationDepth;
        struct Unguard
        {
            std::uint32_t &depth;
            ~Unguard() { --depth; }
        } unguard{_iterationDepth};

        for (const std::unique_ptr<World> &world : _worlds)
        {
            fn(*world);
        }
    }
    template <typename F> void ForEach(F &&fn) const
    {
        for (const std::unique_ptr<World> &world : _worlds)
        {
            fn(static_cast<const World &>(*world));
        }
    }

    /// @brief The engine services a world needs to turn a level file into a
    /// running world. Installed once at startup by the app; a headless server
    /// leaves the render-side ones null and gets a scene + physics with no GPU
    /// assets resolved.
    struct Services
    {
        Render::AssetCache *cache = nullptr;
        Runtime::SceneRenderer *renderer = nullptr;
        /// The scheduler async travel loads on. Null → BeginLoadLevel falls back
        /// to a synchronous load (still correct, just hitches).
        Core::JobSystem *jobs = nullptr;

        /// What a starting world's one-shot systems are given, so Begin and
        /// Loaded reach the same things every per-frame phase reaches.
        ///
        /// Null in a host that has none: a dedicated server has no window and so
        /// no input, exactly as it passes null to every other phase. A world
        /// whose manager has no universal event queue does not begin at all —
        /// BeginWorld needs one to build a context, and half a world is worse
        /// than none.
        Core::EventQueue *universalEvents = nullptr;
        Window::InputContext *input = nullptr;
        Window::ActionMap *actions = nullptr;
        Mondrian::Ui *ui = nullptr;
        Audio::SoundOutput *mixer = nullptr;
        PlayerSettings *settings = nullptr;
        Core::AssetStore *assets = nullptr;
        Steam::Services *steam = nullptr;
    };
    /// @brief Installs @p services in place of any before. A background load
    /// needs only `jobs` to begin, so the rest may follow while its worker runs,
    /// before the first PumpPendingLoad or PromotePendingLoad.
    void SetServices(const Services &services) { _services = services; }

    /// @brief Whether worlds start simulating at Begin or wait for Loaded.
    ///
    /// Set from the game config at startup. Applies to every world the manager
    /// starts, so travel behaves the way the boot level did.
    void SetSimulateFrom(SimulateFrom policy) { _simulateFrom = policy; }
    [[nodiscard]] SimulateFrom GetSimulateFrom() const { return _simulateFrom; }

    /// @brief The most physics bodies each world this manager creates holds.
    ///
    /// Set from the game config at startup, before the first world exists:
    /// Jolt sizes a world when it is built, so a world already made keeps its
    /// size.
    void SetMaxPhysicsBodies(uint32_t maxBodies) { _maxPhysicsBodies = maxBodies; }

    /// @brief The installed services. For code that has a World and needs the
    /// engine-wide pieces a load would use — App::SpawnBlueprint resolving a
    /// freshly spawned instance's assets, notably.
    [[nodiscard]] const Services &GetServices() const { return _services; }

    /// @brief **Travel**: loads @p levelPath into a new world, makes it the
    /// active one, and retires the world that was active.
    ///
    /// This is the game-facing "change level" call — the thing a trigger volume
    /// or a match-end handler invokes. It is deliberately not the editor's Open
    /// Level, which changes *what you are editing* and reuses the edited world in
    /// place; travel replaces the world being played.
    ///
    /// What happens to the outgoing world depends on its role. The **edited**
    /// world is never destroyed — it goes Dormant and unsimulated, so Stop can
    /// still restore the level its author was working on with its undo history
    /// intact. Any other outgoing world is destroyed.
    ///
    /// The asset cache is *not* cleared during the load: the outgoing world is
    /// still alive and rendering while the new one is built. Once the swap is
    /// done, SweepAssetCache() below is the moment to reclaim.
    ///
    /// @return the new world, or nullptr if the level did not load — in which
    /// case nothing changed: the half-created world is destroyed and the caller
    /// keeps playing where it was. Call only at a frame safe point, never
    /// between BeginFrame and EndFrame.
    World *LoadLevel(std::string_view levelPath);

    // --- Deferred travel -----------------------------------------------------
    //
    // The game-facing way to change level. LoadLevel itself is a frame-safe-point
    // operation (it resolves GPU assets and destroys worlds), and the thing most
    // likely to want it — a trigger volume, a match-end handler — runs inside the
    // frame loop's iteration over the worlds, which is the one place it must not
    // be called from. So game code *requests*, and the host applies it at a point
    // where both are safe.

    /// @brief Queues a travel to @p levelPath, to be applied by
    /// ProcessTravelRequest() at the host's next frame safe point.
    ///
    /// Safe to call from anywhere, including from inside a system — that is the
    /// point of it. Only the most recent request survives: two systems asking for
    /// different levels in one frame is a game-logic conflict, and taking the last
    /// one keeps it deterministic rather than travelling twice.
    void RequestTravel(std::string_view levelPath);

    /// @brief Whether a travel has been requested and not yet applied.
    [[nodiscard]] bool HasTravelRequest() const { return _travelRequest.has_value(); }

    /// @brief Applies a queued travel, if any, and clears the request.
    ///
    /// Call once per frame from a safe point — never between BeginFrame and
    /// EndFrame, and never from inside ForEach. Does nothing when no request is
    /// pending. @return whatever LoadLevel returned (nullptr on failure or when
    /// nothing was queued).
    World *ProcessTravelRequest();

    /// @brief Moves an entity — and its whole subtree — from one resident world
    /// into another, keeping its component state and rebuilding its transients in
    /// the destination.
    ///
    /// This is the "persistent across travel" set (Unreal's seamless-travel
    /// entities): the player, their inventory. The game marks what travels;
    /// everything else belongs to the level and is left behind. Subtree-aware —
    /// children come with the root. EntityRefs within the moved set remap;
    /// refs pointing outside it null with a warning (Runtime::TransferEntities).
    ///
    /// Transients are rebuilt per destination world: the Jolt body is removed
    /// from @p src's PhysicsWorld and recreated from its Collider in
    /// @p dst's, and MeshRenderer pointers re-resolve against the cache. Needs the
    /// render Services installed (for the mesh re-resolve); without them the
    /// component data still moves and physics rebuilds, but meshes stay
    /// unresolved until something else resolves the destination scene.
    ///
    /// @return the destination handle of @p root, or NullEntity if @p src or
    /// @p dst is unknown to this manager, or @p root is not alive in @p src.
    ECS::Entity MigrateEntity(World &src, World &dst, ECS::Entity root);

    // --- Async travel (S5) ---------------------------------------------------
    //
    // Travel in three moves instead of one, so a heavy level never hitches the
    // running world: begin a background load, let it finish while the current
    // world keeps simulating, then swap when you choose to. The swap is O(1) —
    // all the cost (parsing the file, building the Jolt bodies) was paid on a
    // worker.
    //
    // What is safe off the main thread, and why it is split this way: a Loading
    // world's scene and physics are touched by nobody else (the fixed loop skips
    // it, the renderer never draws it), so deserializing into it and building its
    // Jolt bodies — a *separate* PhysicsSystem from the one being stepped — runs
    // on a worker with no contention. Resolving its GPU assets is NOT thread-safe,
    // so that half waits for the main-thread promotion, after which assets stream
    // in exactly as on any load.

    /// @brief Starts loading @p levelPath into a new Loading world on a worker,
    /// without disturbing the active world. Drive it each frame with
    /// PumpPendingLoad(), poll PendingLoadReady(), then swap with
    /// PromotePendingLoad(). With no jobs service the deserialize runs
    /// synchronously; asset streaming still proceeds across frames.
    ///
    /// @return the Loading world (address stable), or nullptr if a load is
    /// already pending (one at a time) or the world could not be created.
    World *BeginLoadLevel(std::string_view levelPath);

    /// @brief Advances a pending background load: once the worker has
    /// deserialized, this resolves the world's assets and streams them in — on the
    /// main thread, over successive frames — so that "ready" means meshes and
    /// materials are actually resident, not just the scene graph. Call once per
    /// frame at a safe point (it touches the asset cache / GPU). No-op if nothing
    /// is pending or the worker is still running.
    void PumpPendingLoad();

    /// @brief True when a background load is fully ready for an instant
    /// PromotePendingLoad() — deserialized AND its assets streamed in (no pop-in).
    /// False if none is pending or it is still loading/streaming.
    [[nodiscard]] bool PendingLoadReady() const;

    /// @brief Progress of the pending load in [0, 1] — advances as the worker
    /// deserializes, reaching 1.0 when ready. 0 if none is pending. A UI can show
    /// this as a percentage; it is only a rough guide (the asset streaming after
    /// promotion is separate).
    [[nodiscard]] float PendingLoadProgress() const;

    /// @brief What the pending load is doing and how far it has come. Reading,
    /// with nothing done, if none is pending.
    [[nodiscard]] LevelLoadStatus PendingLoadStatus() const;

    /// @brief Whether a background load is in flight or awaiting promotion.
    [[nodiscard]] bool HasPendingLoad() const { return _pending.has_value(); }

    /// @brief The level path of the pending load, or "" if none.
    [[nodiscard]] std::string_view PendingLoadPath() const;

    /// @brief Swaps the finished background world in as active, retiring the
    /// outgoing world (the edited world goes dormant; a play world is destroyed) —
    /// the same swap travel does, but instant. Resolves the new world's GPU assets
    /// first (the half the worker could not do), so streaming pop-in follows
    /// exactly as on a normal load. If the load is not ready yet this blocks
    /// (help-waiting) until it is — the "swap now anyway" path.
    ///
    /// @return the promoted world, or nullptr if none was pending or the load
    /// failed (in which case the half-built world is destroyed and the active
    /// world is untouched). Call only at a frame safe point (it may resolve/free
    /// GPU assets), never between BeginFrame and EndFrame.
    World *PromotePendingLoad();

    /// @brief Abandons a pending load: waits out the worker (there is no
    /// cancellation token yet) and destroys the half-built world. Used by teardown
    /// and by Stop, which must not leave a worker writing into a world it is about
    /// to free.
    void CancelPendingLoad();

    /// @brief Reclaims GPU memory after a travel, when it is safe to.
    ///
    /// "Safe" is narrow and deliberately so: every live world's MeshRenderers
    /// hold raw pointers into the cache, so a Clear is only allowed when at most
    /// one world can still be drawing — one live world, plus at most a dormant
    /// edited world whose bindings are dropped here and rebuilt when it is
    /// restored. Under those conditions this clears the cache and re-resolves
    /// the survivor, which re-imports its assets from disk asynchronously
    /// (expect the same placeholder pop-in as a normal level load). Otherwise it
    /// does nothing and says why at debug level.
    ///
    /// @return true if the sweep ran.
    bool SweepAssetCache();

    /// @brief Destroys every world except @p keep, moving both roles to it first.
    /// Used by Stop, which tears down whatever the play session created.
    /// @return how many worlds were destroyed.
    std::size_t DestroyAllExcept(World &keep);

private:
    // A vector, not a map: worlds number in the handful, so the O(n) name lookup
    // is cheaper than hashing, and creation order gives deterministic iteration.
    // unique_ptr elements keep addresses stable across insert/erase, which the
    // references held by EditHistory and the panels depend on.
    std::vector<std::unique_ptr<World>> _worlds;
    World *_active = nullptr;
    World *_edited = nullptr;
    std::uint32_t _nextId = 1;
    Services _services;
    const Physics::CollisionSource *_collision;

    /// See SetSimulateFrom. Begin by default, which is how every world behaved
    /// before the policy existed.
    SimulateFrom _simulateFrom = SimulateFrom::Begin;

    /// See SetMaxPhysicsBodies.
    uint32_t _maxPhysicsBodies = Physics::kDefaultMaxBodies;

    // Non-zero while a ForEach is walking _worlds; the mutating operations refuse
    // rather than invalidate it. A counter, not a flag, so nested iteration
    // unwinds correctly.
    std::uint32_t _iterationDepth = 0;
    std::optional<std::string> _travelRequest;

    // Logs and returns false when @p what would mutate the world list mid-walk.
    [[nodiscard]] bool RefuseWhileIterating(std::string_view what) const;

    /// How far the worker has come.
    struct WorkerProgress
    {
        std::atomic<float> fraction{0.f};         ///< Of the whole phase, in [0,1].
        std::atomic<bool> buildingPhysics{false}; ///< The file is read, and its bodies are being built.
    };

    // An in-flight or ready-to-promote background load. The worker fills
    // `world`'s scene + physics and returns whether it succeeded; a synchronous
    // fallback (no jobs service) records the same result in `syncResult` with an
    // invalid task. At most one at a time.
    struct PendingLoad
    {
        World *world = nullptr;
        Core::Task<bool> task; ///< Invalid in the sync path.
        std::string path;
        std::optional<bool> syncResult = std::nullopt; ///< Set (only) by the sync fallback.

        // Phase-1 (deserialize) progress, written by the worker, read by the UI
        // thread. shared_ptr so the worker lambda owns a copy (outliving any
        // PendingLoad move) and so the atomics don't make PendingLoad non-movable.
        std::shared_ptr<WorkerProgress> worker = std::make_shared<WorkerProgress>();

        // Phase-2 (asset streaming) state, all main-thread only, advanced by
        // PumpPendingLoad once the worker is done.
        bool workerDone = false;               ///< Worker finished (or sync path); scene now safe to touch.
        bool workerOk = false;                 ///< ...and it succeeded.
        bool resolveStarted = false;           ///< ResolveSceneAssets has kicked off the streams.
        LoadTally assets = {};                 ///< Of the streams, cache-wide.
        bool ready = false;                    ///< Deserialized AND assets resident (or a failed load).
    };
    std::optional<PendingLoad> _pending;

    // Makes @p incoming the active world and retires whoever was active — the
    // edited world goes dormant, any other outgoing world is destroyed. Shared by
    // synchronous LoadLevel and async PromotePendingLoad.
    World *SwapToActive(World &incoming, std::string levelPath);

    // Removes @p world from the store unconditionally (no role checks). Used for
    // half-built worlds that never held a role. Safe to call with a dangling name
    // capture only after any worker touching it has finished.
    void EraseWorld(World &world);
};

/// @brief Resolves the MeshRenderer of every entity in @p entities from @p
/// world's render services — the step that makes freshly created entities
/// *drawable* rather than merely present.
///
/// Serialized and prepared component data holds durable asset **ids**; the draw
/// path reads the transient GPU pointers Runtime::ResolveMeshRendererAssets
/// derives from them. A level load resolves its whole scene at once
/// (RebindSceneAssetsAndPhysics); entities that appear afterwards — a spawn, a
/// migration, a blueprint instance arriving over the wire — have to be resolved
/// as they are created, or they draw nothing at all.
///
/// **A no-op when the world has no manager, or its manager has no cache.** That
/// is the headless case and it is correct rather than merely
/// tolerated: a dedicated server holds the same entities and has no GPU to
/// resolve them onto.
void ResolveEntityAssets(World &world, std::span<const ECS::Entity> entities);

/// @brief Sets how @p world is drawn between its last two fixed steps: at
/// @p alpha while it is @p stepping, exactly where everything stands otherwise.
/// Call once a frame, before propagating.
void BlendWorld(World &world, bool stepping, float alpha);

/// @brief Builds a freshly loaded or restored scene's physics anew, in the order
/// that works: **propagate first, then rebuild**.
///
/// Every body and character starts over — at its Transform, at rest — so
/// nothing simulated before the load or restore carries into it. A restore that
/// revives entities at their old handles would otherwise read as an edit and
/// keep each body's momentum.
///
/// A body is built in world space and a parented entity's Transform is an
/// offset from its parent, so the parent's world matrix has to exist before the
/// body can be placed. World matrices are transient — never serialized — so a
/// freshly loaded or restored scene has none until propagation runs. Doing it the
/// other way round places every parented body at its local pose.
///
/// A loader calls this so a world is handed over with its bodies already built,
/// the async one on its worker.
///
/// @param propagationTick The caller's propagation bookmark, or 0 to recompute
///        every matrix (correct for a scene whose entities were just replaced).
/// @return The scene's change tick after propagating; store it if the caller
///         keeps a bookmark, discard it to simply lose one frame of skipping.
uint64_t BuildSceneBodies(ECS::Scene &scene, Physics::PhysicsWorld &physics, uint64_t propagationTick = 0);

/// @brief Start a world: run its Begin systems, and start its clock unless
/// @p policy says to wait for its assets.
///
/// Does nothing to a world that has already begun, which is what makes it safe
/// at every commit point rather than only the first one to think of it.
///
/// This is where a world stops being merely resident and becomes one that is
/// being run — the distinction the editor depends on, since a level opened for
/// authoring is Active for a whole session and must never run level-start logic
/// over the scene someone is editing.
void BeginWorld(SystemContext ctx, SimulateFrom policy);

/// @brief Settle a world: run its Loaded systems and release its clock, once
/// @p assetsPending says nothing is still streaming.
///
/// Does nothing until the world has begun, and nothing twice. A world that never
/// streams anything — a headless host, a level of primitives — settles on the
/// first call, so both phases land back to back rather than one never arriving.
void SettleWorld(SystemContext ctx, bool assetsPending);

} // namespace Assisi::App
