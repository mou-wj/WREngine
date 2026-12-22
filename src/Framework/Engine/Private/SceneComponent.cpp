#include "SceneComponent.h"
#include "Transform.hpp"
#include "Log.h"
#include <algorithm>
#include <cmath>
#include "SceneInterface.h"

namespace Engine
{
    namespace
    {
        // A matrix alone cannot recover which axes were mirrored. Carry the authored signs along the hierarchy.
        Core::Float3 ScaleSigns(const SceneComponent* node)
        {
            Core::Float3 signs(1, 1, 1);
            for (; node; node = node->GetAttachParent())
            {
                const auto& scale = node->GetLocalScale();
                for (int axis = 0; axis < 3; ++axis)
                {
                    if (scale[axis] < 0)
                    {
                        signs[axis] = -signs[axis];
                    }
                }
            }
            return signs;
        }

        bool HasInvertibleBasis(const Core::Mat4& world)
        {
            const auto scale = Core::GetScale(world);
            const float det = Core::Determinant(world);
            if (!std::isfinite(det) || std::abs(det) <= 1e-6f * scale.X * scale.Y * scale.Z)
            {
                LOG_WARN("Cannot invert singular parent transform");
                return false;
            }
            return true;
        }

        bool InvertParent(const SceneComponent* parent, Core::Mat4& inverse)
        {
            const auto& world = parent->GetComponentTransform();
            if (!HasInvertibleBasis(world))
            {
                return false;
            }
            inverse = Core::Inverse(world);
            return true;
        }

        bool DecomposeLocal(const Core::Mat4& local, Core::Float3 signs, Core::Float3& rotation, Core::Float3& scale)
        {
            scale = Core::GetScale(local);
            for (int axis = 0; axis < 3; ++axis)
            {
                if (!std::isfinite(scale[axis]) || scale[axis] == 0)
                {
                    LOG_WARN("Cannot extract a unique rotation from a collapsed transform");
                    return false;
                }
                scale[axis] *= signs[axis];
            }
            rotation = Core::GetEulerRotation(local * Core::MakeScaleMatrix(signs));

            // Check each column against its own length before committing either TRS or parent links.
            const auto rebuilt = Core::MakeRotationMatrix(rotation) * Core::MakeScaleMatrix(scale);
            for (int col = 0; col < 3; ++col)
            {
                for (int row = 0; row < 3; ++row)
                {
                    if (std::abs(rebuilt(row, col) - local(row, col)) > 1e-4f * std::abs(scale[col]))
                    {
                        LOG_WARN("Requested transform requires shear and cannot be stored as local TRS");
                        return false;
                    }
                }
            }
            return true;
        }
    }

    SceneComponent::SceneComponent()
    {
    }

    void SceneComponent::SetName(const std::string& name)
    {
        if (m_Name == name)
        {
            return;
        }
        m_Name = name;
        if (_sceneOwner)
        {
            _sceneOwner->NotifyObjectChanged(m_SceneObjectId, EObjectChange::Name);
        }
    }

    void SceneComponent::SetVisible(bool visible)
    {
        if (_bVisible==visible) return;
        _bVisible = visible;
        MarkRenderStateDirty();
        if (_sceneOwner)
        {
            _sceneOwner->NotifyObjectChanged(m_SceneObjectId, EObjectChange::Visibility);
        }
    }
    void SceneComponent::DescribeProperties(std::vector<ComponentProperty>& properties)
    {
        using Type=EComponentPropertyType;
        properties.push_back(MakeComponentProperty<bool>("Visible","Visible","Node",Type::Boolean,
            [this] { return IsVisible(); },[this](bool value) { SetVisible(value); return true; }));
        struct TransformProperty
        {
            const char* Label;
            EComponentPropertySemantic Semantic;
            const Core::Float3& (SceneComponent::*Read)() const;
            void (SceneComponent::*Write)(const Core::Float3&);
            float Speed;
        };
        const TransformProperty transforms[] = {
            {"Position",EComponentPropertySemantic::Position,&SceneComponent::GetLocalLocation,&SceneComponent::SetLocalLocation,0.05f},
            {"Rotation",EComponentPropertySemantic::Rotation,&SceneComponent::GetLocalRotation,&SceneComponent::SetLocalRotation,0.5f},
            {"Scale",EComponentPropertySemantic::Scale,&SceneComponent::GetLocalScale,&SceneComponent::SetLocalScale,0.01f}
        };
        for (const auto& transform:transforms)
        {
            auto property=MakeComponentProperty<Core::Float3>(transform.Label,transform.Label,"Local transform",Type::Vector3,
                [this,transform] { return (this->*transform.Read)(); },[this,transform](Core::Float3 value) {
                    for (int axis=0;axis<3;++axis) {
                        if (!std::isfinite(value[axis])) return false;
                        if (transform.Semantic==EComponentPropertySemantic::Scale && std::abs(value[axis])<0.01f)
                            value[axis]=value[axis]<0 ? -0.01f : 0.01f;
                    }
                    (this->*transform.Write)(value); return true;
                });
            property.Semantic=transform.Semantic; property.Speed=transform.Speed;
            properties.push_back(std::move(property));
        }
    }

