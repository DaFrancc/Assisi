/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/Mondrian/Engine/OpenGlQuads.hpp>

#include <Assisi/Core/Assert.hpp>
#include <Assisi/Core/Logger.hpp>
#include <Assisi/Mondrian/Generated/OpenGlQuadShaders.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>

// How the driver's functions are called, which only 32-bit Windows makes differ.
#ifdef _WIN32
#define ASSISI_GL_CALL __stdcall
#else
#define ASSISI_GL_CALL
#endif

namespace Assisi::Mondrian::Engine
{
namespace
{

/// The OpenGL names used here, with the values its specification gives them.
/// Declared rather than included: the headers are a package a machine that
/// builds the engine need not have.
namespace Gl
{
constexpr uint32_t kTriangles           = 0x0004;
constexpr uint32_t kOne                 = 1;
constexpr uint32_t kOneMinusSourceAlpha = 0x0303;
constexpr uint32_t kBlend               = 0x0BE2;
constexpr uint32_t kUnpackAlignment     = 0x0CF5;
constexpr uint32_t kTexture2d           = 0x0DE1;
constexpr uint32_t kUnsignedByte        = 0x1401;
constexpr uint32_t kRed                 = 0x1903;
constexpr uint32_t kRgba                = 0x1908;
constexpr int32_t kLinear               = 0x2601;
constexpr int32_t kLinearMipmapLinear   = 0x2703;
constexpr uint32_t kMagnifyFilter       = 0x2800;
constexpr uint32_t kMinifyFilter        = 0x2801;
constexpr uint32_t kWrapAcross          = 0x2802;
constexpr uint32_t kWrapDown            = 0x2803;
constexpr uint32_t kColorBuffer         = 0x4000;
constexpr int32_t kRgba8                = 0x8058;
constexpr int32_t kClampToEdge          = 0x812F;
constexpr uint32_t kLastMip             = 0x813D;
constexpr int32_t kR8                   = 0x8229;
constexpr uint32_t kStreamDraw          = 0x88E0;
constexpr uint32_t kFragmentShader      = 0x8B30;
constexpr uint32_t kVertexShader        = 0x8B31;
constexpr uint32_t kCompiled            = 0x8B81;
constexpr uint32_t kLinked              = 0x8B82;
constexpr uint32_t kCompressedBc7       = 0x8E8C;
constexpr uint32_t kStorageBuffer       = 0x90D2;
} // namespace Gl

/// Two triangles, generated in the vertex shader from the vertex index.
constexpr int32_t kVerticesPerQuad = 6;

/// The slot of the instance buffer in mondrian/quad.glsl.
constexpr uint32_t kInstanceBinding = 0;

/// The longest reason a shader that will not build is logged with.
constexpr std::size_t kReasonBytes = 1024;

/// The white texture's one texel.
constexpr unsigned char kWhiteTexel = 255;

/// How OpenGL is told a texture's format: what it keeps the texels as, and what
/// the bytes it is given are.
struct TextureFormat
{
    int32_t stored = 0;
    uint32_t given = 0;
};

/// The uncompressed formats the UI's pictures come in.
std::optional<TextureFormat> UncompressedFormat(Image::PixelFormat format)
{
    switch (format)
    {
    case Image::PixelFormat::Rgba8:
        return TextureFormat{.stored = Gl::kRgba8, .given = Gl::kRgba};
    case Image::PixelFormat::R8:
        return TextureFormat{.stored = Gl::kR8, .given = Gl::kRed};
    case Image::PixelFormat::Bc4:
    case Image::PixelFormat::Bc5:
    case Image::PixelFormat::Bc7:
    case Image::PixelFormat::Count_:
        break;
    }
    return std::nullopt;
}

} // namespace

/// Every OpenGL function called here, as the member called what it is.
struct OpenGlQuads::Functions
{
    void (ASSISI_GL_CALL *AttachShader)(uint32_t, uint32_t);
    void (ASSISI_GL_CALL *BindBuffer)(uint32_t, uint32_t);
    void (ASSISI_GL_CALL *BindBufferBase)(uint32_t, uint32_t, uint32_t);
    void (ASSISI_GL_CALL *BindTexture)(uint32_t, uint32_t);
    void (ASSISI_GL_CALL *BindVertexArray)(uint32_t);
    void (ASSISI_GL_CALL *BlendFunc)(uint32_t, uint32_t);
    void (ASSISI_GL_CALL *BufferData)(uint32_t, std::ptrdiff_t, const void *, uint32_t);
    void (ASSISI_GL_CALL *Clear)(uint32_t);
    void (ASSISI_GL_CALL *ClearColor)(float, float, float, float);
    void (ASSISI_GL_CALL *CompileShader)(uint32_t);
    void (ASSISI_GL_CALL *CompressedTexImage2D)(uint32_t, int32_t, uint32_t, int32_t, int32_t, int32_t, int32_t,
                                                const void *);
    uint32_t (ASSISI_GL_CALL *CreateProgram)();
    uint32_t (ASSISI_GL_CALL *CreateShader)(uint32_t);
    void (ASSISI_GL_CALL *DeleteBuffers)(int32_t, const uint32_t *);
    void (ASSISI_GL_CALL *DeleteProgram)(uint32_t);
    void (ASSISI_GL_CALL *DeleteShader)(uint32_t);
    void (ASSISI_GL_CALL *DeleteTextures)(int32_t, const uint32_t *);
    void (ASSISI_GL_CALL *DeleteVertexArrays)(int32_t, const uint32_t *);
    void (ASSISI_GL_CALL *DrawArraysInstanced)(uint32_t, int32_t, int32_t, int32_t);
    void (ASSISI_GL_CALL *Enable)(uint32_t);
    void (ASSISI_GL_CALL *GenBuffers)(int32_t, uint32_t *);
    void (ASSISI_GL_CALL *GenTextures)(int32_t, uint32_t *);
    void (ASSISI_GL_CALL *GenVertexArrays)(int32_t, uint32_t *);
    void (ASSISI_GL_CALL *GetProgramInfoLog)(uint32_t, int32_t, int32_t *, char *);
    void (ASSISI_GL_CALL *GetProgramiv)(uint32_t, uint32_t, int32_t *);
    void (ASSISI_GL_CALL *GetShaderInfoLog)(uint32_t, int32_t, int32_t *, char *);
    void (ASSISI_GL_CALL *GetShaderiv)(uint32_t, uint32_t, int32_t *);
    int32_t (ASSISI_GL_CALL *GetUniformLocation)(uint32_t, const char *);
    void (ASSISI_GL_CALL *LinkProgram)(uint32_t);
    void (ASSISI_GL_CALL *PixelStorei)(uint32_t, int32_t);
    void (ASSISI_GL_CALL *ShaderSource)(uint32_t, int32_t, const char *const *, const int32_t *);
    void (ASSISI_GL_CALL *TexImage2D)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t,
                                      const void *);
    void (ASSISI_GL_CALL *TexParameteri)(uint32_t, uint32_t, int32_t);
    void (ASSISI_GL_CALL *Uniform1ui)(int32_t, uint32_t);
    void (ASSISI_GL_CALL *Uniform2f)(int32_t, float, float);
    void (ASSISI_GL_CALL *UseProgram)(uint32_t);
    void (ASSISI_GL_CALL *Viewport)(int32_t, int32_t, int32_t, int32_t);

