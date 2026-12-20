#include "EditorScene.h"
#include "RenderThread.h"
#include "EditorViewAxes.h"
#include "AssetManager.h"
#include "AssetResourceMgr.h"
#include "EnvironmentLightResourceManager.h"
#include "LightComponent.h"
#include "EngineGlobal.h"
#include "SceneInterface.h"
#include "StaticMeshComponent.h"
#include "MaterialAsset.h"
#include "Shape.h"
#include "PathInfo.h"
#include "Transform.hpp"
#include "RHIApi.h"
#include "RenderResource.h"
#include "BVH.hpp"
#include <algorithm>
#include <cmath>
#include "Log.h"
#include <stdexcept>
#include <unordered_set>

namespace Editor
{
    namespace
    {
        constexpr float LightIconRadius = 9;
        constexpr int ViewTransitionSteps = 40;
        struct LightIcon { int ObjectIndex; Core::Float2 Center; float Depth; Engine::ELightType Type; };

        struct CameraBasis
        {
            Core::Float3 Forward;
            Core::Float3 Up;
        };

        CameraBasis GetCameraBasis(EEditorViewDirection direction, float yaw, float pitch, const Core::Float3& orbitUp)
        {
            switch (direction)
            {
            case EEditorViewDirection::Top: return {{0, -1, 0}, {0, 0, -1}};
            case EEditorViewDirection::Bottom: return {{0, 1, 0}, {0, 0, 1}};
            case EEditorViewDirection::Left: return {{1, 0, 0}, {0, 1, 0}};
            case EEditorViewDirection::Right: return {{-1, 0, 0}, {0, 1, 0}};
            case EEditorViewDirection::Front: return {{0, 0, -1}, {0, 1, 0}};
            case EEditorViewDirection::Back: return {{0, 0, 1}, {0, 1, 0}};
            default:
                const float cosine = std::cos(pitch);
                return {{std::cos(yaw) * cosine, std::sin(pitch), std::sin(yaw) * cosine}, orbitUp};
            }
        }

        std::vector<LightIcon> BuildLightIcons(const Engine::SceneView& view, const std::vector<EditorScene::Object>& objects)
        {
            std::vector<LightIcon> icons;
            for (size_t i=0; i<objects.size(); ++i)
            {
                const auto* light = dynamic_cast<const Engine::LightComponent*>(objects[i].Component.get());
                if (!light || light->GetLightType()==Engine::ELightType::Sky) continue;
                const auto origin=light->GetWorldLocation(); Core::Float2 center;
                if (!GizmoDrawing::Project(view,origin,center)) continue;
                const auto camera=view.ViewMatrix*std::array<float,4>{origin.X,origin.Y,origin.Z,1};
                icons.push_back({static_cast<int>(i),center,-camera[2],light->GetLightType()});
            }
            // Overlay icons do not depth-test against scene geometry. Nearest
            // icons paint last; picking uses the reverse order and the same diamond.
            std::stable_sort(icons.begin(),icons.end(),[](const auto& a,const auto& b){return a.Depth>b.Depth;});
            return icons;
        }

        void AddLightIcons(RenderCore::RenderGraphBuilder& builder, const Engine::SceneView& view,
            RenderCore::RenderGraphTextureRef color, const std::vector<EditorScene::Object>& objects, int selected)
        {
            std::vector<GizmoDrawing::Triangle> triangles;
            for (const auto& icon : BuildLightIcons(view,objects))
            {
                auto tint=icon.Type==Engine::ELightType::Point ? Core::Float4{0.15f,0.45f,1,1} :
                    (icon.Type==Engine::ELightType::Spot ? Core::Float4{0.2f,0.85f,0.35f,1} : Core::Float4{1,0.65f,0.12f,1});
                if (icon.ObjectIndex==selected) tint={1,1,0,1};
                const auto c=icon.Center;
                const Core::Float2 left{c.X-LightIconRadius,c.Y}, right{c.X+LightIconRadius,c.Y};
                const Core::Float2 top{c.X,c.Y-LightIconRadius}, bottom{c.X,c.Y+LightIconRadius};
                triangles.push_back({left,top,right,tint});triangles.push_back({left,right,bottom,tint});
                const Core::Float4 ink{0.03f,0.03f,0.03f,1};
                GizmoDrawing::Line(triangles,{c.X-3,c.Y},{c.X+3,c.Y},ink,1.5f);
                if (icon.Type==Engine::ELightType::Point)
                    GizmoDrawing::Line(triangles,{c.X,c.Y-3},{c.X,c.Y+3},ink,1.5f);
                else
                {
                    GizmoDrawing::Line(triangles,{c.X,c.Y-3},{c.X+3,c.Y},ink,1.5f);
                    GizmoDrawing::Line(triangles,{c.X,c.Y+3},{c.X+3,c.Y},ink,1.5f);
                }
            }
            GizmoDrawing::AddPass(builder,view,color,triangles,"EditorLightIcons");
        }
    }

    EditorScene::EditorScene() = default;
    EditorScene::~EditorScene() { Shutdown(); }

