#include "StaticMeshAsset.h"
#include "RenderThread.h"
#include "AssetManager.h"
#include "StaticMesh.h"
#include "Material.h"
#include "EngineGlobal.h"
#include "DistanceFieldMgr.h"
#include "PathInfo.h"
#include "tiny_gltf.h"
#include "Transform.hpp"
#include <cstring>
#include "Log.h"

using namespace RenderCore;
namespace Engine {
StaticMeshAsset::StaticMeshAsset(const std::string& path) : m_Name(Core::GetFileName(path)), m_Path(path) {}
StaticMeshAsset::~StaticMeshAsset() = default;
std::shared_ptr<StaticMeshAsset> StaticMeshAsset::Create(const std::string& name, std::shared_ptr<StaticMesh> mesh)
{
    auto asset = std::make_shared<StaticMeshAsset>(name);
    asset->m_Name = name;
    asset->m_Path.clear(); // Project objects have no source-file identity.
    const auto key = AssetManager::AllocateResourceKey();
    AssetResourceMgr::RegisterStaticMesh(key, asset, std::move(mesh));
    asset->m_ResourceKey = key;
    return asset;
}
    namespace
    {
        // Accessors may be interleaved or unaligned. Validate the last element before reading any bytes.
        struct MeshAccessor
        {
            const unsigned char* Data = nullptr;
            size_t Count = 0;
            size_t Stride = 0;
            int Format = 0;
            int Type = 0;

            bool Open(const tinygltf::Model& model, int index)
            {
                if (size_t(index) >= model.accessors.size())
                {
                    return false;
                }
                const auto& accessor = model.accessors[index];
                if (accessor.sparse.isSparse || !accessor.count || size_t(accessor.bufferView) >= model.bufferViews.size())
                {
                    return false;
                }
                const auto& view = model.bufferViews[accessor.bufferView];
                if (size_t(view.buffer) >= model.buffers.size())
                {
                    return false;
                }
                const auto& bytes = model.buffers[view.buffer].data;
                if (view.byteOffset > bytes.size() || view.byteLength > bytes.size() - view.byteOffset ||
                    accessor.byteOffset >= view.byteLength)
                {
                    return false;
                }

                Type = accessor.type;
                Format = accessor.componentType;
                const int stride = accessor.ByteStride(view);
                const int width = tinygltf::GetComponentSizeInBytes(Format);
                const int components = tinygltf::GetNumComponentsInType(Type);
                if (width <= 0 || components <= 0 || stride < width * components)
                {
                    return false;
                }
                const size_t available = view.byteLength - accessor.byteOffset;
                const size_t size = width * components;
                if (available < size || accessor.count - 1 > (available - size) / stride)
                {
                    return false;
                }
                Data = bytes.data() + view.byteOffset + accessor.byteOffset;
                Count = accessor.count;
                Stride = stride;
                return true;
            }

            template<typename T>
            T Read(size_t i, size_t channel = 0) const
            {
                T value;
                std::memcpy(&value, Data + i * Stride + channel * sizeof(T), sizeof(T));
                return value;
            }

            uint32_t Unsigned(size_t i, size_t channel = 0) const
            {
                if (Format == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE) return Read<uint8_t>(i, channel);
                if (Format == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT)
                {
                    return Read<uint16_t>(i, channel);
                }
                return Read<uint32_t>(i, channel);
            }

            float Attribute(size_t i, size_t channel) const
            {
                if (Format == TINYGLTF_COMPONENT_TYPE_FLOAT)
                {
                    return Read<float>(i, channel);
                }
                return Unsigned(i, channel) / (Format == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE ? 255.0f : 65535.0f);
            }

            Core::Float3 XYZ(size_t i) const { return {Read<float>(i), Read<float>(i, 1), Read<float>(i, 2)}; }
        };

