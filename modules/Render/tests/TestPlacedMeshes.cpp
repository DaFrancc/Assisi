/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <doctest/doctest.h>

#include <Assisi/Geometry/MeshData.hpp>
#include <Assisi/Geometry/PlacementList.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/Impostor.hpp>
#include <Assisi/Render/MeshBuffer.hpp>
#include <Assisi/Render/PlacedMeshes.hpp>
#include <Assisi/Render/Sway.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Geometry = Assisi::Geometry;
namespace Render = Assisi::Render;

namespace
{

constexpr uint32_t kBark = 11u;
constexpr uint32_t kLeaves = 12u;
constexpr float kRadius = 2.f;

Geometry::SubMesh SubMeshOf(uint32_t firstIndex, uint32_t indexCount, uint32_t slot)
{
    Geometry::SubMesh submesh;
    submesh.IndexOffset = firstIndex;
    submesh.IndexCount = indexCount;
    submesh.MaterialSlot = slot;
    return submesh;
}

/// Two levels: trunk and leaves up close, one submesh of trunk far away.
/// @p windy says how the wind moves it.
Render::MeshBuffer TreeMesh(uint32_t id, bool windy = false)
{
    Geometry::MeshData data;
    data.Wind.resize(windy ? 1u : 0u);
    data.SubMeshes = {SubMeshOf(0u, 30u, 0u), SubMeshOf(30u, 60u, 1u), SubMeshOf(90u, 6u, 0u)};
    data.Lods = {Geometry::LodRange{.FirstSubMesh = 0u, .SubMeshCount = 2u, .ScreenSizeThreshold = 0.5f},
                 Geometry::LodRange{.FirstSubMesh = 2u, .SubMeshCount = 1u, .ScreenSizeThreshold = 0.f}};
    data.LocalBounds = Geometry::BoundingSphere{glm::vec3(0.f), kRadius};
    data.LocalAabb = Geometry::Aabb{glm::vec3(-kRadius), glm::vec3(kRadius)};
    Render::MeshBuffer mesh;
    mesh.KeepWithoutGpu(std::move(data));
    mesh.SetId(id);
    mesh.SetLocalBounds(Geometry::BoundingSphere{glm::vec3(0.f), kRadius},
                        Geometry::Aabb{glm::vec3(-kRadius), glm::vec3(kRadius)});
    return mesh;
}

Render::PlacedModel ModelOf(const Render::MeshBuffer &mesh, bool castsShadows = true)
{
    return Render::PlacedModel{.materials = {Render::EncodeCullMaterial(kBark, Render::MeshPipeline::Opaque),
                                             Render::EncodeCullMaterial(kLeaves,
                                                                        Render::MeshPipeline::MaskDoubleSided)},
                               .mesh = &mesh,
                               .castsShadows = castsShadows};
}

/// @p kinds.size() kinds, with a placement at each of @p positions, whose kinds
/// go round in turn.
std::shared_ptr<const Geometry::PlacementList> ListOf(std::vector<std::string> kinds,
                                                      std::span<const glm::vec3> positions)
{
    std::vector<Geometry::Placement> placements;
    for (const glm::vec3 &position : positions)
    {
        placements.push_back(Geometry::Placement{
            .position = position, .kind = static_cast<uint32_t>(placements.size() % kinds.size())});
    }
    return std::make_shared<const Geometry::PlacementList>(
        Geometry::MakePlacementList(std::move(kinds), std::move(placements)).value());
}

/// Looking north from @p eye, over a kilometre.
Render::PlacedView Camera(glm::dvec3 origin)
{
    constexpr float kFovY = 1.f;
    constexpr float kNear = 0.1f;
    constexpr float kFar = 1000.f;
    const glm::mat4 projection = glm::perspective(kFovY, 1.f, kNear, kFar);
    return Render::PlacedView{.origin = origin,
                              .frustum = Render::Frustum::FromViewProjection(projection),
                              .tanHalfFovY = glm::tan(0.5f * kFovY)};
}

} // namespace

