#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Scene.h"
#include "RenderThread.h"
#include "PostProcess/AntiAliasingPostProcess.h"
#include "PostProcess/FrameInterpolation.h"
#include "GI/SurfaceCacheSceneGI.h"
#include "SceneView.h"
#include "PrimitiveSceneProxy.h"
#include "PrimitiveComponent.h"
#include "LightComponent.h"
#include "LightSceneProxy.h"
#include "SceneShaderParameters.h"
#include "HintRender.h"
#include "RenderResource.h"
#include "RHIPipelineStateCache.h"
#include "ShaderParameter.h"
#include "Shader.h"
#include "RHIApi.h"
#include "StaticMeshProxy.h"
#include "LocalVertexFactory.h"
#include "StaticMeshComponent.h"
#include "DistanceFieldMgr.h"
#include "Transform.hpp"
#include "BVH.hpp"
#include <cstring>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

using namespace Engine;


namespace Renderer {

    constexpr auto SceneLightResourceDirtyMask=ESceneGPUResourceDirty::DirectionalLight |
        ESceneGPUResourceDirty::PointLight | ESceneGPUResourceDirty::SpotLight | ESceneGPUResourceDirty::SkyLight;

    //====================================================
    // PrimitiveSceneInfo
    //====================================================

    PrimitiveSceneInfo::PrimitiveSceneInfo(std::unique_ptr<Engine::PrimitiveSceneProxy> inProxy)
        : m_Proxy(std::move(inProxy))
    {
        bVisible=m_Proxy && m_Proxy->IsVisible();
    }

    //====================================================
    // LightSceneInfo
    //====================================================

    LightSceneInfo::LightSceneInfo(std::unique_ptr<Engine::LightSceneProxy> inProxy)
        : m_Proxy(std::move(inProxy))
    {
    }

    //====================================================
    // SceneAccelerationStructure

    void SceneAccelerationStructure::Clear()
    {
        m_Nodes.clear();
        m_Primitives.clear();
    }

    void SceneAccelerationStructure::Build(const std::unordered_map<Engine::PrimitiveComponent*, std::unique_ptr<PrimitiveSceneInfo>>& primitiveInfos)
    {
        m_Primitives.clear();
        m_Nodes.clear();

        m_Primitives.reserve(primitiveInfos.size());
        for (auto& pair : primitiveInfos)
        {
            if (!pair.second) continue;
            if (!pair.second->bVisible) continue;
            auto* proxy = pair.second->GetProxy();
            if (proxy)
            {
                m_Primitives.push_back(pair.second.get());
            }
        }

        if (m_Primitives.empty())
        {
            return;
        }

        m_Nodes.reserve(m_Primitives.size() * 2);
        BuildNode(0, static_cast<int>(m_Primitives.size()));
    }

    int SceneAccelerationStructure::Partition(int start, int count, int axis)
    {
        auto compare = [axis](const PrimitiveSceneInfo* a, const PrimitiveSceneInfo* b) {
            const Core::AABB& aBox = a->GetProxy()->GetBounds().Box;
            const Core::AABB& bBox = b->GetProxy()->GetBounds().Box;
            float aCenter = (axis == 0 ? (aBox.Min.X + aBox.Max.X) : (axis == 1 ? (aBox.Min.Y + aBox.Max.Y) : (aBox.Min.Z + aBox.Max.Z)));
            float bCenter = (axis == 0 ? (bBox.Min.X + bBox.Max.X) : (axis == 1 ? (bBox.Min.Y + bBox.Max.Y) : (bBox.Min.Z + bBox.Max.Z)));
            return aCenter < bCenter;
        };

        int mid = start + count / 2;
        std::nth_element(m_Primitives.begin() + start, m_Primitives.begin() + mid, m_Primitives.begin() + start + count, compare);
        return mid;
    }

    int SceneAccelerationStructure::BuildNode(int start, int count)
    {
        int nodeIndex = static_cast<int>(m_Nodes.size());
        m_Nodes.emplace_back();
        Node& current = m_Nodes.back();
        current.Start = start;
        current.Count = count;
        current.LeftChild = -1;
        current.RightChild = -1;
        current.bLeaf = false;
        current.Bounds.SetEmpty();

        for (int index = start; index < start + count; ++index)
        {
            current.Bounds.Merge(m_Primitives[index]->GetProxy()->GetBounds());
        }

        if (count == 1)
        {
            m_Primitives[start]->LeafIndex = nodeIndex;
            current.bLeaf = true;
            return nodeIndex;
        }

        Core::Float3 extent = current.Bounds.Box.GetExtent();
        int axis = 0;
        if (extent.Y > extent.X) axis = 1;
        if (extent.Z > ((axis == 0) ? extent.X : extent.Y)) axis = 2;

        int mid = Partition(start, count, axis);
        current.LeftChild = BuildNode(start, mid - start);
        current.RightChild = BuildNode(mid, start + count - mid);
        m_Nodes[current.LeftChild].Parent = nodeIndex;
        m_Nodes[current.RightChild].Parent = nodeIndex;
        return nodeIndex;
    }

