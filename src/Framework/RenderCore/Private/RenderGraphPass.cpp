#include "RenderGraphPass.h"
#include <algorithm>

namespace RenderCore {

    RenderGraphPass::RenderGraphPass(const std::string& name, EPassFlag passFlag, const RenderGraphParameterStruct& parameter)
        : _name(name),_passFlag(passFlag), _parameterStruct(parameter)
    {

    }

    void RenderGraphPass::AddTextureIntent(const RenderGraphTextureIntent& intent)
    {
        const auto& desc = intent.Texture->GetDesc();
        auto range = intent.SubresourceRange;
        auto covers = [](const auto& outer, const auto& inner)
        {
            return (outer.IsAllMips() || outer.MipIndex == inner.MipIndex) &&
                (outer.IsAllArraySlices() || outer.ArraySlice == inner.ArraySlice) &&
                (outer.IsAllPlaneSlices() || outer.PlaneSlice == inner.PlaneSlice);
        };

        // 同类项已去重，补齐一个维度后再检查另一维度。不同访问方式保留先后顺序。
        for (;;)
        {
            uint32_t mips = 0;
            uint32_t layers = 0;
            auto begin = _textureIntents.end();
            while (begin != _textureIntents.begin())
            {
                const auto& previous = *(begin - 1);
                if (previous.Texture == intent.Texture && previous.RequiredAccess != intent.RequiredAccess)
                {
                    break;
                }
                --begin;
                if (previous.Texture != intent.Texture)
                {
                    continue;
                }

                const auto& other = previous.SubresourceRange;
                if (covers(other, range))
                {
                    return;
                }
                if (other.PlaneSlice != range.PlaneSlice)
                {
                    continue;
                }
                if (other.ArraySlice == range.ArraySlice && other.MipIndex < desc.MipLevels)
                {
                    ++mips;
                }
                if (other.MipIndex == range.MipIndex && other.ArraySlice < desc.ArraySize)
                {
                    ++layers;
                }
            }

            if (mips && range.MipIndex < desc.MipLevels && mips + 1 == desc.MipLevels)
            {
                range.MipIndex = RHI::RHISubresourceRange::KAllSubresources;
            }
            else if (layers && range.ArraySlice < desc.ArraySize && layers + 1 == desc.ArraySize)
            {
                range.ArraySlice = RHI::RHISubresourceRange::KAllSubresources;
            }
            else
            {
                if (range.IsAllMips() || range.IsAllArraySlices())
                {
                    _textureIntents.erase(std::remove_if(begin, _textureIntents.end(), [&](const auto& other)
                    {
                        return other.Texture == intent.Texture && covers(range, other.SubresourceRange);
                    }), _textureIntents.end());
                }
                _textureIntents.push_back({intent.Texture, intent.RequiredAccess, range});
                return;
            }
        }
    }

    namespace
    {
        using RHI::RHITransitionInfo;
        using RHI::RHISubresourceRange;

        void ProcessBarriers(std::vector<RHITransitionInfo>& transitions, std::vector<RenderGraphResource*>& resources)
        {
            size_t size = 0;
            // 只折叠输出末尾按索引连续覆盖完整维度的转换，不重排或跨过其他屏障。
            auto mergeRange = [&](uint32_t count, bool mergeMips)
            {
                if (count < 2 || size < count)
                {
                    return;
                }

                const auto& last = transitions[size - 1];
                if ((mergeMips ? last.MipIndex : last.ArraySlice) != count - 1)
                {
                    return;
                }

                const size_t start = size - count;
                for (uint32_t offset = 0; offset < count - 1; ++offset)
                {
                    const auto& next = transitions[start + offset];
                    if (resources[start + offset] != resources[size - 1] || next.Type != last.Type ||
                        next.AccessBefore != last.AccessBefore || next.AccessAfter != last.AccessAfter ||
                        next.QueueTypeBefore != last.QueueTypeBefore || next.QueueTypeAfter != last.QueueTypeAfter ||
                        next.Flags != last.Flags || next.PlaneSlice != last.PlaneSlice ||
                        next.MipIndex != (mergeMips ? offset : last.MipIndex) ||
                        next.ArraySlice != (mergeMips ? last.ArraySlice : offset))
                    {
                        return;
                    }
                }

                auto& first = transitions[start];
                auto& index = mergeMips ? first.MipIndex : first.ArraySlice;
                index = RHISubresourceRange::KAllSubresources;
                size = start + 1;
            };

            for (size_t i = 0; i < transitions.size(); ++i)
            {
                if (size != i)
                {
                    transitions[size] = transitions[i];
                    resources[size] = resources[i];
                }
                auto* resource = resources[size];
                auto& transition = transitions[size++];
                if (!resource)
                {
                    continue;
                }

                if (transition.Type == RHITransitionInfo::EType::Texture)
                {
                    auto* texture = static_cast<RenderGraphTexture*>(resource);
                    transition.Texture = texture->GetRHITexture();
                    const auto& desc = texture->GetDesc();

                    // Tracker 按层遍历，每层内 Mip 递增。先合并一层，再检查所有层。
                    mergeRange(desc.MipLevels, true);
                    mergeRange(desc.ArraySize, false);
                }
                else if (transition.Type == RHITransitionInfo::EType::Buffer)
                {
                    transition.Buffer = static_cast<RenderGraphBuffer*>(resource)->GetRHIBuffer();
                }
            }
            transitions.resize(size);
            resources.resize(size);
        }
    }

    void BarrierBatchBegin::Process()
    {
        ProcessBarriers(m_Transitions, m_Resources);
    }

    void BarrierBatchEnd::Process()
    {
        ProcessBarriers(m_Transitions, m_Resources);
    }

} // namespace RenderCore