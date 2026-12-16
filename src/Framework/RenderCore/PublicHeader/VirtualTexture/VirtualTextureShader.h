#pragma once
#include "VirtualTextureTypes.h"
#include "RenderGraphBuilder.h"
#include "ShaderParameter.h"

namespace RenderCore
{
    BEGIN_SHADER_PARAMETER_STRUCT(VirtualTextureParameters)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, VTPhysical)
        SHADER_PARAMETER_SAMPLER(VTLinear)
        SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, VTPages)
        SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, VTInfo)
        SHADER_PARAMETER(Core::UInt2, VTSize)
        SHADER_PARAMETER(Core::Float2, VTInvSize)
        SHADER_PARAMETER(uint32_t, VTTile)
        SHADER_PARAMETER(uint32_t, VTBorder)
        SHADER_PARAMETER(uint32_t, VTStride)
        SHADER_PARAMETER(uint32_t, VTColumns)
        SHADER_PARAMETER(uint32_t, VTSlotCount)
        SHADER_PARAMETER(uint32_t, VTAllocationCount)
        SHADER_PARAMETER(uint32_t, VTPageCount)
    END_SHADER_PARAMETER_STRUCT(VirtualTextureParameters)

    BEGIN_SHADER_PARAMETER_STRUCT(VirtualTextureWord)
        SHADER_PARAMETER(uint32_t, Value)
    END_SHADER_PARAMETER_STRUCT(VirtualTextureWord)

    BEGIN_SHADER_PARAMETER_STRUCT(VirtualTextureFeedbackParameters)
        SHADER_PARAMETER_RDG_RWSTRUCTURED_BUFFER(VirtualTextureWord, VTFeedback)
        SHADER_PARAMETER(uint32_t, VTCapacity)
        SHADER_PARAMETER(uint32_t, VTDownsample)
        SHADER_PARAMETER(uint32_t, VTPhase)
    END_SHADER_PARAMETER_STRUCT(VirtualTextureFeedbackParameters)
}