        bool AppendPrimitive(const tinygltf::Model& model, const tinygltf::Primitive& primitive,
            const Core::Mat4& world, LODResource& lod, Core::BoxSphereBounds& bounds)
        {
            if (primitive.mode != TINYGLTF_MODE_TRIANGLES)
            {
                return false;
            }
            MeshAccessor positions, normals, uv, tangents, colors, indices;
            const auto attribute = [&](const char* name, MeshAccessor& stream, int type, bool normalized = false)
            {
                auto it = primitive.attributes.find(name);
                if (it == primitive.attributes.end()) return true;
                if (!stream.Open(model, it->second) || stream.Count != positions.Count)
                {
                    return false;
                }
                if (stream.Type != type && !(&stream == &colors && stream.Type == TINYGLTF_TYPE_VEC3)) return false;
                if (stream.Format == TINYGLTF_COMPONENT_TYPE_FLOAT)
                {
                    return true;
                }
                return normalized && model.accessors[it->second].normalized &&
                    (stream.Format == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT || stream.Format == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE);
            };
            if (!attribute("POSITION", positions, TINYGLTF_TYPE_VEC3) || !positions.Data || !attribute("NORMAL", normals, TINYGLTF_TYPE_VEC3) ||
                !attribute("TEXCOORD_0", uv, TINYGLTF_TYPE_VEC2, true) || !attribute("TANGENT", tangents, TINYGLTF_TYPE_VEC4) ||
                !attribute("COLOR_0", colors, TINYGLTF_TYPE_VEC4, true)) return false;

            if (primitive.indices >= 0)
            {
                if (!indices.Open(model, primitive.indices) || indices.Type != TINYGLTF_TYPE_SCALAR ||
                    model.accessors[primitive.indices].normalized)
                {
                    return false;
                }
                if (indices.Format != TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE && indices.Format != TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT &&
                    indices.Format != TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT)
                {
                    return false;
                }
            }
            auto& streams = lod.VertexBuffers;
            auto& output = lod.IndexBuffer.Indices;
            const size_t base = streams.PositionBuffer.Vertices.size() / 3;
            const size_t count = indices.Data ? indices.Count : positions.Count;
            if (count % 3 || count > UINT32_MAX / sizeof(uint32_t) - output.size() ||
                positions.Count > UINT32_MAX / (4 * sizeof(float)) - base)
            {
                return false;
            }

            const auto x = Core::TransformVector(world, Core::Float3(1, 0, 0));
            const auto y = Core::TransformVector(world, Core::Float3(0, 1, 0));
            const auto z = Core::TransformVector(world, Core::Float3(0, 0, 1));
            const auto nx = Core::Cross(y, z), ny = Core::Cross(z, x), nz = Core::Cross(x, y);
            const float determinant = Core::Dot(x, nx);
            if (!std::isfinite(determinant) || determinant == 0)
            {
                return false;
            }
            const float sign = determinant < 0 ? -1.0f : 1.0f;

            auto& section = lod.Sections.emplace_back();
            section.FirstIndex = static_cast<uint32_t>(output.size());
            section.NumIndices = static_cast<uint32_t>(count);
            section.MaterialIndex = primitive.material;
            for (size_t i = 0; i < count; ++i)
            {
                const auto local = indices.Data ? indices.Unsigned(i) : static_cast<uint32_t>(i);
                if (local >= positions.Count)
                {
                    return false;
                }
                output.push_back(static_cast<uint32_t>(base + local));
                if (sign < 0 && i % 3 == 2)
                {
                    std::swap(output.back(), output[output.size() - 2]);
                }
            }

            auto& points = streams.PositionBuffer.Vertices;
            for (size_t i = 0; i < positions.Count; ++i)
            {
                const auto p = Core::TransformPoint(world, positions.XYZ(i));
                if (!std::isfinite(p.X) || !std::isfinite(p.Y) || !std::isfinite(p.Z))
                {
                    return false;
                }
                bounds.ExpandBy(p);
                points.insert(points.end(), {p.X, p.Y, p.Z});
            }
            std::vector<Core::Float3> generated;
            if (!normals.Data)
            {
                generated.resize(positions.Count, Core::Float3(0, 0, 0));
                auto point = [&](size_t v) { return Core::Float3(points[3*v], points[3*v+1], points[3*v+2]); };
                for (size_t i = section.FirstIndex; i < output.size(); i += 3)
                {
                    const auto a = output[i], b = output[i+1], c = output[i+2];
                    const auto n = Core::Cross(point(b) - point(a), point(c) - point(a));
                    generated[a - base] += n;
                    generated[b - base] += n;
                    generated[c - base] += n;
                }
            }

            auto prepare = [base](VertexBuffer& stream, uint32_t width, bool present, float fill = 0.0f)
            {
                if (!present || stream.bValid)
                {
                    return;
                }
                stream.NumComponents = width;
                stream.bValid = true;
                stream.Vertices.resize(base * width, fill);
            };
            streams.PositionBuffer.bValid = true;
            streams.PositionBuffer.NumComponents = 3;
            prepare(streams.NormalBuffer, 3, true);
            prepare(streams.UVBuffer, 2, uv.Data != nullptr);
            prepare(streams.ColorBuffer, 4, colors.Data != nullptr, 1.0f);
            // If only later sections provide tangents, earlier vertices still need a nonzero orthogonal frame.
            const auto fallbackTangent = [](const Core::Float3& n)
            {
                return Core::Normalize(Core::Cross(n, std::abs(n.X) < 0.9f ? Core::Float3(1, 0, 0) : Core::Float3(0, 1, 0)));
            };
            if (tangents.Data && !streams.TangentBuffer.bValid)
            {
                prepare(streams.TangentBuffer, 4, true);
                const auto& normal = streams.NormalBuffer.Vertices;
                auto& values = streams.TangentBuffer.Vertices;
                for (size_t i = 0; i < base; ++i)
                {
                    const auto t = fallbackTangent({normal[3*i], normal[3*i+1], normal[3*i+2]});
                    values[4*i] = t.X;
                    values[4*i+1] = t.Y;
                    values[4*i+2] = t.Z;
                    values[4*i+3] = 1.0f;
                }
            }
            for (size_t i = 0; i < positions.Count; ++i)
            {
                Core::Float3 n;
                if (normals.Data)
                {
                    // Columns of det(M) * inverse(transpose(M)); normalization cancels the magnitude.
                    const auto v = normals.XYZ(i);
                    n = (nx * v.X + ny * v.Y + nz * v.Z) * sign;
                }
                else
                {
                    n = generated[i];
                }
                n = n.LengthSquared() > 0 ? Core::Normalize(n) : Core::Float3(0, 1, 0);
                auto& normal = streams.NormalBuffer.Vertices;
                normal.insert(normal.end(), {n.X, n.Y, n.Z});
                if (streams.UVBuffer.bValid)
                {
                    auto& values = streams.UVBuffer.Vertices;
                    values.push_back(uv.Data ? uv.Attribute(i, 0) : 0);
                    values.push_back(uv.Data ? uv.Attribute(i, 1) : 0);
                }
                if (streams.ColorBuffer.bValid)
                {
                    auto& values = streams.ColorBuffer.Vertices;
                    for (int c = 0; c < 4; ++c)
                    {
                        const bool hasValue = colors.Data && (c < 3 || colors.Type == TINYGLTF_TYPE_VEC4);
                        values.push_back(hasValue ? colors.Attribute(i, c) : 1.0f);
                    }
                }
                if (streams.TangentBuffer.bValid)
                {
                    auto t = tangents.Data ? Core::TransformVector(world, tangents.XYZ(i)) : Core::Float3(0, 0, 0);
                    t = t - n * Core::Dot(n, t);
                    t = t.LengthSquared() > 0 ? Core::Normalize(t) : fallbackTangent(n);
                    const float w = tangents.Data ? tangents.Read<float>(i, 3) * sign : 1.0f;
                    auto& values = streams.TangentBuffer.Vertices;
                    values.insert(values.end(), {t.X, t.Y, t.Z, w});
                }
            }
            return true;
        }

