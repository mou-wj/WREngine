#pragma once
#include "MulticastDelegate.h"

namespace Engine
{
    class MaterialInterface;
    enum class EMaterialChange { RenderState, Parameters };

    struct MaterialDelegates
    {
        Event<MaterialInterface, const MaterialInterface&, EMaterialChange> OnMaterialChanged;
    };
}
