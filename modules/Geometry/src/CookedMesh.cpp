/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Geometry/CookedMesh.hpp>

#include <Assisi/Core/CookedBlob.hpp>
#include <Assisi/Geometry/MeshValidate.hpp>

namespace Assisi::Geometry
{

namespace
{

constexpr std::size_t kBitsPerByte = 8;

/// The fewest bytes each record can take, used to refuse a count the remaining
/// bytes cannot hold before anything is allocated. A varint is at least one byte.
constexpr std::size_t kFloatBytes          = sizeof(float);
constexpr std::size_t kMinVarIntBytes      = 1;
constexpr std::size_t kVertexFloats        = 12; ///< Position 3, normal 3, UV 2, tangent 4.
constexpr std::size_t kVertexBytes         = kVertexFloats * kFloatBytes;
constexpr std::size_t kBoundsFloats        = 10; ///< Sphere centre 3 + radius 1, AABB min 3 + max 3.
constexpr std::size_t kSubMeshVarInts      = 3;  ///< Index offset, index count, material slot.
constexpr std::size_t kMinSubMeshBytes     = kSubMeshVarInts * kMinVarIntBytes + kBoundsFloats * kFloatBytes;
constexpr std::size_t kLodVarInts          = 2;  ///< First submesh, submesh count.
constexpr std::size_t kMinLodBytes         = kLodVarInts * kMinVarIntBytes + kFloatBytes;
constexpr std::size_t kAssetIdBytes        = sizeof(Core::AssetId::bytes);
constexpr std::size_t kPointBytes          = 3 * kFloatBytes;
constexpr std::size_t kPieceFloats         = 12; ///< Rotation 4, position 3, half extents 3, radius, half height.
constexpr std::size_t kPieceSmallFields    = 4;  ///< Name length, first point, point count, kind: a byte or more each.
constexpr std::size_t kMinPieceBytes       = kPieceFloats * kFloatBytes + kPieceSmallFields * kMinVarIntBytes;

/// The longest piece name a cooked mesh carries: a node name and a part number.
constexpr std::size_t kMaxPieceNameBytes   = 256;

/// A skin record: four 16-bit joint indices and four float weights. The importer
/// refuses a skeleton with more joints than 16 bits can name.
constexpr std::size_t kJointIndexBytes     = sizeof(std::uint16_t);
constexpr std::size_t kSkinRecordBytes     = kMaxInfluences * (kJointIndexBytes + kFloatBytes);
constexpr std::size_t kMatrixFloats        = 16;
constexpr std::size_t kTransformFloats     = 10; ///< Rotation 4, translation 3, scale 3.
constexpr std::size_t kBoxFloats           = 6;  ///< A joint's bounds: min, then max.
constexpr std::size_t kMinJointBytes       = kMinVarIntBytes + sizeof(std::int32_t) +
                                             (kTransformFloats + kMatrixFloats + kBoxFloats) * kFloatBytes;

/// The longest joint name a cooked mesh carries.
constexpr std::size_t kMaxJointNameBytes   = 256;

void WriteVec3(Core::BitWriter &writer, const glm::vec3 &value)
{
    writer.WriteFloat(value.x);
    writer.WriteFloat(value.y);
    writer.WriteFloat(value.z);
}

glm::vec3 ReadVec3(Core::BitReader &reader)
{
    const float x = reader.ReadFloat();
    const float y = reader.ReadFloat();
    const float z = reader.ReadFloat();
    return {x, y, z};
}

void WriteBounds(Core::BitWriter &writer, const BoundingSphere &sphere, const Aabb &box)
{
    WriteVec3(writer, sphere.center);
    writer.WriteFloat(sphere.radius);
    WriteVec3(writer, box.min);
    WriteVec3(writer, box.max);
}

void ReadBounds(Core::BitReader &reader, BoundingSphere &sphere, Aabb &box)
{
    sphere.center = ReadVec3(reader);
    sphere.radius = reader.ReadFloat();
    box.min       = ReadVec3(reader);
    box.max       = ReadVec3(reader);
}

/// Reads a count and refuses it when @p recordBytes each would not fit in what
/// is left.
bool ReadCount(Core::BitReader &reader, std::size_t recordBytes, std::uint32_t &count)
{
    count = reader.ReadVarUInt32();
    if (reader.Failed())
    {
        return false;
    }
    const std::size_t bytesLeft = reader.BitsRemaining() / kBitsPerByte;
    return static_cast<std::size_t>(count) <= bytesLeft / recordBytes;
}

void WriteMatrix(Core::BitWriter &writer, const glm::mat4 &matrix)
{
    for (int32_t column = 0; column < 4; ++column)
    {
        for (int32_t row = 0; row < 4; ++row)
        {
            writer.WriteFloat(matrix[column][row]);
        }
    }
}

glm::mat4 ReadMatrix(Core::BitReader &reader)
{
    glm::mat4 matrix{1.f};
    for (int32_t column = 0; column < 4; ++column)
    {
        for (int32_t row = 0; row < 4; ++row)
        {
            matrix[column][row] = reader.ReadFloat();
        }
    }
    return matrix;
}

void WriteSkin(Core::BitWriter &writer, const MeshData &mesh)
{
    writer.WriteVarUInt32(static_cast<std::uint32_t>(mesh.Skin.size()));
    for (const VertexSkin &skin : mesh.Skin)
    {
        for (int32_t slot = 0; slot < static_cast<int32_t>(kMaxInfluences); ++slot)
        {
            writer.WriteUInt16(static_cast<std::uint16_t>(skin.Joints[slot]));
            writer.WriteFloat(skin.Weights[slot]);
        }
    }

    const Skeleton &skeleton = mesh.Skeleton;
    writer.WriteVarUInt32(skeleton.JointCount());
    for (std::uint32_t joint = 0; joint < skeleton.JointCount(); ++joint)
    {
        const JointTransform &rest = skeleton.RestLocal[joint];
        writer.WriteString(skeleton.Names[joint]);
        writer.WriteInt32(skeleton.Parents[joint]);
        writer.WriteFloat(rest.Rotation.w);
        writer.WriteFloat(rest.Rotation.x);
        writer.WriteFloat(rest.Rotation.y);
        writer.WriteFloat(rest.Rotation.z);
        WriteVec3(writer, rest.Translation);
        WriteVec3(writer, rest.Scale);
        WriteMatrix(writer, skeleton.InverseBind[joint]);
        WriteVec3(writer, skeleton.JointBounds[joint].min);
        WriteVec3(writer, skeleton.JointBounds[joint].max);
    }
    if (!skeleton.Empty())
    {
        WriteMatrix(writer, skeleton.RootTransform);
    }
}

/// Reads what WriteSkin wrote. Whether the tables agree with each other and with
/// the vertices is ValidateMesh's to decide.
bool ReadSkin(Core::BitReader &reader, MeshData &mesh)
{
    std::uint32_t count = 0;
    if (!ReadCount(reader, kSkinRecordBytes, count))
    {
        return false;
    }
    mesh.Skin.resize(count);
    for (VertexSkin &skin : mesh.Skin)
    {
        for (int32_t slot = 0; slot < static_cast<int32_t>(kMaxInfluences); ++slot)
        {
            skin.Joints[slot]  = reader.ReadUInt16();
            skin.Weights[slot] = reader.ReadFloat();
        }
    }

    if (reader.Failed() || !ReadCount(reader, kMinJointBytes, count))
    {
        return false;
    }
    Skeleton &skeleton = mesh.Skeleton;
    skeleton.Names.resize(count);
    skeleton.Parents.resize(count);
    skeleton.RestLocal.resize(count);
    skeleton.InverseBind.resize(count);
    skeleton.JointBounds.resize(count);
    for (std::uint32_t joint = 0; joint < count; ++joint)
    {
        JointTransform &rest = skeleton.RestLocal[joint];
        skeleton.Names[joint] = reader.ReadString(kMaxJointNameBytes);
        skeleton.Parents[joint] = reader.ReadInt32();
        rest.Rotation.w = reader.ReadFloat();
        rest.Rotation.x = reader.ReadFloat();
        rest.Rotation.y = reader.ReadFloat();
        rest.Rotation.z = reader.ReadFloat();
        rest.Translation = ReadVec3(reader);
        rest.Scale = ReadVec3(reader);
        skeleton.InverseBind[joint] = ReadMatrix(reader);
        skeleton.JointBounds[joint].min = ReadVec3(reader);
        skeleton.JointBounds[joint].max = ReadVec3(reader);
    }
    if (count != 0)
    {
        skeleton.RootTransform = ReadMatrix(reader);
    }
    return !reader.Failed();
}

void WriteWind(Core::BitWriter &writer, const MeshData &mesh)
{
    writer.WriteVarUInt32(static_cast<std::uint32_t>(mesh.Wind.size()));
    for (const VertexWind &wind : mesh.Wind)
    {
        writer.WriteUInt8(wind.Bend);
        writer.WriteUInt8(wind.Branch);
        writer.WriteUInt8(wind.Leaf);
        writer.WriteUInt8(wind.Flutter);
    }
}

/// Reads what WriteWind wrote. Whether there is one for each vertex is
/// ValidateMesh's to decide.
bool ReadWind(Core::BitReader &reader, MeshData &mesh)
{
    std::uint32_t count = 0;
    if (!ReadCount(reader, sizeof(VertexWind), count))
    {
        return false;
    }
    mesh.Wind.resize(count);
    for (VertexWind &wind : mesh.Wind)
    {
        wind.Bend    = reader.ReadUInt8();
        wind.Branch  = reader.ReadUInt8();
        wind.Leaf    = reader.ReadUInt8();
        wind.Flutter = reader.ReadUInt8();
    }
    return !reader.Failed();
}

void WriteCollision(Core::BitWriter &writer, const CollisionData &collision)
{
    writer.WriteVarUInt32(static_cast<std::uint32_t>(collision.points.size()));
    for (const glm::vec3 &point : collision.points)
    {
        WriteVec3(writer, point);
    }
    writer.WriteVarUInt32(static_cast<std::uint32_t>(collision.pieces.size()));
    for (const CollisionPiece &piece : collision.pieces)
    {
        writer.WriteString(piece.name);
        writer.WriteFloat(piece.rotation.w);
        writer.WriteFloat(piece.rotation.x);
        writer.WriteFloat(piece.rotation.y);
        writer.WriteFloat(piece.rotation.z);
        WriteVec3(writer, piece.position);
        WriteVec3(writer, piece.halfExtents);
        writer.WriteFloat(piece.radius);
        writer.WriteFloat(piece.halfHeight);
        writer.WriteVarUInt32(piece.firstPoint);
        writer.WriteVarUInt32(piece.pointCount);
        writer.WriteUInt8(static_cast<std::uint8_t>(piece.kind));
    }
}

/// Reads what WriteCollision wrote, refusing a piece whose points run past the
/// point array or whose kind this build does not know.
bool ReadCollision(Core::BitReader &reader, CollisionData &collision)
{
    std::uint32_t count = 0;
    if (!ReadCount(reader, kPointBytes, count))
    {
        return false;
    }
    collision.points.resize(count);
    for (glm::vec3 &point : collision.points)
    {
        point = ReadVec3(reader);
    }
    if (reader.Failed() || !ReadCount(reader, kMinPieceBytes, count))
    {
        return false;
    }
    collision.pieces.resize(count);
    for (CollisionPiece &piece : collision.pieces)
    {
        piece.name = reader.ReadString(kMaxPieceNameBytes);
        piece.rotation.w = reader.ReadFloat();
        piece.rotation.x = reader.ReadFloat();
        piece.rotation.y = reader.ReadFloat();
        piece.rotation.z = reader.ReadFloat();
        piece.position = ReadVec3(reader);
        piece.halfExtents = ReadVec3(reader);
        piece.radius = reader.ReadFloat();
        piece.halfHeight = reader.ReadFloat();
        piece.firstPoint = reader.ReadVarUInt32();
        piece.pointCount = reader.ReadVarUInt32();
        const std::uint8_t kind = reader.ReadUInt8();
        if (reader.Failed() || kind >= static_cast<std::uint8_t>(CollisionPieceKind::Count_) ||
            piece.firstPoint > collision.points.size() ||
            piece.pointCount > collision.points.size() - piece.firstPoint)
        {
            return false;
        }
        piece.kind = static_cast<CollisionPieceKind>(kind);
    }
    return !reader.Failed();
}

} // namespace

std::string_view ToString(CookedMeshError error) noexcept
{
    switch (error)
    {
    case CookedMeshError::NotAMesh:
        return "not a cooked mesh";
    case CookedMeshError::UnsupportedVersion:
        return "a mesh layout this build does not read";
    case CookedMeshError::Truncated:
        return "the mesh bytes end part-way through";
    case CookedMeshError::Invalid:
        return "the mesh's tables disagree with each other";
    }
    return "unknown";
}

void WriteCookedMesh(Core::BitWriter &writer, const MeshData &mesh, std::span<const Core::AssetId> slotMaterials)
{
    Core::WriteCookedHeader(writer, Core::kMeshKind);
    writer.WriteUInt8(kMeshPayloadVersion);

    writer.WriteVarUInt32(static_cast<std::uint32_t>(mesh.Vertices.size()));
    for (const Vertex &vertex : mesh.Vertices)
    {
        WriteVec3(writer, vertex.Position);
        WriteVec3(writer, vertex.Normal);
        writer.WriteFloat(vertex.TextureCoordinates.x);
        writer.WriteFloat(vertex.TextureCoordinates.y);
        writer.WriteFloat(vertex.Tangent.x);
        writer.WriteFloat(vertex.Tangent.y);
        writer.WriteFloat(vertex.Tangent.z);
        writer.WriteFloat(vertex.Tangent.w);
    }
    WriteSkin(writer, mesh);
    WriteWind(writer, mesh);

    writer.WriteVarUInt32(static_cast<std::uint32_t>(mesh.Indices.size()));
    for (const std::uint32_t index : mesh.Indices)
    {
        writer.WriteVarUInt32(index);
    }

    writer.WriteVarUInt32(static_cast<std::uint32_t>(mesh.SubMeshes.size()));
    for (const SubMesh &submesh : mesh.SubMeshes)
    {
        writer.WriteVarUInt32(submesh.IndexOffset);
        writer.WriteVarUInt32(submesh.IndexCount);
        writer.WriteVarUInt32(submesh.MaterialSlot);
        WriteBounds(writer, submesh.LocalBounds, submesh.LocalAabb);
    }

    writer.WriteVarUInt32(static_cast<std::uint32_t>(mesh.Lods.size()));
    for (const LodRange &lod : mesh.Lods)
    {
        writer.WriteVarUInt32(lod.FirstSubMesh);
        writer.WriteVarUInt32(lod.SubMeshCount);
        writer.WriteFloat(lod.ScreenSizeThreshold);
    }

    WriteBounds(writer, mesh.LocalBounds, mesh.LocalAabb);

    writer.WriteVarUInt32(static_cast<std::uint32_t>(slotMaterials.size()));
    for (const Core::AssetId &id : slotMaterials)
    {
        Core::WriteAssetId(writer, id);
    }

    WriteCollision(writer, mesh.Collision);
}

std::expected<CookedMesh, CookedMeshError> ReadCookedMesh(std::span<const std::byte> bytes)
{
    Core::BitReader reader{bytes};

    const std::expected<Core::AssetKindId, Core::CookedBlobError> kind = Core::ReadCookedHeader(reader);
    if (!kind || *kind != Core::kMeshKind)
    {
        if (!kind && kind.error() == Core::CookedBlobError::Truncated)
        {
            return std::unexpected(CookedMeshError::Truncated);
        }
        return std::unexpected(CookedMeshError::NotAMesh);
    }

    const std::uint8_t version = reader.ReadUInt8();
    if (reader.Failed())
    {
        return std::unexpected(CookedMeshError::Truncated);
    }
    if (version != kMeshPayloadVersion)
    {
        return std::unexpected(CookedMeshError::UnsupportedVersion);
    }

    CookedMesh cooked;
    MeshData &mesh = cooked.mesh;

    std::uint32_t count = 0;
    if (!ReadCount(reader, kVertexBytes, count))
    {
        return std::unexpected(CookedMeshError::Truncated);
    }
    mesh.Vertices.resize(count);
    for (Vertex &vertex : mesh.Vertices)
    {
        vertex.Position             = ReadVec3(reader);
        vertex.Normal               = ReadVec3(reader);
        vertex.TextureCoordinates.x = reader.ReadFloat();
        vertex.TextureCoordinates.y = reader.ReadFloat();
        vertex.Tangent.x            = reader.ReadFloat();
        vertex.Tangent.y            = reader.ReadFloat();
        vertex.Tangent.z            = reader.ReadFloat();
        vertex.Tangent.w            = reader.ReadFloat();
    }
    if (reader.Failed() || !ReadSkin(reader, mesh) || !ReadWind(reader, mesh))
    {
        return std::unexpected(CookedMeshError::Truncated);
    }

    if (!ReadCount(reader, kMinVarIntBytes, count))
    {
        return std::unexpected(CookedMeshError::Truncated);
    }
    mesh.Indices.resize(count);
    for (std::uint32_t &index : mesh.Indices)
    {
        index = reader.ReadVarUInt32();
    }

    if (reader.Failed() || !ReadCount(reader, kMinSubMeshBytes, count))
    {
        return std::unexpected(CookedMeshError::Truncated);
    }
    mesh.SubMeshes.resize(count);
    for (SubMesh &submesh : mesh.SubMeshes)
    {
        submesh.IndexOffset  = reader.ReadVarUInt32();
        submesh.IndexCount   = reader.ReadVarUInt32();
        submesh.MaterialSlot = reader.ReadVarUInt32();
        ReadBounds(reader, submesh.LocalBounds, submesh.LocalAabb);
    }

    if (reader.Failed() || !ReadCount(reader, kMinLodBytes, count))
    {
        return std::unexpected(CookedMeshError::Truncated);
    }
    mesh.Lods.resize(count);
    for (LodRange &lod : mesh.Lods)
    {
        lod.FirstSubMesh        = reader.ReadVarUInt32();
        lod.SubMeshCount        = reader.ReadVarUInt32();
        lod.ScreenSizeThreshold = reader.ReadFloat();
    }

    ReadBounds(reader, mesh.LocalBounds, mesh.LocalAabb);
    mesh.BoundsComputed = true;

    if (reader.Failed() || !ReadCount(reader, kAssetIdBytes, count))
    {
        return std::unexpected(CookedMeshError::Truncated);
    }
    cooked.slotMaterials.resize(count);
    for (Core::AssetId &id : cooked.slotMaterials)
    {
        id = Core::ReadAssetId(reader);
    }
    if (reader.Failed())
    {
        return std::unexpected(CookedMeshError::Truncated);
    }
    mesh.Materials.resize(count);

    if (!ReadCollision(reader, mesh.Collision))
    {
        return std::unexpected(reader.Failed() ? CookedMeshError::Truncated : CookedMeshError::Invalid);
    }

    if (!ValidateMesh(mesh))
    {
        return std::unexpected(CookedMeshError::Invalid);
    }
    return cooked;
}

} // namespace Assisi::Geometry
