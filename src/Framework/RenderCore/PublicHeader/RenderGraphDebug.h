#pragma once

#include "RHIDefine.h"
#include <memory>
#include <optional>

namespace RenderCore
{
    inline constexpr uint32_t InvalidRenderGraphDebugId = UINT32_MAX;

    // These values describe the existing last-visitor dependency or transition.
    // Multiple hazards may apply to one pair of read/write accesses.
    enum class ERenderGraphDebugHazard : uint8_t
    {
        None = 0,
        ReadAfterWrite = 1,
        WriteAfterRead = 2,
        WriteAfterWrite = 4
    };

    enum class ERenderGraphDebugAccessMode { Unknown, Read, Write, ReadWrite };

    inline constexpr ERenderGraphDebugAccessMode GetRenderGraphDebugAccessMode(RHI::ERHIResourceAccess access)
    {
        using RHI::ERHIResourceAccess;
        const bool read = EnumHasAnyFlags(access, ERHIResourceAccess::ReadableMask | ERHIResourceAccess::ShadingRateSource);
        const bool write = EnumHasAnyFlags(access, ERHIResourceAccess::WritableMask);
        if (read)
        {
            return write ? ERenderGraphDebugAccessMode::ReadWrite : ERenderGraphDebugAccessMode::Read;
        }
        return write ? ERenderGraphDebugAccessMode::Write : ERenderGraphDebugAccessMode::Unknown;
    }

    struct RenderGraphDebugView
    {
        uint64_t FrameIndex = 0;
        int X = 0;
        int Y = 0;
        int Width = 0;
        int Height = 0;
    };

    struct RenderGraphDebugAccess
    {
        uint32_t PassId = InvalidRenderGraphDebugId;
        uint32_t ResourceId = InvalidRenderGraphDebugId;
        RHI::ERHIResourceAccess Access = RHI::ERHIResourceAccess::Unknown;
        RHI::RHISubresourceRange Range;
    };

    struct RenderGraphDebugDependency
    {
        uint32_t FromPassId = InvalidRenderGraphDebugId;
        uint32_t ToPassId = InvalidRenderGraphDebugId;
        uint32_t ResourceId = InvalidRenderGraphDebugId; // Unspecified for an explicit ordering edge.
        ERenderGraphDebugHazard Hazard = ERenderGraphDebugHazard::None;
        RHI::RHISubresourceRange Range;
    };

    struct RenderGraphDebugBarrier
    {
        uint32_t PassId = InvalidRenderGraphDebugId;
        uint32_t ResourceId = InvalidRenderGraphDebugId;
        RHI::ERHIResourceAccess Before = RHI::ERHIResourceAccess::Unknown;
        RHI::ERHIResourceAccess After = RHI::ERHIResourceAccess::Unknown;
        ERenderGraphDebugHazard Hazard = ERenderGraphDebugHazard::None;
        RHI::RHISubresourceRange Range;
        RHI::RHISubresourceRange IntentRange;
    };

    struct RenderGraphDebugPass
    {
        std::string Name;
        RHI::EQueueType Queue = RHI::EQueueType::Graphics;
        uint32_t ScheduleIndex = InvalidRenderGraphDebugId;
        uint32_t ScheduleGroup = InvalidRenderGraphDebugId;
        std::vector<uint32_t> AccessIds;
        std::vector<uint32_t> PredecessorEdges;
        std::vector<uint32_t> SuccessorEdges;
        std::vector<uint32_t> BarrierIds;
    };

    struct RenderGraphDebugResource
    {
        std::string Name;
        bool bTexture = false;
        bool bExternal = false;
        uint32_t Width = 0;
        uint32_t Height = 0;
        uint32_t Depth = 0;
        uint32_t MipCount = 0;
        uint32_t ArraySize = 0;
        uint32_t SampleCount = 0;
        RHI::ERHIFormat Format = RHI::ERHIFormat::Unknown;
        RHI::ERHITextureType TextureType = RHI::ERHITextureType::Texture2D;
        uint32_t Usage = 0;
        uint32_t Stride = 0;
        std::optional<uint64_t> LogicalBytes;
        uint32_t ObjectId = InvalidRenderGraphDebugId;
        uint32_t AllocationBegin = InvalidRenderGraphDebugId;
        uint32_t AllocationEnd = InvalidRenderGraphDebugId;
        std::vector<uint32_t> AccessIds;
        std::vector<uint32_t> BarrierIds;
    };

    struct RenderGraphDebugGraph
    {
        std::vector<RenderGraphDebugView> Views;
        // Pass and resource IDs are their indices in these arrays.
        std::vector<RenderGraphDebugPass> Passes;
        std::vector<RenderGraphDebugResource> Resources;
        std::vector<RenderGraphDebugAccess> Accesses;
        std::vector<RenderGraphDebugDependency> Dependencies;
        std::vector<RenderGraphDebugBarrier> Barriers;
        std::vector<uint32_t> Schedule;
    };

    struct RenderGraphDebugFrame
    {
        uint64_t FrameIndex = 0;
        std::vector<RenderGraphDebugGraph> Graphs;
    };

    RENDERCORE_API void BeginRenderGraphCapture(uint64_t frameIndex);
    RENDERCORE_API std::shared_ptr<const RenderGraphDebugFrame> EndRenderGraphCapture();
    RENDERCORE_API bool IsRenderGraphCaptureActive();
}