    void SceneAccelerationStructure::Refit(const PrimitiveSceneInfo& primitive)
    {
        // Partition has one primitive per leaf. An unchanged ancestor also leaves its parents unchanged.
        auto& leaf = m_Nodes[primitive.LeafIndex];
        leaf.Bounds = primitive.GetProxy()->GetBounds();
        for (int index = leaf.Parent; index >= 0; index = m_Nodes[index].Parent)
        {
            auto& node = m_Nodes[index];
            auto box = m_Nodes[node.LeftChild].Bounds.Box;
            box.Merge(m_Nodes[node.RightChild].Bounds.Box);
            if (box.Min == node.Bounds.Box.Min && box.Max == node.Bounds.Box.Max)
            {
                break;
            }
            node.Bounds.UpdateFromAABB(box);
        }
    }

    void SceneAccelerationStructure::Query(const Engine::SceneView& view, std::vector<Engine::PrimitiveSceneProxy*>& outPrimitives) const
    {
        if (m_Nodes.empty())
        {
            return;
        }

        auto queryNode = [&](auto&& self, int nodeIndex) -> void {
            const Node& current = m_Nodes[nodeIndex];
            if (!view.IsBoxVisible(current.Bounds.Box))
            {
                return;
            }

            if (current.bLeaf)
            {
                for (int index = current.Start; index < current.Start + current.Count; ++index)
                {
                    outPrimitives.push_back(m_Primitives[index]->GetProxy());
                }
                return;
            }

            if (current.LeftChild != -1)
            {
                self(self, current.LeftChild);
            }
            if (current.RightChild != -1)
            {
                self(self, current.RightChild);
            }
        };

        queryNode(queryNode, 0);
    }


    void SceneAccelerationStructure::Query(const Core::Ray& ray, float maxDistance,
        std::vector<Engine::PrimitiveSceneProxy*>& outPrimitives) const
    {
        if (m_Nodes.empty()) return;
        const auto visit = [&](auto&& self, int index) -> void {
            const auto& node = m_Nodes[index];
            if (!ray.RayIntersectAABB(node.Bounds.Box,maxDistance)) return;
            if (node.bLeaf)
                for (int i=node.Start; i<node.Start+node.Count; ++i) outPrimitives.push_back(m_Primitives[i]->GetProxy());
            else
            {
                if (node.LeftChild>=0) self(self,node.LeftChild);
                if (node.RightChild>=0) self(self,node.RightChild);
            }
        };
        visit(visit,0);
    }

