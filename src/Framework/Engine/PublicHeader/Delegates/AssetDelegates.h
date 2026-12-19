#pragma once
#include "MulticastDelegate.h"
#include <span>
#include <string>

namespace Engine
{
    class AssetManager;
    enum class EAssetChange { Added, Removed, Moved };

    struct AssetChange
    {
        EAssetChange Type;
        std::string Path;
        std::string NewPath;
    };

    struct AssetDelegates
    {
        Event<AssetManager, std::span<const AssetChange>> OnAssetsChanged;
    };
}