TEST_CASE("Each submesh of each level is one command, in pipeline order")
{
    const Render::MeshBuffer mesh = TreeMesh(1u);
    const std::array<glm::vec3, 1> positions{glm::vec3(0.f)};
    Render::PlacedFrame frame;
    frame.bodies.push_back(Render::PlacedBody{.list = ListOf({"pine"}, positions), .models = {ModelOf(mesh)}});

    Render::PlacedTables tables;
    tables.Build(frame);

    REQUIRE(tables.Draws().size() == 5u);
    CHECK(tables.DrawCounts() == std::array<uint32_t, Render::kMeshPipelineCount>{2u, 0u, 2u, 1u});
    CHECK(tables.Draws()[0].args.indexCount == 30u);
    CHECK(tables.Draws()[1].args.indexCount == 6u);
    CHECK(tables.Draws()[4].args.indexCount == 60u);

    REQUIRE(tables.Levels().size() == 2u);
    CHECK(tables.Levels()[0].batchCount == 2u);
    CHECK(tables.Levels()[1].batchCount == 1u);
    const Render::GpuPlacedBatch &leaves = tables.Batches()[tables.Levels()[0].firstBatch + 1u];
    CHECK(leaves.material == kLeaves);
    CHECK(leaves.command == 4u);
}

TEST_CASE("A solid submesh has a second command for copies that are fading, and a cutout needs none")
{
    const Render::MeshBuffer mesh = TreeMesh(1u);
    const std::array<glm::vec3, 1> positions{glm::vec3(0.f)};
    Render::PlacedFrame frame;
    frame.bodies.push_back(Render::PlacedBody{.list = ListOf({"pine"}, positions), .models = {ModelOf(mesh)}});
    Render::PlacedTables tables;
    tables.Build(frame);

    const Render::GpuPlacedBatch &trunk = tables.Batches()[tables.Levels()[0].firstBatch];
    const Render::GpuPlacedBatch &leaves = tables.Batches()[tables.Levels()[0].firstBatch + 1u];
    CHECK(trunk.command != trunk.fadingCommand);
    const Render::PlacedTables::Draw &whole = tables.Draws()[trunk.command];
    const Render::PlacedTables::Draw &fading = tables.Draws()[trunk.fadingCommand];
    CHECK(whole.block == static_cast<uint32_t>(Render::MeshPipeline::Opaque));
    // Where its dots are cut as a cutout's holes are.
    CHECK(fading.block == static_cast<uint32_t>(Render::MeshPipeline::Mask));
    CHECK(whole.args.firstIndex == fading.args.firstIndex);
    CHECK(whole.args.indexCount == fading.args.indexCount);
    CHECK(leaves.command == leaves.fadingCommand);
}

TEST_CASE("A slot with no material, and a kind with no model, draw nothing")
{
    const Render::MeshBuffer mesh = TreeMesh(1u);
    Render::PlacedModel bare = ModelOf(mesh);
    bare.materials[1] = Render::kNoMaterial;
    const std::array<glm::vec3, 2> positions{glm::vec3(1.f), glm::vec3(2.f)};
    Render::PlacedFrame frame;
    frame.bodies.push_back(Render::PlacedBody{.list = ListOf({"pine", "unknown"}, positions), .models = {bare}});

    Render::PlacedTables tables;
    tables.Build(frame);

    // The trunk at each level, whole and fading.
    CHECK(tables.Draws().size() == 4u);
    REQUIRE(tables.Kinds().size() == 2u);
    CHECK(tables.Kinds()[1].levelCount == 0u);
    REQUIRE(tables.KindCounts().size() == 1u);
    CHECK(tables.KindCounts()[0].count == 1u);
}