    bool Scene::Raycast(const Core::Ray& ray, float maxDistance, Engine::ScenePickResult& outResult, Engine::EScenePickFilter filter) const
    {
        outResult = {};
        const auto finite = [](const Core::Float3& v) { return std::isfinite(v.X)&&std::isfinite(v.Y)&&std::isfinite(v.Z); };
        const float length = ray.Direction.Length();
        if (!finite(ray.Origin) || !finite(ray.Direction) || !std::isfinite(length) || length<=1e-8f ||
            !std::isfinite(maxDistance) || maxDistance<=0) return false;
        const Core::Ray normalized{ray.Origin,ray.Direction/length};
        std::vector<Engine::PrimitiveSceneProxy*> candidates;
        if (filter!=Engine::EScenePickFilter::Lights) m_AccelerationStructure.Query(normalized,maxDistance,candidates);
        float nearest = maxDistance;
        for (const auto* candidate : candidates)
        {
            const auto* proxy = dynamic_cast<const Engine::StaticMeshProxy*>(candidate);
            if (!proxy || !proxy->IsVisible()) continue;
            const auto* component = proxy->GetStaticMeshComponent();
            auto* mesh = component->GetStaticMesh();
            if (!mesh || !mesh->GetLODCount()) continue;
            const auto& lod = mesh->GetLODResource(0);
            const auto& positions = lod.VertexBuffers.PositionBuffer;
            const auto& indices = lod.IndexBuffer.Indices;
            if (!positions.bValid || positions.NumComponents<3) continue;
            for (size_t sectionIndex=0; sectionIndex<lod.Sections.size(); ++sectionIndex)
            {
                const auto& section = lod.Sections[sectionIndex];
                if (section.MaterialIndex<0 || !component->GetMaterial(section.MaterialIndex) ||
                    section.FirstIndex>indices.size() || section.NumIndices>indices.size()-section.FirstIndex) continue;
                for (size_t offset=0; offset+2<section.NumIndices; offset+=3)
                {
                    Core::Float3 vertices[3]; bool valid = true;
                    for (int corner=0; corner<3; ++corner)
                    {
                        const int64_t vertex = int64_t(indices[section.FirstIndex+offset+corner])+section.BaseVertexIndex;
                        if (vertex<0 || uint64_t(vertex)>=positions.GetNumVertices()) { valid=false; break; }
                        const auto first = size_t(vertex)*positions.NumComponents;
                        vertices[corner] = Core::TransformPoint(proxy->GetLocalToWorld(),
                            Core::Float3{positions.Vertices[first],positions.Vertices[first+1],positions.Vertices[first+2]});
                        if (!finite(vertices[corner])) { valid=false; break; }
                    }
                    if (!valid) continue;
                    const auto edge1=vertices[1]-vertices[0], edge2=vertices[2]-vertices[0];
                    const auto p=Core::Cross(normalized.Direction,edge2);
                    const float determinant=Core::Dot(edge1,p);
                    if (std::abs(determinant)<=1e-7f*edge1.Length()*edge2.Length()) continue;
                    const auto fromVertex=normalized.Origin-vertices[0];
                    const float u=Core::Dot(fromVertex,p)/determinant;
                    if (u<0 || u>1) continue;
                    const auto q=Core::Cross(fromVertex,edge1);
                    const float v=Core::Dot(normalized.Direction,q)/determinant;
                    if (v<0 || u+v>1) continue;
                    const float distance=Core::Dot(edge2,q)/determinant;
                    if (!std::isfinite(distance) || distance<0 || distance>nearest ||
                        (distance==nearest && outResult.Component)) continue;
                    nearest=distance;
                    // The registered component remains owned by its scene client.
                    outResult.Component=const_cast<Engine::StaticMeshComponent*>(component);
                    outResult.WorldPosition=normalized.Origin+normalized.Direction*distance;
                    outResult.Distance=distance;
                    outResult.SectionIndex=static_cast<int32_t>(sectionIndex);
                    outResult.MaterialIndex=section.MaterialIndex;
                    outResult.TriangleIndex=static_cast<int32_t>(offset/3);
                }
            }
        }
        if (filter!=Engine::EScenePickFilter::Meshes)
            for (const auto& [component,info] : m_LightInfos)
            {
                // Light queries hit the visible hint, even when illumination is disabled.
                if (!component->IsVisible() || !info || !info->GetProxy()) continue;
                float distance;
                if (!HintRender::RaycastLight(*info->GetProxy(),normalized,nearest,distance) ||
                    (distance==nearest && outResult.Component)) continue;
                nearest=distance;
                outResult={};
                outResult.Component=component;
                outResult.WorldPosition=normalized.Origin+normalized.Direction*distance;
                outResult.Distance=distance;
            }
        return outResult.Component!=nullptr;
    }

    //====================================================
    // Scene
    //====================================================

    Scene::Scene()
    {
        RenderCore::ExecuteSync("Initialize scene resources", [this]
        {
            m_ShadowMapAllocator.Initialize(ShadowAllocatorDesc{{4096, 4096}});
            EnsureDistanceFieldResources();
        });
    }

    Scene::~Scene()
    {
        if (m_SurfaceCacheGI)
        {
            RenderCore::ExecuteSync("Release scene GI caches", [this] { m_SurfaceCacheGI.reset(); });
        }
        Engine::LocalVertexFactoryInstanceManager::Get().RemoveInstanceBlock(m_StaticMeshInstances.TransformBlock);
    }


    bool Scene::AddPrimitiveInternal(Engine::PrimitiveComponent* component)
    {
        auto proxy = std::unique_ptr<Engine::PrimitiveSceneProxy>(component->CreateSceneProxy());

        if (!proxy)
        {
            return false;
        }

        SceneCommand command;
        command.Type = ESceneCommandType::AddPrimitive;
        command.PrimitiveComponent = component;
        command.PrimitiveProxy = std::move(proxy);

        std::scoped_lock lock(m_PendingCommandMutex);

        m_PendingCommands.push_back(std::move(command));
        return true;
    }

    void Scene::RemovePrimitiveInternal(Engine::PrimitiveComponent* component)
    {
        SceneCommand command;
        command.Type = ESceneCommandType::RemovePrimitive;
        command.PrimitiveComponent = component;

        std::scoped_lock lock(m_PendingCommandMutex);

        m_PendingCommands.push_back(std::move(command));
    }

