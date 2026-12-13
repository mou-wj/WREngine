#include "StaticMeshProcess.h"
#include "Scene.h"
#include "StaticMeshComponent.h"
#include "StaticMeshResources.h"
#include "StaticMeshProxy.h"
#include "StaticMeshMaterialShader.h"
#include "HashHelper.hpp"
#include "RHIPipelineStateCache.h"
#include "InstanceCullingManager.h"
#include "Log.h"
#include <unordered_map>
#include <set>
using namespace RenderCore;
using namespace RHI;

struct MeshBatchKey
{
    // PSO相关
    RenderCore::VertexFactory* VertexFactory;
    std::shared_ptr<const Engine::MaterialRenderProxy> MaterialProxy;
    RenderCore::RenderBuffer* IndexBuffer;
    RHI::ERHIFrontFace FrontFace;
    bool operator==(const MeshBatchKey& other) const
    {
        return VertexFactory == other.VertexFactory &&
            MaterialProxy == other.MaterialProxy &&
            IndexBuffer == other.IndexBuffer &&
            FrontFace == other.FrontFace;
    }
};

struct MeshElementKey {
    // DrawRange
    uint32_t FirstIndex;
    uint32_t NumIndices;
    int32_t BaseVertexIndex;
    bool operator==(const MeshElementKey& other) const
    {
        return FirstIndex == other.FirstIndex &&
            NumIndices == other.NumIndices &&
            BaseVertexIndex == other.BaseVertexIndex;
    }
};


namespace std
{

    template<>
    struct hash<MeshBatchKey>
    {
        size_t operator()(const MeshBatchKey& key) const noexcept
        {
            size_t hash = 0;
            HashCombine(hash, key.VertexFactory);
            HashCombine(hash, key.MaterialProxy);
            HashCombine(hash, key.IndexBuffer);
            HashCombine(hash, static_cast<uint32_t>(key.FrontFace));
            return hash;
        }
    };

    template<>
    struct hash<MeshElementKey>
    {
        size_t operator()(const MeshElementKey& key) const noexcept
        {
            size_t hash = 0;
            HashCombine(hash, key.FirstIndex);
            HashCombine(hash, key.NumIndices);
            HashCombine(hash, key.BaseVertexIndex);
            return hash;
        }
    };

}
using namespace Engine;
namespace Renderer {

    

    std::unordered_map<MeshBatchKey,std::unordered_map<MeshElementKey,std::set<uint32_t>>>  GMeshBatchElementMap;
    std::unordered_map<size_t,Core::Mat4> GTransformMap;

    bool IsSameInstanceSet(const std::vector<uint32_t>& lhs, const std::set<uint32_t>& rhs)
    {
        if (lhs.size() != rhs.size())
        {
            return false;
        }

        auto iter = rhs.begin();

        for (uint32_t id : lhs)
        {
            if (id != *iter)
            {
                return false;
            }

            ++iter;
        }

        return true;
    }
    void BuildMeshBatchFromMap(
        const std::unordered_map<
        MeshBatchKey,
        std::unordered_map<MeshElementKey, std::set<uint32_t>>>& meshBatchElementMap,
        MeshBatchList& outMeshBatchList)
    {
        outMeshBatchList.clear();

        for (const auto& batchPair : meshBatchElementMap)
        {
            const MeshBatchKey& batchKey = batchPair.first;
            const auto& elementMap = batchPair.second;

            const auto firstBatch = outMeshBatchList.size();
            for (const auto& [elementKey, instanceIds] : elementMap)
            {
                auto first = outMeshBatchList.begin() + firstBatch;
                auto batch = std::find_if(first, outMeshBatchList.end(), [&instanceIds](const MeshBatch& candidate)
                {
                    return IsSameInstanceSet(candidate.InstanceDataIds, instanceIds);
                });
                if (batch == outMeshBatchList.end())
                {
                    auto& newBatch = outMeshBatchList.emplace_back();
                    newBatch.VertexFactory = batchKey.VertexFactory;
                    newBatch.MaterialProxy = batchKey.MaterialProxy;
                    newBatch.IndexBuffer = batchKey.IndexBuffer;
                    newBatch.FrontFace = batchKey.FrontFace;
                    newBatch.InstanceDataIds.assign(instanceIds.begin(), instanceIds.end());
                    newBatch.LocalToWorld = GTransformMap[*instanceIds.begin()];
                    batch = std::prev(outMeshBatchList.end());
                }
                batch->Elements.push_back({elementKey.FirstIndex, elementKey.NumIndices, elementKey.BaseVertexIndex});
            }
        }
    }

