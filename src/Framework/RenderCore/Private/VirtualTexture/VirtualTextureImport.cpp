#include "VirtualTextureInternal.h"
#include "GlobalShader.h"
#include "RHIPipelineStateCache.h"
#include <algorithm>

using namespace RHI;

namespace RenderCore
{
    BEGIN_SHADER_PARAMETER_STRUCT(VirtualTextureImportParameters)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, ImportSource)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, ImportAtlas)
        SHADER_PARAMETER(Core::UInt4, ImportLevel)
        SHADER_PARAMETER(Core::UInt4, ImportLayout)
    END_SHADER_PARAMETER_STRUCT(VirtualTextureImportParameters)

    class VirtualTextureImportCS : public GlobalShader
    {
    public:
        DECLARE_GLOBAL_SHADER_TYPE(VirtualTextureImportCS)
        static void ModifyShaderCompilerEnvironment(const ShaderPermutationParameters&, ShaderCompilerEnvironment&) {}
        static const ShaderParametersMetadata* GetShaderParameterMetadata() { return VirtualTextureImportParameters::GetMetaData(); }
    };

    IMPLEMENT_GLOBAL_SHADER_TYPE(VirtualTextureImportCS, "VirtualTextureImportCS", "/virtualtexture/VirtualTextureImportCS.sf",
        "MainCS", ERHIShaderFrequency::Compute);

    RenderGraphTexture* VirtualTexture::BindResidentTexture(RenderGraphBuilder& graph, EQueueType reader)
    {
        if (!m_State || !m_Desc.bAllowResidentImport)
        {
            return nullptr;
        }
        auto* texture = GetPhysicalTexture();
        auto fence = texture->GetTracker().GetLastAccessFence();
        if (reader != fence.QueueType)
        {
            State::Order(reader, fence.QueueType, fence.Value);
        }
        return graph.RegisterExternalTexture(m_Desc.DebugName + "#" + std::to_string(m_Allocator.GetOwner()), texture);
    }

    VirtualTextureHandle VirtualTexture::ImportResidentTexture(RenderGraphBuilder& graph, RenderTexture& source)
    {
        auto* shader = GShaderMap.GetShader<VirtualTextureImportCS>(0);
        if (!shader || !m_State || !m_Desc.bAllowResidentImport || !source.GetRHI() || &source == GetPhysicalTexture() ||
            m_Desc.PixelFormat != ERHIFormat::R8G8B8A8_UNorm || !m_Desc.BorderSize)
        {
            return {};
        }
        const auto& desc = source.GetRHI()->GetDesc();
        if (desc.Type != ERHITextureType::Texture2D || desc.SampleCount != 1 || desc.ArraySize != 1 ||
            !desc.MipLevels || !desc.Usage.HasAny(ERHITextureCreateFlag::ShaderResource))
        {
            return {};
        }
        RHIComputePipelineStateDesc pipelineDesc;
        pipelineDesc.ComputeShader = static_cast<RHIComputeShader*>(shader->GetRHIShader());
        auto pipeline = RHIPipelineStateCache::GetOrCreateComputePipelineState(pipelineDesc);
        if (!pipeline)
        {
            return {};
        }

        VirtualTextureAllocationDesc request;
        request.Width = desc.Width;
        request.Height = desc.Height;
        request.MipCount = desc.MipLevels;
        request.AddressMode = VirtualTextureAddressMode::Repeat;
        request.ResidencyMode = VirtualTextureResidencyMode::Resident;
        auto handle = Allocate(request);
        auto* allocation = GetAllocationInfo(handle);
        if (!allocation)
        {
            return {};
        }

        // A contiguous pinned range lets readers use firstPage + mipOffset + tileIndex without a page-table SRV.
        auto& state = *m_State;
        state.Collect();
        uint32_t first = 0, count = 0;
        for (const auto& slot : state.Slots)
        {
            if (slot.State != VirtualTexturePageState::Unmapped)
            {
                first = slot.PhysicalPageIndex + 1;
                count = 0;
            }
            else if (++count == allocation->PageCount)
            {
                break;
            }
        }
        if (count != allocation->PageCount)
        {
            Free(handle);
            return {};
        }

        auto fence = source.GetTracker().GetLastAccessFence();
        if (fence.QueueType != EQueueType::Compute)
        {
            State::Order(EQueueType::Compute, fence.QueueType, fence.Value);
        }
        auto* input = graph.RegisterExternalTexture("VT.Source#" + std::to_string(reinterpret_cast<uintptr_t>(source.GetRHI())), &source);
        auto* target = BindResidentTexture(graph, EQueueType::Compute);
        RenderGraphTextureUAVDesc view;
        view.Texture = target;
        view.Format = m_Desc.PixelFormat;
        auto* output = graph.CreateTextureUAV(target->GetName() + ".UAV", view);

        std::erase_if(state.FreeSlots, [=](uint32_t index) { return index >= first && index < first + count; });
        for (uint32_t mip = 0; mip < request.MipCount; ++mip)
        {
            const auto& level = allocation->Mips[mip];
            const uint32_t base = first + level.Offset;
            for (uint32_t y = 0; y < level.PagesY; ++y)
            {
                for (uint32_t x = 0; x < level.PagesX; ++x)
                {
                    MapPage({handle, mip, x, y}, base + y * level.PagesX + x);
                }
            }

            auto* params = graph.AllocateParameter<VirtualTextureImportParameters>();
            params->ImportSource = input;
            params->ImportAtlas = output;
            params->ImportLevel = {level.Width, level.Height, mip, base};
            params->ImportLayout = {m_Desc.TileSize, m_Desc.BorderSize, state.Columns, level.PagesX};
            const uint32_t groupsX = (level.PagesX * state.Side + 7) / 8;
            const uint32_t groupsY = (level.PagesY * state.Side + 7) / 8;
            auto* slots = &state.Slots[base];
            const uint32_t pages = level.PagesX * level.PagesY;
            graph.AddPass("VT.ImportResident", VirtualTextureImportParameters::GetMetaData(), params, EPassFlag::Compute,
                [=](RHICommandListBase& list)
                {
                    auto& cmd = static_cast<RHIComputeCommandList&>(list);
                    cmd.SetComputePipelineState(pipeline);
                    SetShaderParameters(cmd, shader, params);
                    cmd.Dispatch(groupsX, groupsY, 1);
                    // A discarded graph never records this command. Its caller can identify and discard the pending range.
                    for (uint32_t i = 0; i < pages; ++i)
                    {
                        slots[i].State = VirtualTexturePageState::Resident;
                    }
                });
        }
        state.Stats.TotalUploads += count;
        state.Stats.TotalUploadBytes += uint64_t(count) * state.Side * state.Side * GFormatInfoMap.at(m_Desc.PixelFormat).BytesPerPixel;
        return handle;
    }
}