    bool Scene::AddLightInternal(Engine::LightComponent* component, bool bBatch)
    {
        std::scoped_lock lock(m_PendingCommandMutex);
        if (component->GetLightType() == ELightType::Sky)
        {
            // Registration enables a light. Include queued removals/additions so
            // replacing the sky before Flush is deterministic and never overlaps.
            const Engine::LightComponent* sky = nullptr;
            for (const auto& [light, info] : m_LightInfos)
                if (light->GetLightType() == ELightType::Sky) sky = light;
            for (const auto& pending : m_PendingCommands)
            {
                if (pending.Type == ESceneCommandType::RemoveLight && pending.LightComponent == sky)
                    sky = nullptr;
                else if (pending.Type == ESceneCommandType::AddLight && pending.LightComponent->GetLightType() == ELightType::Sky)
                    sky = pending.LightComponent;
            }
            if (sky == component || (sky && bBatch))
            {
                return false;
            }
            if (sky) throw std::invalid_argument("A scene can only have one enabled sky light; remove the current sky light before adding another");
        }
        auto proxy = std::unique_ptr<Engine::LightSceneProxy>(component->CreateSceneProxy());

        if (!proxy)
        {
            return false;
        }

        SceneCommand command;
        command.Type = ESceneCommandType::AddLight;
        command.LightComponent = component;
        command.LightProxy = std::move(proxy);

        m_PendingCommands.push_back(std::move(command));
        return true;
    }

    void Scene::RemoveLightInternal(Engine::LightComponent* component)
    {
        if (GetSceneSetting().LightHintTarget == component) {
            GetSceneSetting().LightHintTarget = nullptr;
        }
        SceneCommand command;
        command.Type = ESceneCommandType::RemoveLight;
        command.LightComponent = component;

        std::scoped_lock lock(m_PendingCommandMutex);

        m_PendingCommands.push_back(std::move(command));
    }

    void Scene::FlushPendingUpdates()
    {
        RenderCore::ExecuteSync("Apply scene updates", [this] { ApplyPendingUpdates(); });
    }

    void Scene::ApplyPendingUpdates()
    {
        std::vector<SceneCommand> commands;

        {
            std::scoped_lock lock(m_PendingCommandMutex);

            commands.swap(m_PendingCommands);
        }
        if (!commands.empty() && m_SuperResolution)
        {
            m_SuperResolution->Invalidate();
        }
        Core::AABB changedCasters;
        bool transformsChanged = false;
        auto& dirty = m_GPUResourceInfo.DirtyFlags;
        for (auto& command : commands)
        {
            switch (command.Type)
            {
                case ESceneCommandType::AddPrimitive:
                {
                    auto& info = m_PrimitiveInfos[command.PrimitiveComponent];
                    auto* snapshot = command.PrimitiveProxy.get();
                    if (info && info->bVisible) changedCasters.Merge(info->GetProxy()->GetBounds().Box);
                    if (snapshot->IsVisible()) changedCasters.Merge(snapshot->GetBounds().Box);

                    // Material bindings come from the component. Only spatial changes need a BVH or instance update.
                    auto* mesh = info ? info->GetProxy()->Cast<Engine::StaticMeshProxy>() : nullptr;
                    auto* next = snapshot->Cast<Engine::StaticMeshProxy>();
                    if (mesh && next && info->bVisible == next->IsVisible())
                    {
                        const bool moved = mesh->GetLocalToWorld() != next->GetLocalToWorld();
                        const auto& before = mesh->GetBounds().Box;
                        const auto& after = next->GetBounds().Box;
                        const bool boundsChanged = before.Min != after.Min || before.Max != after.Max;
                        mesh->UpdateTransformFrom(*next);
                        if (!info->bVisible || dirty.HasAny(ESceneGPUResourceDirty::Primitive)) break;

                        if (boundsChanged)
                        {
                            m_AccelerationStructure.Refit(*info);
                            m_SceneBounds = m_AccelerationStructure.GetBounds();
                        }
                        if (moved)
                        {
                            Engine::LocalVertexFactoryInstanceSubParameters transform{};
                            transform.LocalToWorld = mesh->GetLocalToWorld();
                            const auto id = m_StaticMeshInstances.IDs.at(mesh);
                            m_StaticMeshInstances.TransformBlock->UpdateSubParameters(id, {transform});
                            transformsChanged = true;
                        }
                        break;
                    }

                    if ((info && info->bVisible) || snapshot->IsVisible())
                    {
                        dirty |= ESceneGPUResourceDirty::Primitive;
                    }
                    info = std::make_unique<PrimitiveSceneInfo>(std::move(command.PrimitiveProxy));
                    break;
                }

                case ESceneCommandType::RemovePrimitive:
                {
                    auto it = m_PrimitiveInfos.find(command.PrimitiveComponent);
                    if (it == m_PrimitiveInfos.end()) break;
                    if (it->second->bVisible)
                    {
                        changedCasters.Merge(it->second->GetProxy()->GetBounds().Box);
                        dirty |= ESceneGPUResourceDirty::Primitive;
                    }
                    m_PrimitiveInfos.erase(it);
                    break;
                }

                case ESceneCommandType::AddLight:
                {
                    // Membership changes shift the flattened light indices used by the shadow table.
                    dirty |= SceneLightResourceDirtyMask;
                    command.LightProxy->UpdateFromComponent();
                    command.LightProxy->bUpdateCastShadow = true;
                    m_LightInfos[command.LightComponent] = std::make_unique<LightSceneInfo>(
                        std::move(command.LightProxy));
                    m_LightInfos[command.LightComponent]->bEnabled=command.LightComponent->IsEnabled();
                    
                    break;
                }

                case ESceneCommandType::RemoveLight:
                {
                    // Removal commands borrow the component, not a new proxy.
                    if (auto it = m_LightInfos.find(command.LightComponent); it != m_LightInfos.end())
                    {
                        dirty |= SceneLightResourceDirtyMask;
                        auto* proxy = it->second->GetProxy();
                        auto& shadows = m_GPUResourceInfo.ShadowResourceInfo.LightShadowInfos;
                        if (auto shadow = shadows.find(proxy); shadow != shadows.end())
                        {
                            m_ShadowMapAllocator.ReleaseShadow(shadow->second.Allocation);
                            shadows.erase(shadow);
                        }
                        m_LightIndexs.erase(proxy);
                    }
                    m_LightInfos.erase(command.LightComponent);
                    
                    break;
                }

                default:
                    break;
            }
        }
        // A caster can leave a light's influence. Include both the old and new bounds.
        if (!changedCasters.IsEmpty())
        {
            const auto sphere = Core::BoundingSphere::FromAABB(changedCasters);
            ForEachLight([&](Engine::LightSceneProxy* proxy)
            {
                auto* local = dynamic_cast<Engine::LocalLightSceneProxy*>(proxy);
                if (local && local->IsCastShadow() && sphere.Intersects({local->GetPosition(), local->GetAttenuationRadius()}))
                {
                    local->bUpdateCastShadow = true;
                }
            });
        }

        if (dirty.HasAny(ESceneGPUResourceDirty::Primitive))
        {
            m_AccelerationStructure.Build(m_PrimitiveInfos);
            m_SceneBounds = m_AccelerationStructure.GetBounds();
        }
        else if (transformsChanged)
        {
            Engine::LocalVertexFactoryInstanceManager::Get().UpdateGPUResources();
        }
        UpdateGPUResourceIfNeeded();
    }

