/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file OpenGlQuads.hpp
/// @brief Draws a finalized Mondrian draw list through OpenGL: what puts the UI
/// on screen before Vulkan is up.
///
/// The shader is the one QuadPass draws with, compiled for OpenGL from the same
/// file, so a screen looks the same through either. It needs OpenGL 4.3, which
/// every graphics card with a Vulkan driver has.

#include <Assisi/Image/Image.hpp>
#include <Assisi/Mondrian/DrawList.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace Assisi::Mondrian::Engine
{

class OpenGlQuads
{
public:
    /// The OpenGL version the shaders are written for, which the context a
    /// window makes for this has to be.
    static constexpr int32_t kMajorVersion = 4;
    static constexpr int32_t kMinorVersion = 3;

    using Procedure = void (*)();
    /// @brief Finds an OpenGL function by its name, or null when the driver has
    /// none: what the window library that made the context offers.
    using ProcedureLoader = Procedure (*)(const char *name);

    OpenGlQuads();
    /// @brief Releases everything it made. The context must be current.
    ~OpenGlQuads();

    OpenGlQuads(const OpenGlQuads &) = delete;
    OpenGlQuads &operator=(const OpenGlQuads &) = delete;
    OpenGlQuads(OpenGlQuads &&) = delete;
    OpenGlQuads &operator=(OpenGlQuads &&) = delete;

    /// @brief Builds the shaders and the white texture untextured quads sample.
    /// The context must be current, here and in every call below. False,
    /// logged, when the driver cannot do it.
    [[nodiscard]] bool Initialize(ProcedureLoader load);

    /// @brief Uploads @p image, whose display values must be marked linear, and
    /// returns its id. White, logged, when it cannot be uploaded.
    [[nodiscard]] TextureId AddTexture(const Image::DecodedImage &image);

    /// @brief Puts @p image in @p texture, which AddTexture gave out, in place of
    /// what it held, whatever size that was.
    void SetTexture(TextureId texture, const Image::DecodedImage &image);

    /// @brief Makes the whole window see-through.
    void Clear() const;

    /// @brief Clears the window and draws @p drawList over it,
    /// @p size pixels large. The colours it leaves are premultiplied by their
    /// alpha, which is how a desktop blends a see-through window.
    void Draw(const DrawList &drawList, Extent size);

private:
    struct Functions;

    /// Uploads @p image to OpenGL's texture @p name. False, logged, when it cannot.
    [[nodiscard]] bool Upload(uint32_t name, const Image::DecodedImage &image) const;
    [[nodiscard]] uint32_t Compile(uint32_t stage, const char *source) const;
    [[nodiscard]] bool Link(uint32_t vertexShader, uint32_t fragmentShader);

    /// The driver's functions, found by Initialize; null until then.
    std::unique_ptr<Functions> _gl;
    /// OpenGL's own names for the textures, indexed by TextureId::value.
    std::vector<uint32_t> _textures;
    uint32_t _program = 0;
    uint32_t _vertexArray = 0;
    uint32_t _instances = 0;
    int32_t _viewportAt = 0;
    int32_t _firstInstanceAt = 0;
};

} // namespace Assisi::Mondrian::Engine