        bool ImportGeometry(const tinygltf::Model& model, LODResource& lod, Core::BoxSphereBounds& bounds)
        {
            auto append = [&](int index, const Core::Mat4& world)
            {
                if (size_t(index) >= model.meshes.size())
                {
                    return false;
                }
                for (const auto& primitive : model.meshes[index].primitives)
                {
                    if (!AppendPrimitive(model, primitive, world, lod, bounds))
                    {
                        return false;
                    }
                }
                return true;
            };
            std::vector<int> roots;
            if (!model.scenes.empty())
            {
                const int scene = model.defaultScene < 0 ? 0 : model.defaultScene;
                if (size_t(scene) >= model.scenes.size())
                {
                    return false;
                }
                roots = model.scenes[scene].nodes;
            }
            else if (!model.nodes.empty())
            {
                std::vector<bool> child(model.nodes.size());
                for (const auto& node : model.nodes)
                {
                    for (int index : node.children)
                    {
                        if (size_t(index) >= child.size())
                        {
                            return false;
                        }
                        child[index] = true;
                    }
                }
                for (size_t i = 0; i < child.size(); ++i)
                {
                    if (!child[i])
                    {
                        roots.push_back(static_cast<int>(i));
                    }
                }
            }
            else
            {
                for (size_t i = 0; i < model.meshes.size(); ++i)
                {
                    if (!append(static_cast<int>(i), Core::Mat4::Identity()))
                    {
                        return false;
                    }
                }
            }

            std::vector<bool> visited(model.nodes.size());
            std::vector<std::pair<int, Core::Mat4>> stack;
            for (auto it = roots.rbegin(); it != roots.rend(); ++it)
            {
                stack.emplace_back(*it, Core::Mat4::Identity());
            }
            while (!stack.empty())
            {
                auto [index, parent] = stack.back();
                stack.pop_back();
                if (size_t(index) >= visited.size() || visited[index])
                {
                    return false;
                }
                visited[index] = true;
                const auto& node = model.nodes[index];
                Core::Mat4 local = Core::Mat4::Identity();
                if (!node.matrix.empty())
                {
                    if (node.matrix.size() != 16) return false;
                    for (int i = 0; i < 16; ++i)
                    {
                        local(i % 4, i / 4) = float(node.matrix[i]);
                    }
                }
                else
                {
                    const auto& t = node.translation;
                    const auto& q = node.rotation;
                    const auto& s = node.scale;
                    if ((!t.empty() && t.size() != 3) || (!q.empty() && q.size() != 4) || (!s.empty() && s.size() != 3)) return false;
                    if (!t.empty())
                    {
                        local = Core::MakeTranslationMatrix(Core::Float3(float(t[0]), float(t[1]), float(t[2])));
                    }
                    if (!q.empty()) local = local * Core::MakeRotationMatrix(Core::Quat(float(q[0]), float(q[1]), float(q[2]), float(q[3])));
                    if (!s.empty())
                    {
                        local = local * Core::MakeScaleMatrix(Core::Float3(float(s[0]), float(s[1]), float(s[2])));
                    }
                }
                const auto world = parent * local;
                if (node.mesh >= 0 && !append(node.mesh, world)) return false;
                for (auto it = node.children.rbegin(); it != node.children.rend(); ++it)
                {
                    stack.emplace_back(*it, world);
                }
            }
            return !lod.Sections.empty();
        }
    }