    void AllocateInstanceDataIds(const Scene& scene, MeshBatchList& outMeshBatchList) {
        auto hashInstanceAllocated = [](const std::vector<uint32_t>& ids)->auto {
            size_t hash = 0;
            HashCombine(hash, ids.size());
            for (auto& id : ids) {
                HashCombine(hash, id);
            }
            return hash;
            };
        std::unordered_map<size_t, uint32_t> instanceIdMap;
        auto instanceDataBlock = scene.GetStaticMeshInstances().TransformBlock;
        for (auto& batch : outMeshBatchList) {
            auto iter = instanceIdMap.find(hashInstanceAllocated(batch.InstanceDataIds));
            if (iter == instanceIdMap.end()) {
                auto offset = instanceDataBlock->AddInstanceIds(batch.InstanceDataIds);
                batch.StartInstance = offset;
                batch.InstanceDataBufferAccessor = instanceDataBlock.get();
                batch.InstanceDataBufferSRV = instanceDataBlock->GetInstanceDataSRV();
            }
            else {
                batch.StartInstance = iter->second;
                batch.InstanceDataBufferAccessor = instanceDataBlock.get();
                batch.InstanceDataBufferSRV = instanceDataBlock->GetInstanceDataSRV();
            }
        }
    }


    static void BuildMeshBatches(std::span<const StaticMeshInstance> instances, MeshBatchList& outDrawMeshList)
    {
        GMeshBatchElementMap.clear();

        for (const auto& instance : instances)
        {
            const auto* mesh = instance.Mesh;
            const uint32_t instanceId = instance.InstanceID;
            auto staticMesh = mesh->GetStaticMeshComponent()->GetStaticMesh();
            auto renderData = staticMesh->GetRenderData().get();

            if (renderData->GetLODCount() == 0)
            {
                continue;
            }

            // TODO: 根据距离选择LOD
            const uint32_t lodIndex = 0;

            const LODResource& lod = renderData->GetLODResource(lodIndex);

            if (!lod.VertexFactory)
            {
                continue;
            }

            for (const SectionInfo& section : lod.Sections)
            {
                auto* material = mesh->GetStaticMeshComponent()->GetMaterial(section.MaterialIndex);

                if (!material || IsTransparentBlend(material->GetBlendMode()))
                {
                    continue;
                }

                //----------------------------------------
                // Batch Key
                //----------------------------------------

                MeshBatchKey batchKey;
                batchKey.VertexFactory = lod.VertexFactory.get();
                batchKey.MaterialProxy = material->GetRenderProxyShared();
                batchKey.IndexBuffer = lod.IndexBuffer.Buffer.get();
                batchKey.FrontFace = RHI::ERHIFrontFace::CounterClockwise;

                //----------------------------------------
                // Element Key
                //----------------------------------------

                MeshElementKey elementKey;
                elementKey.FirstIndex = section.FirstIndex;
                elementKey.NumIndices = section.NumIndices;
                elementKey.BaseVertexIndex = section.BaseVertexIndex;

                //----------------------------------------
                // Add Instance
                //----------------------------------------

                GMeshBatchElementMap[batchKey][elementKey].insert(instanceId);

				GTransformMap[instanceId] = mesh->GetLocalToWorld();
            }
        }
		BuildMeshBatchFromMap(GMeshBatchElementMap, outDrawMeshList);
        GMeshBatchElementMap.clear(); // Batches now retain the snapshots; do not keep the last frame globally.
    }

    void StaticMeshDrawBuild(Scene* scene, const Engine::SceneView& view, MeshBatchList& outDrawMeshList)
    {
        const auto visible = InstanceCullingManager().CullInstancesCPU(*scene, view);
        StaticMeshDrawBuild(scene, visible, outDrawMeshList);
    }

    void StaticMeshDrawBuild(Scene* scene, std::span<const StaticMeshInstance> visible, MeshBatchList& outDrawMeshList)
    {
        BuildMeshBatches(visible, outDrawMeshList);
        AllocateInstanceDataIds(*scene, outDrawMeshList);
    }

