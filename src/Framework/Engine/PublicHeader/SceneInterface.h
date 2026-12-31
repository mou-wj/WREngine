// SceneInterface.h
// Interface-only scene abstraction for Renderer-side access.
#pragma once
#include "EngineExport.h"
#include "Delegates/SceneDelegates.h"
#include <map>
#include "Math.hpp"
#include <cstdint>
#include <functional>
#include <vector>

namespace Core { struct Ray; }

namespace Engine {
    // Forward declarations for scene components and render-side snapshots.
    class PrimitiveComponent;
    class PrimitiveSceneProxy; // Render-side primitive snapshot.
    class LightComponent;
    class SceneComponent;
    class SceneView; // View data passed to rendering.

    struct SceneTransformUpdate
    {
        SceneComponent* Component;
        Core::Float3 Position;
        Core::Float3 Rotation;
        Core::Float3 Scale;
    };

    using FrameIndex = uint64_t;

    enum class EFeatureLevel : uint8_t {
        Low = 0,
        Medium = 1,
        High = 2
    };

    enum class ESelectionHighlight : uint8_t { Outline, Fill };

    enum class ETransparencyView : uint32_t { Composite, Classification, SortOrder, Refraction };

    enum class ETransparencyMethod : uint8_t { Sorted, Weighted, LayeredRefraction };

    enum class EGlobalIlluminationMethod : uint8_t { ScreenSpace, Flux };

    enum class ESuperResolutionPreset : uint8_t { Native, Quality, Balanced, Performance, Custom };

    enum class ESuperResolutionView : uint32_t
    {
        Final, LowResolution, Reconstructed, ReprojectedHistory, HistoryWeight, Disocclusion, Reactive
    };

    struct SuperResolutionSettings {
        ESuperResolutionPreset Preset = ESuperResolutionPreset::Native;
        ESuperResolutionView View = ESuperResolutionView::Final;
        float RenderScale = 0.67f;
        float HistoryWeight = 0.88f;
        float Sharpening = 0.1f;
        bool bEnabled = false;
        bool bTemporal = true;
    };

    enum class EFrameInterpolationView : uint32_t
    {
        Generated, Previous, Current, CameraMotion, ForwardFlow, BackwardFlow, Confidence, Occlusion, Warped
    };

    struct SceneSetting {
        ETransparencyView TransparencyView = ETransparencyView::Composite;
        ETransparencyMethod TransparencyMethod = ETransparencyMethod::Sorted;
        EGlobalIlluminationMethod GlobalIlluminationMethod = EGlobalIlluminationMethod::ScreenSpace;
        SuperResolutionSettings SuperResolution;
        EFrameInterpolationView FrameInterpolationView = EFrameInterpolationView::Generated;
        bool bPreviewFrameInterpolation = false;
        bool bEnableGlobalIllumination = true;
        SceneObjectId HighlightedObject = 0;
        ESelectionHighlight SelectionHighlight = ESelectionHighlight::Outline;
        bool bDrawGrid = false;
        bool bDrawLightHints = false;
        // Borrowed light to visualize; nullptr draws no light hint. Remove the
        // light from its scene before destroying it so this reference is cleared.
        const LightComponent* LightHintTarget = nullptr;

        // The surface and the optional grid share the same world-space XZ plane.
        bool bDrawLand = false;
        float LandHeight = 0.0f;
        Core::Float3 LandBaseColor{0.42f, 0.42f, 0.42f};
        float LandRoughness = 0.85f;
        float LandMetallic = 0.0f;
    };

    enum class EScenePickFilter : uint8_t { Meshes, Lights, All };

    struct ScenePickResult {
        SceneComponent* Component = nullptr; // Borrowed until scene/component changes.
        Core::Float3 WorldPosition;
        float Distance = 0; // World distance from ray origin.
        int32_t SectionIndex = -1; // Geometry metadata stays -1 for lights.
        int32_t MaterialIndex = -1;
        int32_t TriangleIndex = -1; // Within SectionIndex of rendered LOD0.
    };

    /*
    ===============================================================================
        SceneInterface
        Shared scene interface implemented by Renderer.
    ===============================================================================
    */
    class ENGINE_API SceneInterface {
    public:
        virtual ~SceneInterface() = default;

        // Configure before BeginRender on the scene's control thread. Renderer
        // snapshots these values while building the graph, not on GPU execution.
        SceneSetting& GetSceneSetting() { return m_SceneSetting; }
        const SceneSetting& GetSceneSetting() const { return m_SceneSetting; }

        // Read registered proxies, serially with scene/asset mutations. Mesh
        // bounds follow Flush; existing light notifications update proxies directly.
        // Normalizes the direction; maxDistance is in world units. Miss resets outResult.
        // Mesh-only default preserves geometry/material queries. All additionally
        // tests local-light range surfaces and the directional-light hint arrow.
        virtual bool Raycast(const Core::Ray& ray, float maxDistance, ScenePickResult& outResult,
            EScenePickFilter filter = EScenePickFilter::Meshes) const = 0;

        // -------------------------------------------------------------------------
        // Component registration; implementations queue pending scene updates.
        // -------------------------------------------------------------------------
        void AddPrimitive(PrimitiveComponent* component);
        void RemovePrimitive(PrimitiveComponent* component);
        void AddLight(LightComponent* component);
        void RemoveLight(LightComponent* component);
        bool AddObject(SceneComponent* component);
        bool RemoveObject(SceneComponent* component);
        size_t SetTransforms(std::span<const SceneTransformUpdate> updates);
        size_t AddObjects(std::span<SceneComponent* const> components);
        size_t RemoveObjects(std::span<SceneComponent* const> components);
        SceneDelegates& GetDelegates() { return m_Delegates; }
        const auto& GetRegisteredObjects() const { return m_Objects; }
        SceneComponent* FindObject(SceneObjectId id) const;

        virtual void FlushPendingUpdates() = 0;
        virtual void NotifyComponentChanged(SceneComponent* component) = 0;
        // Called externally to process pending global distance field block updates.
        virtual bool UpdateGlobalDistanceFieldIfNeeded() = 0;

    private:
        friend class SceneComponent;
        virtual bool AddPrimitiveInternal(PrimitiveComponent* component) = 0;
        virtual bool AddLightInternal(LightComponent* component, bool bBatch) = 0;
        virtual void RemovePrimitiveInternal(PrimitiveComponent* component) = 0;
        virtual void RemoveLightInternal(LightComponent* component) = 0;
        SceneObjectId RegisterObject(SceneComponent* component, bool bBatch);
        SceneObjectId UnregisterObject(SceneComponent* component);
        void NotifyObjectChanged(SceneObjectId id, EObjectChange change);

        SceneDelegates m_Delegates;
        std::map<SceneObjectId, SceneComponent*> m_Objects;
        SceneObjectId m_NextObjectId = 1;
        SceneSetting m_SceneSetting;
    };
} // namespace Engine