    void EditorScene::BindScene()
    {
        ++m_TreeRevision;
        auto& events = m_Scene->GetDelegates();
        m_ObjectsAdded = events.OnObjectsAdded.AddLambda([this](Engine::SceneObjectIds)
        {
            ++m_TreeRevision;
            m_bSceneDirty = true;
        });
        m_ObjectsRemoved = events.OnObjectsRemoved.AddLambda([this](Engine::SceneObjectIds ids)
        {
            ++m_TreeRevision;
            m_bSceneDirty = true;
            if (m_SelectedObjectId && std::ranges::find(ids, m_SelectedObjectId) != ids.end())
            {
                Select(-1);
            }
        });
        m_ObjectsChanged = events.OnObjectsChanged.AddLambda([this](Engine::SceneObjectIds ids, Engine::EObjectChange change)
        {
            if (change != Engine::EObjectChange::Name)
            {
                m_bSceneDirty = true;
            }
            if (change != Engine::EObjectChange::Name && change != Engine::EObjectChange::Hierarchy)
            {
                return;
            }
            ++m_TreeRevision;
            for (auto id : ids)
            {
                auto* component = m_Scene->FindObject(id);
                const int index = FindObjectIndex(component);
                if (index >= 0)
                {
                    m_Objects[index].Name = component->GetName();
                    m_bModified = true;
                }
            }
        });
    }

    void EditorScene::UnbindScene()
    {
        auto& events = m_Scene->GetDelegates();
        events.OnObjectsAdded.Remove(m_ObjectsAdded);
        events.OnObjectsRemoved.Remove(m_ObjectsRemoved);
        events.OnObjectsChanged.Remove(m_ObjectsChanged);
        ++m_TreeRevision;
    }

    void EditorScene::Initialize()
    {
        if (m_Scene)
        {
            return;
        }
        m_Scene.reset(Engine::GetRenderModuleInstance()->AllocateScene());
        BindScene();
        auto& sceneSetting = m_Scene->GetSceneSetting();
        sceneSetting.bDrawGrid = true;
        sceneSetting.bDrawLightHints = true;
        m_Camera.SetTarget({0, 0, 0});
        m_Camera.SetPosition({2, 2, 2});
        m_Camera.SetUp({0, 1, 0});
        m_Scene->FlushPendingUpdates();
        LOG_INFO("[Editor] Scene ready: 0 nodes");
    }

    void EditorScene::CreateDefaultLights()
    {
        const auto selection = m_SelectedObjectId;
        const bool modified = m_bModified;
        std::vector<Object> lights;
        const auto addLight = [&](const char* name, std::unique_ptr<Engine::LightComponent> light)
        {
            lights.push_back({name, std::move(light), m_NextObjectId++});
        };

        auto directional = std::make_unique<Engine::DirectionalLightComponent>();
        directional->SetDirection({-1, -1, -1});
        directional->SetColor({1, 1, 1});
        directional->SetIntensity(1);
        directional->SetCastShadow(true);
        addLight("Directional light",std::move(directional));

        auto point = std::make_unique<Engine::PointLightComponent>();
        point->SetWorldLocation({5, 4, 5});
        point->SetColor({1, 0.5f, 0.2f});
        point->SetIntensity(1);
        point->SetAttenuationRadius(10);
        point->SetCastShadow(true);
        addLight("Point light",std::move(point));

        auto spot = std::make_unique<Engine::SpotLightComponent>();
        spot->SetWorldLocation({3, 2, 0});
        spot->SetDirection({-1, -0.5f, 0});
        spot->SetColor({0.2f, 0.5f, 1});
        spot->SetIntensity(1);
        spot->SetAttenuationRadius(15);
        spot->SetInnerConeAngle(20);
        spot->SetOuterConeAngle(45);
        spot->SetCastShadow(true);
        addLight("Spot light",std::move(spot));

        auto sky = std::make_unique<Engine::SkyLightComponent>();
        auto& environments = Engine::EnvironmentLightResourceManager::Get();
        environments.ApplyEnvironment(*sky,environments.GetDefaultEnvironment());
        addLight("Sky light",std::move(sky));
        AddObjects(std::move(lights));
        SelectObject(selection);
        m_bModified = modified;
        m_Scene->FlushPendingUpdates();
        m_bSceneDirty = false;
    }

    void EditorScene::RemoveProjectObjects()
    {
        Select(-1);
        if (m_bSceneDirty)
        {
            m_Scene->FlushPendingUpdates();
        }
        std::vector<Engine::SceneComponent*> components;
        components.reserve(m_Objects.size());
        for (auto& object : m_Objects)
        {
            components.push_back(object.Component.get());
        }
        m_Scene->RemoveObjects(components);
        m_Scene->FlushPendingUpdates(); // Consume borrowed pointers before their owners go away.
        m_Objects.clear();
        m_bSceneDirty = false;
    }

    void EditorScene::Shutdown()
    {
        m_ViewTransitionStepsRemaining = 0;
        ClearTransformTargets();
        if (!m_Scene) return;
        m_Viewport = nullptr; // The application has already released its window submissions.
        RemoveProjectObjects();
        UnbindScene();
        Engine::EnvironmentLightResourceManager::Get().ReleaseUnused();
        RenderCore::EnqueueRenderCommand("Release editor scene resources", [scene = std::move(m_Scene)]() mutable { scene.reset(); });
    }

    void EditorScene::AddMesh(const std::shared_ptr<Engine::StaticMeshAsset>& asset)
    {
        std::vector<Object> batch;
        batch.push_back(PrepareMesh(asset, {}, {}));
        AddObjects(std::move(batch));
    }

    EditorScene::Object EditorScene::PrepareMesh(const std::shared_ptr<Engine::StaticMeshAsset>& asset, const std::string& objectName,
        const std::function<void(Engine::SceneComponent&)>& configure)
    {
        if (!asset || !m_Scene) throw std::invalid_argument("Cannot add a mesh without an asset and scene");
        Object object;
        object.Id = m_NextObjectId++;
        object.Name = objectName.empty() ? asset->GetName() + " #" + std::to_string(object.Id) : objectName;
        auto component = std::make_unique<Engine::StaticMeshComponent>();
        component->SetStaticMesh(asset->GetMesh());
        if (configure)
        {
            configure(*component);
        }
        object.Component = std::move(component);
        return object;
    }