    BEGIN_SHADER_PARAMETER_STRUCT(StaticMeshIndirectBatch)
        SHADER_PARAMETER(uint32_t, FirstInstance)
        SHADER_PARAMETER(uint32_t, InstanceCount)
        SHADER_PARAMETER(uint32_t, FirstDraw)
        SHADER_PARAMETER(uint32_t, DrawCount)
    END_SHADER_PARAMETER_STRUCT(StaticMeshIndirectBatch)

    BEGIN_SHADER_PARAMETER_STRUCT(StaticMeshIndirectDrawArgs)
        SHADER_PARAMETER(uint32_t, IndexCount)
        SHADER_PARAMETER(uint32_t, InstanceCount)
        SHADER_PARAMETER(uint32_t, FirstIndex)
        SHADER_PARAMETER(int32_t, VertexOffset)
        SHADER_PARAMETER(uint32_t, FirstInstance)
    END_SHADER_PARAMETER_STRUCT(StaticMeshIndirectDrawArgs)
    static_assert(sizeof(StaticMeshIndirectDrawArgs) == sizeof(RHIDrawIndexedIndirectArguments));

    BEGIN_SHADER_PARAMETER_STRUCT(BuildStaticMeshIndirectDrawsParameters)
        SHADER_PARAMETER(uint32_t, BatchCount)
        SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(InstanceCullWord, Visibility)
        SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(InstanceCullWord, CandidateIDs)
        SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(StaticMeshIndirectBatch, Batches)
        SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(StaticMeshIndirectDrawArgs, Draws)
        SHADER_PARAMETER_RDG_RWSTRUCTURED_BUFFER(InstanceCullWord, CompactedIDs)
        SHADER_PARAMETER_RDG_RWSTRUCTURED_BUFFER(StaticMeshIndirectDrawArgs, IndirectArguments)
    END_SHADER_PARAMETER_STRUCT(BuildStaticMeshIndirectDrawsParameters)

    class BuildStaticMeshIndirectDrawsCS : public GlobalShader
    {
    public:
        DECLARE_GLOBAL_SHADER_TYPE(BuildStaticMeshIndirectDrawsCS);
        static const ShaderParametersMetadata* GetShaderParameterMetadata() { return BuildStaticMeshIndirectDrawsParameters::GetMetaData(); }
    };
    IMPLEMENT_GLOBAL_SHADER_TYPE(BuildStaticMeshIndirectDrawsCS, "BuildStaticMeshIndirectDrawsCS", "/tools/BuildStaticMeshIndirectDrawsCS.sf", "MainCS", ERHIShaderFrequency::Compute);

    namespace
    {
        RenderGraphBufferSRVRef CreateSRV(RenderGraphBuilder& builder, RenderGraphBufferRef buffer)
        {
            RenderGraphBufferSRVDesc desc;
            desc.Buffer = buffer;
            desc.Stride = buffer->GetDesc().Stride;
            desc.NumElements = buffer->GetDesc().Size / desc.Stride;
            return builder.CreateBufferSRV(buffer->GetName() + ".SRV", desc);
        }

        template<typename T>
        RenderGraphBufferRef Upload(RenderGraphBuilder& builder, const std::string& name, const std::vector<T>& data)
        {
            RenderGraphBufferDesc desc;
            desc.Size = data.size() * sizeof(T);
            desc.Stride = sizeof(T);
            desc.Usage = ERHIBufferUsageFlag::Structured | ERHIBufferUsageFlag::ShaderResource | ERHIBufferUsageFlag::TransferDst;
            auto* buffer = builder.CreateBuffer(name, desc);
            builder.AddUploadBuffer(buffer, data.data(), desc.Size);
            return buffer;
        }

        RenderGraphBufferUAVRef CreateOutput(RenderGraphBuilder& builder, const std::string& name,
            RenderGraphBufferSRVRef input, ERHIBufferUsageFlag drawUsage)
        {
            RenderGraphBufferDesc bufferDesc;
            bufferDesc.Size = input->GetDesc().NumElements * uint64_t(input->GetDesc().Stride);
            bufferDesc.Stride = input->GetDesc().Stride;
            bufferDesc.Usage = ERHIBufferUsageFlag::Structured | ERHIBufferUsageFlag::UnorderedAccess | drawUsage;
            RenderGraphBufferUAVDesc desc;
            desc.Buffer = builder.CreateBuffer(name, bufferDesc);
            desc.Stride = bufferDesc.Stride;
            desc.NumElements = input->GetDesc().NumElements;
            return builder.CreateBufferUAV(name + ".UAV", desc);
        }
    }

