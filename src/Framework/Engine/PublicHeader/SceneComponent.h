#pragma once

#include <vector>
#include <string>
#include <cstdint>
#include "Math.hpp"
#include "EngineExport.h"
#include "TypeIDCast.h"
#include "ComponentProperty.h"

namespace Engine
{
	class SceneInterface;
    // SceneComponent 为场景独有，一个scenecomponent不能加入到多个scneeinterface
    class ENGINE_API SceneComponent
    {
    public:
        SceneComponent();
        virtual ~SceneComponent();
        DECLARE_TYPE_ID_BASE_TYPE(SceneComponent)
    public:
        uint64_t GetSceneObjectId() const { return m_SceneObjectId; }
        const std::string& GetName() const { return m_Name; }
        void SetName(const std::string& name);
        bool IsVisible() const { return _bVisible; }
        void SetVisible(bool visible);
        // Append typed property descriptions. Derived components extend or filter
        // these descriptions; UI implementations select controls from metadata.
        virtual void DescribeProperties(std::vector<ComponentProperty>& properties);
        void AttachTo(SceneComponent* parent, bool keepWorldTransform = false);

        void Detach(bool keepWorldTransform = false);

        SceneComponent* GetAttachParent() const;

        const std::vector<SceneComponent*>&
            GetAttachChildren() const;

        void SetSceneOwner(SceneInterface* owner);
        SceneInterface* GetSceneOwner() const;
        void SetLocalTransform(const Core::Float3& location, const Core::Float3& rotation, const Core::Float3& scale);
        void SetLocalLocation(const Core::Float3& location);

        void SetLocalRotation(const Core::Float3& rotation);

        void SetLocalScale(const Core::Float3& scale);

        void SetWorldLocation(const Core::Float3& location);

        void SetWorldRotation(const Core::Float3& rotation);

        void SetWorldScale(const Core::Float3& scale);

        SceneInterface* OwnerScene;         // scene this component is registered with
    public:
        const Core::Float3&
            GetLocalLocation() const;

        const Core::Float3&
            GetLocalRotation() const;

        const Core::Float3&
            GetLocalScale() const;

        Core::Float3 GetWorldLocation() const;
        Core::Float3 GetWorldRotation() const;
        Core::Float3 GetWorldScale() const;

    public:
        const Core::Mat4&
            GetComponentTransform() const;

        Core::Float3 GetForwardVector() const;
        Core::Float3 GetRightVector();
        Core::Float3 GetUpVector();

    public:
        virtual void MarkRenderStateDirty();

    protected:
        virtual void OnTransformChanged();

        void MarkTransformDirty();
        void NotifyPropertyChanged();

        void UpdateTransformIfDirty() const;

        void UpdateWorldTransform() const;

    protected:
        bool _bVisible = true;
        Core::Float3 _localLocation = Core::Float3(0.0f, 0.0f, 0.0f);

        Core::Float3 _localRotation = Core::Float3(0.0f, 0.0f, 0.0f);

        Core::Float3 _localScale = Core::Float3(1.0f, 1.0f, 1.0f);

        mutable Core::Mat4 _worldTransform = Core::Mat4::Identity();

        mutable bool _bTransformDirty = true;

    protected:
        SceneComponent* _parent = nullptr;

        std::vector<SceneComponent*>
            _children;
        SceneInterface* _sceneOwner = nullptr;

    private:
        friend class SceneInterface;
        bool ApplyLocalTransform(const Core::Float3& location, const Core::Float3& rotation, const Core::Float3& scale);
        uint64_t m_SceneObjectId = 0;
        std::string m_Name;
    };
}