TEST_CASE("A copy's position is kept from its square's corner")
{
    const Render::MeshBuffer mesh = TreeMesh(1u);
    const std::array<glm::vec3, 1> positions{glm::vec3(3001.25f, 7.f, -2999.5f)};
    Render::PlacedFrame frame;
    frame.bodies.push_back(Render::PlacedBody{.list = ListOf({"pine"}, positions), .models = {ModelOf(mesh)}});

    Render::PlacedTables tables;
    tables.Build(frame);

    REQUIRE(tables.Squares().size() == 1u);
    const glm::vec2 corner = tables.Squares()[0].corner;
    const glm::vec3 kept = tables.Placements()[0].position;
    CHECK(kept.x >= 0.f);
    CHECK(kept.x < Geometry::kPlacementSquareSize);
    CHECK(kept.z >= 0.f);
    CHECK(kept.z < Geometry::kPlacementSquareSize);
    CHECK(kept.x + corner.x == doctest::Approx(positions[0].x));
    CHECK(kept.y == doctest::Approx(positions[0].y));
    CHECK(kept.z + corner.y == doctest::Approx(positions[0].z));
    // The box is around the whole copy, not only the point it stands on.
    CHECK(tables.Squares()[0].box.min.x == doctest::Approx(kept.x - kRadius));
    CHECK(tables.Squares()[0].box.max.y == doctest::Approx(kept.y + kRadius));
}

TEST_CASE("Hiding a copy changes that copy, and nothing is sent again")
{
    const Render::MeshBuffer mesh = TreeMesh(1u);
    const std::array<glm::vec3, 3> positions{glm::vec3(100.f, 0.f, 0.f), glm::vec3(0.f), glm::vec3(5.f)};
    Render::PlacedFrame frame;
    frame.bodies.push_back(Render::PlacedBody{.list = ListOf({"pine"}, positions), .models = {ModelOf(mesh)}});
    Render::PlacedTables tables;
    tables.Build(frame);
    CHECK(tables.UpdateHidden(frame).empty());

    // Out of order, one listed twice, and one no placement has.
    const std::vector<uint32_t> hidden{900u, 0u, 0u};
    frame.bodies[0].hidden = hidden;
    CHECK(tables.Describe(frame));
    const std::span<const Render::PlacedToggle> away = tables.UpdateHidden(frame);
    REQUIRE(away.size() == 1u);
    CHECK(tables.Placements()[away[0].placement].hidden == 1u);
    CHECK(tables.BoundsOf(away[0]).center.x == doctest::Approx(100.f));
    CHECK(tables.UpdateHidden(frame).empty());

    frame.bodies[0].hidden = {};
    const std::span<const Render::PlacedToggle> back = tables.UpdateHidden(frame);
    REQUIRE(back.size() == 1u);
    CHECK(tables.Placements()[back[0].placement].hidden == 0u);
}

TEST_CASE("Tables built while a copy is hidden start with it hidden")
{
    const Render::MeshBuffer mesh = TreeMesh(1u);
    const std::array<glm::vec3, 2> positions{glm::vec3(1.f), glm::vec3(2.f)};
    const std::vector<uint32_t> hidden{1u};
    Render::PlacedFrame frame;
    frame.bodies.push_back(
        Render::PlacedBody{.list = ListOf({"pine"}, positions), .models = {ModelOf(mesh)}, .hidden = hidden});
    Render::PlacedTables tables;
    tables.Build(frame);
    CHECK(tables.Placements()[0].hidden == 0u);
    CHECK(tables.Placements()[1].hidden == 1u);
    CHECK(tables.UpdateHidden(frame).empty());
}

TEST_CASE("A changed list, mesh or material is not described by the old tables")
{
    const Render::MeshBuffer mesh = TreeMesh(1u);
    const Render::MeshBuffer other = TreeMesh(2u);
    const std::array<glm::vec3, 1> positions{glm::vec3(0.f)};
    Render::PlacedFrame frame;
    frame.bodies.push_back(Render::PlacedBody{.list = ListOf({"pine"}, positions), .models = {ModelOf(mesh)}});
    Render::PlacedTables tables;
    CHECK_FALSE(tables.Describe(frame));
    tables.Build(frame);
    CHECK(tables.Describe(frame));

    Render::PlacedFrame moved = frame;
    moved.bodies[0].origin = glm::dvec3(10.0);
    CHECK(tables.Describe(moved));

    Render::PlacedFrame remeshed = frame;
    remeshed.bodies[0].models = {ModelOf(other)};
    CHECK_FALSE(tables.Describe(remeshed));

    Render::PlacedFrame repainted = frame;
    repainted.bodies[0].models[0].materials[0] = Render::kNoMaterial;
    CHECK_FALSE(tables.Describe(repainted));

    Render::PlacedFrame stiller = frame;
    stiller.bodies[0].models[0].sway = 0.5f;
    CHECK_FALSE(tables.Describe(stiller));

    Render::PlacedFrame relisted = frame;
    relisted.bodies[0].list = ListOf({"pine"}, positions);
    CHECK_FALSE(tables.Describe(relisted));

    CHECK_FALSE(tables.Describe(Render::PlacedFrame{}));
}