    SceneComponent::~SceneComponent()
    {
        Detach();

        while (!_children.empty())
        {
            _children.back()->Detach();
        }
    }

    void SceneComponent::AttachTo(SceneComponent* parent, bool keepWorldTransform)
    {
        if (_parent == parent)
        {
            return;
        }

        for (auto* ancestor = parent; ancestor; ancestor = ancestor->_parent)
        {
            if (ancestor == this)
            {
                return;
            }
        }
        if (keepWorldTransform)
        {
            auto local = GetComponentTransform();
            auto signs = ScaleSigns(this);
            if (parent)
            {
                Core::Mat4 inverse;
                if (!InvertParent(parent, inverse))
                {
                    return;
                }
                local = inverse * local;
                const auto parentSigns = ScaleSigns(parent);
                for (int axis = 0; axis < 3; ++axis)
                {
                    signs[axis] *= parentSigns[axis];
                }
            }

            Core::Float3 rotation, scale;
            if (!DecomposeLocal(local, signs, rotation, scale))
            {
                return;
            }
            _localLocation = Core::GetTranslation(local);
            _localRotation = rotation;
            _localScale = scale;
        }

        if (_parent)
        {
            std::erase(_parent->_children, this);
        }
        _parent = parent;
        if (_parent)
        {
            _parent->_children.push_back(this);
        }

        MarkTransformDirty();
        if (_sceneOwner)
        {
            _sceneOwner->NotifyObjectChanged(m_SceneObjectId, EObjectChange::Hierarchy);
        }
    }

    void SceneComponent::Detach(bool keepWorldTransform)
    {
        AttachTo(nullptr, keepWorldTransform);
    }

    SceneComponent*
        SceneComponent::GetAttachParent() const
    {
        return _parent;
    }

    const std::vector<SceneComponent*>&
        SceneComponent::GetAttachChildren() const
    {
        return _children;
    }

    void SceneComponent::SetSceneOwner(SceneInterface* owner)
    {
        if (owner)
        {
            owner->AddObject(this);
        }
        else if (_sceneOwner)
        {
            _sceneOwner->RemoveObject(this);
        }
    }

    SceneInterface* SceneComponent::GetSceneOwner() const
    {
        if (_sceneOwner)
        {
            return _sceneOwner;
        }

        if (_parent)
        {
            return _parent->GetSceneOwner();
        }

        return nullptr;
    }

    bool SceneComponent::ApplyLocalTransform(const Core::Float3& location, const Core::Float3& rotation, const Core::Float3& scale)
    {
        if (_localLocation == location && _localRotation == rotation && _localScale == scale)
        {
            return false;
        }
        _localLocation = location;
        _localRotation = rotation;
        _localScale = scale;
        MarkTransformDirty();
        return true;
    }

    void SceneComponent::SetLocalTransform(const Core::Float3& location, const Core::Float3& rotation, const Core::Float3& scale)
    {
        if (ApplyLocalTransform(location, rotation, scale) && _sceneOwner)
        {
            _sceneOwner->NotifyObjectChanged(m_SceneObjectId, EObjectChange::Transform);
        }
    }

    void SceneComponent::SetLocalLocation(const Core::Float3& location)
    {
        SetLocalTransform(location, _localRotation, _localScale);
    }

    void SceneComponent::SetLocalRotation(const Core::Float3& rotation)
    {
        SetLocalTransform(_localLocation, rotation, _localScale);
    }

    void SceneComponent::SetLocalScale(const Core::Float3& scale)
    {
        SetLocalTransform(_localLocation, _localRotation, scale);
    }

    void SceneComponent::SetWorldLocation(const Core::Float3& location)
    {
        Core::Mat4 inverse;
        if (_parent && !InvertParent(_parent, inverse))
        {
            return;
        }
        SetLocalLocation(_parent ? Core::TransformPoint(inverse, location) : location);
    }

