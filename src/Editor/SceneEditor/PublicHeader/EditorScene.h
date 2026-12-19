#pragma once
#include "ViewportClient.h"
#include "Camera.h"
#include "SceneView.h"
#include "EditorTranslationGizmo.h"
#include "ProjectArchive.h"
#include "Delegates/SceneDelegates.h"
#include "Quaternion.hpp"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Engine
{
    class SceneInterface;
    class StaticMeshAsset;
    class MaterialAsset;
    class StaticMeshComponent;
    class LightComponent;
}

namespace Editor
{
    enum class EEditorViewDirection { Orbit, Top, Bottom, Left, Right, Front, Back };
    enum class EEditorSceneObject { PointLight, SpotLight, DirectionalLight, SkyLight, Cube, Sphere, Plane, Cylinder };

    // Scene-editor session and viewport client; assets still own real resources.
    class SCENEEDITOR_API EditorScene final : public Engine::ViewportClient
    {
    public:
        using Object = Engine::ProjectNode;
        EditorScene();
        ~EditorScene() override;
        void Initialize();
        void CreateDefaultLights();
        void Shutdown();
        void ClearObjects();
        void ReplaceObjects(Engine::ProjectSnapshot snapshot);
        const std::vector<Engine::AssetSP>& GetProjectAssets() const { return m_ProjectAssets; }
        void SetProjectAssets(std::vector<Engine::AssetSP> assets) { m_ProjectAssets = std::move(assets); }
        bool HasUnsavedChanges() const { return m_bModified; }
        void MarkSaved() { m_bModified = false; }
        void AddMesh(const std::shared_ptr<Engine::StaticMeshAsset>& asset);
        bool CanAddObject(EEditorSceneObject type) const;
        const Object& AddObject(EEditorSceneObject type, const std::string& objectName = {},
            const std::function<void(Engine::SceneComponent&)>& configure = {});
        const Object& PrepareObject(std::vector<Object>& batch, EEditorSceneObject type, const std::string& objectName,
            const std::function<void(Engine::SceneComponent&)>& configure);
        void AddObjects(std::vector<Object> batch);
        bool ApplyMaterialAt(const std::shared_ptr<Engine::MaterialAsset>& material, const Core::Float2& viewportPosition);
        void DuplicateSelected();
        void RemoveSelected();
        void Select(int index);
        void SelectObject(Engine::SceneObjectId id);
        Engine::SceneObjectId GetSelectedObjectId() const { return m_SelectedObjectId; }
        uint64_t GetTreeRevision() const { return m_TreeRevision; }
        const std::shared_ptr<Engine::SceneInterface>& GetSharedScene() const { return m_Scene; }
        int GetSelectedIndex() const { return m_SelectedIndex; }
        Engine::SceneComponent* GetSelected() const;
        Engine::StaticMeshComponent* GetSelectedMesh() const;
        const std::vector<Object>& GetObjects() const { return m_Objects; }
        Engine::SceneInterface* GetSceneInterface() const { return m_Scene.get(); }
        const Engine::SceneView* GetCurrentView() const
        {
            const auto& views = m_ViewFamily.GetViews();
            return views.empty() ? nullptr : &views.front();
        }
        void NotifySelectedChanged();
        void NotifyMaterialsChanged();
        void SetTranslationTarget(Engine::SceneComponent* component);
        Engine::SceneComponent* GetTranslationTarget() const { return m_TranslationGizmo.GetTarget(); }
        void ClearTranslationHover() { m_TranslationGizmo.ClearHover(); }
        void SetRotationTarget(Engine::SceneComponent* component);
        Engine::SceneComponent* GetRotationTarget() const { return m_RotationGizmo.GetTarget(); }
        void SetScaleTarget(Engine::SceneComponent* component);
        Engine::SceneComponent* GetScaleTarget() const { return m_ScaleGizmo.GetTarget(); }
        void ClearTransformHover();
        void FocusSelected();
        void SetViewDirection(EEditorViewDirection direction);
        EEditorViewDirection GetViewDirection() const { return m_ViewDirection; }
        void Draw(Engine::Viewport* viewport) override;
        // The host also refreshes this before Draw, so leaving the viewport or
        // hovering a GUI overlay clears orientation-axis hover without input capture.
        void UpdateViewportHover(Core::Float2 position) { m_ViewportPointer = position; }
        bool OnMouseButton(const SlateCore::MouseButtonEvent& event) override;
        bool OnMouseMove(const SlateCore::MouseMoveEvent& event) override;
        bool OnMouseWheel(const SlateCore::MouseWheelEvent& event) override;
        bool OnFocusLost() override;
        void OnViewportResized(int width, int height) override;
    private:
        void SetSelection(Engine::SceneComponent* component, int projectIndex);
        void BindScene();
        void UnbindScene();
        void RemoveProjectObjects();
        Object PrepareMesh(const std::shared_ptr<Engine::StaticMeshAsset>& asset, const std::string& objectName,
            const std::function<void(Engine::SceneComponent&)>& configure);
        void UpdateCamera();
        void BeginViewTransition(EEditorViewDirection direction);
        void AdvanceViewTransition();
        void WaitForLastDraw();
        void ClearTransformTargets();
        void EndTransformDrag();
        bool IsTransformDragging() const;
        void SelectAt(Core::Float2 position);
        int FindObjectIndex(const Engine::SceneComponent* component) const;
        Engine::Viewport* m_Viewport = nullptr;
        std::shared_ptr<Engine::SceneInterface> m_Scene;
        Engine::DelegateHandle m_ObjectsAdded;
        Engine::DelegateHandle m_ObjectsRemoved;
        Engine::DelegateHandle m_ObjectsChanged;
        Engine::SceneObjectId m_SelectedObjectId = 0;
        uint64_t m_TreeRevision = 0;
        std::vector<Object> m_Objects;
        std::vector<Engine::AssetSP> m_ProjectAssets;
        Engine::Camera m_Camera;
        Engine::SceneViewFamily m_ViewFamily;
        EditorTranslationGizmo m_TranslationGizmo;
        EditorRotationGizmo m_RotationGizmo;
        EditorScaleGizmo m_ScaleGizmo;
        int m_SelectedIndex = -1;
        uint64_t m_NextObjectId = 1;
        float m_Distance = 3.4641f;
        float m_Yaw = -2.3561945f;
        float m_Pitch = -0.6154797f;
        Core::Float3 m_OrbitUp{0,1,0};
        int m_PressedAxis = -1;
        Core::Float2 m_AxisPressPosition;
        Core::Float3 m_AxisStartOffset;
        Core::Float3 m_AxisStartUp;
        bool m_bAxisDragging = false;
        EEditorViewDirection m_ViewDirection = EEditorViewDirection::Orbit;
        EEditorViewDirection m_ViewTransitionDirection = EEditorViewDirection::Orbit;
        Core::Quat m_ViewTransitionStart;
        Core::Quat m_ViewTransitionTarget;
        int m_ViewTransitionStepsRemaining = 0;
        bool m_bRotating = false;
        bool m_bPanning = false;
        bool m_bSceneDirty = false;
        bool m_bModified = false;
        Core::Float2 m_ViewportPointer{-1,-1};
        Core::Float2 m_PickPressPosition;
        bool m_bPickPending = false;
        bool m_bPickMoved = false;
    };
}
