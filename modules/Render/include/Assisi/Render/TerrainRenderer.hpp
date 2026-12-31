/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file TerrainRenderer.hpp
/// @brief Ground from a heightmap on the GPU: its depth, its lit surface, and
/// its shadow in the sun's cascades.
///
/// Each heightmap placed in the level is one texture, uploaded the first frame
/// it is placed and freed the first it is not. The patches TerrainGrid picks
/// are drawn as instances of one index buffer with no vertices: terrain.vert
/// reads each vertex's height from the texture.

#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/GroundCache.hpp>
#include <Assisi/Render/RenderFrame.hpp>
#include <Assisi/Render/ShadowDepthRenderer.hpp>
#include <Assisi/Render/TerrainGrid.hpp>
#include <Assisi/Render/TerrainPainter.hpp>

#include <nvrhi/nvrhi.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace Assisi::Core
{
class TaskGroup;
} // namespace Assisi::Core

namespace Assisi::Render
{

/// @brief How much longer than wide a pixel's footprint on the ground may be
/// before the picture of far ground blurs across it.
inline constexpr float kTerrainAnisotropy = 4.0f;

/// @brief The share of a level's range by whose end its patches have wholly
/// become the coarser level. The walk measures in double and the shader in
/// float, and a patch that finished a rounding error late would leave a crack.
inline constexpr float kTerrainMorphEnd = 0.999f;

/// @brief terrain/ground.glsl's Terrain, field for field.
struct TerrainConstants
{
    glm::ivec4 eye{0};
    glm::vec4 grid{0.0f};
    glm::vec4 heights{0.0f};
    glm::vec4 texturing{0.0f};
    glm::vec4 shadow{0.0f};
    glm::vec4 cover{0.0f};
    glm::vec4 kept{0.0f};
};

/// @brief What @p body is drawn with, seen from @p frame's camera and with
/// shadow maps measured from @p shadowOrigin.
[[nodiscard]] TerrainConstants MakeTerrainConstants(const TerrainBody &body, const TerrainFrame &frame,
                                                    glm::dvec3 shadowOrigin);

/// @brief The next mip of a square of @p heights, @p size along each side:
/// half as many each way, rounded down, each the average of the ground it
/// covers.
///
/// Heights halve from an odd count, so each one covers a little more than two:
/// the weights say how much of three.
/// @pre @p size is at least two.
[[nodiscard]] std::vector<uint16_t> HalveHeights(std::span<const uint16_t> heights, uint32_t size);

class TerrainRenderer
{
public:
    struct InitParams
    {
        nvrhi::IDevice *device = nullptr;
        /// The mesh pass's set-0 layout (MeshPass::FrameBindingLayout).
        nvrhi::IBindingLayout *frameLayout = nullptr;
        /// The asset cache's material textures.
        nvrhi::IBindingLayout *bindlessLayout = nullptr;
        nvrhi::IDescriptorTable *bindlessTable = nullptr;
        nvrhi::IBuffer *materialTable = nullptr;
        std::string vertexSpvPath;
        std::string depthVertexSpvPath;
        std::string shadowVertexSpvPath;
        std::string pixelSpvPath;
        /// The same, for patches wholly drawn from kept ground.
        std::string keptPixelSpvPath;
        std::string pictureSpvPath;
        std::string pictureMipSpvPath;
        std::string cacheSpvPath;
    };

    /// @brief The bias a shadow map's own pipelines draw with.
    struct ShadowBias
    {
        float slope = 0.0f;
        float slopeClamp = 0.0f;
        bool operator==(const ShadowBias &) const = default;
    };

    /// @brief Loads the shaders. Allocates no texture: those come with the
    /// first heightmap placed.
    [[nodiscard]] bool Initialize(const InitParams &params);

    /// @brief Builds the pipelines that draw into the scene target, as tasks of
    /// @p tasks, again whenever it changes format or sample count. Once those
    /// have been waited for, IsValid() says whether all were built.
    /// @pre Initialize() returned true.
    void RebuildPipelines(const nvrhi::FramebufferInfo &framebufferInfo, Core::TaskGroup &tasks);

