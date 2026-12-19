#include "Bindings.h"
#include "StaticMesh.h"
#include "AssetManager.h"
#include "StaticMeshAsset.h"
#include "StaticMeshComponent.h"
#include "MaterialAsset.h"
#include "TextureAsset.h"
#include <filesystem>

namespace Script
{
    static bool IsResident(const Engine::AssetSP& asset)
    {
        if (!asset)
        {
            return false;
        }
        const auto assets = Engine::AssetManager::Get().GetResidentAssets();
        return std::find(assets.begin(), assets.end(), asset) != assets.end();
    }

    Engine::AssetSP AssetHandle::Get() const
    {
        CheckState(State);
        auto asset = Asset.lock();
        if (!IsResident(asset))
        {
            throw std::runtime_error("Asset has expired or been unloaded");
        }
        return asset;
    }

    Engine::StaticMesh* AssetHandle::Mesh() const
    {
        auto asset = std::dynamic_pointer_cast<Engine::StaticMeshAsset>(Get());
        if (!asset || !asset->GetMesh())
        {
            throw py::type_error("Expected a loaded static mesh");
        }
        return asset->GetMesh();
    }

    static py::dict MeshInfo(Engine::StaticMesh& mesh, size_t lod)
    {
        if (lod >= mesh.GetLODCount())
        {
            throw py::index_error("LOD index out of range");
        }
        auto& data = mesh.GetLODResource(lod);
        auto& box = mesh.GetBounds().Box;
        return py::dict("lod_count"_a = mesh.GetLODCount(), "sections"_a = data.GetNumSections(),
            "vertices"_a = data.VertexBuffers.PositionBuffer.GetNumVertices(), "triangles"_a = data.IndexBuffer.GetNumIndices() / 3,
            "materials"_a = mesh.GetNumMaterials(), "bounds"_a = py::make_tuple(box.Min, box.Max),
            "clusters"_a = mesh.GetRenderData()->VirtualGeometryData.Clusters.size());
    }

    static Engine::AssetSP Load(const std::string& path)
    {
        auto& manager = Engine::AssetManager::Get();
        auto file = std::filesystem::path(path);
        std::error_code ec;
        if (!std::filesystem::is_regular_file(file, ec))
        {
            throw py::value_error("Missing asset file: " + path);
        }
        auto ext = file.extension().string();
        for (char& c : ext)
        {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        if (ext == ".glb" || ext == ".gltf")
        {
            return manager.LoadSync<Engine::StaticMeshAsset>(path);
        }
        if (ext == ".json")
        {
            return manager.LoadSync<Engine::MaterialAsset>(path);
        }
        if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga" || ext == ".hdr")
        {
            return manager.LoadSync<Engine::TextureAsset>(path);
        }
        throw py::value_error("Unsupported asset extension: " + ext);
    }

    BindingInfo RegisterAssetBindings(py::module_& module, const WeakState& state)
    {
        py::class_<AssetHandle>(module, "Asset")
            .def("get_name", [](const AssetHandle& a) { return a.Get()->GetName(); }, "Read asset name.")
            .def("get_path", [](const AssetHandle& a) { return a.Get()->GetPath(); }, "Read source path.")
            .def("get_type", [](const AssetHandle& a)
            {
                auto asset = a.Get();
                if (dynamic_cast<Engine::StaticMeshAsset*>(asset.get()))
                {
                    return "StaticMesh";
                }
                if (dynamic_cast<Engine::MaterialAsset*>(asset.get()))
                {
                    return "Material";
                }
                return dynamic_cast<Engine::TextureAsset*>(asset.get()) ? "Texture" : "Asset";
            }, "Read asset type.")
            .def("is_valid", [](const AssetHandle& a)
            {
                CheckState(a.State);
                return IsResident(a.Asset.lock());
            }, "Check residency and identity.")
            .def("get_mesh_info", [](const AssetHandle& a, size_t lod) { return MeshInfo(*a.Mesh(), lod); },
                "lod"_a = 0, "Read LOD counts, bounds, material slots and virtual cluster count.")
            .def("__eq__", [](const AssetHandle& a, const AssetHandle& b) { return a.Get() == b.Get(); }, "other"_a);

        module.def("load_asset", [state](const std::string& path)
        {
            CheckState(state);
            auto asset = Load(path);
            if (!asset)
            {
                throw py::value_error("Cannot load asset: " + path);
            }
            return AssetHandle{state, asset};
        }, "path"_a, "Load or reuse a mesh, material JSON or texture.");
        module.def("find_asset", [state](const std::string& path)
        {
            CheckState(state);
            auto asset = Engine::AssetManager::Get().GetAssetShared<Engine::IAsset>(path);
            return IsResident(asset) ? py::cast(AssetHandle{state, asset}) : py::none();
        }, "path"_a, "Read a resident asset or None.");
        module.def("get_loaded_assets", [state]
        {
            CheckState(state);
            std::vector<AssetHandle> result;
            for (const auto& asset : Engine::AssetManager::Get().GetResidentAssets())
            {
                result.push_back({state, asset});
            }
            return result;
        }, "List resident assets.");
        return {"Asset", "Find or load resident glTF/GLB, material JSON and image assets.",
            "Paths are host-local. Handles require a live resident asset. Mesh LOD indices start at zero.",
            "engine.get_loaded_assets()"};
    }

    BindingInfo RegisterMeshBindings(py::class_<ObjectHandle>& object)
    {
        object.def("get_mesh_info", [](const ObjectHandle& obj, size_t lod)
        {
            return MeshInfo(*obj.Component<Engine::StaticMeshComponent>().GetStaticMesh(), lod);
        }, "lod"_a = 0, "Read geometry counts and local bounds.")
        .def("set_mesh", [](const ObjectHandle& obj, const AssetHandle& asset)
        {
            auto& component = obj.Component<Engine::StaticMeshComponent>();
            auto* mesh = asset.Mesh();
            if (component.GetStaticMesh() != mesh)
            {
                component.SetStaticMesh(mesh);
                ++obj.Get().MaterialRevision;
            }
        }, "mesh"_a, "Replace mesh and reset overrides on change.");
        return {"Mesh", "Inspect and replace the mesh of a static mesh node.",
            "LOD is zero based and must exist. Replacing geometry discards material overrides. Only loaded static mesh assets are accepted.",
            "scene.add_sphere().get_mesh_info(lod=0)"};
    }
}