    void EditorScene::AddObjects(std::vector<Object> batch)
    {
        if (batch.empty())
        {
            return;
        }
        WaitForLastDraw();
        std::vector<Engine::SceneComponent*> components;
        components.reserve(batch.size());
        for (auto& object : batch)
        {
            if (!object.Component || object.Component->GetSceneObjectId())
            {
                throw std::invalid_argument("Expected an unregistered editor component");
            }
            object.Component->SetName(object.Name);
            components.push_back(object.Component.get());
        }
        // Publish project ownership before the scene broadcasts the registration IDs.
        const size_t first = m_Objects.size();
        m_Objects.insert(m_Objects.end(), std::make_move_iterator(batch.begin()), std::make_move_iterator(batch.end()));
        if (m_Scene->AddObjects(components) != components.size())
        {
            m_Scene->FlushPendingUpdates();
            m_Scene->RemoveObjects(components);
            m_Scene->FlushPendingUpdates();
            m_Objects.resize(first);
            throw std::runtime_error("Cannot register the prepared scene objects");
        }
        m_bModified = true;
        Select(static_cast<int>(m_Objects.size()) - 1);
    }

    bool EditorScene::CanAddObject(EEditorSceneObject type) const
    {
        if (!m_Scene) return false;
        return type != EEditorSceneObject::SkyLight || std::none_of(m_Objects.begin(),m_Objects.end(),[](const auto& object) {
            const auto* light = dynamic_cast<const Engine::LightComponent*>(object.Component.get());
            return light && light->GetLightType() == Engine::ELightType::Sky;
        });
    }

    const EditorScene::Object& EditorScene::AddObject(EEditorSceneObject type, const std::string& objectName,
        const std::function<void(Engine::SceneComponent&)>& configure)
    {
        std::vector<Object> batch;
        PrepareObject(batch, type, objectName, configure);
        AddObjects(std::move(batch));
        return m_Objects.back();
    }

    const EditorScene::Object& EditorScene::PrepareObject(std::vector<Object>& batch, EEditorSceneObject type,
        const std::string& objectName, const std::function<void(Engine::SceneComponent&)>& configure)
    {
        if (!CanAddObject(type)) throw std::runtime_error("The scene is unavailable or already has a sky light");
        using Shape = Engine::EBasicMeshShape;
        const auto addShape = [&](Shape shape, const char* shapeName) -> const Object&
        {
            // Reuse the live geometry and its local distance field. Each component still owns its own properties.
            const auto path = std::string("builtin://shape/") + shapeName;
            for (const auto* objects : {&m_Objects, &batch})
            {
                for (const auto& object : *objects)
                {
                    const auto* component = dynamic_cast<const Engine::StaticMeshComponent*>(object.Component.get());
                    const auto* mesh = component ? component->GetStaticMesh() : nullptr;
                    const auto asset = mesh ? mesh->GetAsset() : nullptr;
                    if (asset && asset->GetPath() == path)
                    {
                        return batch.emplace_back(PrepareMesh(asset, objectName, configure));
                    }
                }
            }
            return batch.emplace_back(PrepareMesh(Engine::StaticMeshAsset::CreateShape(shape), objectName, configure));
        };
        std::unique_ptr<Engine::LightComponent> light;
        const char* name;
        switch (type)
        {
        case EEditorSceneObject::Cube: return addShape(Shape::Cube, "Cube");
        case EEditorSceneObject::Sphere: return addShape(Shape::Sphere, "Sphere");
        case EEditorSceneObject::Plane: return addShape(Shape::Plane, "Plane");
        case EEditorSceneObject::Cylinder: return addShape(Shape::Cylinder, "Cylinder");
        case EEditorSceneObject::PointLight:
        {
            auto point = std::make_unique<Engine::PointLightComponent>();
            point->SetAttenuationRadius(10); light = std::move(point); name = "Point light"; break;
        }
        case EEditorSceneObject::SpotLight:
        {
            auto spot = std::make_unique<Engine::SpotLightComponent>();
            spot->SetDirection({0,-1,0}); spot->SetAttenuationRadius(15);
            spot->SetInnerConeAngle(20); spot->SetOuterConeAngle(45);
            light = std::move(spot); name = "Spot light"; break;
        }
        case EEditorSceneObject::DirectionalLight:
        {
            auto directional = std::make_unique<Engine::DirectionalLightComponent>();
            directional->SetDirection({-1,-1,-1}); light = std::move(directional); name = "Directional light"; break;
        }
        case EEditorSceneObject::SkyLight:
        {
            for (const auto& object : batch)
            {
                if (dynamic_cast<Engine::SkyLightComponent*>(object.Component.get()))
                {
                    throw std::invalid_argument("The batch already has a sky light");
                }
            }
            auto sky = std::make_unique<Engine::SkyLightComponent>();
            auto& environments = Engine::EnvironmentLightResourceManager::Get();
            environments.ApplyEnvironment(*sky,environments.GetDefaultEnvironment());
            light = std::move(sky); name = "Sky light"; break;
        }
        default: throw std::invalid_argument("Unknown scene object type");
        }
        light->SetColor({1,1,1}); light->SetIntensity(1); light->SetCastShadow(true);
        if (configure)
        {
            configure(*light);
        }
        const auto id = m_NextObjectId++;
        batch.push_back({objectName.empty() ? std::string(name) + " #" + std::to_string(id) : objectName, std::move(light), id});
        return batch.back();
    }

    void EditorScene::ClearObjects()
    {
        ClearTransformTargets();
        WaitForLastDraw();
        RemoveProjectObjects();
        m_ProjectAssets.clear();
        m_NextObjectId = 1;
        m_bModified = false;
        Engine::EnvironmentLightResourceManager::Get().ReleaseUnused();
        m_Camera.SetTarget({0,0,0}); m_Distance = 3.4641f;
        SetViewDirection(EEditorViewDirection::Orbit);
    }