TEST_CASE("A view gets the squares it reaches, with room for every copy at the levels it could draw at")
{
    const Render::MeshBuffer mesh = TreeMesh(1u);
    // Seventy ahead of the camera in one square, and one a long way behind it.
    std::vector<glm::vec3> positions(70u, glm::vec3(1.f, 0.f, -200.f));
    positions.emplace_back(0.f, 0.f, 500.f);
    Render::PlacedFrame frame;
    frame.bodies.push_back(Render::PlacedBody{.list = ListOf({"pine"}, positions), .models = {ModelOf(mesh)}});
    Render::PlacedTables tables;
    tables.Build(frame);

    Render::PlacedPlan plan;
    const std::array<Render::PlacedView, 1> views{Camera(glm::dvec3(0.0))};
    Render::PlanPlacedViews(tables, frame, views, plan);

    REQUIRE(plan.runs.size() == 2u);
    CHECK(plan.runs[0].placementCount == Render::kPlacedRunLength);
    CHECK(plan.runs[1].placementCount == 70u - Render::kPlacedRunLength);
    CHECK(plan.runs[1].firstPlacement == plan.runs[0].firstPlacement + Render::kPlacedRunLength);
    REQUIRE(plan.commands.size() == 5u);
    // All of them are far enough away to draw the coarser level, whose one
    // command is the second.
    CHECK(plan.commands[1].firstInstance == 0u);
    CHECK(plan.commands[2].firstInstance == 70u);
    CHECK(plan.instances == 70u);
    CHECK(plan.commands[0].instanceCount == 0u);
}

TEST_CASE("A square near enough for two levels has room for its copies at both")
{
    const Render::MeshBuffer mesh = TreeMesh(1u);
    const std::array<glm::vec3, 2> positions{glm::vec3(1.f, 0.f, -4.f), glm::vec3(1.f, 0.f, -60.f)};
    Render::PlacedFrame frame;
    frame.bodies.push_back(Render::PlacedBody{.list = ListOf({"pine"}, positions), .models = {ModelOf(mesh)}});
    Render::PlacedTables tables;
    tables.Build(frame);

    Render::PlacedPlan plan;
    Render::PlacedView view = Camera(glm::dvec3(0.0));
    const std::span<const Render::PlacedView> views(&view, 1u);
    Render::PlanPlacedViews(tables, frame, views, plan);
    CHECK(plan.instances == 6u);

    // Told which level to draw, it needs room for that one only.
    view.namedLevel = 1u;
    Render::PlanPlacedViews(tables, frame, views, plan);
    CHECK(plan.instances == 2u);
    view.namedLevel = 0u;
    Render::PlanPlacedViews(tables, frame, views, plan);
    CHECK(plan.instances == 4u);
}

TEST_CASE("A sun shadow view has room for a level coarser than on screen, and leaves need only that one")
{
    const Render::MeshBuffer mesh = TreeMesh(1u);
    Render::PlacedModel rock = ModelOf(mesh);
    rock.materials[1] = rock.materials[0];
    const std::array<glm::vec3, 1> positions{glm::vec3(1.f, 0.f, -4.f)};
    Render::PlacedFrame frame;
    frame.bodies.push_back(Render::PlacedBody{.list = ListOf({"rock"}, positions), .models = {rock}});
    Render::PlacedTables tables;
    tables.Build(frame);

    Render::PlacedPlan plan;
    Render::PlacedView view = Camera(glm::dvec3(0.0));
    const std::span<const Render::PlacedView> views(&view, 1u);
    Render::PlanPlacedViews(tables, frame, views, plan);
    CHECK(plan.instances == 2u);
    view.shadowExtent = 100.f;
    Render::PlanPlacedViews(tables, frame, views, plan);
    CHECK(plan.instances == 3u);

    frame.bodies[0].models = {ModelOf(mesh)};
    tables.Build(frame);
    CHECK(tables.Kinds()[0].traits.Has(Render::PlacedKindTrait::Cutout));
    Render::PlanPlacedViews(tables, frame, views, plan);
    CHECK(plan.instances == 1u);
}