    [[nodiscard]] bool IsValid() const
    {
        return _depthPipeline != nullptr && _litPipeline != nullptr && _keptPipeline != nullptr;
    }

    /// @brief Uploads what the frame's draws read: the textures of a new
    /// heightmap or ground map, where each terrain is and the patches in view.
    /// Paints a terrain's picture when it is new or its materials changed.
    /// Frees the textures of all that @p frame no longer holds.
    void Prepare(nvrhi::ICommandList *commandList, const TerrainFrame &frame, glm::dvec3 shadowOrigin);

    /// @brief Draws the ground's depth into @p target.
    /// @pre Prepare this frame, with the same @p frame.
    void DrawDepth(const RenderFrame &target, const TerrainFrame &frame, nvrhi::IBindingSet *frameBindings);

    /// @brief Shades the ground DrawDepth left nearest.
    void DrawLit(const RenderFrame &target, const TerrainFrame &frame, nvrhi::IBindingSet *frameBindings);

    /// @brief Draws the ground into each of the sun's shadow views in
    /// @p targets, over what is there.
    void DrawShadows(nvrhi::ICommandList *commandList, const TerrainFrame &frame,
                     std::span<const ShadowDepthTarget> targets, ShadowBias bias);

    /// @brief How many heightmaps hold a texture.
    [[nodiscard]] size_t TextureCount() const { return _grounds.size(); }

private:
    /// @brief A heightmap's texture and the set that binds it for shadows.
    struct Ground
    {
        std::shared_ptr<const Geometry::Heightmap> heightmap;
        nvrhi::TextureHandle texture;
        nvrhi::BindingSetHandle shadowSet;
        TerrainSteepness steepness;
    };

    /// @brief A ground map's texture, and the picture painted from it.
    struct Cover
    {
        std::shared_ptr<const Geometry::GroundMap> map;
        nvrhi::TextureHandle points;
        nvrhi::TextureHandle picture;
        /// The TerrainBody::materialsVersion the picture shows, once painted.
        uint64_t paintedVersion = 0u;
        bool painted = false;
    };

    /// @brief The set that draws one heightmap under one ground map, or under
    /// none.
    struct View
    {
        const Geometry::Heightmap *heightmap = nullptr;
        const Geometry::GroundMap *map = nullptr;
        nvrhi::BindingSetHandle set;
    };

    /// @brief A structured buffer that grows to what a frame needs.
    struct GrowingBuffer
    {
        nvrhi::BufferHandle buffer;
        size_t capacity = 0u;
    };

    /// @brief Some of one terrain's patches, one after another.
    struct PatchRun
    {
        uint32_t firstNode = 0u;
        uint32_t nodeCount = 0u;
    };