    void Scene::NotifyComponentChanged(SceneComponent* component)
    {
        if (!component) return;
        if (m_SuperResolution)
        {
            m_SuperResolution->Invalidate();
        }
        if (auto* light = dynamic_cast<Engine::LightComponent*>(component))
        {
            if (auto it = m_LightInfos.find(light); it != m_LightInfos.end())
            {
                if (it->second->bEnabled!=light->IsEnabled())
                    m_GPUResourceInfo.DirtyFlags |= SceneLightResourceDirtyMask;
                it->second->bEnabled=light->IsEnabled();
                if (!light->IsEnabled()) m_LightIndexs.erase(it->second->GetProxy());
                it->second->GetProxy()->UpdateFromComponent();
                it->second->GetProxy()->bUpdateCastShadow = true;
            }
            switch (light->GetLightType())
            {
            case ELightType::Directional:
                m_GPUResourceInfo.DirtyFlags |= ESceneGPUResourceDirty::DirectionalLight;
                break;

            case ELightType::Point:
                m_GPUResourceInfo.DirtyFlags |= ESceneGPUResourceDirty::PointLight;
                break;

            case ELightType::Spot:
                m_GPUResourceInfo.DirtyFlags |= ESceneGPUResourceDirty::SpotLight;
                break;
            case ELightType::Sky:
                m_GPUResourceInfo.DirtyFlags |= ESceneGPUResourceDirty::SkyLight;
                break;
            }
        }

        if (auto* primitive = dynamic_cast<Engine::PrimitiveComponent*>(component))
        {
            if (!AddPrimitiveInternal(primitive))
            {
                // A registered component may lose its mesh and regain it later.
                RemovePrimitiveInternal(primitive);
            }
        }
    }