    void EditorScene::ReplaceObjects(Engine::ProjectSnapshot snapshot)
    {
        auto& objects = snapshot.Nodes;
        std::shared_ptr<Engine::SceneInterface> scene(Engine::GetRenderModuleInstance()->AllocateScene());
        scene->GetSceneSetting().bDrawGrid = true;
        scene->GetSceneSetting().bDrawLightHints = true;
        scene->GetSceneSetting().bEnableGlobalIllumination = m_Scene->GetSceneSetting().bEnableGlobalIllumination;
        scene->GetSceneSetting().GlobalIlluminationMethod = m_Scene->GetSceneSetting().GlobalIlluminationMethod;
        // Stage registration before replacing the current scene. These owners stay
        // alive until their borrowed registration/removal commands are consumed.
        std::vector<Engine::SceneComponent*> components;
        components.reserve(objects.size());
        for (auto& object : objects)
        {
            object.Component->SetName(object.Name);
            components.push_back(object.Component.get());
        }
        try
        {
            if (scene->AddObjects(components) != components.size())
            {
                throw std::runtime_error("Cannot register scene snapshot");
            }
            scene->FlushPendingUpdates();
        }
        catch (...)
        {
            scene->RemoveObjects(components);
            scene->FlushPendingUpdates();
            throw;
        }
        ClearObjects();
        UnbindScene();
        m_Scene = std::move(scene);
        m_Objects = std::move(objects);
        BindScene();
        m_ProjectAssets = std::move(snapshot.Assets);
        for (const auto& object : m_Objects) m_NextObjectId = std::max(m_NextObjectId,object.Id + 1);
        m_bModified = false;
    }

    int EditorScene::FindObjectIndex(const Engine::SceneComponent* component) const
    {
        for (size_t i=0; i<m_Objects.size(); ++i)
            if (m_Objects[i].Component.get()==component) return static_cast<int>(i);
        return -1;
    }

    void EditorScene::SelectAt(Core::Float2 position)
    {
        const auto* view=m_ViewFamily.GetView(0);
        Core::Ray ray;float maximum;
        if (!m_Scene || !view || !view->MakeRay(position,ray,maximum)) return;
        // Solid geometry takes priority over light icons and range hints.
        Engine::ScenePickResult result;
        if (m_Scene->Raycast(ray,maximum,result,Engine::EScenePickFilter::Meshes))
        { SelectObject(result.Component->GetSceneObjectId());return; }
        const auto icons=BuildLightIcons(*view,m_Objects);
        for (auto icon=icons.rbegin(); icon!=icons.rend(); ++icon)
            if (std::abs(position.X-icon->Center.X)+std::abs(position.Y-icon->Center.Y)<=LightIconRadius)
            { Select(icon->ObjectIndex);return; }
        SelectObject(m_Scene->Raycast(ray,maximum,result,Engine::EScenePickFilter::Lights) ? result.Component->GetSceneObjectId() : 0);
    }

    bool EditorScene::ApplyMaterialAt(const std::shared_ptr<Engine::MaterialAsset>& material, const Core::Float2& viewportPosition)
    {
        if (!material || !material->GetMaterial()) throw std::invalid_argument("A valid material asset is required");
        if (material->GetMaterial()->GetBlendMode()!=Engine::EBlendMode::Opaque)
            throw std::runtime_error("The scene renderer currently supports Opaque materials only");
        const auto* view=m_ViewFamily.GetView(0);
        if (!m_Scene || !view) return false;
        Core::Ray ray;float maximum;
        if (!view->MakeRay({viewportPosition.X*view->Viewport.Width,viewportPosition.Y*view->Viewport.Height},ray,maximum)) return false;
        Engine::ScenePickResult result;
        if (!m_Scene->Raycast(ray,maximum,result)) return false;
        const int index=FindObjectIndex(result.Component);
        auto* component=dynamic_cast<Engine::StaticMeshComponent*>(result.Component);
        if (index<0 || !component || result.MaterialIndex<0) return false;
        WaitForLastDraw();
        component->SetMaterial(result.MaterialIndex,material->GetMaterial());
        Select(index);m_Scene->NotifyComponentChanged(component);m_bSceneDirty=true; m_bModified=true;
        return true;
    }

    void EditorScene::DuplicateSelected()
    {
        auto* selected = GetSelectedMesh();
        if (!selected) return;
        auto asset = selected->GetStaticMesh()->GetAsset();
        const auto location = selected->GetLocalLocation() + Core::Float3{1.5f, 0, 0};
        const auto rotation = selected->GetLocalRotation();
        const auto scale = selected->GetLocalScale();
        AddMesh(asset);
        GetSelected()->SetLocalLocation(location);
        GetSelected()->SetLocalRotation(rotation);
        GetSelected()->SetLocalScale(scale);
        for (uint32_t slot = 0; slot < selected->GetNumMaterials(); ++slot)
        {
            auto* source = selected->GetMaterial(slot);
            if (!source) continue;
            GetSelectedMesh()->SetMaterial(slot, source->GetAsset()->GetMaterial());
            if (const auto* instance = selected->GetMaterialInstance(slot))
                for (const auto& definition : source->GetParameterDefinitions())
                    if (instance->HasOverride(definition.Name, definition.Type))
                        GetSelectedMesh()->SetMaterialParameter(slot, definition.Name,
                            instance->GetParameter(definition.Name, definition.Type)->GetValueVariant());
        }
        NotifySelectedChanged();
    }