    void SceneComponent::SetWorldRotation(const Core::Float3& rotation)
    {
        if (!_parent)
        {
            SetLocalRotation(rotation);
            return;
        }

        Core::Mat4 inverse;
        if (!InvertParent(_parent, inverse))
        {
            return;
        }
        const auto local = inverse * Core::MakeRotationMatrix(rotation) * Core::MakeScaleMatrix(GetWorldScale());
        Core::Float3 signs, localRotation, localScale;
        for (int axis = 0; axis < 3; ++axis)
        {
            signs[axis] = _localScale[axis] < 0 ? -1.0f : 1.0f;
        }
        if (DecomposeLocal(local, signs, localRotation, localScale))
        {
            SetLocalTransform(_localLocation, localRotation, localScale);
        }
    }

    void SceneComponent::SetWorldScale(const Core::Float3& scale)
    {
        if (!_parent)
        {
            SetLocalScale(scale);
            return;
        }

        // Each local axis has its own stretch under a rotated, non-uniform parent.
        const auto& parent = _parent->GetComponentTransform();
        if (!HasInvertibleBasis(parent))
        {
            return;
        }
        const auto stretch = Core::GetScale(parent * Core::MakeRotationMatrix(_localRotation));
        const auto signs = ScaleSigns(_parent);
        Core::Float3 localScale;
        for (int axis = 0; axis < 3; ++axis)
        {
            if (!std::isfinite(stretch[axis]) || stretch[axis] == 0)
            {
                LOG_WARN("Cannot set world scale along a collapsed parent axis");
                return;
            }
            localScale[axis] = scale[axis] * signs[axis] / stretch[axis];
        }
        SetLocalScale(localScale);
    }

    const Core::Float3&
        SceneComponent::GetLocalLocation() const
    {
        return _localLocation;
    }

    const Core::Float3&
        SceneComponent::GetLocalRotation() const
    {
        return _localRotation;
    }

    const Core::Float3&
        SceneComponent::GetLocalScale() const
    {
        return _localScale;
    }

    Core::Float3
        SceneComponent::GetWorldLocation() const
    {
        UpdateTransformIfDirty();

        return Core::GetTranslation(_worldTransform);
    }

    Core::Float3
        SceneComponent::GetWorldRotation() const
    {
        UpdateTransformIfDirty();

        return Core::GetEulerRotation(_worldTransform * Core::MakeScaleMatrix(ScaleSigns(this)));
    }

    Core::Float3
        SceneComponent::GetWorldScale() const
    {
        UpdateTransformIfDirty();

        const auto signs = ScaleSigns(this);
        auto scale = Core::GetScale(_worldTransform);
        for (int axis = 0; axis < 3; ++axis)
        {
            scale[axis] *= signs[axis];
        }
        return scale;
    }

    const Core::Mat4&
        SceneComponent::GetComponentTransform() const
    {
        UpdateTransformIfDirty();

        return _worldTransform;
    }

    Core::Float3
        SceneComponent::GetForwardVector() const
    {
        UpdateTransformIfDirty();

        return Core::Normalize(Core::TransformVector(_worldTransform, Core::Float3(1.0f, 0.0f, 0.0f)));
    }

    Core::Float3
        SceneComponent::GetRightVector()
    {
        UpdateTransformIfDirty();

        return Core::Normalize(Core::TransformVector(_worldTransform, Core::Float3(0.0f, 1.0f, 0.0f)));
    }

    Core::Float3
        SceneComponent::GetUpVector()
    {
        UpdateTransformIfDirty();

        return Core::Normalize(Core::TransformVector(_worldTransform, Core::Float3(0.0f, 0.0f, 1.0f)));
    }

    void SceneComponent::MarkRenderStateDirty()
    {
        if (auto* owner = GetSceneOwner())
        {
            owner->NotifyComponentChanged(this);
        }
    }

    void SceneComponent::NotifyPropertyChanged()
    {
        MarkRenderStateDirty();
        if (_sceneOwner)
        {
            _sceneOwner->NotifyObjectChanged(m_SceneObjectId, EObjectChange::Properties);
        }
    }

    void SceneComponent::OnTransformChanged()
    {
        
    }

    void SceneComponent::MarkTransformDirty()
    {
        _bTransformDirty = true;

        for (SceneComponent* child : _children)
        {
            child->MarkTransformDirty();
        }

        OnTransformChanged();
        MarkRenderStateDirty();
    }

    void SceneComponent::UpdateTransformIfDirty() const
    {
        if (!_bTransformDirty)
        {
            return;
        }

        UpdateWorldTransform();
    }

    void SceneComponent::UpdateWorldTransform() const
    {
        Core::Mat4 localTransform = Core::MakeTransformMatrix(_localLocation, _localRotation, _localScale);

        if (_parent)
        {
            _worldTransform =
                _parent->GetComponentTransform()
                * localTransform;
        }
        else
        {
            _worldTransform = localTransform;
        }

        _bTransformDirty = false;
    }
}