    /// Finds every one of them. False, logged, at the first the driver lacks.
    [[nodiscard]] bool Load(ProcedureLoader load)
    {
        return Find(load, "glAttachShader", AttachShader) && Find(load, "glBindBuffer", BindBuffer) &&
               Find(load, "glBindBufferBase", BindBufferBase) && Find(load, "glBindTexture", BindTexture) &&
               Find(load, "glBindVertexArray", BindVertexArray) && Find(load, "glBlendFunc", BlendFunc) &&
               Find(load, "glBufferData", BufferData) && Find(load, "glClear", Clear) &&
               Find(load, "glClearColor", ClearColor) && Find(load, "glCompileShader", CompileShader) &&
               Find(load, "glCompressedTexImage2D", CompressedTexImage2D) &&
               Find(load, "glCreateProgram", CreateProgram) && Find(load, "glCreateShader", CreateShader) &&
               Find(load, "glDeleteBuffers", DeleteBuffers) && Find(load, "glDeleteProgram", DeleteProgram) &&
               Find(load, "glDeleteShader", DeleteShader) && Find(load, "glDeleteTextures", DeleteTextures) &&
               Find(load, "glDeleteVertexArrays", DeleteVertexArrays) &&
               Find(load, "glDrawArraysInstanced", DrawArraysInstanced) && Find(load, "glEnable", Enable) &&
               Find(load, "glGenBuffers", GenBuffers) && Find(load, "glGenTextures", GenTextures) &&
               Find(load, "glGenVertexArrays", GenVertexArrays) &&
               Find(load, "glGetProgramInfoLog", GetProgramInfoLog) && Find(load, "glGetProgramiv", GetProgramiv) &&
               Find(load, "glGetShaderInfoLog", GetShaderInfoLog) && Find(load, "glGetShaderiv", GetShaderiv) &&
               Find(load, "glGetUniformLocation", GetUniformLocation) && Find(load, "glLinkProgram", LinkProgram) &&
               Find(load, "glPixelStorei", PixelStorei) && Find(load, "glShaderSource", ShaderSource) &&
               Find(load, "glTexImage2D", TexImage2D) && Find(load, "glTexParameteri", TexParameteri) &&
               Find(load, "glUniform1ui", Uniform1ui) && Find(load, "glUniform2f", Uniform2f) &&
               Find(load, "glUseProgram", UseProgram) && Find(load, "glViewport", Viewport);
    }

private:
    template <typename Function> [[nodiscard]] static bool Find(ProcedureLoader load, const char *name, Function &found)
    {
        found = reinterpret_cast<Function>(load(name));
        if (found == nullptr)
        {
            Core::Log::Warn("Mondrian: this machine's OpenGL has no {}.", name);
            return false;
        }
        return true;
    }
};