    void EditorScene::RemoveSelected()
    {
        auto* selected = GetSelected();
        if (!selected || m_SelectedIndex < 0) return;
        ClearTransformTargets();
        WaitForLastDraw();
        if (m_bSceneDirty) m_Scene->FlushPendingUpdates();
        std::unordered_set<Engine::SceneComponent*> removed;
        for (auto& object : m_Objects) {
            for (auto* ancestor=object.Component.get(); ancestor; ancestor=ancestor->GetAttachParent())
                if (ancestor==selected) { removed.insert(object.Component.get()); break; }
        }
        std::vector<Engine::SceneComponent*> components(removed.begin(), removed.end());
        m_Scene->RemoveObjects(components);
        // Pending removal borrows the component: consume it before destroying its owner.
        m_Scene->FlushPendingUpdates();
        m_bSceneDirty = false;
        m_Objects.erase(std::remove_if(m_Objects.begin(),m_Objects.end(),[&](const auto& object) { return removed.contains(object.Component.get()); }),m_Objects.end());
        Engine::EnvironmentLightResourceManager::Get().ReleaseUnused();
        Engine::AssetResourceMgr::ReleaseUnused();
        m_bModified = true;
        LOG_INFO("[Editor] Removed node; count=%zu", m_Objects.size());
    }
    void EditorScene::Select(int index)
    {
        auto* component = index >= 0 && index < static_cast<int>(m_Objects.size()) ? m_Objects[index].Component.get() : nullptr;
        SetSelection(component, index);
    }

    void EditorScene::SelectObject(Engine::SceneObjectId id)
    {
        auto* component = m_Scene ? m_Scene->FindObject(id) : nullptr;
        SetSelection(component, component ? FindObjectIndex(component) : -1);
    }

    void EditorScene::SetSelection(Engine::SceneComponent* component, int projectIndex)
    {
        const auto id = component ? component->GetSceneObjectId() : 0;
        if (id != m_SelectedObjectId)
        {
            ClearTransformTargets();
        }
        m_SelectedObjectId = id;
        m_SelectedIndex = id ? projectIndex : -1;
        if (m_Scene)
        {
            auto& settings = m_Scene->GetSceneSetting();
            settings.LightHintTarget = dynamic_cast<Engine::LightComponent*>(component);
            settings.HighlightedObject = dynamic_cast<Engine::StaticMeshComponent*>(component) ? id : 0;
        }
    }
    void EditorScene::SetTranslationTarget(Engine::SceneComponent* component)
    {
        if (component && component->GetSceneOwner() != m_Scene.get())
            throw std::invalid_argument("Translation target must belong to the editor scene");
        if (component && m_TranslationGizmo.GetTarget() != component) ClearTransformTargets();
        m_TranslationGizmo.SetTarget(component);
    }
    void EditorScene::SetRotationTarget(Engine::SceneComponent* component)
    {
        if (component && component->GetSceneOwner() != m_Scene.get())
            throw std::invalid_argument("Rotation target must belong to the editor scene");
        if (component && m_RotationGizmo.GetTarget() != component) ClearTransformTargets();
        m_RotationGizmo.SetTarget(component);
    }
    void EditorScene::SetScaleTarget(Engine::SceneComponent* component)
    {
        if (component && component->GetSceneOwner() != m_Scene.get())
            throw std::invalid_argument("Scale target must belong to the editor scene");
        if (component && m_ScaleGizmo.GetTarget() != component) ClearTransformTargets();
        m_ScaleGizmo.SetTarget(component);
    }
    void EditorScene::ClearTransformTargets()
    {
        m_bPickPending = false;
        m_TranslationGizmo.SetTarget(nullptr);
        m_RotationGizmo.SetTarget(nullptr);
        m_ScaleGizmo.SetTarget(nullptr);
    }
    void EditorScene::ClearTransformHover()
    { m_TranslationGizmo.ClearHover(); m_RotationGizmo.ClearHover(); m_ScaleGizmo.ClearHover(); }
    void EditorScene::EndTransformDrag()
    { m_bPickPending=false; m_TranslationGizmo.EndDrag(); m_RotationGizmo.EndDrag(); m_ScaleGizmo.EndDrag(); ClearTransformHover(); }
    bool EditorScene::IsTransformDragging() const
    { return m_TranslationGizmo.IsDragging() || m_RotationGizmo.IsDragging() || m_ScaleGizmo.IsDragging(); }
    Engine::SceneComponent* EditorScene::GetSelected() const
    {
        return m_Scene && m_SelectedObjectId ? m_Scene->FindObject(m_SelectedObjectId) : nullptr;
    }
    Engine::StaticMeshComponent* EditorScene::GetSelectedMesh() const
    { return dynamic_cast<Engine::StaticMeshComponent*>(GetSelected()); }
    void EditorScene::NotifySelectedChanged()
    {
        if (auto* component = GetSelected())
        {
            WaitForLastDraw();
            m_Scene->NotifyComponentChanged(component);
            m_bSceneDirty = true; m_bModified = true;
        }
    }
    void EditorScene::NotifyMaterialsChanged()
    {
        WaitForLastDraw();
        for (const auto& object : m_Objects)
            if (dynamic_cast<Engine::StaticMeshComponent*>(object.Component.get())) m_Scene->NotifyComponentChanged(object.Component.get());
        m_bSceneDirty = true; m_bModified = true;
    }
    void EditorScene::FocusSelected()
    {
        if (auto* component = GetSelected())
        {
            EndTransformDrag();
            m_Camera.SetTarget(component->GetWorldLocation());
            UpdateCamera();
        }
    }

