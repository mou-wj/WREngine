#include "SceneInterface.h"
#include "Engine.h"
#include "PrimitiveComponent.h"
#include "LightComponent.h"

namespace Engine
{
    SceneComponent* SceneInterface::FindObject(SceneObjectId id) const
    {
        auto it = m_Objects.find(id);
        return it == m_Objects.end() ? nullptr : it->second;
    }

    SceneObjectId SceneInterface::RegisterObject(SceneComponent* component, bool bBatch)
    {
        if (!component || component->_sceneOwner || !IsInEngineThread())
        {
            return 0;
        }
        if (auto* primitive = dynamic_cast<PrimitiveComponent*>(component))
        {
            if (!AddPrimitiveInternal(primitive))
            {
                return 0;
            }
        }
        else if (auto* light = dynamic_cast<LightComponent*>(component))
        {
            if (!AddLightInternal(light, bBatch))
            {
                return 0;
            }
        }
        const auto id = m_NextObjectId++;
        m_Objects.emplace(id, component);
        component->_sceneOwner = this;
        component->m_SceneObjectId = id;
        return id;
    }

    SceneObjectId SceneInterface::UnregisterObject(SceneComponent* component)
    {
        if (!component || component->_sceneOwner != this || !component->m_SceneObjectId || !IsInEngineThread())
        {
            return 0;
        }
        if (auto* primitive = dynamic_cast<PrimitiveComponent*>(component))
        {
            RemovePrimitiveInternal(primitive);
        }
        else if (auto* light = dynamic_cast<LightComponent*>(component))
        {
            RemoveLightInternal(light);
        }
        const auto id = component->m_SceneObjectId;
        m_Objects.erase(id);
        component->_sceneOwner = nullptr;
        component->m_SceneObjectId = 0;
        return id;
    }

    void SceneInterface::AddPrimitive(PrimitiveComponent* component) { AddObject(component); }
    void SceneInterface::RemovePrimitive(PrimitiveComponent* component) { RemoveObject(component); }
    void SceneInterface::AddLight(LightComponent* component) { AddObject(component); }
    void SceneInterface::RemoveLight(LightComponent* component) { RemoveObject(component); }

    bool SceneInterface::AddObject(SceneComponent* component)
    {
        const auto id = RegisterObject(component, false);
        if (id)
        {
            m_Delegates.OnObjectsAdded.Broadcast({&id, 1});
        }
        return id != 0;
    }

    bool SceneInterface::RemoveObject(SceneComponent* component)
    {
        const auto id = UnregisterObject(component);
        if (id)
        {
            m_Delegates.OnObjectsRemoved.Broadcast({&id, 1});
        }
        return id != 0;
    }

    size_t SceneInterface::SetTransforms(std::span<const SceneTransformUpdate> updates)
    {
        if (!IsInEngineThread())
        {
            return 0;
        }
        std::vector<SceneObjectId> changed;
        changed.reserve(updates.size());
        for (const auto& update : updates)
        {
            auto* component = update.Component;
            if (component && component->_sceneOwner == this && component->m_SceneObjectId &&
                component->ApplyLocalTransform(update.Position, update.Rotation, update.Scale))
            {
                changed.push_back(component->m_SceneObjectId);
            }
        }
        if (!changed.empty())
        {
            m_Delegates.OnObjectsChanged.Broadcast(changed, EObjectChange::Transform);
        }
        return changed.size();
    }

    size_t SceneInterface::AddObjects(std::span<SceneComponent* const> components)
    {
        std::vector<SceneObjectId> added;
        added.reserve(components.size());
        for (auto* component : components)
        {
            if (const auto id = RegisterObject(component, true))
            {
                added.push_back(id);
            }
        }
        if (!added.empty())
        {
            m_Delegates.OnObjectsAdded.Broadcast(added);
        }
        return added.size();
    }

    size_t SceneInterface::RemoveObjects(std::span<SceneComponent* const> components)
    {
        std::vector<SceneObjectId> removed;
        removed.reserve(components.size());
        for (auto* component : components)
        {
            if (const auto id = UnregisterObject(component))
            {
                removed.push_back(id);
            }
        }
        if (!removed.empty())
        {
            m_Delegates.OnObjectsRemoved.Broadcast(removed);
        }
        return removed.size();
    }

    void SceneInterface::NotifyObjectChanged(SceneObjectId id, EObjectChange change)
    {
        if (id && IsInEngineThread())
        {
            m_Delegates.OnObjectsChanged.Broadcast({&id, 1}, change);
        }
    }
}
