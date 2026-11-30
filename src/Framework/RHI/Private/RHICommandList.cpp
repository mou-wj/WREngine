#include "RHICommandList.h"
#include "RHICommandContex.h"
#include "RHIApi.h"
#include <bit>
#include <stdexcept>

namespace RHI {

namespace
{
    bool IsResolveAction(ERenderTargetActions actions)
    {
        return (static_cast<uint8_t>(actions) & static_cast<uint8_t>(ERenderTargetActions::StoreOpMask)) ==
            static_cast<uint8_t>(ERenderTargetStoreOp::Resolve);
    }

    bool IsColorResolveView(const RHITextureDesc& desc, uint32_t mip, int32_t slice)
    {
        return (desc.Type == ERHITextureType::Texture2DArray ||
                (desc.Type == ERHITextureType::Texture2D && slice == 0)) &&
            mip < desc.MipLevels && slice >= 0 && static_cast<uint32_t>(slice) < desc.ArraySize &&
            EnumHasAnyFlags(desc.Usage, ERHITextureCreateFlag::RenderTarget);
    }

    void ValidateRenderPassResolveTargets(const RHIRenderPassInfo& info)
    {
        const auto& targets = info.RenderTargets;
        if (targets.DepthStencil.ResolveTarget || IsResolveAction(targets.DepthStencil.Actions))
        {
            throw std::invalid_argument("Depth/stencil attachment resolve is not supported");
        }

        for (uint32_t index = 0; index < targets.NumColorAttachments; ++index)
        {
            const auto& color = targets.ColorAttachments[index];
            if (!color.ResolveTarget)
            {
                if (IsResolveAction(color.Actions))
                {
                    throw std::invalid_argument("Color attachment resolve store action requires a ResolveTarget");
                }
                continue;
            }
            if (!color.Texture)
            {
                throw std::invalid_argument("Color ResolveTarget requires a source attachment");
            }

            const auto& source = color.Texture->GetDesc();
            const auto& destination = color.ResolveTarget->GetDesc();
            const auto format = GFormatInfoMap.find(source.Format);
            if (source.Format != destination.Format || format == GFormatInfoMap.end() || format->second.bIsDepth ||
                format->second.bIsStencil || source.Format == ERHIFormat::R16_UInt ||
                source.Format == ERHIFormat::R32_UInt || source.Format == ERHIFormat::R32G32_UInt)
            {
                throw std::invalid_argument("Color resolve requires matching normalized or floating-point formats");
            }
            if (source.SampleCount <= 1 || source.SampleCount > 64 || !std::has_single_bit(source.SampleCount) ||
                destination.SampleCount != 1 || color.MipIndex != 0 ||
                !IsColorResolveView(source, color.MipIndex, color.ArraySlice) ||
                !IsColorResolveView(destination, color.MipIndex, color.ArraySlice))
            {
                throw std::invalid_argument("Color resolve requires matching 2D attachment views with a multisample source and single-sample target");
            }

            const auto& sourceSize = color.Texture->GetMipSize(color.MipIndex);
            const auto& destinationSize = color.ResolveTarget->GetMipSize(color.MipIndex);
            const auto& area = info.RenderArea;
            if (sourceSize.X != destinationSize.X || sourceSize.Y != destinationSize.Y ||
                area.X < 0 || area.Y < 0 || !area.Width || !area.Height ||
                uint64_t(area.X) + area.Width > uint64_t(sourceSize.X) ||
                uint64_t(area.Y) + area.Height > uint64_t(sourceSize.Y))
            {
                throw std::invalid_argument("Color resolve requires equal attachment extents and a valid render area");
            }

            for (uint32_t otherIndex = 0; otherIndex < index; ++otherIndex)
            {
                const auto& other = targets.ColorAttachments[otherIndex];
                if (other.ResolveTarget == color.ResolveTarget && other.MipIndex == color.MipIndex &&
                    other.ArraySlice == color.ArraySlice)
                {
                    throw std::invalid_argument("Color attachments cannot resolve to the same subresource");
                }
            }
        }
    }
}

RHICommandDispatch::RHICommandDispatch(uint32_t x, uint32_t y, uint32_t z)
    : X(x), Y(y), Z(z) {}

void RHICommandDispatch::Execute(RHICommandListBase& cmdList)
{
    auto* computeContext = dynamic_cast<RHIComputeContex*>(cmdList.GetContext());
    if (computeContext)
    {
        computeContext->Dispatch(X, Y, Z);
    }
}

RHICommandDraw::RHICommandDraw(uint32_t v, uint32_t i, uint32_t fv, uint32_t fi)
    : VertexCount(v), InstanceCount(i), FirstVertex(fv), FirstInstance(fi) {}

void RHICommandDraw::Execute(RHICommandListBase& cmdList)
{
    auto* graphicsContext = dynamic_cast<RHIGraphicContex*>(cmdList.GetContext());
    if (graphicsContext)
    {
        graphicsContext->Draw(VertexCount, InstanceCount, FirstVertex, FirstInstance);
    }
}

RHICommandDrawIndexed::RHICommandDrawIndexed(RHIBuffer* indexBuffer, uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance) : IndexBuffer(indexBuffer), IndexCount(indexCount), FirstIndex(firstIndex), InstanceCount(instanceCount), FirstInstance(firstInstance), VertexOffset(vertexOffset) {}
void RHICommandDrawIndexed::Execute(RHICommandListBase& cmdList) {
	auto* graphicsContext = dynamic_cast<RHIGraphicContex*>(cmdList.GetContext());
	if (graphicsContext)
	{
		graphicsContext->DrawIndexed(IndexBuffer, IndexCount, InstanceCount, FirstIndex, VertexOffset, FirstInstance);
	}
}

void RHICommandDrawIndexedIndirect::Execute(RHICommandListBase& cmdList)
{
    auto* context = dynamic_cast<RHIGraphicContex*>(cmdList.GetContext());
    if (!context)
    {
        throw std::logic_error("Indexed indirect draw requires a graphics context");
    }
    context->DrawIndexedIndirect(IndexBuffer, ArgumentBuffer, ArgumentOffset);
}

void RHIGraphicCommandList::DrawIndexedIndirect(RHIBuffer* indexBuffer, RHIBuffer* argumentBuffer, uint64_t argumentOffset)
{
    if (!indexBuffer || !argumentBuffer || !indexBuffer->GetDesc().Usage.HasAll(ERHIBufferUsageFlag::Index) ||
        (indexBuffer->GetDesc().Stride != 2 && indexBuffer->GetDesc().Stride != 4) ||
        !argumentBuffer->GetDesc().Usage.HasAll(ERHIBufferUsageFlag::Indirect) || argumentOffset % 4 ||
        argumentOffset > argumentBuffer->GetDesc().Size ||
        sizeof(RHIDrawIndexedIndirectArguments) > argumentBuffer->GetDesc().Size - argumentOffset)
    {
        throw std::invalid_argument("Invalid indexed indirect buffers, offset or argument range");
    }
    AddCommand<RHICommandDrawIndexedIndirect>(indexBuffer, argumentBuffer, argumentOffset);
}

RHICommandTraceRays::RHICommandTraceRays(uint32_t w, uint32_t h, uint32_t d)
    : Width(w), Height(h), Depth(d) {}

void RHICommandTraceRays::Execute(RHICommandListBase& cmdList)
{
    auto* graphicsContext = dynamic_cast<RHIGraphicContex*>(cmdList.GetContext());
    if (graphicsContext)
    {
        graphicsContext->TraceRays(Width, Height, Depth);
    }
}

RHICommandBegin::RHICommandBegin(){}
void RHICommandBegin::Execute(RHICommandListBase& cmdList) {
    auto* context = dynamic_cast<RHIContextBase*>(cmdList.GetContext());
    if (context)
    {
        context->Begin();
    }
}
RHICommandEnd::RHICommandEnd() {}
void RHICommandEnd::Execute(RHICommandListBase& cmdList) {
    auto* context = dynamic_cast<RHIContextBase*>(cmdList.GetContext());
    if (context)
    {
        context->End();
    }
}
RHICommandBeginTransitions::RHICommandBeginTransitions(std::vector<const RHITransition*> inTransitions):Transitions(inTransitions) {}
void RHICommandBeginTransitions::Execute(RHICommandListBase& cmdList) {
    auto* context = dynamic_cast<RHIContextBase*>(cmdList.GetContext());
    if (context)
    {
        context->BeginTransitions(Transitions);
    }
}
RHICommandEndTransitions::RHICommandEndTransitions(std::vector<const RHITransition*> inTransitions) :Transitions(inTransitions) {}
void RHICommandEndTransitions::Execute(RHICommandListBase& cmdList) {
    auto* context = dynamic_cast<RHIContextBase*>(cmdList.GetContext());
    if (context)
    {
        context->EndTransitions(Transitions);
    }
}


RHICommandCopyTexture::RHICommandCopyTexture(RHITexture* src, RHITexture* dst, const RHICopyTextureDesc& copyDesc)
    : Src(src), Dst(dst), CopyDesc(copyDesc)
{
}

void RHICommandCopyTexture::Execute(RHICommandListBase& cmdList)
{
    auto* context = dynamic_cast<RHIContextBase*>(cmdList.GetContext());
    if (context)
    {
        context->CopyTexture(Src, Dst, CopyDesc);
    }
}

RHICommandBlitTexture::RHICommandBlitTexture(RHITexture* src, RHITexture* dst, const RHIBlitTextureDesc& blitDesc)
    : Src(src), Dst(dst), BlitDesc(blitDesc)
{
}

void RHICommandBlitTexture::Execute(RHICommandListBase& cmdList)
{
    auto* context = dynamic_cast<RHIContextBase*>(cmdList.GetContext());
    if (context)
    {
        context->BlitTexture(Src, Dst, BlitDesc);
    }
}
RHICommandUpdateTexture::RHICommandUpdateTexture(RHITexture* texture, const void* data, const RHIUpdateTextureRegion& region)
    : Texture(texture), Data(data), Region(region)
{
}
void RHICommandUpdateTexture::Execute(RHICommandListBase& cmdList)
{
    GRHIApi->UpdateTexture(cmdList,Texture, Data, Region);
}
RHICommandUpdateBuffer::RHICommandUpdateBuffer(RHIBuffer* buffer, const void* data, const RHIUpdateBufferRegion& region)
    : Buffer(buffer), Data(data), Region(region)
{
}
void RHICommandUpdateBuffer::Execute(RHICommandListBase& cmdList)
{
    GRHIApi->UpdateBuffer(cmdList, Buffer, Data, Region);
}

RHICommandSetComputePipelineState::RHICommandSetComputePipelineState(RHIComputePipelineState* pipelineState)
    : PipelineState(pipelineState)
{
}

void RHICommandSetComputePipelineState::Execute(RHICommandListBase& cmdList)
{
    auto* computeContext = dynamic_cast<RHIComputeContex*>(cmdList.GetContext());
    if (computeContext)
    {
        computeContext->SetComputePipelineState(PipelineState);
    }
}

RHICommandSetComputeShaderParameters::RHICommandSetComputeShaderParameters(RHIComputeShader* shader, const RHIBatchedShaderParameters& parameters)
    : Shader(shader), Parameters(parameters)
{
}

void RHICommandSetComputeShaderParameters::Execute(RHICommandListBase& cmdList)
{
    auto* computeContext = dynamic_cast<RHIComputeContex*>(cmdList.GetContext());
    if (computeContext)
    {
        computeContext->SetBatchedShaderParameters(Shader, Parameters);
    }
}

RHICommandSetGraphicShaderParameters::RHICommandSetGraphicShaderParameters(RHIGraphicShader* shader, const RHIBatchedShaderParameters& parameters)
    : Shader(shader), Parameters(parameters)
{
}

void RHICommandSetGraphicShaderParameters::Execute(RHICommandListBase& cmdList)
{
    auto* graphicContext = dynamic_cast<RHIGraphicContex*>(cmdList.GetContext());
    if (graphicContext)
    {
        graphicContext->SetBatchedShaderParameters(Shader, Parameters);
    }
}

RHICommandSetRayTracingShaderParameters::RHICommandSetRayTracingShaderParameters(RHIRayTracingShader* shader, const RHIBatchedShaderParameters& parameters)
    : Shader(shader), Parameters(parameters)
{
}

void RHICommandSetRayTracingShaderParameters::Execute(RHICommandListBase& cmdList)
{
    auto* graphicContext = dynamic_cast<RHIGraphicContex*>(cmdList.GetContext());
    if (graphicContext)
    {
        graphicContext->SetBatchedShaderParameters(Shader, Parameters);
    }
}

RHICommandSetStreamSource::RHICommandSetStreamSource(uint32_t streamIndex, RHIBuffer* vertexBuffer, uint32_t offset)
    : StreamIndex(streamIndex), VertexBuffer(std::move(vertexBuffer)), Offset(offset)
{
}

void RHICommandSetStreamSource::Execute(RHICommandListBase& cmdList)
{
    auto* graphicContext = dynamic_cast<RHIGraphicContex*>(cmdList.GetContext());
    if (graphicContext)
    {
        graphicContext->SetStreamSource(StreamIndex, VertexBuffer, Offset);
    }
}

RHICommandSetGraphicPipelineState::RHICommandSetGraphicPipelineState(RHIGraphicsPipelineState* pipelineState)
    : PipelineState(pipelineState)
{
}

void RHICommandSetGraphicPipelineState::Execute(RHICommandListBase& cmdList)
{
    auto* graphicContext = dynamic_cast<RHIGraphicContex*>(cmdList.GetContext());
    if (graphicContext)
    {
        graphicContext->SetGraphicPipelineState(PipelineState);
    }
}

RHICommandSetViewport::RHICommandSetViewport(float x, float y, float w, float h, float minDepth, float maxDepth)
    : X(x), Y(y), W(w), H(h), MinDepth(minDepth), MaxDepth(maxDepth)
{
}

void RHICommandSetViewport::Execute(RHICommandListBase& cmdList)
{
    auto* graphicContext = dynamic_cast<RHIGraphicContex*>(cmdList.GetContext());
    if (graphicContext)
    {
        graphicContext->SetViewport(X, Y, W, H, MinDepth, MaxDepth);
    }
}

RHICommandSetScissor::RHICommandSetScissor(int32_t x, int32_t y, uint32_t w, uint32_t h)
    : X(x), Y(y), W(w), H(h)
{
}

void RHICommandSetScissor::Execute(RHICommandListBase& cmdList)
{
    auto* graphicContext = dynamic_cast<RHIGraphicContex*>(cmdList.GetContext());
    if (graphicContext)
    {
        graphicContext->SetScissor(X, Y, W, H);
    }
}

RHICommandBeginRenderPass::RHICommandBeginRenderPass(const RHIRenderPassInfo& renderPassInfo)
    : RenderPassInfo(renderPassInfo)
{
}

void RHICommandBeginRenderPass::Execute(RHICommandListBase& cmdList)
{
    ValidateRenderPassResolveTargets(RenderPassInfo);
    auto* graphicContext = dynamic_cast<RHIGraphicContex*>(cmdList.GetContext());
    if (graphicContext)
    {
        graphicContext->BeginRenderPass(RenderPassInfo);
    }
}

void RHICommandEndRenderPass::Execute(RHICommandListBase& cmdList)
{
    auto* graphicContext = dynamic_cast<RHIGraphicContex*>(cmdList.GetContext());
    if (graphicContext)
    {
        graphicContext->EndRenderPass();
    }
}

RHICommandSetRayTracingPipelineState::RHICommandSetRayTracingPipelineState(RHIRayTracingPipelineState* pipelineState)
    : PipelineState(pipelineState)
{
}

void RHICommandSetRayTracingPipelineState::Execute(RHICommandListBase& cmdList)
{
    auto* graphicContext = dynamic_cast<RHIGraphicContex*>(cmdList.GetContext());
    if (graphicContext)
    {
        graphicContext->SetRayTracingPipelineState(PipelineState);
    }
}

RHICommandBuildAccelerationStructure::RHICommandBuildAccelerationStructure(RHIRayTracingAccelerationStructure* accelerationStructure)
    : AccelerationStructure(accelerationStructure)
{
}

void RHICommandBuildAccelerationStructure::Execute(RHICommandListBase& cmdList)
{
    auto* graphicContext = dynamic_cast<RHIGraphicContex*>(cmdList.GetContext());
    if (graphicContext)
    {
        graphicContext->BuildAccelerationStructure(AccelerationStructure);
    }
}

RHICommandUpdateAccelerationStructure::RHICommandUpdateAccelerationStructure(RHIRayTracingAccelerationStructure* accelerationStructure)
    : AccelerationStructure(accelerationStructure)
{
}

void RHICommandUpdateAccelerationStructure::Execute(RHICommandListBase& cmdList)
{
    auto* graphicContext = dynamic_cast<RHIGraphicContex*>(cmdList.GetContext());
    if (graphicContext)
    {
        graphicContext->UpdateAccelerationStructure(AccelerationStructure);
    }
}


RHICommandListBase::RHICommandListBase(RHIContextBase* context)
    : _context(context)
{
}

RHICommandListBase::~RHICommandListBase() { _commands.clear(); };

void RHICommandListBase::ExecuteAll()
{
    for (auto& cmd : _commands)
    {
        if (cmd)
        {
            cmd->Execute(*this);
        }
    }
}

void RHICommandListBase::Clear()
{
    _commands.clear();
}

void RHICommandListBase::SetImmediate(bool bImmediate)
{
    _bImmediate = bImmediate;
}

bool RHICommandListBase::IsImmediate() const
{
    return _bImmediate;
}

RHIContextBase* RHICommandListBase::GetContext() const
{
    return _context;
}

RHIContextBase* RHICommandListBase::GetCommandContex() const
{
    return _context;
}

void RHICommandListBase::Begin()
{
    AddCommand<RHICommandBegin>();
}

void RHICommandListBase::End()
{
    AddCommand<RHICommandEnd>();
}

void RHICommandListBase::BeginTransitions(std::vector<const RHITransition*> transitions)
{
    AddCommand<RHICommandBeginTransitions>(transitions);
}

void RHICommandListBase::EndTransitions(std::vector<const RHITransition*> transitions)
{
    AddCommand<RHICommandEndTransitions>(transitions);
}
void RHICommandListBase::CopyTexture(RHITexture* src, RHITexture* dst, const RHICopyTextureDesc& copyDesc)
{
    AddCommand<RHICommandCopyTexture>(src, dst, copyDesc);
}
void RHICommandListBase::BlitTexture(RHITexture* src, RHITexture* dst, const RHIBlitTextureDesc& blitDesc) {
    AddCommand<RHICommandBlitTexture>(src, dst, blitDesc);
}



RHIComputeCommandList::RHIComputeCommandList(RHIComputeContex* context)
    : RHICommandListBase(context)
{
}

RHIComputeContex* RHIComputeCommandList::GetComputeContext() const
{
    return dynamic_cast<RHIComputeContex*>(_context);
}

void RHIComputeCommandList::SetComputePipelineState(RHIComputePipelineState* pipelineState)
{
    AddCommand<RHICommandSetComputePipelineState>(pipelineState);
}

void RHIComputeCommandList::SetBatchedShaderParameters(RHIComputeShader* shader, const RHIBatchedShaderParameters& batchedShaderParameter)
{
    AddCommand<RHICommandSetComputeShaderParameters>(shader, batchedShaderParameter);
}

void RHIComputeCommandList::Dispatch(uint32_t x, uint32_t y, uint32_t z)
{
    AddCommand<RHICommandDispatch>(x, y, z);
}

RHIGraphicCommandList::RHIGraphicCommandList(RHIGraphicContex* context)
    : RHICommandListBase(context)
{
}

RHIGraphicContex* RHIGraphicCommandList::GetGraphicContext() const
{
    return dynamic_cast<RHIGraphicContex*>(_context);
}

void RHIGraphicCommandList::SetBatchedShaderParameters(RHIGraphicShader* shader, const RHIBatchedShaderParameters& batchedShaderParameter)
{
    AddCommand<RHICommandSetGraphicShaderParameters>(shader, batchedShaderParameter);
}

void RHIGraphicCommandList::SetBatchedShaderParameters(RHIRayTracingShader* shader, const RHIBatchedShaderParameters& batchedShaderParameter)
{
    AddCommand<RHICommandSetRayTracingShaderParameters>(shader, batchedShaderParameter);
}

void RHIGraphicCommandList::SetStreamSource(uint32_t streamIndex, RHIBuffer* vertexBuffer, uint32_t offset)
{
    AddCommand<RHICommandSetStreamSource>(streamIndex, std::move(vertexBuffer), offset);
}

void RHIGraphicCommandList::SetGraphicPipelineState(RHIGraphicsPipelineState* pipelineState)
{
    AddCommand<RHICommandSetGraphicPipelineState>(pipelineState);
}

void RHIGraphicCommandList::SetViewport(float x, float y, float w, float h, float minDepth, float maxDepth)
{
    AddCommand<RHICommandSetViewport>(x, y, w, h, minDepth, maxDepth);
}

void RHIGraphicCommandList::SetScissor(int32_t x, int32_t y, uint32_t w, uint32_t h)
{
    AddCommand<RHICommandSetScissor>(x, y, w, h);
}

void RHIGraphicCommandList::Draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance)
{
    AddCommand<RHICommandDraw>(vertexCount, instanceCount, firstVertex, firstInstance);
}
void RHIGraphicCommandList::DrawIndexed(RHIBuffer* indexBuffer, uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance) {
    AddCommand<RHICommandDrawIndexed>(indexBuffer, indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
}

void RHIGraphicCommandList::BeginRenderPass(const RHIRenderPassInfo& renderPassInfo)
{
    AddCommand<RHICommandBeginRenderPass>(renderPassInfo);
}

void RHIGraphicCommandList::EndRenderPass()
{
    AddCommand<RHICommandEndRenderPass>();
}

void RHIGraphicCommandList::SetRayTracingPipelineState(RHIRayTracingPipelineState* pipelineState)
{
    AddCommand<RHICommandSetRayTracingPipelineState>(pipelineState);
}

void RHIGraphicCommandList::BuildAccelerationStructure(RHIRayTracingAccelerationStructure* accelerationStructure)
{
    AddCommand<RHICommandBuildAccelerationStructure>(accelerationStructure);
}

void RHIGraphicCommandList::UpdateAccelerationStructure(RHIRayTracingAccelerationStructure* accelerationStructure)
{
    AddCommand<RHICommandUpdateAccelerationStructure>(accelerationStructure);
}


void RHIGraphicCommandList::TraceRays(uint32_t width, uint32_t height, uint32_t depth)
{
    AddCommand<RHICommandTraceRays>(width, height, depth);
}

} // namespace RHI