    IndirectStaticMeshDraws AddIndirectStaticMeshDraws(RenderGraphBuilder& builder, const Scene& scene,
        const GPUInstanceCullingResult& visibility, MeshBatchList& batches)
    {
        auto* shader = GShaderMap.GetShader<BuildStaticMeshIndirectDrawsCS>(0);
        const auto& instances = scene.GetStaticMeshInstances();
        if (!visibility.VisibilityFlags || visibility.InstanceCount != instances.Instances.size() || !shader)
        {
            return {};
        }

        BuildMeshBatches(instances.Instances, batches);
        if (batches.empty())
        {
            return {};
        }

        auto* params = builder.AllocateParameter<BuildStaticMeshIndirectDrawsParameters>();
        const auto prefix = "StaticMesh.BuildIndirectDraws." + std::to_string(reinterpret_cast<uintptr_t>(params));
        std::vector<uint32_t> ids;
        std::vector<StaticMeshIndirectBatch> ranges;
        std::vector<RHIDrawIndexedIndirectArguments> draws;
        ranges.reserve(batches.size());
        auto* transformsSRV = instances.TransformBlock->GetInstanceDataSRV();
        for (auto& batch : batches)
        {
            batch.InstanceDataBufferSRV = transformsSRV;
            batch.StartInstance = static_cast<uint32_t>(ids.size());
            batch.FirstIndirectDraw = static_cast<uint32_t>(draws.size());
            auto& range = ranges.emplace_back();
            range.FirstInstance = batch.StartInstance;
            range.InstanceCount = static_cast<uint32_t>(batch.InstanceDataIds.size());
            range.FirstDraw = batch.FirstIndirectDraw;
            range.DrawCount = static_cast<uint32_t>(batch.Elements.size());
            ids.insert(ids.end(), batch.InstanceDataIds.begin(), batch.InstanceDataIds.end());
            for (const auto& element : batch.Elements)
            {
                draws.push_back({element.NumIndices, 0, element.FirstIndex, element.BaseVertexIndex, 0});
            }
        }

        params->BatchCount = static_cast<uint32_t>(batches.size());
        params->Visibility = CreateSRV(builder, visibility.VisibilityFlags);
        params->CandidateIDs = CreateSRV(builder, Upload(builder, prefix + ".CandidateIDs", ids));
        params->Batches = CreateSRV(builder, Upload(builder, prefix + ".Batches", ranges));
        params->Draws = CreateSRV(builder, Upload(builder, prefix + ".Draws", draws));
        params->CompactedIDs = CreateOutput(builder, prefix + ".InstanceIDs", params->CandidateIDs, ERHIBufferUsageFlag::Vertex);
        params->IndirectArguments = CreateOutput(builder, prefix + ".Arguments", params->Draws, ERHIBufferUsageFlag::Indirect);

        RHIComputePipelineStateDesc desc;
        desc.ComputeShader = static_cast<RHIComputeShader*>(shader->GetRHIShader());
        auto* pipeline = RHIPipelineStateCache::GetOrCreateComputePipelineState(desc);
        builder.AddPass("StaticMesh.BuildIndirectDraws", BuildStaticMeshIndirectDrawsParameters::GetMetaData(), params, EPassFlag::Compute,
            [=](RHICommandListBase& list)
            {
                auto& cmd = static_cast<RHIComputeCommandList&>(list);
                cmd.SetComputePipelineState(pipeline);
                SetShaderParameters(cmd, shader, params);
                const uint32_t groups = (params->BatchCount + 63u) / 64u;
                cmd.Dispatch(std::min(65535u, groups), (groups + 65534u) / 65535u, 1);
            });

        IndirectStaticMeshDraws output;
        output.InstanceIDs = params->CompactedIDs->GetDesc().Buffer;
        output.Arguments = params->IndirectArguments->GetDesc().Buffer;
        output.Transforms = builder.RegisterExternalBuffer(prefix + ".Transforms", instances.TransformBlock->GetInstanceDataBuffer());
        return output;
    }

