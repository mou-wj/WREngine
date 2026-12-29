#include "OpenGLUtils.h"
#include "OpenGLContext.h"
#include "OpenGLPipelineState.h"
#include "OpenGLResource.h"
#include "OpenGLRenderTarget.h"
#include "RHIUtils.h"
#include "Log.h"
#include "glad/gl.h"

namespace RHIOpenGL
{
    namespace
    {
        struct VertexAttribFormatInfo
        {
            GLint ComponentCount = 0;
            GLenum ComponentType = GL_FLOAT;
            GLboolean Normalized = GL_FALSE;
            bool bIntegerAttribute = false;
            bool bIsValid = false;
        };

        VertexAttribFormatInfo GetVertexAttribFormatInfo(RHI::ERHIFormat format)
        {
            switch (format)
            {
            case RHI::ERHIFormat::R8_UNorm:
                return { 1, GL_UNSIGNED_BYTE, GL_TRUE, false, true };
            case RHI::ERHIFormat::R8G8B8A8_UNorm:
            case RHI::ERHIFormat::B8G8R8A8_UNorm:
                return { 4, GL_UNSIGNED_BYTE, GL_TRUE, false, true };
            case RHI::ERHIFormat::R16G16_Float:
                return { 2, GL_HALF_FLOAT, GL_FALSE, false, true };
            case RHI::ERHIFormat::R16G16B16A16_Float:
                return { 4, GL_HALF_FLOAT, GL_FALSE, false, true };
            case RHI::ERHIFormat::R16_UInt:
                return { 1, GL_UNSIGNED_SHORT, GL_FALSE, true, true };
            case RHI::ERHIFormat::R32_UInt:
                return { 1, GL_UNSIGNED_INT, GL_FALSE, true, true };
            case RHI::ERHIFormat::R32_Float:
                return { 1, GL_FLOAT, GL_FALSE, false, true };
            case RHI::ERHIFormat::R32G32_Float:
                return { 2, GL_FLOAT, GL_FALSE, false, true };
            case RHI::ERHIFormat::R32G32B32_Float:
                return { 3, GL_FLOAT, GL_FALSE, false, true };
            case RHI::ERHIFormat::R32G32B32A32_Float:
                return { 4, GL_FLOAT, GL_FALSE, false, true };
            default:
                return {};
            }
        }

        RHI::ERenderTargetLoadOp GetLoadOp(RHI::ERenderTargetActions actions)
        {
            const uint8_t load = static_cast<uint8_t>(actions) >> static_cast<uint8_t>(RHI::ERenderTargetActions::LoadOpShift);
            switch (load)
            {
            case static_cast<uint8_t>(RHI::ERenderTargetLoadOp::DontCare):
                return RHI::ERenderTargetLoadOp::DontCare;
            case static_cast<uint8_t>(RHI::ERenderTargetLoadOp::Load):
                return RHI::ERenderTargetLoadOp::Load;
            case static_cast<uint8_t>(RHI::ERenderTargetLoadOp::Clear):
                return RHI::ERenderTargetLoadOp::Clear;
            default:
                return RHI::ERenderTargetLoadOp::DontCare;
            }
        }
    }

    void OpenGLGraphicContext::ApplyVertexDescState(const RHI::RHIGraphicsPipelineStateDesc& desc)
    {
        GLint maxAttribCount = 0;
        glGetIntegerv(GL_MAX_VERTEX_ATTRIBS, &maxAttribCount);

        for (GLint attribIndex = 0; attribIndex < maxAttribCount; ++attribIndex)
        {
            glDisableVertexAttribArray(static_cast<GLuint>(attribIndex));
            glVertexAttribDivisor(static_cast<GLuint>(attribIndex), 0);
        }

        if (!desc.VertexDescState)
        {
            m_bVertexLayoutDirty = false;
            return;
        }

        const auto& vertexDesc = desc.VertexDescState->GetDesc();
        std::unordered_map<uint32_t, RHI::RHIVertexBindingDesc> bindingDescs;
        for (const auto& binding : vertexDesc.Bindings)
        {
            bindingDescs[binding.Binding] = binding;
        }

        for (const auto& attribute : vertexDesc.Attributes)
        {
            if (attribute.Binding >= 8 || static_cast<GLint>(attribute.Location) >= maxAttribCount)
            {
                continue;
            }

            const auto formatInfo = GetVertexAttribFormatInfo(attribute.Format);
            if (!formatInfo.bIsValid)
            {
                continue;
            }

            auto* vertexBuffer = dynamic_cast<OpenGLBuffer*>(m_BoundVertexBuffers[attribute.Binding]);
            if (!vertexBuffer)
            {
                continue;
            }

            uint32_t stride = 0;
            auto bindingIt = bindingDescs.find(attribute.Binding);
            if (bindingIt != bindingDescs.end())
            {
                stride = bindingIt->second.Stride;
            }

            if (stride == 0)
            {
                stride = static_cast<uint32_t>(RHI::GetFormatSize(attribute.Format));
            }

            glBindBuffer(GL_ARRAY_BUFFER, vertexBuffer->GetHandle());
            glEnableVertexAttribArray(attribute.Location);

            const uintptr_t byteOffset = static_cast<uintptr_t>(m_BoundVertexBufferOffsets[attribute.Binding]) +
                static_cast<uintptr_t>(attribute.Offset);

            if (formatInfo.bIntegerAttribute)
            {
                glVertexAttribIPointer(
                    attribute.Location,
                    formatInfo.ComponentCount,
                    formatInfo.ComponentType,
                    static_cast<GLsizei>(stride),
                    reinterpret_cast<void*>(byteOffset));
            }
            else
            {
                glVertexAttribPointer(
                    attribute.Location,
                    formatInfo.ComponentCount,
                    formatInfo.ComponentType,
                    formatInfo.Normalized,
                    static_cast<GLsizei>(stride),
                    reinterpret_cast<void*>(byteOffset));
            }

            const GLuint divisor =
                (bindingIt != bindingDescs.end() && bindingIt->second.InputRate == RHI::ERHIInputRate::PerInstance)
                ? 1u
                : 0u;
            glVertexAttribDivisor(attribute.Location, divisor);
        }

        m_bVertexLayoutDirty = false;
    }