OpenGlQuads::OpenGlQuads() = default;

OpenGlQuads::~OpenGlQuads()
{
    if (_gl == nullptr)
    {
        return;
    }
    // Deleting the name zero does nothing, so a half-built one needs no care.
    _gl->DeleteTextures(static_cast<int32_t>(_textures.size()), _textures.data());
    _gl->DeleteBuffers(1, &_instances);
    _gl->DeleteVertexArrays(1, &_vertexArray);
    _gl->DeleteProgram(_program);
}

bool OpenGlQuads::Initialize(ProcedureLoader load)
{
    std::unique_ptr<Functions> functions = std::make_unique<Functions>();
    if (!functions->Load(load))
    {
        return false;
    }
    _gl = std::move(functions);

    const uint32_t vertexShader   = Compile(Gl::kVertexShader, kOpenGlQuadVertexShader);
    const uint32_t fragmentShader = Compile(Gl::kFragmentShader, kOpenGlQuadFragmentShader);
    const bool linked = vertexShader != 0 && fragmentShader != 0 && Link(vertexShader, fragmentShader);
    _gl->DeleteShader(vertexShader);
    _gl->DeleteShader(fragmentShader);
    if (!linked)
    {
        return false;
    }
    _viewportAt      = _gl->GetUniformLocation(_program, "pass.viewport");
    _firstInstanceAt = _gl->GetUniformLocation(_program, "pass.firstInstance");

    // Empty, since the vertex shader makes its own corners, but OpenGL draws
    // nothing without one bound.
    _gl->GenVertexArrays(1, &_vertexArray);
    _gl->GenBuffers(1, &_instances);

    Image::DecodedImage white;
    white.width      = 1;
    white.height     = 1;
    white.format     = Image::PixelFormat::Rgba8;
    white.colorSpace = Image::ColorSpace::Linear;
    white.mips.emplace_back(Image::kRgba8BytesPerTexel, kWhiteTexel);
    return AddTexture(white) == kWhiteTexture;
}

uint32_t OpenGlQuads::Compile(uint32_t stage, const char *source) const
{
    const uint32_t shader = _gl->CreateShader(stage);
    _gl->ShaderSource(shader, 1, &source, nullptr);
    _gl->CompileShader(shader);
    int32_t compiled = 0;
    _gl->GetShaderiv(shader, Gl::kCompiled, &compiled);
    if (compiled != 0)
    {
        return shader;
    }
    std::array<char, kReasonBytes> reason{};
    _gl->GetShaderInfoLog(shader, static_cast<int32_t>(reason.size()), nullptr, reason.data());
    Core::Log::Warn("Mondrian: an OpenGL quad shader does not compile: {}", std::string{reason.data()});
    _gl->DeleteShader(shader);
    return 0;
}

bool OpenGlQuads::Link(uint32_t vertexShader, uint32_t fragmentShader)
{
    _program = _gl->CreateProgram();
    _gl->AttachShader(_program, vertexShader);
    _gl->AttachShader(_program, fragmentShader);
    _gl->LinkProgram(_program);
    int32_t linked = 0;
    _gl->GetProgramiv(_program, Gl::kLinked, &linked);
    if (linked != 0)
    {
        return true;
    }
    std::array<char, kReasonBytes> reason{};
    _gl->GetProgramInfoLog(_program, static_cast<int32_t>(reason.size()), nullptr, reason.data());
    Core::Log::Warn("Mondrian: the OpenGL quad shaders do not link: {}", std::string{reason.data()});
    return false;
}

TextureId OpenGlQuads::AddTexture(const Image::DecodedImage &image)
{
    uint32_t texture = 0;
    _gl->GenTextures(1, &texture);
    if (!Upload(texture, image))
    {
        _gl->DeleteTextures(1, &texture);
        return kWhiteTexture;
    }
    _textures.push_back(texture);
    return TextureId{static_cast<uint32_t>(_textures.size() - 1)};
}