TEST_CASE("A map that is kept has room for the levels its copies will need as the camera comes closer")
{
    const Render::MeshBuffer mesh = TreeMesh(1u);
    const std::array<glm::vec3, 1> positions{glm::vec3(1.f, 0.f, -60.f)};
    Render::PlacedFrame frame;
    frame.bodies.push_back(Render::PlacedBody{.list = ListOf({"pine"}, positions), .models = {ModelOf(mesh)}});
    Render::PlacedTables tables;
    tables.Build(frame);

    // The far level is one instance and the near one two, trunk and leaves.
    Render::PlacedPlan plan;
    Render::PlacedView view = Camera(glm::dvec3(0.0));
    const std::span<const Render::PlacedView> views(&view, 1u);
    Render::PlanPlacedViews(tables, frame, views, plan);
    CHECK(plan.instances == 1u);
    CHECK(plan.views[0].kept == glm::vec4(0.f));

    view.cameraMoves = 1000.f;
    Render::PlanPlacedViews(tables, frame, views, plan);
    CHECK(plan.instances == 2u);
    CHECK(plan.views[0].kept.x == 1000.f);

    // The map is not read near the camera, so the far level will do.
    view.readFrom = 55.f;
    Render::PlanPlacedViews(tables, frame, views, plan);
    CHECK(plan.instances == 1u);
    CHECK(plan.views[0].kept.y == 55.f);
}

/// Of TreeMesh, with a card of its own mesh id.
Render::Impostor ImpostorOf(uint32_t cardId)
{
    Render::Impostor impostor;
    impostor.card.KeepWithoutGpu(Render::MakeImpostorCard(Geometry::BoundingSphere{glm::vec3(0.f), kRadius}, {}, 1.f));
    impostor.card.SetId(cardId);
    return impostor;
}

TEST_CASE("An impostor is one more level, drawn after every mesh")
{
    const Render::MeshBuffer mesh = TreeMesh(1u);
    const Render::Impostor impostor = ImpostorOf(7u);
    const std::array<glm::vec3, 1> positions{glm::vec3(0.f)};
    Render::PlacedFrame frame;
    frame.bodies.push_back(Render::PlacedBody{.list = ListOf({"pine"}, positions), .models = {ModelOf(mesh)}});
    Render::PlacedTables tables;
    tables.Build(frame);
    CHECK(tables.ImpostorDraws() == 0u);
    CHECK_FALSE(tables.Kinds()[0].traits.Has(Render::PlacedKindTrait::Impostor));

    // The photos arrive a while after the mesh, and the tables have to notice.
    frame.bodies[0].models[0].impostor = &impostor;
    CHECK_FALSE(tables.Describe(frame));
    tables.Build(frame);
    CHECK(tables.Describe(frame));
    CHECK(tables.ImpostorDraws() == 1u);
    CHECK(tables.DrawCounts() == std::array<uint32_t, Render::kMeshPipelineCount>{2u, 0u, 2u, 1u});
    CHECK(tables.Kinds()[0].traits.Has(Render::PlacedKindTrait::Impostor));
    CHECK(tables.Kinds()[0].levelCount == 2u);
    REQUIRE(tables.Levels().size() == 3u);
    REQUIRE(tables.Draws().size() == 6u);
    CHECK(tables.Draws()[5].block == Render::PlacedTables::kImpostorBlock);
    const Render::GpuPlacedBatch &card = tables.Batches()[tables.Levels()[2].firstBatch];
    CHECK(card.command == 5u);
    CHECK(card.fadingCommand == 5u);

    // Taken again, after a material was edited.
    const Render::Impostor again = ImpostorOf(8u);
    frame.bodies[0].models[0].impostor = &again;
    CHECK_FALSE(tables.Describe(frame));
}