    void OpenGLGraphicContext::ApplyPrimitiveTopologyState(const RHI::RHIGraphicsPipelineStateDesc& desc)
    {
        switch (desc.PrimitiveTopology)
        {
        case RHI::EPrimitiveTopology::PointList:
            m_CurrentPrimitiveTopology = GL_POINTS;
            break;
        case RHI::EPrimitiveTopology::LineList:
            m_CurrentPrimitiveTopology = GL_LINES;
            break;
        case RHI::EPrimitiveTopology::LineStrip:
            m_CurrentPrimitiveTopology = GL_LINE_STRIP;
            break;
        case RHI::EPrimitiveTopology::TriangleStrip:
            m_CurrentPrimitiveTopology = GL_TRIANGLE_STRIP;
            break;
        default:
            m_CurrentPrimitiveTopology = GL_TRIANGLES;
            break;
        }
    }

    void OpenGLGraphicContext::ApplyRasterizerState(const RHI::RHIGraphicsPipelineStateDesc& desc)
    {
        if (!desc.RasterizerState)
        {
            glDisable(GL_CULL_FACE);
            return;
        }

        const auto& rasterizer = desc.RasterizerState->GetDesc();
        if (rasterizer.CullMode == RHI::ERHICullMode::Back)
        {
            glEnable(GL_CULL_FACE);
            glCullFace(GL_BACK);
        }
        else if (rasterizer.CullMode == RHI::ERHICullMode::Front)
        {
            glEnable(GL_CULL_FACE);
            glCullFace(GL_FRONT);
        }
        else
        {
            glDisable(GL_CULL_FACE);
        }

        if (rasterizer.FrontFace == RHI::ERHIFrontFace::Clockwise)
        {
            glFrontFace(GL_CW);
        }
        else
        {
            glFrontFace(GL_CCW);
        }
    }

    void OpenGLGraphicContext::ApplyDepthStencilState(const RHI::RHIGraphicsPipelineStateDesc& desc)
    {
        if (!desc.DepthStencilState)
        {
            glDisable(GL_DEPTH_TEST);
            return;
        }

        const auto& depthStencil = desc.DepthStencilState->GetDesc();
        if (depthStencil.bDepthTestEnable)
        {
            glEnable(GL_DEPTH_TEST);
            glDepthFunc(ConvertRHICompareOpToGL(depthStencil.DepthCompareOp));
        }
        else
        {
            glDisable(GL_DEPTH_TEST);
        }

        if (depthStencil.bDepthWriteEnable)
        {
            glDepthMask(GL_TRUE);
        }
        else
        {
            glDepthMask(GL_FALSE);
        }
    }

    void OpenGLGraphicContext::ApplyColorBlendState(const RHI::RHIGraphicsPipelineStateDesc& desc)
    {
        const auto* blend=desc.ColorBlendState ? &desc.ColorBlendState->GetDesc() : nullptr;
        for (uint32_t i=0; i<desc.AttachmentDesc.ColorAttachmentCount; ++i)
        {
            const auto* attachment=blend && i<blend->Attachments.size() ? &blend->Attachments[i] : nullptr;
            if (attachment && attachment->bBlendEnable)
            {
                glEnablei(GL_BLEND,i);
                glBlendEquationSeparatei(i,GL_FUNC_ADD,GL_FUNC_ADD);
                glBlendFuncSeparatei(i, GL_SRC_ALPHA, GetDestinationColorBlendFactor(attachment->BlendMode), GL_ONE, GL_ZERO);
            }
            else glDisablei(GL_BLEND,i);
            const uint32_t mask=attachment ? attachment->ColorWriteMask : 0xF;
            glColorMaski(i,(mask&1)!=0,(mask&2)!=0,(mask&4)!=0,(mask&8)!=0);
        }
    }