    static StaticMeshSP LoadMesh(const std::string& path)
    {
        tinygltf::Model model;
        tinygltf::TinyGLTF loader;
        std::string err, warn;

        bool ret = false;
        if (path.ends_with(".glb")) {
            ret = loader.LoadBinaryFromFile(&model, &err, &warn, path.c_str());
        }
        else {
            ret = loader.LoadASCIIFromFile(&model, &err, &warn, path.c_str());
        }

        CHECK_WARN(warn.empty(), "GLTF Warning: %s", warn.c_str());
        CHECK_ERROR(err.empty(), "GLTF Error: %s", err.c_str());
        if (!ret) return nullptr;

        auto renderData = std::make_shared<StaticMeshRenderData>();
        auto staticMesh = std::make_shared<StaticMesh>(renderData);

        LODResource lod;
        if (!ImportGeometry(model, lod, renderData->Bounds))
        {
            LOG_ERROR("Invalid or unsupported glTF triangle geometry: %s", path.c_str());
            return nullptr;
        }

        // ------------------- Materials -------------------
        std::vector<std::shared_ptr<MaterialAsset>> materials;
        materials.reserve(model.materials.size() + 1);

        for (size_t i = 0; i < model.materials.size(); ++i) {
            
            const auto& mat = model.materials[i];
            auto m = std::make_unique<Material>();
            m->SetBlendMode(EBlendMode::Opaque);
            m->SetShadingModel(EShadingModel::Lit);

            // BaseColor
            if (!mat.pbrMetallicRoughness.baseColorFactor.empty()) {
                std::array<float, 4> color = { 1,1,1,1 };
                for (int c = 0; c < 4; ++c)
                    color[c] = float(mat.pbrMetallicRoughness.baseColorFactor[c]);
                m->SetParameterValue<EMaterialParameterSemantic::BaseColor, FVectorType>("BaseColor", color);
            }

            // Metallic / Roughness
            m->SetParameterValue<EMaterialParameterSemantic::Metallic, FScalarType>("Metallic", float(mat.pbrMetallicRoughness.metallicFactor));
            m->SetParameterValue<EMaterialParameterSemantic::Roughness, FScalarType>("Roughness", float(mat.pbrMetallicRoughness.roughnessFactor));

            // Alpha mode
            if (mat.alphaMode == "OPAQUE") m->SetBlendMode(EBlendMode::Opaque);
            else if (mat.alphaMode == "MASK") m->SetBlendMode(EBlendMode::Masked);
            else if (mat.alphaMode == "BLEND") m->SetBlendMode(EBlendMode::Translucent);
            materials.push_back(MaterialAsset::Create(path + "#material/" + std::to_string(i), mat.name, std::move(m)));
        }
        // Missing primitive material references explicitly depend on the default asset.
        const auto defaultSlot = static_cast<int32_t>(materials.size());
        for (auto& section : lod.Sections)
        {
            if (size_t(section.MaterialIndex) < model.materials.size())
            {
                continue;
            }
            if (materials.size() == model.materials.size())
            {
                auto fallback = AssetManager::Get().LoadSync<MaterialAsset>(Core::GetProjectDir() + "/resources/material/DefaultWhite/material.json");
                if (!fallback)
                {
                    return nullptr;
                }
                materials.push_back(std::move(fallback));
            }
            section.MaterialIndex = defaultSlot;
        }

        RenderCore::ExecuteSync("Initialize imported mesh LOD", [&] { lod.InitializeResources(); });
        renderData->AddLOD(std::move(lod));
        GDistanceFieldMgr.BuildMeshDistanceField(*renderData.get());
        for (const auto& material : materials)
        {
            staticMesh->AddMaterial(material);
        }
        return staticMesh;
    }
    bool AssetResourceMgr::LoadStaticMesh(AssetResourceKey key, const std::shared_ptr<StaticMeshAsset>& asset)
    {
        auto mesh = LoadMesh(asset->GetPath());
        if (!mesh)
        {
            return false;
        }
        RegisterStaticMesh(key, asset, std::move(mesh));
        return true;
    }

    bool StaticMeshAsset::Load()
    {
        if (m_ResourceKey != AssetResourceKey::Invalid)
        {
            return GetMesh() != nullptr;
        }
        const auto key = AssetManager::AllocateResourceKey();
        if (!AssetResourceMgr::LoadStaticMesh(key, std::static_pointer_cast<StaticMeshAsset>(shared_from_this())))
        {
            return false;
        }
        m_ResourceKey = key;
        return true;
    }
}