TEST_CASE("Room for impostors is kept only where a copy can be small enough")
{
    const Render::MeshBuffer mesh = TreeMesh(1u);
    const Render::Impostor impostor = ImpostorOf(7u);
    Render::PlacedView view = Camera(glm::dvec3(0.0));
    view.impostorsUnder = 0.1f;
    // A copy is this share of the screen's height at this distance.
    const float edge = kRadius / (view.impostorsUnder * view.tanHalfFovY);
    // The instances kept for the whole view, with one copy @p away metres off.
    const auto roomAt = [&](float away, const Render::PlacedView &seen)
    {
        const std::array<glm::vec3, 1> positions{glm::vec3(0.f, 0.f, -away)};
        Render::PlacedFrame frame;
        Render::PlacedModel model = ModelOf(mesh);
        model.impostor = &impostor;
        frame.bodies.push_back(Render::PlacedBody{.list = ListOf({"pine"}, positions), .models = {model}});
        Render::PlacedTables tables;
        tables.Build(frame);
        Render::PlacedPlan plan;
        Render::PlanPlacedViews(tables, frame, std::span<const Render::PlacedView>(&seen, 1u), plan);
        return plan.levelTotals;
    };
    using Totals = std::vector<uint32_t>;
    CHECK(roomAt(0.5f * edge, view) == Totals{0u, 1u, 0u});
    CHECK(roomAt(2.f * edge, view) == Totals{0u, 0u, 1u});
    // A hair to either side of the switch, the shader may find it either.
    CHECK(roomAt(0.995f * edge, view) == Totals{0u, 1u, 1u});
    CHECK(roomAt(1.005f * edge, view) == Totals{0u, 1u, 1u});

    // A view that shows none, such as a lamp's shadow map.
    Render::PlacedView without = view;
    without.impostorsUnder = 0.f;
    CHECK(roomAt(2.f * edge, without) == Totals{0u, 1u, 0u});

    // A mesh's shadow is a mesh's however coarse, never its impostor's.
    Render::PlacedView shadow = view;
    shadow.shadowExtent = 1000.f;
    CHECK(roomAt(0.5f * edge, shadow) == Totals{0u, 1u, 0u});
    CHECK(roomAt(2.f * edge, shadow) == Totals{0u, 0u, 1u});

    // Every copy at a level somebody asked for is a mesh.
    Render::PlacedView named = view;
    named.namedLevel = 5u;
    CHECK(roomAt(2.f * edge, named) == Totals{0u, 1u, 0u});
}