    void BindMeshBatchInstances(RHIGraphicCommandList& cmd, const MeshBatch& batch, const IndirectStaticMeshDraws& draws)
    {
        auto* factory = static_cast<Engine::LocalVertexFactory*>(batch.VertexFactory);
        if (draws.InstanceIDs)
        {
            factory->BindInstanceBuffer(cmd, draws.InstanceIDs->GetRHIBuffer(), batch.StartInstance * sizeof(uint32_t));
        }
        else if (batch.InstanceDataIds.size() > 1)
        {
            factory->BindInstanceBuffer(cmd, batch.InstanceDataBufferAccessor->GetInstanceIdBuffer()->GetRHI(), 0);
        }
    }

    void DrawStaticMeshBatch(RHIGraphicCommandList& cmd, const MeshBatch& batch, const IndirectStaticMeshDraws& draws)
    {
        uint64_t draw = batch.FirstIndirectDraw;
        for (const auto& element : batch.Elements)
        {
            if (draws.Arguments)
            {
                cmd.DrawIndexedIndirect(batch.IndexBuffer->GetRHI(), draws.Arguments->GetRHIBuffer(),
                    draw++ * sizeof(RHIDrawIndexedIndirectArguments));
            }
            else
            {
                cmd.DrawIndexed(batch.IndexBuffer->GetRHI(), element.NumIndices, static_cast<uint32_t>(batch.InstanceDataIds.size()),
                    element.FirstIndex, element.BaseVertexIndex, batch.StartInstance);
            }
        }
    }

    namespace
    {
        BEGIN_SHADER_PARAMETER_STRUCT(StaticMeshForwardPassParameters)
            SHADER_PARAMETER_STRUCT_REFERENCE(IndirectStaticMeshDraws, IndirectDraws)
            SHADER_PARAMETER_STRUCT_REFERENCE(StaticMeshMaterialShaderVSParameters, vertexParameters)
            SHADER_PARAMETER_STRUCT_REFERENCE(StaticMeshMaterialShaderPSParameters, pixelParameters)
        END_SHADER_PARAMETER_STRUCT(StaticMeshForwardPassParameters)

        BEGIN_SHADER_PARAMETER_STRUCT(StaticMeshGBufferPassParameters)
            SHADER_PARAMETER_STRUCT_REFERENCE(IndirectStaticMeshDraws, IndirectDraws)
            SHADER_PARAMETER_STRUCT_REFERENCE(StaticMeshMaterialShaderVSParameters, vertexParameters)
            SHADER_PARAMETER_STRUCT_REFERENCE(StaticMeshMaterialGBufferShaderPSParameters, pixelParameters)
        END_SHADER_PARAMETER_STRUCT(StaticMeshGBufferPassParameters)