    bool Scene::UpdateGlobalDistanceFieldIfNeeded()
    {
        static bool firstInit = false;
        if ( EnumHasAnyFlags(m_GPUResourceInfo.DirtyFlags, ESceneGPUResourceDirty::GlobalDistanceField) || firstInit == false) {
            firstInit = true;
            //收集静态网格信息，更新距离场
            DistanceFieldMergePassInput input;
            Core::AABB affectBox;

            for (auto& primitive : m_PrimitiveInfos) {

                if (!primitive.second->bVisible) continue;
				if(primitive.second->GetProxy()->IsA<StaticMeshProxy>()){
                    
                    StaticMeshProxy* staticMeshProxyIns = primitive.second->GetProxy()->Cast<StaticMeshProxy>();
                    auto renderData = staticMeshProxyIns->GetStaticMeshComponent()->GetStaticMesh()->GetRenderData();
                    auto allocation = renderData->LODResources[0].DistanceFieldData.Allocation;
                    DistanceFieldSourceParameters source;
                    source.LocalToWorld = staticMeshProxyIns->GetLocalToWorld();
                    source.WorldToLocal = staticMeshProxyIns->GetWorldToLocal();
                    Core::UInt3 offset(allocation.X, allocation.Y, allocation.Z);
                    Core::UInt3 size(allocation.SizeX, allocation.SizeY, allocation.SizeZ);
                    source.Offset = offset;
                    source.InputResolution = size;
                    auto localBound = renderData->Bounds;
                    auto bound = staticMeshProxyIns->GetBounds();
                    Core::Float3 boundMin,boundMax;
                    boundMin = localBound.Box.Min;
                    boundMax = localBound.Box.Max;
                    source.BoundsMax = boundMax;
                    source.BoundsMin = boundMin;
                    affectBox.Merge(bound.Box);
                    input.SourceParams.emplace_back(source);
                }
            }
            if (input.SourceParams.empty()) {
                return false;
            }
            GlobalDistanceFieldBlockClipMap clipMap;
            auto suc = m_GPUResourceInfo.DistanceFieldResourceInfo.StaticDistanceField.Allocate(affectBox, clipMap);
            //收集需要更新的globaldistancefield 区域id
            std::vector<uint32_t> affectBlockIDs;
            m_GPUResourceInfo.DistanceFieldResourceInfo.StaticDistanceField.GetBlocksInsideBounds(affectBox, affectBlockIDs);
            for (auto& id : affectBlockIDs) {
                const auto block = m_GPUResourceInfo.DistanceFieldResourceInfo.StaticDistanceField.GetBlock(id);
				if (block) {
					DistanceFieldOutParameters out;
					out.Offset = Core::Int3(block->Allocation.X, block->Allocation.Y, block->Allocation.Z);
					out.BoundsMin = block->Bounds.Min;
					out.BoundsMax = block->Bounds.Max;
					input.OutputParams.emplace_back(out);
				}
            }
            if (input.OutputParams.empty()) {
                return false;
            }

            input.InputSDFTexture = Engine::GDistanceFieldMgr.GetAtlas().GetAtlasTexture();
            input.OutputSDFTexture = m_GPUResourceInfo.DistanceFieldResourceInfo.StaticDistanceField.GetAtlas().GetAtlasTexture();
            ExecuteDistanceFieldMergePass(input);

        }
        return false;
    }

    void Scene::ForEachPrimitive(std::function<void(Engine::PrimitiveSceneProxy*)> visitor)
    {
        for (auto& pair : m_PrimitiveInfos)
        {
            auto* info = pair.second.get();

            if (!info->bVisible)
            {
                continue;
            }

            visitor(info->GetProxy());
        }
    }

    void Scene::ForEachLight(std::function<void(Engine::LightSceneProxy*)> visitor)
    {
        for (auto& pair : m_LightInfos)
        {
            auto* info = pair.second.get();

            if (!info->bEnabled)
            {
                continue;
            }

            visitor(info->GetProxy());
        }
    }

    const SceneGPUResourceInfo& Scene::GetGPUResourceInfo() const
    {
        return m_GPUResourceInfo;
    }

    ShadowMapAllocator& Scene::GetShadowMapAllocator()
    {
        return m_ShadowMapAllocator;
    }

    const Core::BoxSphereBounds& Scene::GetSceneBounds() const
    {
        return m_SceneBounds;
    }

    LightShadowInfo& Scene::GetLightShadowInfo(Engine::LightSceneProxy* light)
    {
        return m_GPUResourceInfo.ShadowResourceInfo.LightShadowInfos[light];
    }

    std::vector<Engine::PrimitiveSceneProxy*> Scene::GatherVisiblePrimitivesCPU(const Engine::SceneView& view) const
    {
        std::vector<Engine::PrimitiveSceneProxy*> result;
        result.reserve(m_PrimitiveInfos.size());

        if (m_AccelerationStructure.IsValid())
        {
            m_AccelerationStructure.Query(view, result);
            return result;
        }

        for (const auto& pair : m_PrimitiveInfos)
        {
            const PrimitiveSceneInfo* info = pair.second.get();
            if (!info || !info->bVisible)
            {
                continue;
            }
            Engine::PrimitiveSceneProxy* proxy = info->GetProxy();
            if (!proxy)
            {
                continue;
            }
            if (view.IsBoxVisible(proxy->GetBounds().Box))
            {
                result.push_back(proxy);
            }
        }
        return result;
    }

    std::vector<Engine::PrimitiveSceneProxy*> Scene::GatherVisiblePrimitives(const Engine::SceneView& view) const
    {
        auto result = GatherVisiblePrimitivesCPU(view);
        // The ground participates in camera and shadow draws, but must not
        // enlarge the pickable scene BVH or the global distance field.
        auto* surface = m_Land.GetSurface();
        if (surface && view.IsBoxVisible(surface->GetBounds().Box))
        {
            result.push_back(surface);
        }
        return result;
    }