    [[nodiscard]] bool CreatePatch();
    /// @brief The single texels bound where a terrain has no ground map.
    [[nodiscard]] bool CreatePlainCover();
    /// @brief Frees what @p frame holds no longer.
    void DropUnused(const TerrainFrame &frame);
    /// @brief Uploads @p body's ground map if it is new, and paints its picture
    /// if that is out of date.
    void PrepareCover(nvrhi::ICommandList *commandList, const TerrainBody &body);
    /// @brief Keeps the ground the camera is over painted around it.
    void PrepareCache(nvrhi::ICommandList *commandList, const TerrainFrame &frame);
    /// @brief Uploads the patches in view, each terrain's with those that need
    /// its materials blended first.
    void PrepareNodes(nvrhi::ICommandList *commandList, const TerrainFrame &frame);
    /// @brief Whether all of @p node can be drawn from the ground kept of
    /// @p body, which is the one the camera is over.
    [[nodiscard]] bool IsKept(const TerrainBody &body, const TerrainFrame &frame, const TerrainNode &node);
    /// @brief Writes @p bytes to @p target, growing it first if they do not
    /// fit, which drops every binding set. False if it failed to grow.
    [[nodiscard]] bool Upload(nvrhi::ICommandList *commandList, GrowingBuffer &target,
                              std::span<const std::byte> bytes, size_t stride);
    [[nodiscard]] nvrhi::TextureHandle CreateTexture(nvrhi::ICommandList *commandList,
                                                     const Geometry::Heightmap &heightmap) const;
    /// @brief The ground @p heightmap was uploaded as, or null.
    [[nodiscard]] Ground *FindGround(const Geometry::Heightmap *heightmap);
    /// @brief What @p map was uploaded as, or null.
    [[nodiscard]] Cover *FindCover(const Geometry::GroundMap *map);
    /// @brief The set that draws @p body, made if there is none yet, or null.
    [[nodiscard]] nvrhi::IBindingSet *ViewSetFor(const TerrainBody &body);
    /// @brief Draws the patches of each terrain that need blending with
    /// @p blending, and the others with @p kept.
    void DrawView(const RenderFrame &target, const TerrainFrame &frame, nvrhi::IBindingSet *frameBindings,
                  nvrhi::IGraphicsPipeline *blending, nvrhi::IGraphicsPipeline *kept);
    /// @brief What every pipeline that draws ground into the scene starts from.
    [[nodiscard]] nvrhi::GraphicsPipelineDesc GroundPipelineDesc() const;
    /// @brief RebuildPipelines' tasks. Each writes one handle, null if it failed.
    void BuildDepthPipeline(const nvrhi::FramebufferInfo &framebufferInfo);
    void BuildLitPipeline(nvrhi::GraphicsPipelineHandle &pipeline, nvrhi::IShader *pixelShader,
                          const nvrhi::FramebufferInfo &framebufferInfo);
    /// @brief Builds the shadow pipeline for @p info and @p bias if it is not
    /// already.
    [[nodiscard]] bool EnsureShadowPipeline(const nvrhi::FramebufferInfo &info, ShadowBias bias);
    /// @brief Picks the patches each of @p targets sees, into the shadow
    /// scratch: a run per terrain for each target in turn.
    void GatherShadowNodes(const TerrainFrame &frame, std::span<const ShadowDepthTarget> targets);

    nvrhi::IDevice *_device = nullptr;
    nvrhi::IBindingLayout *_frameLayout = nullptr;
    nvrhi::IBindingLayout *_bindlessLayout = nullptr;
    nvrhi::IDescriptorTable *_bindlessTable = nullptr;

    nvrhi::ShaderHandle _vertexShader;
    nvrhi::ShaderHandle _depthVertexShader;
    nvrhi::ShaderHandle _shadowVertexShader;
    nvrhi::ShaderHandle _pixelShader;
    nvrhi::ShaderHandle _keptPixelShader;
    nvrhi::BindingLayoutHandle _viewLayout;
    nvrhi::BindingLayoutHandle _shadowLayout;
    nvrhi::GraphicsPipelineHandle _depthPipeline;
    nvrhi::GraphicsPipelineHandle _litPipeline;
    nvrhi::GraphicsPipelineHandle _keptPipeline;
    nvrhi::GraphicsPipelineHandle _shadowPipeline;
    nvrhi::SamplerHandle _sampler;
    nvrhi::BufferHandle _patchIndices;
    nvrhi::TextureHandle _plainPoints;
    nvrhi::TextureHandle _plainPicture;
    nvrhi::TextureHandle _plainCache;
    nvrhi::TextureHandle _noise;
    TerrainPainter _painter;
    GroundCache _cache;

    GrowingBuffer _constants;
    GrowingBuffer _nodes;
    GrowingBuffer _shadowNodes;
    GrowingBuffer _materialRows;
    GrowingBuffer _cacheLevels;
    std::vector<Ground> _grounds;
    std::vector<Cover> _covers;
    std::vector<View> _views;

    // Kept for their capacity.
    std::vector<TerrainConstants> _constantsScratch;
    std::vector<TerrainNode> _nodesScratch;
    std::vector<TerrainNode> _shadowScratch;
    std::vector<PatchRun> _shadowRuns;
    /// How many of each terrain's patches need its materials blended.
    std::vector<uint32_t> _blendedCounts;

    glm::dvec3 _shadowOrigin{0.0};
    nvrhi::FramebufferInfo _shadowInfo;
    ShadowBias _shadowBias;
};

} // namespace Assisi::Render