    void OpenGLCommandContext::UploadUniformBufferData(const RHI::RHIBatchedShaderParameters& parameter)
    {
        if (parameter.UniformParameters.empty() || parameter.Data.empty())
        {
            return;
        }

        // 1) 按 BufferIndex (= GL UBO binding) 统计 cbuffer 大小 = max(BaseIndex + Size)
        std::unordered_map<uint32_t, uint32_t> cbufferSizes;
        for (const auto& uniformParam : parameter.UniformParameters)
        {
            if (uniformParam.Offset > parameter.Data.size() ||
                uniformParam.Size > parameter.Data.size() - uniformParam.Offset)
            {
                continue;
            }
            if (uniformParam.BaseIndex + uniformParam.Size < uniformParam.BaseIndex)
            {
                continue; // uint32 overflow
            }
            const uint32_t end = uniformParam.BaseIndex + uniformParam.Size;
            auto it = cbufferSizes.find(uniformParam.BufferIndex);
            if (it == cbufferSizes.end() || end > it->second)
            {
                cbufferSizes[uniformParam.BufferIndex] = end;
            }
        }
        if (cbufferSizes.empty())
        {
            return;
        }

        // 2) 对每个 binding 让 ring buffer cache 准备一段
        for (const auto& kv : cbufferSizes)
        {
            _uboCache.EnsureRange(kv.first, kv.second);
        }

        // 3) 按 BaseIndex 写入各 member
        for (const auto& uniformParam : parameter.UniformParameters)
        {
            if (uniformParam.Offset > parameter.Data.size() ||
                uniformParam.Size > parameter.Data.size() - uniformParam.Offset)
            {
                continue;
            }
            _uboCache.WriteSlice(uniformParam.BufferIndex,
                uniformParam.BaseIndex,
                parameter.Data.data() + uniformParam.Offset,
                uniformParam.Size);
        }

        // 4) 把段绑到 GL（ring buffer 优势：单 GL buffer 跨多个 binding range 表达）
        for (const auto& kv : cbufferSizes)
        {
            _uboCache.Bind(kv.first);
        }
    }