        template<typename PassParameters>
        void AddStaticMeshMaterialPass(RenderGraphBuilder& builder, Scene* scene, const SceneView& view,
            const MeshBatch& batch, const IndirectStaticMeshDraws& draws, const RenderTargetBindingSlots& targets,
            std::optional<ERHICullMode> cullModeOverride, ShaderType* pixelShaderType, const char* passName)
        {
            constexpr bool isForward = std::is_same_v<PassParameters, StaticMeshForwardPassParameters>;
            const auto& materialProxy = *batch.MaterialProxy;
            const bool supportsInstance = draws.Arguments || batch.InstanceDataIds.size() > 1;
            LocalVertexFactoryFeatureFlags flags;
            flags.PackedFlags = batch.VertexFactory->GetVertexFactoryFlags();
            if (supportsInstance)
            {
                flags.SupportsInstanceData = true;
            }

            MeshMaterialShaderKey shaderKey;
            shaderKey.ShaderType = &StaticMeshMaterialShaderVS::StaticType;
            shaderKey.VF = &LocalVertexFactory::StaticType;
            shaderKey.PermutationId = 0;
            shaderKey.VertexFactoryFlags = flags.PackedFlags;
            shaderKey.MaterialParameter.ShadingModel = materialProxy.GetShadingModel();
            const auto materialResource = materialProxy.GetResource();
            auto* vertexShader = materialResource->GetMeshShader(shaderKey);
            shaderKey.ShaderType = static_cast<MeshMaterialShaderType*>(pixelShaderType);
            auto* pixelShader = materialResource->GetMeshShader(shaderKey);

            RHIRasterizerStateDesc rasterizerDesc;
            rasterizerDesc.PolygonMode = ERHIPolygonMode::Fill;
            rasterizerDesc.CullMode = materialProxy.ResolveCullMode(cullModeOverride);
            rasterizerDesc.FrontFace = batch.FrontFace;
            rasterizerDesc.LineWidth = 1.0f;
            rasterizerDesc.bDepthBiasEnable = false;

            RHIDepthStencilStateDesc depthStencilDesc;
            depthStencilDesc.bDepthTestEnable = true;
            depthStencilDesc.bDepthWriteEnable = true;
            depthStencilDesc.DepthCompareOp = ERHICompareOp::Less;

            RHIColorBlendAttachmentDesc blendAttachment;
            blendAttachment.bBlendEnable = isForward && IsTransparentBlend(materialProxy.GetBlendMode());
            RHIColorBlendStateDesc blendDesc;
            blendDesc.Attachments.assign(targets.NumColorRenderTargets, blendAttachment);

            RHIGraphicsPipelineStateDesc pipelineDesc;
            pipelineDesc.ShaderStages.VertexShader = dynamic_cast<RHIVertexShader*>(vertexShader->GetRHIShader());
            pipelineDesc.ShaderStages.FragmentShader = dynamic_cast<RHIFragmentShader*>(pixelShader->GetRHIShader());
            pipelineDesc.RasterizerState = RHIPipelineStateCache::GetOrCreateRasterizerState(rasterizerDesc);
            pipelineDesc.DepthStencilState = RHIPipelineStateCache::GetOrCreateDepthStencilState(depthStencilDesc);
            pipelineDesc.ColorBlendState = RHIPipelineStateCache::GetOrCreateColorBlendState(blendDesc);
            pipelineDesc.VertexDescState = batch.VertexFactory->GetRHIVertexDescState();
            if (supportsInstance)
            {
                pipelineDesc.VertexDescState = static_cast<LocalVertexFactory*>(batch.VertexFactory)->GetRHIInstancedVertexDescState();
            }

            auto& attachments = pipelineDesc.AttachmentDesc;
            attachments.ColorAttachmentCount = targets.NumColorRenderTargets;
            for (uint32_t i = 0; i < targets.NumColorRenderTargets; ++i)
            {
                attachments.ColorAttachments[i].Format = targets[i].Texture->GetDesc().Format;
                attachments.ColorAttachments[i].Actions = targets[i].Action;
            }
            attachments.bEnableDepth = true;
            attachments.DepthStencilFormat = targets.DepthStencil.Texture->GetDesc().Format;
            attachments.DepthActions = targets.DepthStencil.DepthAction;
            auto* pipeline = RHIPipelineStateCache::GetOrCreateGraphicsPipelineState(pipelineDesc);

            auto* params = builder.AllocateParameter<PassParameters>();
            params->IndirectDraws = draws;
            auto& vertexFactory = params->vertexParameters.vertexFactoryParameters;
            vertexFactory.CameraWorldPosition = view.CameraWorldPos;
            vertexFactory.ViewProjection = view.ViewProjectionMatrix;
            vertexFactory.LocalToWorld = batch.LocalToWorld;
            if (supportsInstance)
            {
                vertexFactory.LocalVFInstanceInfo.InstanceData = batch.InstanceDataBufferSRV;
            }
            params->pixelParameters.vertexFactoryParameters = vertexFactory;
            params->pixelParameters.renderTargetSlots = targets;
            if constexpr (isForward)
            {
                BuildShaderParameters(scene, builder, params->pixelParameters.Scene);
            }
            BuildShaderParameters(batch.MaterialProxy.get(), builder, params->pixelParameters.Material);

            builder.AddPass<PassParameters>(passName, PassParameters::GetMetaData(), params, EPassFlag::Graphic,
                [batch, viewport = view.Viewport, vertexShader, pixelShader, pipeline, params](RHICommandListBase& list)
                {
                    auto& cmd = static_cast<RHIGraphicCommandList&>(list);
                    cmd.SetGraphicPipelineState(pipeline);
                    batch.VertexFactory->Bind(cmd);
                    BindMeshBatchInstances(cmd, batch, params->IndirectDraws);
                    cmd.SetViewport(viewport.X, viewport.Y, viewport.Width, viewport.Height, 0.0f, 1.0f);
                    cmd.SetScissor(viewport.X, viewport.Y, viewport.Width, viewport.Height);
                    SetShaderParameters(cmd, vertexShader, &params->vertexParameters);
                    SetShaderParameters(cmd, pixelShader, &params->pixelParameters);

                    RHIRenderPassInfo passInfo;
                    passInfo.RenderTargets = params->pixelParameters.renderTargetSlots.GetBoundRenderTarget();
                    passInfo.RenderTargets.DepthStencil.ClearBinding.Depth = 1.0f;
                    passInfo.RenderArea.X = viewport.X;
                    passInfo.RenderArea.Y = viewport.Y;
                    passInfo.RenderArea.Width = viewport.Width;
                    passInfo.RenderArea.Height = viewport.Height;
                    cmd.BeginRenderPass(passInfo);
                    DrawStaticMeshBatch(cmd, batch, params->IndirectDraws);
                    cmd.EndRenderPass();
                });
        }
    }