TEST_CASE("Room for copies that are fading is kept only where one can be near a change")
{
    const Render::MeshBuffer mesh = TreeMesh(1u);
    const Render::Impostor impostor = ImpostorOf(7u);
    Render::PlacedView view = Camera(glm::dvec3(0.0));
    view.impostorsUnder = 0.1f;
    view.fadeStretch = 0.5f;
    const float edge = kRadius / (view.impostorsUnder * view.tanHalfFovY);
    // The copy's trunk on its way out, and everything there is room for.
    struct Room
    {
        std::vector<uint32_t> levels;
        std::vector<uint32_t> fading;
        uint32_t instances = 0u;
    };
    const auto roomAt = [&](float away, const Render::PlacedView &seen, const Render::Impostor *card)
    {
        const std::array<glm::vec3, 1> positions{glm::vec3(0.f, 0.f, -away)};
        Render::PlacedFrame frame;
        Render::PlacedModel model = ModelOf(mesh);
        model.impostor = card;
        frame.bodies.push_back(Render::PlacedBody{.list = ListOf({"pine"}, positions), .models = {model}});
        Render::PlacedTables tables;
        tables.Build(frame);
        Render::PlacedPlan plan;
        Render::PlanPlacedViews(tables, frame, std::span<const Render::PlacedView>(&seen, 1u), plan);
        return Room{plan.levelTotals, plan.fadingTotals, plan.instances};
    };
    using Totals = std::vector<uint32_t>;

    // Half as large again as at the change is two thirds of the way there.
    const Room fading = roomAt(0.75f * edge, view, &impostor);
    CHECK(fading.levels == Totals{0u, 1u, 1u});
    CHECK(fading.fading == Totals{0u, 1u, 1u});
    // The trunk whole, the trunk fading, and the card.
    CHECK(fading.instances == 3u);

    const Room before = roomAt(0.55f * edge, view, &impostor);
    CHECK(before.levels == Totals{0u, 1u, 0u});
    CHECK(before.fading == Totals{0u, 0u, 0u});
    CHECK(before.instances == 1u);
    const Room after = roomAt(1.2f * edge, view, &impostor);
    CHECK(after.levels == Totals{0u, 0u, 1u});
    CHECK(after.instances == 1u);

    // Between two levels of the mesh, whose first goes down to half the screen.
    const float half = kRadius / (0.5f * view.tanHalfFovY);
    const Room levels = roomAt(0.8f * half, view, nullptr);
    CHECK(levels.levels == Totals{1u, 1u});
    CHECK(levels.fading == Totals{1u, 1u});

    // Changing in one step, as shadow maps do.
    Render::PlacedView step = view;
    step.fadeStretch = 0.f;
    CHECK(roomAt(0.75f * edge, step, &impostor).levels == Totals{0u, 1u, 0u});
    CHECK(roomAt(0.75f * edge, step, &impostor).instances == 1u);
}

TEST_CASE("A default frustum leaves nothing out")
{
    const Render::MeshBuffer mesh = TreeMesh(1u);
    const std::array<glm::vec3, 2> positions{glm::vec3(0.f, 0.f, -100.f), glm::vec3(0.f, 0.f, 500.f)};
    Render::PlacedFrame frame;
    frame.bodies.push_back(Render::PlacedBody{.list = ListOf({"pine"}, positions), .models = {ModelOf(mesh)}});
    Render::PlacedTables tables;
    tables.Build(frame);

    Render::PlacedPlan plan;
    Render::PlacedView view = Camera(glm::dvec3(0.0));
    view.frustum = Render::Frustum{};
    Render::PlanPlacedViews(tables, frame, std::span<const Render::PlacedView>(&view, 1u), plan);
    CHECK(plan.runs.size() == 2u);
}

TEST_CASE("Views share one plan, each with its own commands and instances")
{
    const Render::MeshBuffer mesh = TreeMesh(1u);
    const Render::MeshBuffer shadeless = TreeMesh(2u);
    const std::array<glm::vec3, 4> positions{glm::vec3(1.f, 0.f, -20.f), glm::vec3(2.f, 0.f, -20.f),
                                             glm::vec3(3.f, 0.f, -20.f), glm::vec3(4.f, 0.f, -20.f)};
    Render::PlacedFrame frame;
    frame.bodies.push_back(Render::PlacedBody{.list = ListOf({"pine", "fern"}, positions),
                                              .models = {ModelOf(mesh), ModelOf(shadeless, false)}});
    Render::PlacedTables tables;
    tables.Build(frame);

    std::array<Render::PlacedView, 2> views{Camera(glm::dvec3(0.0)), Camera(glm::dvec3(0.0))};
    views[1].castersOnly = true;
    Render::PlacedPlan plan;
    Render::PlanPlacedViews(tables, frame, views, plan);

    CHECK(plan.runs.size() == 2u);
    CHECK(plan.views[1].firstCommand == tables.Draws().size());
    CHECK(plan.commands.size() == 2u * tables.Draws().size());
    // Two of each kind, all at the coarser level; the ferns cast nothing.
    CHECK(plan.instances == 4u + 2u);
}