    void EditorScene::SetViewDirection(EEditorViewDirection direction)
    {
        m_ViewTransitionStepsRemaining = 0;
        // Keep the current pivot and distance. These angles also let an orbit drag
        // continue from the chosen axis instead of jumping to the old camera angle.
        constexpr float halfPi = 1.5707963268f;
        switch (direction)
        {
        case EEditorViewDirection::Top: m_Yaw = -halfPi; m_Pitch = -halfPi; break;
        case EEditorViewDirection::Bottom: m_Yaw = -halfPi; m_Pitch = halfPi; break;
        case EEditorViewDirection::Left: m_Yaw = 0; m_Pitch = 0; break;
        case EEditorViewDirection::Right: m_Yaw = 2 * halfPi; m_Pitch = 0; break;
        case EEditorViewDirection::Front: m_Yaw = -halfPi; m_Pitch = 0; break;
        case EEditorViewDirection::Back: m_Yaw = halfPi; m_Pitch = 0; break;
        case EEditorViewDirection::Orbit: m_Yaw = -2.3561945f; m_Pitch = -0.6154797f; break;
        default: throw std::invalid_argument("Unknown editor view direction");
        }
        m_ViewDirection = direction;
        EndTransformDrag();
        m_OrbitUp = {0,1,0};
        m_PressedAxis = -1;
        m_bAxisDragging = false;
        m_bRotating = m_bPanning = false;
        UpdateCamera();
    }

    void EditorScene::BeginViewTransition(EEditorViewDirection direction)
    {
        if (m_ViewTransitionStepsRemaining == 0 && m_ViewDirection == direction)
        {
            return;
        }

        EndTransformDrag();
        const auto basis = GetCameraBasis(direction, m_Yaw, m_Pitch, m_OrbitUp);
        m_ViewTransitionStart = Core::GetQuaternionRotation(m_Camera.GetViewMatrix());
        m_ViewTransitionTarget = Core::GetQuaternionRotation(Core::LookAtRH(-basis.Forward, {0, 0, 0}, basis.Up));
        m_ViewTransitionDirection = direction;
        m_ViewTransitionStepsRemaining = ViewTransitionSteps;
    }

    void EditorScene::AdvanceViewTransition()
    {
        // Freeze the displayed basis during an axis press so the same sphere can be released or dragged.
        if (m_ViewTransitionStepsRemaining == 0 || m_PressedAxis >= 0)
        {
            return;
        }
        if (--m_ViewTransitionStepsRemaining == 0)
        {
            SetViewDirection(m_ViewTransitionDirection);
            return;
        }

        const float alpha = static_cast<float>(ViewTransitionSteps - m_ViewTransitionStepsRemaining) / ViewTransitionSteps;
        const auto rotation = Core::MakeRotationMatrix(Core::Slerp(m_ViewTransitionStart, m_ViewTransitionTarget, alpha));
        // These are view-matrix rows: screen up and the inverse of camera forward in world space.
        const Core::Float3 forward{-rotation(2, 0), -rotation(2, 1), -rotation(2, 2)};
        m_OrbitUp = {rotation(1, 0), rotation(1, 1), rotation(1, 2)};
        m_Yaw = std::atan2(forward.Z, forward.X);
        m_Pitch = std::atan2(forward.Y, std::hypot(forward.X, forward.Z));
        m_ViewDirection = EEditorViewDirection::Orbit;
        m_Camera.SetUp(m_OrbitUp);
        m_Camera.SetPosition(m_Camera.GetTarget() - forward * m_Distance);
    }