void OpenGlQuads::SetTexture(TextureId texture, const Image::DecodedImage &image)
{
    ASSISI_ASSERT(texture.value < _textures.size(), "SetTexture names a texture that was never added");
    if (texture.value < _textures.size())
    {
        (void)Upload(_textures[texture.value], image);
    }
}

bool OpenGlQuads::Upload(uint32_t name, const Image::DecodedImage &image) const
{
    const std::optional<TextureFormat> format = UncompressedFormat(image.format);
    const bool compressed = image.format == Image::PixelFormat::Bc7;
    if (image.mips.empty() || (!format && !compressed) || !Image::ValidateMipChain(image))
    {
        Core::Log::Error("Mondrian: OpenGL cannot be given a picture, so it is not drawn.");
        return false;
    }

    _gl->BindTexture(Gl::kTexture2d, name);
    // Rows are packed, and one of single bytes need not be a multiple of four.
    _gl->PixelStorei(Gl::kUnpackAlignment, 1);

    int32_t levels = 0;
    for (const std::vector<unsigned char> &mip : image.mips)
    {
        // A chain a downsample cut short ends at its first empty level.
        if (mip.empty())
        {
            break;
        }
        const int32_t width  = static_cast<int32_t>(Image::MipExtent(image.width, static_cast<uint32_t>(levels)));
        const int32_t height = static_cast<int32_t>(Image::MipExtent(image.height, static_cast<uint32_t>(levels)));
        if (compressed)
        {
            _gl->CompressedTexImage2D(Gl::kTexture2d, levels, Gl::kCompressedBc7, width, height, 0,
                                      static_cast<int32_t>(mip.size()), mip.data());
        }
        else
        {
            _gl->TexImage2D(Gl::kTexture2d, levels, format->stored, width, height, 0, format->given,
                            Gl::kUnsignedByte, mip.data());
        }
        ++levels;
    }
    _gl->TexParameteri(Gl::kTexture2d, Gl::kLastMip, levels - 1);
    _gl->TexParameteri(Gl::kTexture2d, Gl::kMinifyFilter, Gl::kLinearMipmapLinear);
    _gl->TexParameteri(Gl::kTexture2d, Gl::kMagnifyFilter, Gl::kLinear);
    _gl->TexParameteri(Gl::kTexture2d, Gl::kWrapAcross, Gl::kClampToEdge);
    _gl->TexParameteri(Gl::kTexture2d, Gl::kWrapDown, Gl::kClampToEdge);
    return true;
}

void OpenGlQuads::Clear() const
{
    if (_gl == nullptr)
    {
        return;
    }
    _gl->ClearColor(0.f, 0.f, 0.f, 0.f);
    _gl->Clear(Gl::kColorBuffer);
}

void OpenGlQuads::Draw(const DrawList &drawList, Extent size)
{
    ASSISI_ASSERT(drawList.IsFinalized(), "OpenGlQuads::Draw given a DrawList that was never finalized");
    if (_gl == nullptr || _program == 0)
    {
        return;
    }
    _gl->Viewport(0, 0, static_cast<int32_t>(size.width), static_cast<int32_t>(size.height));
    Clear();

    const std::span<const QuadInstance> instances = drawList.Instances();
    if (instances.empty())
    {
        return;
    }
    _gl->BindBuffer(Gl::kStorageBuffer, _instances);
    _gl->BufferData(Gl::kStorageBuffer, static_cast<std::ptrdiff_t>(instances.size_bytes()), instances.data(),
                    Gl::kStreamDraw);
    _gl->BindBufferBase(Gl::kStorageBuffer, kInstanceBinding, _instances);

    _gl->UseProgram(_program);
    _gl->BindVertexArray(_vertexArray);
    _gl->Enable(Gl::kBlend);
    _gl->BlendFunc(Gl::kOne, Gl::kOneMinusSourceAlpha);
    _gl->Uniform2f(_viewportAt, static_cast<float>(size.width), static_cast<float>(size.height));
    for (const DrawEntry &entry : drawList.Entries())
    {
        ASSISI_ASSERT(entry.texture.value < _textures.size(), "a draw names a texture that was never added");
        const std::size_t texture = entry.texture.value < _textures.size() ? entry.texture.value : kWhiteTexture.value;
        _gl->BindTexture(Gl::kTexture2d, _textures[texture]);
        _gl->Uniform1ui(_firstInstanceAt, entry.firstInstance);
        _gl->DrawArraysInstanced(Gl::kTriangles, 0, kVerticesPerQuad, static_cast<int32_t>(entry.instanceCount));
    }
}

} // namespace Assisi::Mondrian::Engine
