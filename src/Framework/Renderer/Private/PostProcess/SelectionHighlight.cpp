#include "SceneRenderer.h"
#include "GlobalShader.h"
#include "RHIPipelineStateCache.h"
#include "StaticMeshComponent.h"
#include "StaticMeshResources.h"

namespace Renderer
{
    using namespace Engine;
    using namespace RenderCore;
    using namespace RHI;

    BEGIN_SHADER_PARAMETER_STRUCT(SelectionHighlightParameters)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SelectedDepth)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, OpaqueDepth)
        SHADER_PARAMETER(Core::Float4, SelectionViewport)
        SHADER_PARAMETER(Core::Float2, OutputToDepth)
        SHADER_PARAMETER(uint32_t, FillSelection)
        SHADER_PARAMETER_RENDER_TARGET_BINDING_SLOTS(Targets)
    END_SHADER_PARAMETER_STRUCT(SelectionHighlightParameters)

    class SelectionHighlightVS : public GlobalShader
    {
    public:
        DECLARE_GLOBAL_SHADER_TYPE(SelectionHighlightVS)
        static const ShaderParametersMetadata* GetShaderParameterMetadata() { return nullptr; }
    };

    class SelectionHighlightPS : public GlobalShader
    {
    public:
        DECLARE_GLOBAL_SHADER_TYPE(SelectionHighlightPS)
        static const ShaderParametersMetadata* GetShaderParameterMetadata() { return SelectionHighlightParameters::GetMetaData(); }
    };

    IMPLEMENT_GLOBAL_SHADER_TYPE(SelectionHighlightVS, "SelectionHighlightVS",
        "/tools/FullScreenVS.sf", "MainVS", ERHIShaderFrequency::Vertex);
    IMPLEMENT_GLOBAL_SHADER_TYPE(SelectionHighlightPS, "SelectionHighlightPS",
        "/tools/SelectionHighlightPS.sf", "MainPS", ERHIShaderFrequency::Fragment);

    void SceneRenderer::AddSelectionHighlightPass(RenderGraphBuilder& builder, const SceneView& view,
        RenderGraphTextureRef color, const SceneSetting& settings)
    {
        const auto* component = dynamic_cast<const StaticMeshComponent*>(Scene->FindObject(settings.HighlightedObject));
        const auto* mesh = component && component->IsVisible() ? component->GetStaticMesh() : nullptr;
        const auto& rect = view.Viewport;
        if (!mesh || !mesh->GetLODCount() || rect.Width <= 0 || rect.Height <= 0)
        {
            return;
        }

        const auto& lod = mesh->GetLODResource(0);
        if (!lod.VertexFactory || !lod.IndexBuffer.Buffer)
        {
            return;
        }

        // A single local instance keeps other objects sharing this mesh out of the selection depth.
        MeshBatchList batches;
        for (const auto& section : lod.Sections)
        {
            const auto* material = component->GetMaterial(section.MaterialIndex);
            if (!material || !section.NumIndices)
            {
                continue;
            }
            auto& batch = batches.emplace_back();
            batch.MaterialProxy = material->GetRenderProxyShared();
            batch.VertexFactory = lod.VertexFactory.get();
            batch.IndexBuffer = lod.IndexBuffer.Buffer.get();
            batch.LocalToWorld = component->GetComponentTransform();
            batch.InstanceDataIds.push_back(0);
            batch.Elements.push_back({section.FirstIndex, section.NumIndices, section.BaseVertexIndex});
        }
        if (batches.empty())
        {
            return;
        }

        auto depthDesc = SceneTextures.SceneDepth->GetDesc();
        depthDesc.Width = rect.Width;
        depthDesc.Height = rect.Height;
        auto* selectedDepth = builder.CreateTexture("Selection.Depth", depthDesc);
        AddPreDepthPass(builder, batches, view.ViewProjectionMatrix, selectedDepth, CullModeOverride, true);

        const auto& output = color->GetDesc();
        const auto& input = SceneTextures.SceneDepth->GetDesc();
        ViewRect viewport = rect;
        if (input.Width != output.Width || input.Height != output.Height)
        {
            // Super resolution is restricted to a single full view.
            viewport = {0, 0, int(output.Width), int(output.Height)};
        }
        auto* params = builder.AllocateParameter<SelectionHighlightParameters>();
        params->SelectedDepth = selectedDepth;
        params->OpaqueDepth = SceneTextures.SceneDepth;
        params->SelectionViewport = {float(rect.X), float(rect.Y), float(rect.Width), float(rect.Height)};
        params->OutputToDepth = {float(rect.Width) / viewport.Width, float(rect.Height) / viewport.Height};
        params->FillSelection = settings.SelectionHighlight == ESelectionHighlight::Fill;
        params->Targets.NumColorRenderTargets = 1;
        params->Targets[0].Texture = color;
        params->Targets[0].Action = ERenderTargetActions::Load_Store;

        const auto* vertex = GShaderMap.GetShader<SelectionHighlightVS>(0);
        const auto* pixel = GShaderMap.GetShader<SelectionHighlightPS>(0);
        RHIRasterizerStateDesc raster{};
        raster.CullMode = ERHICullMode::None;
        RHIDepthStencilStateDesc depth{};
        depth.bDepthTestEnable = false;
        depth.bDepthWriteEnable = false;
        RHIColorBlendAttachmentDesc attachment{};
        attachment.bBlendEnable = true;
        attachment.ColorWriteMask = 0x7;
        RHIColorBlendStateDesc blend{};
        blend.Attachments = {attachment};

        RHIGraphicsPipelineStateDesc desc{};
        desc.ShaderStages.VertexShader = static_cast<RHIVertexShader*>(vertex->GetRHIShader());
        desc.ShaderStages.FragmentShader = static_cast<RHIFragmentShader*>(pixel->GetRHIShader());
        desc.VertexDescState = RHIPipelineStateCache::GetOrCreateVertexDescState({});
        desc.RasterizerState = RHIPipelineStateCache::GetOrCreateRasterizerState(raster);
        desc.DepthStencilState = RHIPipelineStateCache::GetOrCreateDepthStencilState(depth);
        desc.ColorBlendState = RHIPipelineStateCache::GetOrCreateColorBlendState(blend);
        desc.AttachmentDesc.ColorAttachmentCount = 1;
        desc.AttachmentDesc.ColorAttachments[0] = {output.Format, ERenderTargetActions::Load_Store};
        auto* pipeline = RHIPipelineStateCache::GetOrCreateGraphicsPipelineState(desc);
        builder.AddPass("Selection.Highlight", SelectionHighlightParameters::GetMetaData(), params,
            EPassFlag::Graphic, [=](RHICommandListBase& list)
            {
                auto& cmd = static_cast<RHIGraphicCommandList&>(list);
                cmd.SetGraphicPipelineState(pipeline);
                cmd.SetViewport(viewport.X, viewport.Y, viewport.Width, viewport.Height, 0.0f, 1.0f);
                cmd.SetScissor(viewport.X, viewport.Y, viewport.Width, viewport.Height);
                SetShaderParameters(cmd, pixel, params);
                RHIRenderPassInfo pass{};
                pass.RenderTargets = params->Targets.GetBoundRenderTarget();
                pass.RenderArea = {viewport.X, viewport.Y, uint32_t(viewport.Width), uint32_t(viewport.Height)};
                cmd.BeginRenderPass(pass);
                cmd.Draw(3);
                cmd.EndRenderPass();
            });
    }
}