    void AddStaticMeshForwardPass(RenderGraphBuilder& builder, Scene& scene, const SceneView& view,
        const MeshBatch& batch, const IndirectStaticMeshDraws& draws, const RenderTargetBindingSlots& targets,
        std::optional<ERHICullMode> cullModeOverride)
    {
        AddStaticMeshMaterialPass<StaticMeshForwardPassParameters>(builder, &scene, view, batch, draws, targets,
            cullModeOverride, StaticMeshMaterialShaderPS::GetStaticType(), "StaticMeshDrawPass");
    }

    bool AddStaticMeshGBufferPass(RenderGraphBuilder& builder, const SceneView& view,
        const MeshBatch& batch, const IndirectStaticMeshDraws& draws, const RenderTargetBindingSlots& targets,
        std::optional<ERHICullMode> cullModeOverride)
    {
        if (IsTransparentBlend(batch.MaterialProxy->GetBlendMode()))
        {
            LOG_ERROR("Blend mode not supported");
            return false;
        }
        AddStaticMeshMaterialPass<StaticMeshGBufferPassParameters>(builder, nullptr, view, batch, draws, targets,
            cullModeOverride, StaticMeshMaterialGBufferShaderPS::GetStaticType(), "StaticMeshGBufferPass");
        return true;
    }

    void AddStaticMeshDefferedShadingPass(RenderCore::RenderGraphBuilder& builder, StaticMeshMaterialDefferedShadingCSParameters* params, bool isIBLMode)
    {
        RHIComputePipelineStateDesc computePipelineDesc;
        auto defferedShaderType = ShaderType::GetRegisterMap()[ShaderType::EShaderTypeFlag::Material]["StaticMeshMaterialDefferedShadingCS"];
        MaterialShaderKey key;
        key.ShaderType = static_cast<MaterialShaderType*>(defferedShaderType); ;
        key.PermutationId = 0;
        std::string passName = "StaticMeshDefferedDrawPass";
        if (isIBLMode) {
            key.PermutationId = 1;
            passName = "StaticMeshDefferedDrawIBLPass";
        }
        key.MaterialParameter.ShadingModel = EShadingModel::Lit;
        auto cshader = GMaterialShaderMap.GetShader(key);
        computePipelineDesc.ComputeShader = dynamic_cast<RHI::RHIComputeShader*>(cshader->GetRHIShader());
        auto defferedDrawPipeline = RHIPipelineStateCache::GetOrCreateComputePipelineState(computePipelineDesc);
        builder.AddPass<StaticMeshMaterialDefferedShadingCSParameters>(
            passName,
            StaticMeshMaterialDefferedShadingCSParameters::GetMetaData(),
            params,
            EPassFlag::Compute,
            [=](RHI::RHICommandListBase& rhiCmdList)
            {
                auto& cmd = static_cast<RHI::RHIComputeCommandList&>(rhiCmdList);
                StaticMeshMaterialDefferedShadingCSParameters* materialParams = params;

                cmd.SetComputePipelineState(defferedDrawPipeline);

                // Bind shader parameters.
                SetShaderParameters(cmd, cshader, params);

                cmd.Dispatch((static_cast<uint32_t>(params->ScreenSize.X) + 7) / 8,
                             (static_cast<uint32_t>(params->ScreenSize.Y) + 7) / 8, 1);
            }
        );
    }



}