    void OpenGLCommandContext::ApplyShaderParameters(const RHI::RHIBatchedShaderParameters& parameter, OpenGLShaderBase* shader)
    {
        UploadUniformBufferData(parameter);

        for (const auto& resourceParam : parameter.ResourceParameters)
        {
            
            const uint32_t slot = resourceParam.Index + resourceParam.ArrayIndex;
            switch (resourceParam.Type)
            {
            case RHI::RHIShaderResourceParameter::EType::Texture:
            {
                auto* texture = dynamic_cast<OpenGLTexture*>(resourceParam.GetResourceAs<RHI::RHITexture>());
                glBindTextureUnit(slot, texture ? texture->GetHandle() : 0u);
                glBindSampler(slot, 0u); // 清掉早前残留的 sampler
                break;
            }
            case RHI::RHIShaderResourceParameter::EType::SRV:
            {
                auto* srv = dynamic_cast<OpenGLShaderResourceView*>(resourceParam.GetResourceAs<RHI::RHIShaderResourceView>());
                if (srv == nullptr) break;
                if (srv->IsTexture())
                {
                    // mip/array 切片已由 glTextureView 在 view 创建时确定；
                    // 这里只决定是否再清掉配对的 sampler。
                    auto* view = srv->GetTextureView();
                    glBindTextureUnit(slot, view ? view->GetHandle() : 0u);
                    glBindSampler(slot, 0u);
                }
                else if (auto* buffer = dynamic_cast<OpenGLBuffer*>(srv->GetResource()))
                {
                    const auto& view = srv->GetBufferSRVDesc();
                    const uint64_t size = view.NumElements ? view.NumElements * view.Stride
                                                          : buffer->GetDesc().Size - view.Offset;
                    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, slot, buffer->GetHandle(),
                                      static_cast<GLintptr>(view.Offset), static_cast<GLsizeiptr>(size));
                }
                break;
            }
            case RHI::RHIShaderResourceParameter::EType::UniformBuffer:
            {
                auto* buffer = dynamic_cast<OpenGLBuffer*>(resourceParam.GetResourceAs<RHI::RHIBuffer>());
                if (buffer == nullptr)
                {
                    break; // StructNested 路径：Resource 为空，跳过 bind
                }
                glBindBufferBase(GL_UNIFORM_BUFFER, slot, buffer->GetHandle());
                break;
            }
            case RHI::RHIShaderResourceParameter::EType::UAV:
            {
                auto* uav = dynamic_cast<OpenGLUnorderedAccessView*>(resourceParam.GetResourceAs<RHI::RHIUnorderedAccessView>());
                if (uav == nullptr) break;
                if (uav->IsTexture())
                {
                    auto* view = uav->GetTextureView();
                    if (view != nullptr)
                    {
                        const auto& info = uav->GetTexUAVDesc();
                        GLuint handle = view->GetHandle();
						glBindImageTextures(slot, 1, &handle);
                        //glBindImageTexture(slot,
                        //                  view->GetHandle(),
                        //                  0,
                        //                  GL_FALSE,
                        //                  0,
                        //                  GL_READ_WRITE,
                        //                  ConvertRHIFormatToGLFormat(info.Format));
                    }
                }
                else if (auto* buffer = dynamic_cast<OpenGLBuffer*>(uav->GetResource()))
                {
                    const auto& view = uav->GetBufferUAVDesc();
                    const uint64_t size = view.NumElements ? view.NumElements * view.Stride
                                                          : buffer->GetDesc().Size - view.Offset;
                    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, slot, buffer->GetHandle(),
                                      static_cast<GLintptr>(view.Offset), static_cast<GLsizeiptr>(size));
                }
                break;
            }
            case RHI::RHIShaderResourceParameter::EType::AccelerationStructure:
            default:
                break;
            }
        }

        // ResourceBindings has no ordering guarantee. Texture binds clear stale samplers,
        // so apply the reflected texture/sampler pairs after all texture units are set.
        if (!shader)
        {
            return;
        }
        for (const auto& resource : parameter.ResourceParameters)
        {
            if (resource.Type != RHI::RHIShaderResourceParameter::EType::Sampler)
            {
                continue;
            }
            const auto slot = resource.Index + resource.ArrayIndex;
            auto* sampler = dynamic_cast<OpenGLSampler*>(resource.GetResourceAs<RHI::RHISampler>());
            for (const auto& combined : shader->GetShaderReflection().CombinedBindings)
            {
                if (combined.SamplerBinding == slot)
                {
                    glBindSampler(combined.CombinedBinding, sampler ? sampler->GetHandle() : 0u);
                }
            }
        }
    }

    OpenGLCommandContext::OpenGLCommandContext(OpenGLQueue* inQueue)
        : _queue(inQueue)
    {
    }

    void OpenGLCommandContext::ExecuteNativeCommands()
    {
        for (const auto& command : _nativeCommands)
        {
            if (command)
            {
                command();
            }
        }
        _nativeCommands.clear();
        _commandResources.clear();
    }

    void OpenGLCommandContext::RetainShaderResources(const RHI::RHIBatchedShaderParameters& parameters)
    {
        // Recorded bindings contain raw pointers. A view also borrows its underlying resource.
        const auto retainView = [this](auto* view)
        {
            RetainResource(view);
            if (view->IsBuffer())
            {
                RetainResource(static_cast<OpenGLBuffer*>(view->GetResource()));
            }
            else
            {
                RetainResource(static_cast<OpenGLTexture*>(view->GetResource()));
            }
        };
        using Type = RHI::RHIShaderResourceParameter::EType;
        for (const auto& binding : parameters.ResourceParameters)
        {
            auto* resource = binding.Resource;
            if (!resource)
            {
                continue;
            }

            switch (binding.Type)
            {
            case Type::Texture:
                RetainResource(static_cast<OpenGLTexture*>(resource));
                break;
            case Type::SRV:
                retainView(static_cast<OpenGLShaderResourceView*>(resource));
                break;
            case Type::UAV:
                retainView(static_cast<OpenGLUnorderedAccessView*>(resource));
                break;
            case Type::UniformBuffer:
                RetainResource(static_cast<OpenGLBuffer*>(resource));
                break;
            case Type::Sampler:
                RetainResource(static_cast<OpenGLSampler*>(resource));
                break;
            default:
                break;
            }
        }
    }

    void OpenGLCommandContext::Begin()
    {
        _nativeCommands.clear();
        _commandResources.clear();
        _uboCache.Reset();
    }

    void OpenGLCommandContext::End()
    {
        // no-op: command list is recorded in NativeCommands and will be executed later
    }

    void OpenGLCommandContext::BeginTransitions(std::vector<const RHI::RHITransition*> transitions)
    {
        (void)transitions;
    }

    void OpenGLCommandContext::EndTransitions(std::vector<const RHI::RHITransition*> transitions)
    {
        GLbitfield barriers = 0;
        for (const auto* transition : transitions)
        {
            barriers |= *transition->GetPrivateData<GLbitfield>();
        }
        if (barriers)
        {
            // Capture the mask, not transient transition pointers; GL runs on the context worker.
            _nativeCommands.emplace_back([barriers]() { glMemoryBarrier(barriers); });
        }
    }

    void OpenGLCommandContext::CopyTexture(RHI::RHITexture* src, RHI::RHITexture* dst, const RHI::RHICopyTextureDesc& copyDesc)
    {
        _nativeCommands.emplace_back([src, dst, copyDesc]()
        {
            auto* glSrc = dynamic_cast<OpenGLTexture*>(src);
            auto* glDst = dynamic_cast<OpenGLTexture*>(dst);
            if (!glSrc || !glDst || copyDesc.LayerCount == 0 ||
                copyDesc.SrcRegion.Width == 0 || copyDesc.SrcRegion.Height == 0 || copyDesc.SrcRegion.Depth == 0)
            {
                return;
            }

            const auto& srcDesc = glSrc->GetDesc();
            const auto& dstDesc = glDst->GetDesc();
            if (copyDesc.SrcMipIndex >= srcDesc.MipLevels || copyDesc.DstMipIndex >= dstDesc.MipLevels ||
                copyDesc.SrcArraySlice != 0 || copyDesc.DstArraySlice != 0 ||
                copyDesc.SrcRegion.OffsetX < 0 || copyDesc.SrcRegion.OffsetY < 0 || copyDesc.SrcRegion.OffsetZ < 0 ||
                copyDesc.DstRegion.OffsetX < 0 || copyDesc.DstRegion.OffsetY < 0 || copyDesc.DstRegion.OffsetZ < 0)
            {
                return;
            }

            glCopyImageSubData(glSrc->GetHandle(), GL_TEXTURE_2D,
                static_cast<GLint>(copyDesc.SrcMipIndex), copyDesc.SrcRegion.OffsetX,
                copyDesc.SrcRegion.OffsetY, copyDesc.SrcRegion.OffsetZ,
                glDst->GetHandle(), GL_TEXTURE_2D,
                static_cast<GLint>(copyDesc.DstMipIndex), copyDesc.DstRegion.OffsetX,
                copyDesc.DstRegion.OffsetY, copyDesc.DstRegion.OffsetZ,
                static_cast<GLsizei>(copyDesc.SrcRegion.Width),
                static_cast<GLsizei>(copyDesc.SrcRegion.Height),
                static_cast<GLsizei>(copyDesc.SrcRegion.Depth));
        });
    }

    void OpenGLCommandContext::BlitTexture(RHI::RHITexture* src, RHI::RHITexture* dst, const RHI::RHIBlitTextureDesc& blitDesc)
    {
        _nativeCommands.emplace_back([src, dst, blitDesc]()
        {
            auto* glSrc = dynamic_cast<OpenGLTexture*>(src);
            auto* glDst = dynamic_cast<OpenGLTexture*>(dst);
            if (!glSrc || !glDst || blitDesc.LayerCount == 0 ||
                blitDesc.SrcRegion.Width == 0 || blitDesc.SrcRegion.Height == 0 ||
                blitDesc.DstRegion.Width == 0 || blitDesc.DstRegion.Height == 0)
            {
                return;
            }

            GLuint readFramebuffer = 0;
            GLuint drawFramebuffer = 0;
            glGenFramebuffers(1, &readFramebuffer);
            glGenFramebuffers(1, &drawFramebuffer);

            glBindFramebuffer(GL_READ_FRAMEBUFFER, readFramebuffer);
            glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                glSrc->GetHandle(), static_cast<GLint>(blitDesc.SrcMipIndex));
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawFramebuffer);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                glDst->GetHandle(), static_cast<GLint>(blitDesc.DstMipIndex));

            const GLenum filter = blitDesc.Filter == RHI::ERHIFilter::Nearest ? GL_NEAREST : GL_LINEAR;
            glBlitFramebuffer(
                blitDesc.SrcRegion.OffsetX, blitDesc.SrcRegion.OffsetY,
                blitDesc.SrcRegion.OffsetX + static_cast<int32_t>(blitDesc.SrcRegion.Width),
                blitDesc.SrcRegion.OffsetY + static_cast<int32_t>(blitDesc.SrcRegion.Height),
                blitDesc.DstRegion.OffsetX, blitDesc.DstRegion.OffsetY,
                blitDesc.DstRegion.OffsetX + static_cast<int32_t>(blitDesc.DstRegion.Width),
                blitDesc.DstRegion.OffsetY + static_cast<int32_t>(blitDesc.DstRegion.Height),
                GL_COLOR_BUFFER_BIT, filter);

            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glDeleteFramebuffers(1, &readFramebuffer);
            glDeleteFramebuffers(1, &drawFramebuffer);
        });
    }

    OpenGLComputeContext::OpenGLComputeContext(OpenGLQueue* inQueue)
        : OpenGLCommandContext(inQueue)
    {
    }

    void OpenGLComputeContext::SetComputePipelineState(RHI::RHIComputePipelineState* pipelineState)
    {
        _nativeCommands.emplace_back([this, pipelineState]()
        {
            _uboCache.Reset();

            auto* glPipeline = dynamic_cast<OpenGLComputePipelineState*>(pipelineState);
            if (!glPipeline)
            {
                return;
            }

            m_CurrentPipelineState = pipelineState;
            glUseProgram(glPipeline->GetProgramHandle());

            // 收集 CS 的 UBO 声明大小，作为后续 EnsureRange 的下界；只记 hint
            // 不分配 GPU 资源。pipeline 切换时已经 Reset，所以这里覆盖干净。
            if (auto* csBase = dynamic_cast<OpenGLShaderBase*>(glPipeline->GetDesc().ComputeShader))
            {
                for (const auto& kv : csBase->GetShaderResourceLayout().UniformBufferSizes)
                {
                    _uboCache.HintUniformBufferSize(kv.first, kv.second);
                }
            }
        });
    }

    void OpenGLComputeContext::SetBatchedShaderParameters(RHI::RHIComputeShader* shader, const RHI::RHIBatchedShaderParameters& parameter)
    {
        RetainShaderResources(parameter);
        _nativeCommands.emplace_back([this, shader, parameter]()
        {
            RHI::RHIBatchedShaderParameters parameterCopy = parameter;
            (void)shader; // shader 类型当前未被绑定逻辑使用
            ApplyShaderParameters(parameterCopy, dynamic_cast<OpenGLShaderBase*>(shader));
        });
    }

    void OpenGLComputeContext::Dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ)
    {
        _nativeCommands.emplace_back([groupCountX, groupCountY, groupCountZ]()
        {
            glDispatchCompute(groupCountX, groupCountY, groupCountZ);
        });
    }

    OpenGLGraphicContext::OpenGLGraphicContext(OpenGLQueue* inQueue)
        : OpenGLCommandContext(inQueue),m_CurrentFramebuffer(new OpenGLFramebuffer())
    {
        
    }
    OpenGLGraphicContext::~OpenGLGraphicContext() {

    }
    void OpenGLGraphicContext::SetBatchedShaderParameters(RHI::RHIGraphicShader* shader, const RHI::RHIBatchedShaderParameters& parameter)
    {
        RetainShaderResources(parameter);
        _nativeCommands.emplace_back([this, shader, parameter]()
        {
            (void)shader; // shader 类型当前未被绑定逻辑使用
            ApplyShaderParameters(parameter, dynamic_cast<OpenGLShaderBase*>(shader));
        });
    }

    void OpenGLGraphicContext::SetStreamSource(uint32_t streamIndex, RHI::RHIBuffer* vertexBuffer, uint32_t offset)
    {
        _nativeCommands.emplace_back([this, streamIndex, vertexBuffer, offset]()
        {
            if (streamIndex >= 8)
            {
                return;
            }

            m_BoundVertexBuffers[streamIndex] = vertexBuffer;
            m_BoundVertexBufferOffsets[streamIndex] = offset;
            m_bVertexLayoutDirty = true;
        });
    }

    void OpenGLGraphicContext::SetGraphicPipelineState(RHI::RHIGraphicsPipelineState* pipelineState)
    {
        _nativeCommands.emplace_back([this, pipelineState]()
        {
            _uboCache.Reset();

            auto* glPipeline = dynamic_cast<OpenGLGraphicsPipelineState*>(pipelineState);
            if (!glPipeline)
            {
                return;
            }

            m_CurrentPipelineState = pipelineState;
            if (m_CurrentVertexArray == 0)
            {
                glGenVertexArrays(1, &m_CurrentVertexArray);
            }

            glBindVertexArray(m_CurrentVertexArray);
            glUseProgram(glPipeline->GetProgramHandle());

            const auto& desc = pipelineState->GetDesc();
            // Vertex streams may be rebound after the PSO. Apply the layout at draw time.
            m_bVertexLayoutDirty = true;
            ApplyPrimitiveTopologyState(desc);
            ApplyRasterizerState(desc);
            ApplyDepthStencilState(desc);
            ApplyColorBlendState(desc);

            // 收集 VS + FS 的 UBO 声明大小。HintUniformBufferSize 内部取 max，
            // 所以同一 binding 在两 stage 各自反射出不同大小时以较大者为准——
            // 这与 GL 一 program 共享 UBO 槽位的语义一致（同一 binding 两 stage
            // 必须都看得见数据，段大小取大值才能覆盖两者期望）。
            if (auto* vsBase = dynamic_cast<OpenGLShaderBase*>(desc.ShaderStages.VertexShader))
            {
                for (const auto& kv : vsBase->GetShaderResourceLayout().UniformBufferSizes)
                {
                    _uboCache.HintUniformBufferSize(kv.first, kv.second);
                }
            }
            if (auto* fsBase = dynamic_cast<OpenGLShaderBase*>(desc.ShaderStages.FragmentShader))
            {
                for (const auto& kv : fsBase->GetShaderResourceLayout().UniformBufferSizes)
                {
                    _uboCache.HintUniformBufferSize(kv.first, kv.second);
                }
            }
            
        });
    }

    void OpenGLGraphicContext::SetViewport(float x, float y, float w, float h, float minDepth, float maxDepth)
    {
        _nativeCommands.emplace_back([x, y, w, h, minDepth, maxDepth]()
        {
            glViewport(static_cast<GLint>(x), static_cast<GLint>(y), static_cast<GLsizei>(w), static_cast<GLsizei>(h));
            glDepthRangef(minDepth, maxDepth);
        });
    }

    void OpenGLGraphicContext::SetScissor(int32_t x, int32_t y, uint32_t w, uint32_t h)
    {
        _nativeCommands.emplace_back([x, y, w, h]()
        {
            glScissor(x, y, static_cast<GLsizei>(w), static_cast<GLsizei>(h));
        });
    }

    void OpenGLGraphicContext::Draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance)
    {
        _nativeCommands.emplace_back([this, vertexCount, instanceCount, firstVertex, firstInstance]()
        {
            if (m_CurrentVertexArray != 0)
            {
                glBindVertexArray(m_CurrentVertexArray);
            }

            if (m_bVertexLayoutDirty && m_CurrentPipelineState)
            {
                ApplyVertexDescState(m_CurrentPipelineState->GetDesc());
            }

            glDrawArrays(m_CurrentPrimitiveTopology, static_cast<GLint>(firstVertex), static_cast<GLsizei>(vertexCount * instanceCount));
            (void)firstInstance;
        });
    }

    void OpenGLGraphicContext::DrawIndexed(RHI::RHIBuffer* indexBuffer, uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance)
    {
        _nativeCommands.emplace_back([this, indexBuffer, indexCount, instanceCount, firstIndex, vertexOffset, firstInstance]()
        {
            if (m_CurrentVertexArray != 0)
            {
                glBindVertexArray(m_CurrentVertexArray);
            }

            if (m_bVertexLayoutDirty && m_CurrentPipelineState)
            {
                ApplyVertexDescState(m_CurrentPipelineState->GetDesc());
            }

            auto* glIndexBuffer = dynamic_cast<OpenGLBuffer*>(indexBuffer);
            if (!glIndexBuffer)
            {
                return;
            }

            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, glIndexBuffer->GetHandle());
            const GLenum indexType = glIndexBuffer->GetDesc().Stride == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
            glDrawElementsInstancedBaseVertexBaseInstance(
                m_CurrentPrimitiveTopology, static_cast<GLsizei>(indexCount), indexType,
                reinterpret_cast<void*>(static_cast<uintptr_t>(firstIndex) * glIndexBuffer->GetDesc().Stride),
                static_cast<GLsizei>(instanceCount), vertexOffset, firstInstance);
        });
    }

    void OpenGLGraphicContext::DrawIndexedIndirect(RHI::RHIBuffer* indexBuffer, RHI::RHIBuffer* argumentBuffer, uint64_t argumentOffset)
    {
        _nativeCommands.emplace_back([this, indexBuffer, argumentBuffer, argumentOffset]()
        {
            if (m_CurrentVertexArray != 0)
            {
                glBindVertexArray(m_CurrentVertexArray);
            }
            if (m_bVertexLayoutDirty && m_CurrentPipelineState)
            {
                ApplyVertexDescState(m_CurrentPipelineState->GetDesc());
            }
            auto* indices = static_cast<OpenGLBuffer*>(indexBuffer);
            auto* arguments = static_cast<OpenGLBuffer*>(argumentBuffer);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices->GetHandle());
            glBindBuffer(GL_DRAW_INDIRECT_BUFFER, arguments->GetHandle());
            const GLenum type = indices->GetDesc().Stride == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
            glDrawElementsIndirect(m_CurrentPrimitiveTopology, type, reinterpret_cast<const void*>(argumentOffset));
            glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
        });
    }

    void OpenGLGraphicContext::BeginRenderPass(const RHI::RHIRenderPassInfo& renderPassInfo)
    {
        const auto& attachments = renderPassInfo.RenderTargets;
        for (uint8_t i = 0; i < attachments.NumColorAttachments; ++i)
        {
            RetainResource(static_cast<OpenGLTexture*>(attachments.ColorAttachments[i].Texture));
            RetainResource(static_cast<OpenGLTexture*>(attachments.ColorAttachments[i].ResolveTarget));
        }
        RetainResource(static_cast<OpenGLTexture*>(attachments.DepthStencil.Texture));
        m_RenderPassInfo = renderPassInfo;
        _nativeCommands.emplace_back([this, renderPassInfo]()
        {
            m_CurrentFramebuffer->Create();
            m_CurrentFramebuffer->Reset();
            m_CurrentFramebuffer->Bind();

            const auto& targets = renderPassInfo.RenderTargets;
            GLenum drawBuffers[8] = {};
            uint32_t colorCount = 0;

            for (uint8_t i = 0; i < targets.NumColorAttachments; ++i)
            {
                const auto& colorTarget = targets.ColorAttachments[i];
                if (!colorTarget.Texture)
                {
                    continue;
                }

                auto* glColorTexture = dynamic_cast<OpenGLTexture*>(colorTarget.Texture);
                if (!glColorTexture)
                {
                    continue;
                }

                const auto& desc = glColorTexture->GetDesc();
                const auto target = ConvertRHITextureTypeToGLTextureType(desc.Type, desc.SampleCount);
                m_CurrentFramebuffer->AttachColorTexture(glColorTexture->GetHandle(), i, target,
                    colorTarget.MipIndex, colorTarget.ArraySlice);
                drawBuffers[colorCount++] = GL_COLOR_ATTACHMENT0 + i;
            }

            if (colorCount > 0)
            {
                glDrawBuffers(colorCount, drawBuffers);
                glReadBuffer(drawBuffers[0]);
            }
            else
            {
                glDrawBuffer(GL_NONE);
                glReadBuffer(GL_NONE);
            }

            if (targets.DepthStencil.Texture)
            {
                auto* glDepthTexture = dynamic_cast<OpenGLTexture*>(targets.DepthStencil.Texture);
                if (glDepthTexture)
                {
                    const auto& desc = glDepthTexture->GetDesc();
                    const auto target = ConvertRHITextureTypeToGLTextureType(desc.Type, desc.SampleCount);
                    m_CurrentFramebuffer->AttachDepthTexture(glDepthTexture->GetHandle(), target,
                        targets.DepthStencil.MipIndex, targets.DepthStencil.ArraySlice);
                }
            }

            if (renderPassInfo.RenderArea.Width > 0 && renderPassInfo.RenderArea.Height > 0)
            {
                glViewport(renderPassInfo.RenderArea.X, renderPassInfo.RenderArea.Y,
                    renderPassInfo.RenderArea.Width, renderPassInfo.RenderArea.Height);
            }

            const GLenum framebufferStatus = m_CurrentFramebuffer->CheckStatus();
            CHECK_ERROR(framebufferStatus == GL_FRAMEBUFFER_COMPLETE, "[OpenGLRHI] Framebuffer incomplete: 0x%x", framebufferStatus);

            glEnable(GL_SCISSOR_TEST);
            glScissor(0, 0, renderPassInfo.RenderTargets.Dimensions.X, renderPassInfo.RenderTargets.Dimensions.Y);

            for (uint32_t drawBuffer = 0; drawBuffer < colorCount; ++drawBuffer)
            {
                const auto& colorTarget = targets.ColorAttachments[drawBuffers[drawBuffer] - GL_COLOR_ATTACHMENT0];
                if (GetLoadOp(colorTarget.Actions) != RHI::ERenderTargetLoadOp::Clear)
                {
                    continue;
                }

                constexpr float defaultColor[4] = {0.0f, 0.0f, 0.0f, 1.0f};
                const float* color = colorTarget.ClearBinding.Binding == RHI::RHIClearValueBinding::ClearValueBinding::Color
                    ? colorTarget.ClearBinding.Color : defaultColor;
                const auto format = colorTarget.Texture->GetDesc().Format;
                if (format == RHI::ERHIFormat::R16_UInt || format == RHI::ERHIFormat::R32_UInt || format == RHI::ERHIFormat::R32G32_UInt)
                {
                    const GLuint uintColor[] = {static_cast<GLuint>(color[0]), static_cast<GLuint>(color[1]),
                        static_cast<GLuint>(color[2]), static_cast<GLuint>(color[3])};
                    glClearBufferuiv(GL_COLOR, drawBuffer, uintColor);
                }
                else
                {
                    glClearBufferfv(GL_COLOR, drawBuffer, color);
                }
            }

            if (targets.DepthStencil.Texture && GetLoadOp(targets.DepthStencil.Actions) == RHI::ERenderTargetLoadOp::Clear)
            {
                double clearDepthValue = 1.0;
                int clearStencilValue = 0;
                if (targets.DepthStencil.ClearBinding.Binding == RHI::RHIClearValueBinding::ClearValueBinding::DepthStencil)
                {
                    clearDepthValue = static_cast<double>(targets.DepthStencil.ClearBinding.Depth);
                    clearStencilValue = static_cast<int>(targets.DepthStencil.ClearBinding.Stencil);
                }

                // A render-pass clear must not inherit the preceding draw's depth write mask.
                GLboolean depthWriteMask = GL_TRUE;
                glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWriteMask);
                glDepthMask(GL_TRUE);
                glClearDepth(clearDepthValue);
                glClearStencil(clearStencilValue);
                glClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
                glDepthMask(depthWriteMask);
            }
        });
    }

    void OpenGLGraphicContext::EndRenderPass()
    {
        _nativeCommands.emplace_back([this, renderPassInfo = m_RenderPassInfo]()
        {
            glDisable(GL_SCISSOR_TEST);

            const auto& targets = renderPassInfo.RenderTargets;
            const auto& area = renderPassInfo.RenderArea;
            OpenGLFramebuffer resolveFramebuffer;
            for (uint32_t index = 0; index < targets.NumColorAttachments; ++index)
            {
                const auto& color = targets.ColorAttachments[index];
                if (!color.ResolveTarget)
                {
                    continue;
                }

                const auto* destination = static_cast<OpenGLTexture*>(color.ResolveTarget);
                const auto& desc = destination->GetDesc();
                resolveFramebuffer.AttachColorTexture(destination->GetHandle(), 0,
                    ConvertRHITextureTypeToGLTextureType(desc.Type), color.MipIndex, color.ArraySlice);
                const auto sourceFramebuffer = m_CurrentFramebuffer->GetHandle();
                const auto destinationFramebuffer = resolveFramebuffer.GetHandle();
                glNamedFramebufferReadBuffer(sourceFramebuffer, GL_COLOR_ATTACHMENT0 + index);
                glNamedFramebufferDrawBuffer(destinationFramebuffer, GL_COLOR_ATTACHMENT0);
                const GLint right = area.X + static_cast<GLint>(area.Width);
                const GLint bottom = area.Y + static_cast<GLint>(area.Height);
                const bool enableSRGB = RHI::GFormatInfoMap.at(desc.Format).bIsSRGB && !glIsEnabled(GL_FRAMEBUFFER_SRGB);
                if (enableSRGB)
                {
                    glEnable(GL_FRAMEBUFFER_SRGB);
                }
                glBlitNamedFramebuffer(sourceFramebuffer, destinationFramebuffer, area.X, area.Y, right, bottom,
                    area.X, area.Y, right, bottom, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                if (enableSRGB)
                {
                    glDisable(GL_FRAMEBUFFER_SRGB);
                }
            }
            m_CurrentFramebuffer->Unbind();

            if (m_CurrentVertexArray != 0)
            {
                glBindVertexArray(0);
            }
        });
        m_RenderPassInfo = {};
    }

    void OpenGLGraphicContext::SetBatchedShaderParameters(RHI::RHIRayTracingShader* shader, const RHI::RHIBatchedShaderParameters& parameter)
    {
        (void)shader;
        (void)parameter;
        ThrowRayTracingUnsupported();
    }

    void OpenGLGraphicContext::SetRayTracingPipelineState(RHI::RHIRayTracingPipelineState* pipelineState)
    {
        (void)pipelineState;
        ThrowRayTracingUnsupported();
    }

    void OpenGLGraphicContext::BuildAccelerationStructure(RHI::RHIRayTracingAccelerationStructure* accelerationStructure)
    {
        (void)accelerationStructure;
        ThrowRayTracingUnsupported();
    }

    void OpenGLGraphicContext::UpdateAccelerationStructure(RHI::RHIRayTracingAccelerationStructure* accelerationStructure)
    {
        (void)accelerationStructure;
        ThrowRayTracingUnsupported();
    }

    void OpenGLGraphicContext::TraceRays(uint32_t width, uint32_t height, uint32_t depth)
    {
        (void)width;
        (void)height;
        (void)depth;
        ThrowRayTracingUnsupported();
    }
}