TEST_CASE("A list far from the world's origin keeps its copies' places")
{
    const Render::MeshBuffer mesh = TreeMesh(1u);
    const std::array<glm::vec3, 1> positions{glm::vec3(10.5f, 0.f, 20.25f)};
    constexpr double kFar = 3.0e7;
    Render::PlacedFrame frame;
    frame.bodies.push_back(Render::PlacedBody{.origin = glm::dvec3(kFar, 0.0, 0.0),
                                              .list = ListOf({"pine"}, positions),
                                              .models = {ModelOf(mesh)}});
    Render::PlacedTables tables;
    tables.Build(frame);

    Render::PlacedView view = Camera(glm::dvec3(kFar + 0.25, 0.0, 60.0));
    Render::PlacedPlan plan;
    Render::PlanPlacedViews(tables, frame, std::span<const Render::PlacedView>(&view, 1u), plan);
    REQUIRE(plan.runs.size() == 1u);
    CHECK(plan.runs[0].corner.x + tables.Placements()[0].position.x == doctest::Approx(10.25f));
    CHECK(plan.runs[0].corner.z + tables.Placements()[0].position.z == doctest::Approx(-39.75f));
}

TEST_CASE("The wind moves only the kinds whose mesh says how, as far as their model says")
{
    const Render::MeshBuffer tree = TreeMesh(1u, true);
    const Render::MeshBuffer rock = TreeMesh(2u);
    const std::array<glm::vec3, 2> positions{glm::vec3(0.f), glm::vec3(3.f, 0.f, 0.f)};
    Render::PlacedFrame frame;
    frame.bodies.push_back(
        Render::PlacedBody{.list = ListOf({"pine", "rock"}, positions), .models = {ModelOf(tree), ModelOf(rock)}});
    frame.bodies[0].models[0].sway = 1.5f;
    Render::PlacedTables tables;
    tables.Build(frame);

    CHECK(tables.Kinds()[0].aabbMax.w == 1.5f);
    CHECK(tables.Kinds()[1].aabbMax.w == 0.f);
}

TEST_CASE("A square is as wide as the wind can carry its copies, and no wider for ones it cannot move")
{
    const Render::MeshBuffer tree = TreeMesh(1u, true);
    const Render::MeshBuffer rock = TreeMesh(2u);
    const std::array<glm::vec3, 1> positions{glm::vec3(5.f, 0.f, 5.f)};
    for (const Render::MeshBuffer *const mesh : {&tree, &rock})
    {
        Render::PlacedFrame frame;
        frame.bodies.push_back(Render::PlacedBody{.list = ListOf({"kind"}, positions), .models = {ModelOf(*mesh)}});
        Render::PlacedTables tables;
        tables.Build(frame);
        REQUIRE(tables.Squares().size() == 1u);
        const Geometry::Aabb &box = tables.Squares()[0].box;
        const float across = mesh->HasWind() ? kRadius + Render::MaxSwayReach(kRadius, 1.f) : kRadius;
        CHECK(box.max.x - box.min.x == doctest::Approx(2.f * across));
    }
}

TEST_CASE("The camera's view carries the wind to the graphics card, and a shadow map's copies stand still")
{
    const Render::MeshBuffer mesh = TreeMesh(1u, true);
    const std::array<glm::vec3, 1> positions{glm::vec3(0.f, 0.f, -20.f)};
    Render::PlacedFrame frame;
    frame.bodies.push_back(Render::PlacedBody{.list = ListOf({"pine"}, positions), .models = {ModelOf(mesh)}});
    Render::PlacedTables tables;
    tables.Build(frame);

    const Render::SwayView wind = Render::MakeSwayView(Render::Gusts{.speed = 8.f, .gustFactor = 1.5f},
                                                       Render::SwaySettings{.radius = 90.f}, glm::dvec3(0.0), 12.0);
    std::array<Render::PlacedView, 2> views{Camera(glm::dvec3(0.0)), Camera(glm::dvec3(0.0))};
    views[0].sway = &wind;
    Render::PlacedPlan plan;
    Render::PlanPlacedViews(tables, frame, views, plan);

    REQUIRE(plan.views.size() == 2u);
    CHECK(plan.views[0].sway.x == 90.f);
    CHECK(plan.views[0].gusts.wind == wind.gusts.wind);
    CHECK(plan.views[0].gusts.cell == wind.gusts.cell);
    CHECK(plan.views[1].sway.x == 0.f);
}