    void EditorScene::Draw(Engine::Viewport* viewport)
    {
        if (!m_Scene || !viewport) return;
        m_Viewport = viewport;
        AdvanceViewTransition();
        if (m_bSceneDirty)
        {
            WaitForLastDraw();
        }
        const float aspect = static_cast<float>(viewport->GetWidth()) / std::max(1, viewport->GetHeight());
        m_Camera.SetPerspective(Core::DegToRad(45.0f), aspect, 0.1f, 1000);
        Engine::SceneView view;
        view.CameraWorldPos = m_Camera.GetPosition();
        view.NearClip = m_Camera.GetNearPlane();
        view.FarClip = m_Camera.GetFarPlane();
        view.ViewMatrix = m_Camera.GetViewMatrix();
        view.ProjectionMatrix = m_Camera.GetProjectionMatrix();
        view.ViewProjectionMatrix = view.ProjectionMatrix * view.ViewMatrix;
        view.InvViewProjectionMatrix = Core::Inverse(view.ViewProjectionMatrix);
        view.bDepthRangeZeroToOne = true;
        view.Viewport.Width = viewport->GetWidth();
        view.Viewport.Height = viewport->GetHeight();
        view.DrawExtensions.push_back({[this](auto& builder, const auto& sceneView, auto color, auto depth) {
            AddLightIcons(builder,sceneView,color,m_Objects,m_SelectedIndex);
            m_TranslationGizmo.AddPass(builder,sceneView,color);
            m_RotationGizmo.AddPass(builder,sceneView,color);
            m_ScaleGizmo.AddPass(builder,sceneView,color);
        }, true});
        view.DrawExtensions.push_back({[this](auto& builder, const auto& sceneView, auto color, auto depth) {
            const int hovered=ViewAxes::HitTest(sceneView.ViewMatrix,sceneView.Viewport.Width,sceneView.Viewport.Height,m_ViewportPointer);
            ViewAxes::AddPass(builder,sceneView,color,m_PressedAxis>=0 ? m_PressedAxis : hovered);
        }, true});
        m_ViewFamily.Scene = m_Scene.get();
        m_ViewFamily.RenderTarget = viewport;
        m_ViewFamily.ClearViews();
        m_ViewFamily.AddView(view);
        m_ViewFamily.BuildAllViews();
        auto* renderer = Engine::GetRenderModuleInstance();
        if (m_bSceneDirty)
        {
            RenderCore::ExecuteSync("Update and draw editor scene", [this, renderer]
            {
                m_Scene->FlushPendingUpdates();
                m_bSceneDirty = false;
                renderer->BeginRender(&m_ViewFamily);
            });
        }
        else
        {
            renderer->BeginRender(&m_ViewFamily);
        }
    }
    bool EditorScene::OnMouseButton(const SlateCore::MouseButtonEvent& event)
    {
        UpdateViewportHover({static_cast<float>(event.X),static_cast<float>(event.Y)});
        const bool pressed = event.Event != SlateCore::EInputEvent::Released;
        if (event.Button == SlateCore::EMouseButton::Left)
        {
            if (!pressed && IsTransformDragging())
            {
                EndTransformDrag();
                if (const auto* view = m_ViewFamily.GetView(0))
                {
                    m_TranslationGizmo.UpdateHover(*view,{static_cast<float>(event.X),static_cast<float>(event.Y)});
                    m_RotationGizmo.UpdateHover(*view,{static_cast<float>(event.X),static_cast<float>(event.Y)});
                    m_ScaleGizmo.UpdateHover(*view,{static_cast<float>(event.X),static_cast<float>(event.Y)});
                }
                return true;
            }
            if (pressed && m_Viewport && !m_bRotating && !m_bPanning)
            {
                m_PressedAxis = ViewAxes::HitTest(m_Camera.GetViewMatrix(),m_Viewport->GetWidth(),m_Viewport->GetHeight(),
                    {static_cast<float>(event.X),static_cast<float>(event.Y)});
                if (m_PressedAxis < 0)
                {
                    m_ViewTransitionStepsRemaining = 0;
                    const auto* view = m_ViewFamily.GetView(0);
                    const Core::Float2 position{static_cast<float>(event.X),static_cast<float>(event.Y)};
                    if (!view) return false;
                    if (m_TranslationGizmo.BeginDrag(*view,position) ||
                        m_RotationGizmo.BeginDrag(*view,position) || m_ScaleGizmo.BeginDrag(*view,position)) return true;
                    Core::Ray ray; float maximum;
                    if (!view->MakeRay(position,ray,maximum)) return false;
                    m_PickPressPosition=position;m_bPickPending=true;m_bPickMoved=false;
                    return true;
                }
                ClearTransformHover();
                m_AxisPressPosition = {static_cast<float>(event.X),static_cast<float>(event.Y)};
                m_AxisStartOffset = m_Camera.GetPosition()-m_Camera.GetTarget();
                m_AxisStartUp = Core::Normalize(m_Camera.GetUp());
                m_bAxisDragging = false;
                return true;
            }
            if (!pressed && m_PressedAxis >= 0)
            {
                const int endpoint = m_PressedAxis;
                const bool click = !m_bAxisDragging && m_Viewport && endpoint == ViewAxes::HitTest(m_Camera.GetViewMatrix(),
                    m_Viewport->GetWidth(),m_Viewport->GetHeight(),{static_cast<float>(event.X),static_cast<float>(event.Y)});
                m_PressedAxis = -1; m_bAxisDragging = false;
                if (click)
                {
                    const EEditorViewDirection directions[] = {EEditorViewDirection::Right,EEditorViewDirection::Left,
                        EEditorViewDirection::Top,EEditorViewDirection::Bottom,EEditorViewDirection::Front,EEditorViewDirection::Back};
                    BeginViewTransition(directions[endpoint]);
                }
                return true;
            }
            if (!pressed && m_bPickPending)
            {
                const Core::Float2 position{static_cast<float>(event.X),static_cast<float>(event.Y)};
                const bool click=!m_bPickMoved && (position-m_PickPressPosition).LengthSquared()<16;
                m_bPickPending=false;
                if (click) SelectAt(position);
                return true;
            }
            return false;
        }
        m_bPickPending=false;
        if (m_PressedAxis >= 0 || IsTransformDragging()) return true;
        ClearTransformHover();
        if (pressed && (event.Button == SlateCore::EMouseButton::Right || event.Button == SlateCore::EMouseButton::Middle))
        {
            m_ViewTransitionStepsRemaining = 0;
        }
        if (event.Button == SlateCore::EMouseButton::Right) { m_bRotating = pressed; return true; }
        if (event.Button == SlateCore::EMouseButton::Middle) { m_bPanning = pressed; return true; }
        return false;
    }
    bool EditorScene::OnMouseMove(const SlateCore::MouseMoveEvent& event)
    {
        UpdateViewportHover({static_cast<float>(event.X),static_cast<float>(event.Y)});
        if (m_bPickPending)
        {
            if ((m_ViewportPointer-m_PickPressPosition).LengthSquared()>=16) m_bPickMoved=true;
            return true;
        }
        if (IsTransformDragging())
        {
            const auto* view = m_ViewFamily.GetView(0);
            const Core::Float2 position{static_cast<float>(event.X),static_cast<float>(event.Y)};
            Core::Float3 value;
            if (!view) return true;
            if (m_TranslationGizmo.IsDragging() && m_TranslationGizmo.Drag(*view,position,value) &&
                (value-m_TranslationGizmo.GetTarget()->GetWorldLocation()).LengthSquared() > 1e-12f)
            {
                // PrimitiveComponent's dirty override is a placeholder. Publish
                // explicitly, as the node inspector does, after the normal wait.
                WaitForLastDraw();
                m_TranslationGizmo.GetTarget()->SetWorldLocation(value);
                m_Scene->NotifyComponentChanged(m_TranslationGizmo.GetTarget());
                m_bSceneDirty = true; m_bModified = true;
            }
            else if (m_RotationGizmo.IsDragging() && m_RotationGizmo.Drag(*view,position,value) &&
                (value-m_RotationGizmo.GetTarget()->GetLocalRotation()).LengthSquared() > 1e-12f)
            {
                WaitForLastDraw();
                m_RotationGizmo.GetTarget()->SetLocalRotation(value);
                m_Scene->NotifyComponentChanged(m_RotationGizmo.GetTarget());
                m_bSceneDirty = true; m_bModified = true;
            }
            else if (m_ScaleGizmo.IsDragging() && m_ScaleGizmo.Drag(*view,position,value) &&
                (value-m_ScaleGizmo.GetTarget()->GetLocalScale()).LengthSquared() > 1e-12f)
            {
                WaitForLastDraw();
                m_ScaleGizmo.GetTarget()->SetLocalScale(value);
                m_Scene->NotifyComponentChanged(m_ScaleGizmo.GetTarget());
                m_bSceneDirty = true; m_bModified = true;
            }
            return true;
        }
        if (m_PressedAxis >= 0)
        {
            const float dx = event.X-m_AxisPressPosition.X, dy = event.Y-m_AxisPressPosition.Y;
            if (dx*dx+dy*dy >= 16) m_bAxisDragging = true;
            if (m_bAxisDragging)
            {
                m_ViewTransitionStepsRemaining = 0;
                // Compose yaw and pitch from the press-time basis. Rotate the up
                // vector with pitch as well, so pole views stay continuous.
                const auto rotate = [](const Core::Float3& vector, const Core::Float3& axis, float angle) {
                    const float cosine = std::cos(angle), sine = std::sin(angle);
                    return vector*cosine + Core::Cross(axis,vector)*sine +
                        axis*(Core::Dot(axis,vector)*(1-cosine));
                };
                const auto yawOffset = rotate(m_AxisStartOffset,m_AxisStartUp,-dx*0.005f);
                const auto right = Core::Normalize(Core::Cross(m_AxisStartUp,yawOffset));
                const auto offset = rotate(yawOffset,right,-dy*0.005f);
                const auto forward = -Core::Normalize(offset);
                m_Yaw = std::atan2(forward.Z,forward.X);
                m_Pitch = std::asin(std::clamp(forward.Y,-1.0f,1.0f));
                m_OrbitUp = rotate(m_AxisStartUp,right,-dy*0.005f);
                m_ViewDirection = EEditorViewDirection::Orbit;
                m_Camera.SetUp(m_OrbitUp);
                m_Camera.SetPosition(m_Camera.GetTarget()+offset);
            }
            return true;
        }
        if (m_bRotating)
        {
            m_OrbitUp = {0,1,0};
            m_ViewDirection = EEditorViewDirection::Orbit;
            m_Yaw += event.DeltaX * 0.005f;
            m_Pitch = std::clamp(m_Pitch - event.DeltaY * 0.005f, -1.5f, 1.5f);
            UpdateCamera();
            return true;
        }
        if (m_bPanning)
        {
            const auto forward = Core::Normalize(m_Camera.GetTarget() - m_Camera.GetPosition());
            const auto right = Core::Normalize(Core::Cross(forward, m_Camera.GetUp()));
            const auto up = Core::Normalize(Core::Cross(right, forward));
            const auto offset = (-right * static_cast<float>(event.DeltaX) + up * static_cast<float>(event.DeltaY)) * (0.005f * m_Distance);
            m_Camera.SetTarget(m_Camera.GetTarget() + offset);
            UpdateCamera();
            return true;
        }
        if (const auto* view = m_ViewFamily.GetView(0))
        {
            if (m_Viewport && ViewAxes::HitTest(m_Camera.GetViewMatrix(),m_Viewport->GetWidth(),m_Viewport->GetHeight(),
                {static_cast<float>(event.X),static_cast<float>(event.Y)}) < 0)
            {
                const Core::Float2 position{static_cast<float>(event.X),static_cast<float>(event.Y)};
                m_TranslationGizmo.UpdateHover(*view,position);
                m_RotationGizmo.UpdateHover(*view,position);
                m_ScaleGizmo.UpdateHover(*view,position);
            }
            else ClearTransformHover();
        }
        return false;
    }
    bool EditorScene::OnMouseWheel(const SlateCore::MouseWheelEvent& event)
    {
        m_bPickPending=false;
        if (m_PressedAxis >= 0 || IsTransformDragging()) return true;
        ClearTransformHover();
        m_Distance = std::clamp(m_Distance - event.Delta * 0.25f, 0.2f, 1000.0f);
        UpdateCamera();
        return true;
    }
    bool EditorScene::OnFocusLost()
    {
        m_bPickPending=false;m_ViewportPointer={-1,-1};
        EndTransformDrag();
        m_bRotating = m_bPanning = m_bAxisDragging = false; m_PressedAxis = -1; return true;
    }
    void EditorScene::OnViewportResized(int, int)
    { m_bPickPending=false; m_ViewportPointer={-1,-1}; EndTransformDrag(); }
    void EditorScene::WaitForLastDraw()
    {
        if (!m_Viewport || !m_Viewport->GetRenderTarget()) return;
        // UI sampling updates this tracker at its actual submission. Its completion
        // also covers the scene draw it waited on, before scene buffers are rebuilt.
        const auto fence = m_Viewport->GetRenderTarget()->GetTracker().GetLastAccessFence();
        if (fence.Value) RHI::GRHIApi->GetQueue(fence.QueueType)->WaitValue(fence.Value);
    }
    void EditorScene::UpdateCamera()
    {
        const auto basis = GetCameraBasis(m_ViewDirection, m_Yaw, m_Pitch, m_OrbitUp);
        m_Camera.SetUp(basis.Up);
        m_Camera.SetPosition(m_Camera.GetTarget() - basis.Forward * m_Distance);
    }
}
