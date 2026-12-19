#include "Bindings.h"
#include "StaticMeshComponent.h"
#include "StaticMeshAsset.h"
#include "StaticMesh.h"
#include "LightComponent.h"

namespace Script
{
    static const SceneHost& GetHost(const WeakState& state)
    {
        auto* host = CheckState(state).Host;
        if (!host)
        {
            throw std::runtime_error("This operation requires a synchronous scene host call");
        }
        return *host;
    }

    void RegisterHostBindings(py::module_& module, const WeakState& state)
    {
        module.def("_host_info", [state]
        {
            auto& host = GetHost(state);
            size_t meshes = 0;
            size_t shapes = 0;
            size_t lights = 0;
            for (const auto& node : host.Objects)
            {
                if (auto* component = dynamic_cast<Engine::StaticMeshComponent*>(node.Component.get()))
                {
                    ++meshes;
                    auto* mesh = component->GetStaticMesh();
                    auto asset = mesh ? mesh->GetAsset() : nullptr;
                    if (asset && asset->GetPath().starts_with("builtin://shape/"))
                    {
                        ++shapes;
                    }
                }
                else if (dynamic_cast<Engine::LightComponent*>(node.Component.get()))
                {
                    ++lights;
                }
            }
            return py::dict("Project"_a = host.Project, "ObjectCount"_a = host.Objects.size(),
                "MeshCount"_a = meshes, "ShapeCount"_a = shapes, "LightCount"_a = lights);
        });

        module.def("_host_add", [state](const std::string& type, const std::string& name, py::function configure)
        {
            auto& host = GetHost(state);
            const auto& node = host.AddObject(type, name, [&](Engine::SceneComponent& component)
            {
                // AddObject owns the component. The borrowed handle expires before registration.
                auto pending = std::make_shared<std::reference_wrapper<Engine::SceneComponent>>(component);
                configure(ObjectHandle{{state, 0}, 0, pending});
            });
            return py::dict("Name"_a = node.Name, "ObjectID"_a = node.Id);
        }, "type"_a, "name"_a, "configure"_a);
    }
}
