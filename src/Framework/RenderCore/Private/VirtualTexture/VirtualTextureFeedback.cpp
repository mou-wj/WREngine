#include "VirtualTextureInternal.h"
#include "VirtualTexture/VirtualTextureShader.h"
#include <algorithm>

using namespace RHI;

namespace RenderCore
{
    VirtualTextureParameters VirtualTexture::GetBinding(RenderGraphBuilder& graph, const VirtualTextureBinding& binding) const
    {
        VirtualTextureParameters p{};
        if (!m_State || m_State->Graph != &graph || binding.PhysicalTexture != m_State->Binding.PhysicalTexture ||
            binding.PageTable != m_State->Binding.PageTable || binding.TextureInfo != m_State->Binding.TextureInfo)
        {
            return p;
        }
        auto srv = [&](RenderGraphBuffer* buffer)
        {
            RenderGraphBufferSRVDesc desc;
            desc.Buffer = buffer;
            desc.Stride = 4;
            desc.NumElements = buffer->GetDesc().Size / 4;
            return graph.CreateBufferSRV(buffer->GetName() + ".SRV", desc);
        };
        p.VTPhysical = binding.PhysicalTexture;
        p.VTLinear = m_State->Linear.get();
        p.VTPages = srv(binding.PageTable);
        p.VTInfo = srv(binding.TextureInfo);
        p.VTSize = {m_Desc.PhysicalTextureWidth, m_Desc.PhysicalTextureHeight};
        p.VTInvSize = {1.0f / m_Desc.PhysicalTextureWidth, 1.0f / m_Desc.PhysicalTextureHeight};
        p.VTTile = m_Desc.TileSize;
        p.VTBorder = m_Desc.BorderSize;
        p.VTStride = m_State->Side;
        p.VTColumns = m_State->Columns;
        p.VTSlotCount = uint32_t(m_State->Slots.size());
        p.VTAllocationCount = m_Desc.MaxAllocations;
        p.VTPageCount = m_Desc.MaxVirtualPages;
        return p;
    }

    BEGIN_SHADER_PARAMETER_STRUCT(VirtualTextureReadbackParameters)
        RDG_BUFFER_ACCESS(Source, ERHIResourceAccess::TransferSrc)
    END_SHADER_PARAMETER_STRUCT(VirtualTextureReadbackParameters)

    RenderBuffer* VirtualTexture::GetFeedbackResource() const
    {
        return m_State && m_State->Capture ? m_State->Capture->Buffer.get() : nullptr;
    }

    bool VirtualTexture::BeginFeedback(RenderGraphBuilder& graph, VirtualTextureFeedbackParameters& binding)
    {
        if (!m_State || m_State->Graph != &graph || m_State->Capture || m_State->Feedback.empty())
        {
            return false;
        }
        auto& state = *m_State;
        for (uint32_t n = 0; n < state.Feedback.size(); ++n)
        {
            auto& slot = state.Feedback[state.NextFeedback++ % state.Feedback.size()];
            if (slot.Mapped || !State::Completed(slot.Fence))
            {
                continue;
            }
            state.Capture = &slot;
            state.FeedbackTarget = graph.RegisterExternalBuffer("VT.Feedback", slot.Buffer.get());
            std::vector<uint32_t> clear(2 + (m_Desc.MaxVirtualPages + 31) / 32);
            graph.AddUploadBuffer(state.FeedbackTarget, clear.data(), clear.size() * 4, RenderGraphBuilder::EUploadPolicy::Immediate);
            RenderGraphBufferUAVDesc desc;
            desc.Buffer = state.FeedbackTarget;
            desc.Stride = 4;
            desc.NumElements = desc.Buffer->GetDesc().Size / 4;
            binding.VTFeedback = graph.CreateBufferUAV("VT.FeedbackUAV", desc);
            binding.VTCapacity = m_Desc.FeedbackCapacity;
            binding.VTDownsample = m_Desc.FeedbackDownsampleFactor;
            binding.VTPhase = uint32_t(state.Frame - 1);
            return true;
        }
        ++state.Stats.BusyFeedbackFrames;
        return false;
    }

    bool VirtualTexture::EndFeedback(RenderGraphBuilder& graph)
    {
        if (!m_State || m_State->Graph != &graph || !m_State->FeedbackTarget)
        {
            return false;
        }
        auto* params = graph.AllocateParameter<VirtualTextureReadbackParameters>();
        params->Source = m_State->FeedbackTarget;
        m_State->FeedbackTarget = nullptr;
        auto* slot = m_State->Capture;
        graph.AddPass("VT.FeedbackReadback", VirtualTextureReadbackParameters::GetMetaData(), params, EPassFlag::Graphic,
            [slot, params](RHICommandListBase& cmd)
            {
                slot->Mapped = GRHIApi->MapReadBuffer(cmd, params->Source->GetRHIBuffer(), {});
            });
        return true;
    }

    void VirtualTexture::ProcessCompletedFeedback()
    {
        if (!m_State || m_State->bSubmitted)
        {
            return;
        }
        auto& state = *m_State;
        for (auto& slot : state.Feedback)
        {
            if (!slot.Mapped || !State::Completed(slot.Fence))
            {
                continue;
            }
            const auto* data = static_cast<const uint32_t*>(slot.Mapped);
            const auto count = std::min(data[0], m_Desc.FeedbackCapacity);
            state.Received += count;
            state.Overflowed += data[1];
            state.Stats.FeedbackCount += count;
            state.Stats.FeedbackOverflowCount += data[1];
            const auto* records = data + 2 + (m_Desc.MaxVirtualPages + 31) / 32;
            for (uint32_t i = 0; i < count; ++i)
            {
                const auto* record = records + i * 6;
                VirtualTexturePageID page{{record[0], record[1], m_Allocator.GetOwner()}, record[2], record[3], record[4]};
                if (GetPageIndex(page) == UINT32_MAX)
                {
                    continue;
                }
                if (record[5] == UINT32_MAX)
                {
                    RequestPage(page);
                }
                else if (GetVirtualPageInfo(page).PhysicalPageIndex == record[5])
                {
                    auto& physical = state.Slots[record[5]];
                    if (physical.LastUpdateFrame <= slot.Frame)
                    {
                        ++state.RequestsReceived;
                        physical.LastAccessFrame = state.Frame + 1;
                    }
                }
            }
            GRHIApi->Unmap(slot.Mapped);
            slot.Mapped = nullptr;
        }
    }
}