    void Scene::UpdateLand(const Engine::SceneSetting& settings, const Engine::SceneViewFamily& views)
    {
        if (!m_Land.Update(settings, views))
        {
            return;
        }
        UpdatePrimitiveGPUResource();
        ForEachLight([](Engine::LightSceneProxy* light)
        {
            if (light->IsCastShadow())
            {
                light->bUpdateCastShadow = true;
            }
        });
        if (m_SuperResolution)
        {
            m_SuperResolution->Invalidate();
        }
    }

    void Scene::UpdatePrimitiveGPUResource()
    {
        uint32_t primitiveCount = 0;
        auto& meshes = m_StaticMeshInstances;
        meshes.Instances.clear();
        meshes.IDs.clear();
        meshes.Instances.reserve(m_PrimitiveInfos.size());
        std::vector<Engine::LocalVertexFactoryInstanceSubParameters> transforms;
        transforms.reserve(m_PrimitiveInfos.size());
        const auto appendPrimitive = [&](Engine::PrimitiveSceneProxy* proxy)
        {
            ++primitiveCount;
            if (auto* mesh = proxy->Cast<Engine::StaticMeshProxy>())
            {
                const auto id = static_cast<uint32_t>(transforms.size());
                meshes.Instances.push_back({mesh, id});
                meshes.IDs.emplace(mesh, id);
                transforms.emplace_back().LocalToWorld = mesh->GetLocalToWorld();
            }
        };
        ForEachPrimitive(appendPrimitive);
        if (auto* surface = m_Land.GetSurface())
        {
            appendPrimitive(surface);
        }
        m_GPUResourceInfo.PrimitiveResourceInfo.PrimitiveCount = primitiveCount;

        auto& localVF = Engine::LocalVertexFactoryInstanceManager::Get();
        localVF.RemoveInstanceBlock(meshes.TransformBlock);
        meshes.TransformBlock.reset();
        if (!transforms.empty())
        {
            meshes.TransformBlock = localVF.CreateInstanceBlock("ScenePrimitiveLocalVFInstances");
            meshes.TransformBlock->AddSubParameters(transforms);
        }
        localVF.UpdateGPUResources();
    }

    void Scene::EnsureDistanceFieldResources()
    {
        auto& dfRes = m_GPUResourceInfo.DistanceFieldResourceInfo;
        dfRes.StaticDistanceField.Initialize();
    }

