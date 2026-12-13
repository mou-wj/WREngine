#include "InstanceCullingManager.h"

#include "FrustumCullPass.h"
#include "HZBOcclusionTest.h"
#include "Log.h"
#include "RHIApi.h"
#include "Scene.h"
#include "SceneView.h"
#include "StaticMeshProxy.h"

#include <span>

using namespace RenderCore;
using namespace RHI;

namespace Renderer
{
    namespace
    {
        BEGIN_SHADER_PARAMETER_STRUCT(VisibilityReadbackParameters)
            RDG_BUFFER_ACCESS(Visibility, ERHIResourceAccess::TransferSrc)
        END_SHADER_PARAMETER_STRUCT(VisibilityReadbackParameters)

        template<typename T>
        RenderGraphBufferRef UploadCullingData(RenderGraphBuilder& builder, const std::string& name, std::span<const T> data)
        {
            RenderGraphBufferDesc desc;
            desc.Size = data.size_bytes();
            desc.Stride = sizeof(T);
            desc.Usage = ERHIBufferUsageFlag::Structured | ERHIBufferUsageFlag::ShaderResource | ERHIBufferUsageFlag::TransferDst;
            auto* buffer = builder.CreateBuffer(name, desc);
            builder.AddUploadBuffer(buffer, data.data(), desc.Size);
            return buffer;
        }

        RenderGraphBufferRef UploadInstanceBounds(RenderGraphBuilder& builder, const std::string& name,
            std::span<const StaticMeshInstance> instances)
        {
            std::vector<InstanceCullBounds> bounds;
            bounds.reserve(instances.size());
            for (const auto& instance : instances)
            {
                const auto& box = instance.Mesh->GetBounds().Box;
                auto& entry = bounds.emplace_back();
                entry.Min = Core::Float4(box.Min, 0.0f);
                entry.Max = Core::Float4(box.Max, 0.0f);
            }
            return UploadCullingData(builder, name, std::span<const InstanceCullBounds>(bounds));
        }

        bool MatchesView(const RHITextureDesc& depth, const Engine::SceneView& view)
        {
            return depth.Type == ERHITextureType::Texture2D && depth.Format == ERHIFormat::R32_Float &&
                depth.SampleCount == 1 && depth.MipLevels != 0 &&
                view.Viewport.X == 0 && view.Viewport.Y == 0 &&
                view.Viewport.Width > 0 && view.Viewport.Height > 0 &&
                depth.Width == static_cast<uint32_t>(view.Viewport.Width) &&
                depth.Height == static_cast<uint32_t>(view.Viewport.Height);
        }
    }

    InstanceCullingManager::InstanceCullingManager(RenderGraphBuilder& builder, RenderGraphTextureRef depthPyramid)
        : m_Builder(&builder), m_DepthPyramid(depthPyramid)
    {
    }

    InstanceCullingManager::InstanceCullingManager(RenderTexture& completedDepthPyramid)
        : m_CompletedDepthPyramid(&completedDepthPyramid)
    {
    }

    std::vector<StaticMeshInstance> InstanceCullingManager::CullInstancesCPU(const Scene& scene, const Engine::SceneView& view) const
    {
        const auto& meshes = scene.GetStaticMeshInstances();
        std::vector<StaticMeshInstance> visible;
        for (auto* primitive : scene.GatherVisiblePrimitives(view))
        {
            if (auto* mesh = primitive->Cast<Engine::StaticMeshProxy>())
            {
                const auto id = meshes.IDs.find(mesh);
                if (id != meshes.IDs.end())
                {
                    visible.push_back({mesh, id->second});
                }
            }
        }
        if (visible.empty() || !m_CompletedDepthPyramid || !m_CompletedDepthPyramid->GetRHI() ||
            !MatchesView(m_CompletedDepthPyramid->GetRHI()->GetDesc(), view))
        {
            return visible;
        }

        // The CPU frustum query already reduced the input. These flags correspond to the candidate slots.
        RenderGraphBuilder graph;
        auto* depth = graph.RegisterExternalTexture("InstanceCulling.CPU.FarDepth", m_CompletedDepthPyramid);
        auto* bounds = UploadInstanceBounds(graph, "InstanceCulling.CPU.Bounds", visible);
        std::vector<uint32_t> ones(visible.size(), 1);
        auto* frustum = UploadCullingData(graph, "InstanceCulling.CPU.Candidates", std::span<const uint32_t>(ones));
        auto* flags = AddHZBOcclusionTestPass(graph, bounds, frustum, depth, view.ViewProjectionMatrix, view.bDepthRangeZeroToOne);
        if (!flags)
        {
            return visible;
        }

        auto* params = graph.AllocateParameter<VisibilityReadbackParameters>();
        params->Visibility = flags;
        graph.AddPass("InstanceCulling.CPU.PrepareReadback", VisibilityReadbackParameters::GetMetaData(), params, EPassFlag::Graphic,
            [](RHICommandListBase&) {});
        graph.Execute();

        // This graphics submission follows the graph's compute-to-graphics transition.
        // Wait for the copy's own fence before consuming CPU data or releasing the graph.
        auto* queue = GRHIApi->GetQueue(EQueueType::Graphics);
        auto* context = queue->AcquireCommandContext();
        RHICommandListBase cmd(context);
        cmd.SetImmediate(true);
        cmd.Begin();
        void* mapped = GRHIApi->MapReadBuffer(cmd, flags->GetRHIBuffer(), {});
        cmd.End();
        queue->WaitValue(queue->ExecuteContext(context));
        if (!mapped)
        {
            LOG_WARN("Instance visibility readback failed. Keeping the CPU frustum candidates.");
            return visible;
        }

        const auto* visibility = static_cast<const uint32_t*>(mapped);
        size_t write = 0;
        for (size_t read = 0; read < visible.size(); ++read)
        {
            if (visibility[read] != 0)
            {
                visible[write++] = visible[read];
            }
        }
        GRHIApi->Unmap(mapped);
        visible.resize(write);
        return visible;
    }

    GPUInstanceCullingResult InstanceCullingManager::CullInstancesGPU(const Scene& scene, const Engine::SceneView& view) const
    {
        const auto& instances = scene.GetStaticMeshInstances().Instances;
        if (!m_Builder || instances.empty())
        {
            return {};
        }

        auto& graph = *m_Builder;
        auto* query = graph.AllocateParameter<GPUInstanceCullingResult>();
        const auto prefix = "InstanceCulling.GPU." + std::to_string(reinterpret_cast<uintptr_t>(query));
        auto* bounds = UploadInstanceBounds(graph, prefix + ".Bounds", instances);
        auto* frustum = AddFrustumCullPass(graph, bounds, view.ViewProjectionMatrix, view.bDepthRangeZeroToOne);
        if (!frustum)
        {
            return {};
        }

        query->VisibilityFlags = frustum;
        query->InstanceCount = static_cast<uint32_t>(instances.size());
        if (m_DepthPyramid && MatchesView(m_DepthPyramid->GetDesc(), view))
        {
            if (auto* flags = AddHZBOcclusionTestPass(graph, bounds, frustum, m_DepthPyramid, view.ViewProjectionMatrix,
                view.bDepthRangeZeroToOne))
            {
                query->VisibilityFlags = flags;
            }
        }
        return *query;
    }
}
