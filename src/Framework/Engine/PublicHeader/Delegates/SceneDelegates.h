#pragma once
#include "MulticastDelegate.h"
#include <cstdint>
#include <span>

namespace Engine
{
    class SceneInterface;
    using SceneObjectId = uint64_t;
    using SceneObjectIds = std::span<const SceneObjectId>;

    enum class EObjectChange { Name, Transform, Visibility, Hierarchy, Properties };

    // IDs identify one registration in this scene. Spans are valid only during dispatch.
    struct SceneDelegates
    {
        Event<SceneInterface, SceneObjectIds> OnObjectsAdded;
        Event<SceneInterface, SceneObjectIds> OnObjectsRemoved;
        Event<SceneInterface, SceneObjectIds, EObjectChange> OnObjectsChanged;
    };
}
