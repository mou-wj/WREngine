#include "Bindings.h"
#include "StaticMeshComponent.h"
#include "MaterialAsset.h"
#include "Material.h"
#include "TextureAsset.h"

namespace Script
{
    using Mesh = Engine::StaticMeshComponent;
    using ParameterType = Engine::EMaterialParameterType;

    struct MaterialHandle
    {
        ObjectHandle Object;
        uint32_t Slot;
        uint64_t Revision;

        Mesh& Component() const
        {
            auto& mesh = Object.Component<Mesh>();
            if (Object.Get().MaterialRevision != Revision || Slot >= mesh.GetNumMaterials() || !mesh.GetMaterial(Slot))
            {
                throw std::runtime_error("Material assignment has changed");
            }
            return mesh;
        }

        Engine::MaterialParameterValue Read(const std::string& name, ParameterType type) const
        {
            auto* material = Component().GetMaterial(Slot);
            auto* parameter = material->GetParameter(Engine::CanonicalMaterialParameterName(name), type);
            if (!parameter)
            {
                throw py::key_error(name);
            }
            return parameter->GetValueVariant();
        }

        void Write(const std::string& name, const Engine::MaterialParameterValue& value) const
        {
            auto& mesh = Component();
            if (mesh.SetMaterialParameter(Slot, name, value))
            {
                mesh.MarkRenderStateDirty();
            }
        }
    };

    static MaterialHandle GetMaterial(const ObjectHandle& obj, uint32_t slot)
    {
        auto& mesh = obj.Component<Mesh>();
        if (slot >= mesh.GetNumMaterials() || !mesh.GetMaterial(slot))
        {
            throw py::index_error("No material in this slot");
        }
        return {obj, slot, obj.Get().MaterialRevision};
    }

    static void SetVector(const MaterialHandle& material, const std::string& name, Core::Float4 value)
    {
        if (!std::isfinite(value.X) || !std::isfinite(value.Y) || !std::isfinite(value.Z) || !std::isfinite(value.W))
        {
            throw py::value_error("Expected finite color components");
        }
        material.Write(name, std::array<float, 4>{value.X, value.Y, value.Z, value.W});
    }

    BindingInfo RegisterMaterialBindings(py::module_& module, py::class_<ObjectHandle>& object)
    {
        py::class_<MaterialHandle>(module, "Material", "Component material slot. Writes create local overrides.")
            .def("is_instance", [](const MaterialHandle& m) { return m.Component().GetMaterialInstance(m.Slot) != nullptr; },
                "Read whether this slot has a local instance.")
            .def("get_name", [](const MaterialHandle& m) { return m.Component().GetMaterial(m.Slot)->GetAsset()->GetName(); },
                "Read base material name.")
            .def("get_scalar", [](const MaterialHandle& m, const std::string& name)
            {
                return std::get<float>(m.Read(name, ParameterType::Scalar));
            }, "name"_a, "Read a scalar.")
            .def("get_vector", [](const MaterialHandle& m, const std::string& name)
            {
                auto v = std::get<std::array<float, 4>>(m.Read(name, ParameterType::Vector));
                return Core::Float4(v[0], v[1], v[2], v[3]);
            }, "name"_a, "Read a vector or linear color.")
            .def("get_texture_path", [](const MaterialHandle& m, const std::string& name)
            {
                auto texture = std::get<std::shared_ptr<Engine::TextureAsset>>(m.Read(name, ParameterType::Texture));
                return texture ? texture->GetPath() : std::string();
            }, "name"_a, "Read the input texture path, empty if absent.")
            .def("set_scalar", [](const MaterialHandle& m, const std::string& name, float value)
            {
                if (!std::isfinite(value))
                {
                    throw py::value_error("Expected a finite scalar");
                }
                m.Write(name, value);
            }, "name"_a, "value"_a, "Override one scalar.")
            .def("set_vector", &SetVector, "name"_a, "value"_a, "Override a four-component vector.")
            .def("set_vector", [](const MaterialHandle& m, const std::string& name, Float3 rgb)
            {
                SetVector(m, name, {rgb.X, rgb.Y, rgb.Z, 1});
            }, "name"_a, "rgb"_a, "Override RGB with alpha one.")
            .def("set_color", &SetVector, "name"_a, "rgba"_a, "Override linear RGBA.")
            .def("set_texture", [](const MaterialHandle& m, const std::string& name, const AssetHandle& asset)
            {
                auto texture = std::dynamic_pointer_cast<Engine::TextureAsset>(asset.Get());
                if (!texture)
                {
                    throw py::type_error("Expected a texture asset");
                }
                m.Write(name, texture);
            }, "name"_a, "texture"_a, "Override a texture with a resident asset.");

        object.def("get_material", &GetMaterial, "slot"_a = 0, "Read the material slot without creating an instance.")
            .def("create_material_instance", [](const ObjectHandle& obj, uint32_t slot)
            {
                auto handle = GetMaterial(obj, slot);
                handle.Component().GetOrCreateMaterialInstance(slot);
                return handle;
            }, "slot"_a = 0, "Create or reuse a component material instance.")
            .def("set_material", [](const ObjectHandle& obj, const AssetHandle& asset, uint32_t slot)
            {
                auto& mesh = obj.Component<Mesh>();
                auto material = std::dynamic_pointer_cast<Engine::MaterialAsset>(asset.Get());
                if (!material || !material->GetMaterial())
                {
                    throw py::type_error("Expected a material asset");
                }
                if (slot >= mesh.GetNumMaterials())
                {
                    throw py::index_error("Material slot out of range");
                }
                mesh.SetMaterial(slot, material->GetMaterial());
                ++obj.Get().MaterialRevision;
            }, "asset"_a, "slot"_a = 0, "Replace base material and discard local overrides in the slot.");
        return {"Material", "Read material slots and create per-component overrides.",
            "Use a mesh and an existing zero-based slot. Use linear RGB or RGBA for BaseColor, Roughness and Metallic in [0,1]. Assignment invalidates previous handles.",
            "scene.add_cube().get_material().set_scalar('Roughness', 0.5)"};
    }
}
