#pragma once
#include <unordered_map>
#include <vector>
#include <stdexcept>
#include <memory>
#include "RHIDefine.h"
#include "RHIApi.h"

namespace std {
    template<>
    struct hash<RHI::RHISubresourceRange> {
        size_t operator()(const RHI::RHISubresourceRange& range) const noexcept {
            size_t h = 0;
            h ^= std::hash<uint32_t>{}(range.MipIndex) + 0x9e3779b9 + (h << 6) + (h >> 2);
            h ^= std::hash<uint32_t>{}(range.ArraySlice) + 0x9e3779b9 + (h << 6) + (h >> 2);
            h ^= std::hash<uint32_t>{}(range.PlaneSlice) + 0x9e3779b9 + (h << 6) + (h >> 2);
            return h;
        }
    };
}
template<typename TState>
class TextureSubresourceStateContainer
{
public:
    void Initialize(uint32_t numLayer, uint32_t numMip, uint32_t numPlane, TState state)
    {
        m_NumLayer = numLayer;
        m_NumMip = numMip;
        m_NumPlane = numPlane;
        SetWhole(state);
    }

    void SetWhole(TState state)
    {
        m_WholeState = state;
        m_SubStates.clear();
    }

    void SetSubresource(const RHI::RHISubresourceRange& range, const TState& state)
    {
        if (CoversWhole(range))
        {
            SetWhole(state);
            return;
        }

        // 展开通配维度，只保存具体的 Mip、数组层和 Plane。
        if (m_SubStates.empty())
        {
            m_SubStates.assign(size_t(m_NumPlane) * m_NumLayer * m_NumMip, m_WholeState);
        }
        ForEachIndex(range, [&](const auto&, size_t index) { m_SubStates[index] = state; });
    }

    // 只有整图状态统一时才能用一次整图访问代替所有子资源。
    template<typename Visitor>
    void ForEach(const RHI::RHISubresourceRange& range, Visitor&& visit) const
    {
        if (m_SubStates.empty() && CoversWhole(range))
        {
            visit(RHI::RHISubresourceRange{}, m_WholeState);
            return;
        }
        ForEachIndex(range, [&](const auto& subresource, size_t index)
        {
            visit(subresource, m_SubStates.empty() ? m_WholeState : m_SubStates[index]);
        });
    }

    TState Get(const RHI::RHISubresourceRange& range) const
    {
        TState result{};
        bool first = true;
        ForEach(range, [&](const auto&, auto access)
        {
            if (first)
            {
                result = access;
                first = false;
            }
            else if (result != access)
            {
                result = TState{};
            }
        });
        return result;
    }

    bool IsWholeStateOnly() const { return m_SubStates.empty(); }

private:
    bool CoversWhole(const RHI::RHISubresourceRange& range) const
    {
        return (range.IsAllMips() || (m_NumMip == 1 && range.MipIndex == 0)) &&
            (range.IsAllArraySlices() || (m_NumLayer == 1 && range.ArraySlice == 0)) &&
            (range.IsAllPlaneSlices() || (m_NumPlane == 1 && range.PlaneSlice == 0));
    }

    template<typename Visitor>
    void ForEachIndex(const RHI::RHISubresourceRange& range, Visitor&& visit) const
    {
        const uint32_t firstMip = range.IsAllMips() ? 0 : range.MipIndex;
        const uint32_t firstLayer = range.IsAllArraySlices() ? 0 : range.ArraySlice;
        const uint32_t firstPlane = range.IsAllPlaneSlices() ? 0 : range.PlaneSlice;
        const uint32_t endMip = range.IsAllMips() ? m_NumMip : firstMip + 1;
        const uint32_t endLayer = range.IsAllArraySlices() ? m_NumLayer : firstLayer + 1;
        const uint32_t endPlane = range.IsAllPlaneSlices() ? m_NumPlane : firstPlane + 1;
        if (endMip > m_NumMip || endLayer > m_NumLayer || endPlane > m_NumPlane)
        {
            throw std::out_of_range("Texture subresource range exceeds texture dimensions");
        }

        for (uint32_t plane = firstPlane; plane < endPlane; ++plane)
        {
            for (uint32_t layer = firstLayer; layer < endLayer; ++layer)
            {
                const size_t base = (size_t(plane) * m_NumLayer + layer) * m_NumMip;
                for (uint32_t mip = firstMip; mip < endMip; ++mip)
                {
                    visit(RHI::RHISubresourceRange(mip, layer, plane), base + mip);
                }
            }
        }
    }

    uint32_t m_NumLayer = 1;
    uint32_t m_NumMip = 1;
    uint32_t m_NumPlane = 1;
    TState m_WholeState{};
    std::vector<TState> m_SubStates;
};