    void Scene::UpdateGPUResourceIfNeeded()
    {
        const auto dirty = m_GPUResourceInfo.DirtyFlags & (SceneLightResourceDirtyMask | ESceneGPUResourceDirty::Primitive);
        uint32_t lightIndex = 0;
        if (dirty == ESceneGPUResourceDirty::None)
        {
            return;
        }

        auto& lightRes = m_GPUResourceInfo.LightResourceInfo;

        //------------------------------------------------
        // Directional
        //------------------------------------------------

        if (EnumHasAnyFlags(dirty, ESceneGPUResourceDirty::DirectionalLight))
        {
            std::vector<DirectionalLightData> gpuData;

            for (auto& pair : m_LightInfos)
            {
                auto* proxy = pair.second->GetProxy();

                if (!proxy || !pair.second->bEnabled)
                    continue;

                if (proxy->GetLightType() != ELightType::Directional)
                {
                    continue;
                }

                DirectionalLightData data{};
                data.Common.Color = proxy->GetColor();
                data.Common.Intensity = proxy->GetIntensity();
                data.LightId = lightIndex;
                m_LightIndexs[proxy] = lightIndex;
                lightIndex++;
                auto dirProxy = dynamic_cast<DirectionalLightSceneProxy*>(proxy);
                data.Direction = dirProxy ? dirProxy->GetDirection() : Core::Float3(0.0f, -1.0f, 0.0f);
                gpuData.emplace_back(data);
                
            }

            lightRes.DirectionalLightCount = static_cast<uint32_t>(gpuData.size());
            RHI::RHIBufferDesc desc;
            desc.Size = gpuData.size() * sizeof(DirectionalLightData);
            if (desc.Size == 0) {
                desc.Size = 1;
            }
            desc.Usage = RHI::ERHIBufferUsageFlag::ShaderResource | RHI::ERHIBufferUsageFlag::TransferDst;
            lightRes.DirectionalLightBuffer = std::make_shared<RenderCore::RenderBuffer>(desc);
            lightRes.DirectionalLightBuffer->InitRHIResource();
            if (!gpuData.empty()) lightRes.DirectionalLightBuffer->UploadData(gpuData.data(), desc.Size);
        }
        else lightIndex += lightRes.DirectionalLightCount;

        //------------------------------------------------
        // Point
        //------------------------------------------------

        if (EnumHasAnyFlags(dirty, ESceneGPUResourceDirty::PointLight))
        {
            std::vector<PointLightData> gpuData;

            for (auto& pair : m_LightInfos)
            {
                auto* proxy = pair.second->GetProxy();

                if (!proxy || !pair.second->bEnabled)
                    continue;

                if (proxy->GetLightType() != ELightType::Point)
                {
                    continue;
                }

                PointLightData data{};
                data.Common.Color = proxy->GetColor();
                data.Common.Intensity = proxy->GetIntensity();
                data.Position = proxy->GetPosition();
                data.LightId = lightIndex;
                m_LightIndexs[proxy] = lightIndex;
                lightIndex++;
                auto pointLightProxy = dynamic_cast<PointLightSceneProxy*>(proxy);
                data.Radius = pointLightProxy->GetAttenuationRadius();

                gpuData.emplace_back(data);
            }

            lightRes.PointLightCount = static_cast<uint32_t>(gpuData.size());
            RHI::RHIBufferDesc desc;
            desc.Size = gpuData.size() * sizeof(PointLightData);
            if (desc.Size == 0) {
                desc.Size = 1;
            }
            desc.Usage = RHI::ERHIBufferUsageFlag::ShaderResource | RHI::ERHIBufferUsageFlag::TransferDst;
            lightRes.PointLightBuffer = std::make_shared<RenderCore::RenderBuffer>(desc);
            lightRes.PointLightBuffer->InitRHIResource();
            if (!gpuData.empty()) lightRes.PointLightBuffer->UploadData(gpuData.data(), desc.Size);
        }
        else lightIndex += lightRes.PointLightCount;

        //------------------------------------------------
        // Spot
        //------------------------------------------------

        if (EnumHasAnyFlags(dirty, ESceneGPUResourceDirty::SpotLight))
        {
            std::vector<SpotLightData> gpuData;

            for (auto& pair : m_LightInfos)
            {
                auto* proxy = pair.second->GetProxy();

                if (!proxy || !pair.second->bEnabled)
                    continue;

                if (proxy->GetLightType() != ELightType::Spot)
                {
                    continue;
                }

                SpotLightData data{};
                data.Common.Color = proxy->GetColor();
                data.Common.Intensity = proxy->GetIntensity();
                data.LightId = lightIndex;
                m_LightIndexs[proxy] = lightIndex;
                lightIndex++;
                data.Position = proxy->GetPosition();
                auto spotLightProxy = dynamic_cast<SpotLightSceneProxy*>(proxy);
                data.Radius = spotLightProxy->GetAttenuationRadius();
                data.Direction = spotLightProxy->GetDirection();
                // Components/proxies store radians; the shading cone compares cosines.
                data.InnerConeCos = std::cos(spotLightProxy->GetInnerConeAngle());
                data.OuterConeCos = std::cos(spotLightProxy->GetOuterConeAngle());

                gpuData.emplace_back(data);
            }

            lightRes.SpotLightCount = static_cast<uint32_t>(gpuData.size());
            RHI::RHIBufferDesc desc;
            desc.Size = gpuData.size() * sizeof(SpotLightData);
            if (desc.Size == 0) {
                desc.Size = 1;
            }
            desc.Usage = RHI::ERHIBufferUsageFlag::ShaderResource | RHI::ERHIBufferUsageFlag::TransferDst;
            lightRes.SpotLightBuffer = std::make_shared<RenderCore::RenderBuffer>(desc);
            lightRes.SpotLightBuffer->InitRHIResource();
            if (!gpuData.empty()) lightRes.SpotLightBuffer->UploadData(gpuData.data(), desc.Size);
        }

        if (EnumHasAnyFlags(dirty, ESceneGPUResourceDirty::Primitive))
        {
            UpdatePrimitiveGPUResource();
        }
        if (EnumHasAnyFlags(dirty, ESceneGPUResourceDirty::SkyLight))
        {
            lightRes.IBLSpecularTexture = nullptr;
            lightRes.IBLDiffuseTexture = nullptr;
            for (auto& pair : m_LightInfos)
            {
                auto* proxy = pair.second->GetProxy();

                if (!proxy || !pair.second->bEnabled)
                    continue;

                if (proxy->GetLightType() != ELightType::Sky)
                {
                    continue;
                }
                auto skyLightProxy = dynamic_cast<SkyLightSceneProxy*>(proxy);
                lightRes.IBLSpecularTexture = skyLightProxy->GetSpecularPrefilter();
                lightRes.IBLDiffuseTexture = skyLightProxy->GetDiffuseIrradiance();
            }
        }
        m_GPUResourceInfo.DirtyFlags &= ~dirty;
    }

} // namespace Renderer