namespace RenderCore {


// 资源追踪基类
class RenderResourceTrackerBase {
public:
    virtual ~RenderResourceTrackerBase() = default;
    // 追踪和更新最后的访问Fence
    void UpdateLastAccessFence(const RHI::RHIFence& fence) { _lastAccessFence = fence; }
    const RHI::RHIFence& GetLastAccessFence() const { return _lastAccessFence; }
protected:
    RHI::RHIFence _lastAccessFence;
};

// 纹理资源追踪
class RenderTextureTracker : public RenderResourceTrackerBase {
public:
    void Initialize(uint32_t numLayer, uint32_t numMip, uint32_t numPlane) {
		m_NumLayer = numLayer;
		m_NumMip = numMip;
		m_NumPlane = numPlane;
		m_SubresourceAccess.Initialize(numLayer, numMip, numPlane, RHI::ERHIResourceAccess::Unknown);
    }
    struct NeededTransientSubInfo {
        RHI::RHISubresourceRange Range;
        RHI::ERHIResourceAccess CurrenAccess;
    };
    std::vector<NeededTransientSubInfo> GetNeededTransientSubInfo(RHI::ERHIResourceAccess dstAccess,
        uint32_t firstLayer, uint32_t numLayer, uint32_t firstMip, uint32_t numMip,
        uint32_t firstPlane = 0, uint32_t numPlane = 1) const
    {
        std::vector<NeededTransientSubInfo> results;
        auto collect = [&](const auto& range, auto currentAccess)
        {
            if (currentAccess != dstAccess)
            {
                results.push_back({range, currentAccess});
            }
        };

        if (firstLayer == 0 && numLayer == m_NumLayer && firstMip == 0 && numMip == m_NumMip &&
            firstPlane == 0 && numPlane == m_NumPlane)
        {
            ForEachSubresourceAccess({}, collect);
            return results;
        }

        for (uint32_t plane = firstPlane; plane < firstPlane + numPlane; ++plane)
        {
            for (uint32_t layer = firstLayer; layer < firstLayer + numLayer; ++layer)
            {
                for (uint32_t mip = firstMip; mip < firstMip + numMip; ++mip)
                {
                    ForEachSubresourceAccess({mip, layer, plane}, collect);
                }
            }
        }
        return results;
    }

    void UpdateSubresourceAccess(const RHI::RHISubresourceRange& range, RHI::ERHIResourceAccess access)
    {
        m_SubresourceAccess.SetSubresource(range, access);
    }

    template<typename Visitor>
    void ForEachSubresourceAccess(const RHI::RHISubresourceRange& range, Visitor&& visit) const
    {
        m_SubresourceAccess.ForEach(range, visit);
    }

    // 混合状态不能作为屏障的 AccessBefore，转换时应逐项访问。
    RHI::ERHIResourceAccess GetSubresourceAccess(const RHI::RHISubresourceRange& range) const
    {
        return m_SubresourceAccess.Get(range);
    }

private:
    TextureSubresourceStateContainer<RHI::ERHIResourceAccess> m_SubresourceAccess;
    uint32_t m_NumLayer = 1;
    uint32_t m_NumMip = 1;
	uint32_t m_NumPlane = 1;
};

// 缓冲区资源追踪
class RenderBufferTracker : public RenderResourceTrackerBase {
public:
    void UpdateAccess(RHI::ERHIResourceAccess access) { m_BufferAccess = access; }
    RHI::ERHIResourceAccess GetLastAccess() const { return m_BufferAccess; }
private:
    RHI::ERHIResourceAccess m_BufferAccess = RHI::ERHIResourceAccess::Unknown;
};

inline void TransitionResource(
    RHI::RHIApi* api,
    RHI::RHICommandListBase& cmdList,
    RHI::RHIViewableResource* resource,
    RHI::ERHIResourceAccess currentAccess,
    RHI::ERHIResourceAccess targetAccess,
    RHI::EQueueType currentQueueType,
    RHI::EQueueType targetQueueType,
    const RHI::RHISubresourceRange& range = {})
{
    if (!api || !resource)
    {
        return;
    }

    if (currentAccess == targetAccess && currentQueueType == targetQueueType)
    {
        return;
    }

    std::vector<RHI::RHITransitionInfo> infos;
    if (auto* texture = dynamic_cast<RHI::RHITexture*>(resource))
    {
        infos.emplace_back(texture, currentAccess, targetAccess);
        static_cast<RHI::RHISubresourceRange&>(infos.back()) = range;
    }
    else if (auto* buffer = dynamic_cast<RHI::RHIBuffer*>(resource))
    {
        infos.emplace_back(buffer, currentAccess, targetAccess);
    }
    else
    {
        return;
    }

    char* transitionMem = new char[RHI::G_RHITransition_TotalSize];
    auto* transition = new(transitionMem) RHI::RHITransition();
    api->RHICreateTransition(transition, RHI::RHITransitionCreateInfo(RHI::ERHITransitionCreateFlags::None, std::move(infos)));

    cmdList.BeginTransitions({ transition });
    cmdList.EndTransitions({ transition });

    api->RHIReleaseTransition(transition);
    delete transitionMem;
}


} // namespace RenderCore