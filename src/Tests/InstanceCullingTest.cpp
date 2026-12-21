#include "TestBase.h"
#include "../Framework/Renderer/Private/DepthPyramidGenerate.h"
#include "../Framework/Renderer/Private/InstanceCullingManager.h"
#include "../Framework/Renderer/Private/Scene.h"
#include "SceneView.h"
#include "LightComponent.h"
#include "StaticMeshComponent.h"
#include "StaticMeshProxy.h"
#include "RHIApi.h"
#include "RHIPipelineStateCache.h"
#include "Transform.hpp"

#include <array>
#include <chrono>
#include <iostream>
#include <stdexcept>

namespace Test
{
    using namespace RenderCore;
    using namespace RHI;

    namespace
    {
        // Queries only need a static mesh proxy's bounds and identity.
        class CullTestMesh final : public Engine::StaticMeshComponent
        {
        public:
            explicit CullTestMesh(const Renderer::InstanceCullBounds& bounds)
                : m_Bounds(Core::AABB{{bounds.Min.X, bounds.Min.Y, bounds.Min.Z}, {bounds.Max.X, bounds.Max.Y, bounds.Max.Z}})
            {
            }

            const Core::BoxSphereBounds& GetBounds() const override { return m_Bounds; }
            void OnTransformChanged() override
            {
                m_Bounds = Core::BoxSphereBounds(Core::AABB{{-0.1f, -0.1f, 0.2f}, {0.1f, 0.1f, 0.4f}});
                m_Bounds.Transform(GetComponentTransform());
            }
            Engine::PrimitiveSceneProxy* CreateSceneProxy() const override { return new Engine::StaticMeshProxy(this); }

        private:
            Core::BoxSphereBounds m_Bounds;
        };

        BEGIN_SHADER_PARAMETER_STRUCT(InstanceCullingReadbackParameters)
            RDG_BUFFER_ACCESS(Frustum, ERHIResourceAccess::TransferSrc)
            RDG_BUFFER_ACCESS(Occlusion, ERHIResourceAccess::TransferSrc)
        END_SHADER_PARAMETER_STRUCT(InstanceCullingReadbackParameters)

        void PrepareReadback(RenderGraphBuilder& graph, InstanceCullingReadbackParameters* params)
        {
            graph.AddPass("InstanceCullingTest.PrepareReadback", InstanceCullingReadbackParameters::GetMetaData(),
                params, EPassFlag::Graphic, [](RHICommandListBase&) {});
        }

        std::pair<void*, void*> ReadVisibility(RenderGraphBufferRef frustum, RenderGraphBufferRef occlusion)
        {
            auto* queue = GRHIApi->GetQueue(EQueueType::Graphics);
            auto* context = queue->AcquireCommandContext();
            RHICommandListBase cmd(context);
            cmd.SetImmediate(true);
            cmd.Begin();
            void* frustumData = frustum ? GRHIApi->MapReadBuffer(cmd, frustum->GetRHIBuffer(), {}) : nullptr;
            void* occlusionData = GRHIApi->MapReadBuffer(cmd, occlusion->GetRHIBuffer(), {});
            cmd.End();
            queue->WaitValue(queue->ExecuteContext(context));
            return {frustumData, occlusionData};
        }
    }

    class InstanceCullingTest : public TestBase
    {
    public:
        void Setup() override
        {
            GRHIApi = CreateTestRHIApi();
            GRHIApi->Init();
            GTransientResourceAllocator.InitRHI();
            InitGlobalRenderResource();
            auto& types = ShaderType::GetRegisterMap()[ShaderType::EShaderTypeFlag::Global];
            const auto original = types;
            std::erase_if(types, [](const auto& entry)
            {
                return entry.first != "FrustumCullCS" && entry.first != "HZBOcclusionTestCS" &&
                    entry.first != "DepthPyramidGenerateCS";
            });
            GShaderMap.Initialize();
            types = original;
        }

        void Run() override
        {
            // Odd dimensions exercise the partial footprints during max reduction.
            constexpr uint32_t width = 31;
            constexpr uint32_t height = 23;
            const bool bOpenGL = GShaderPlatform == ERHIShaderPlatform::OpenGL;
            std::array<float, width * height> samples;
            samples.fill(1.0f);
            for (uint32_t y = 0; y < height; ++y)
            {
                if (bOpenGL ? (y >= height / 2) : (y < height / 2))
                {
                    for (uint32_t x = 0; x < width / 2; ++x)
                    {
                        samples[y * width + x] = bOpenGL ? 0.675f : 0.35f;
                    }
                }
            }

            RHITextureDesc desc;
            desc.Width = width;
            desc.Height = height;
            desc.Format = ERHIFormat::R32_Float;
            desc.Usage = ERHITextureCreateFlag::ShaderResource | ERHITextureCreateFlag::TransferDest;
            RenderTexture depth(desc);
            depth.InitRHIResource();
            depth.UploadData(samples.data(), 0, 0);

            RenderGraphBuilder builder;
            RenderGraphTextureDesc pyramidDesc;
            static_cast<RHITextureDesc&>(pyramidDesc) = desc;
            pyramidDesc.MipLevels = 5;
            pyramidDesc.Usage = ERHITextureCreateFlag::ShaderResource | ERHITextureCreateFlag::UAV;
            auto* pyramid = builder.CreateTexture("InstanceCullingTest.MaxDepth", pyramidDesc);
            if (!Renderer::AddBuildDepthPyramidPass(builder, {builder.RegisterExternalTexture("Depth", &depth), pyramid, true}))
            {
                throw std::runtime_error("Depth pyramid shader unavailable");
            }

            std::array<Renderer::InstanceCullBounds, 7> bounds{};
            const auto set = [&](uint32_t index, const Core::Float4& min, const Core::Float4& max)
            {
                bounds[index].Min = min;
                bounds[index].Max = max;
            };
            set(0, {-0.6f, 0.45f, 0.7f, 0}, {-0.53f, 0.51f, 0.8f, 0}); // Fully hidden.
            set(1, {-0.6f, -0.53f, 0.7f, 0}, {-0.53f, -0.45f, 0.8f, 0}); // Uncovered.
            set(2, {-0.6f, 0.45f, 0.2f, 0}, {-0.53f, 0.51f, 0.3f, 0}); // In front.
            set(3, {-0.7f, 0.45f, 0.7f, 0}, {0.13f, 0.51f, 0.8f, 0}); // Straddles uncovered texels.
            set(4, {-0.6f, 0.45f, -0.1f, 0}, {-0.53f, 0.51f, 0.8f, 0}); // Crosses near plane.
            set(5, {1.3f, 0.45f, 0.7f, 0}, {1.4f, 0.51f, 0.8f, 0}); // Outside right plane.
            set(6, {-0.6f, 0.45f, -0.7f, 0}, {-0.53f, 0.51f, -0.5f, 0}); // Outside near plane.
            constexpr std::array<uint32_t, 7> expectedFrustum{1, 1, 1, 1, 1, 0, 0};
            constexpr std::array<uint32_t, 7> expectedOcclusion{0, 1, 1, 1, 1, 0, 0};

            RenderGraphBufferDesc boundsDesc;
            boundsDesc.Size = sizeof(bounds);
            boundsDesc.Stride = sizeof(bounds.front());
            boundsDesc.Usage = ERHIBufferUsageFlag::Structured | ERHIBufferUsageFlag::ShaderResource | ERHIBufferUsageFlag::TransferDst;
            auto* boundsBuffer = builder.CreateBuffer("InstanceCullingTest.Bounds", boundsDesc);
            builder.AddUploadBuffer(boundsBuffer, bounds.data(), sizeof(bounds));
            auto* params = builder.AllocateParameter<InstanceCullingReadbackParameters>();
            params->Frustum = Renderer::AddFrustumCullPass(builder, boundsBuffer, Core::Mat4::Identity(), true);
            params->Occlusion = Renderer::AddHZBOcclusionTestPass(builder, boundsBuffer, params->Frustum, pyramid, Core::Mat4::Identity(), true);
            if (!params->Frustum || !params->Occlusion)
            {
                throw std::runtime_error("Instance culling shader unavailable");
            }

            PrepareReadback(builder, params);
            builder.Execute();
            const auto [frustum, occlusion] = ReadVisibility(params->Frustum, params->Occlusion);
            if (!frustum || !occlusion)
            {
                throw std::runtime_error("Could not read GPU visibility flags");
            }
            const auto* frustumFlags = static_cast<const uint32_t*>(frustum);
            const auto* occlusionFlags = static_cast<const uint32_t*>(occlusion);
            bool bMatch = true;
            for (uint32_t i = 0; i < bounds.size(); ++i)
            {
                std::cout << "instance=" << i << " frustum=" << frustumFlags[i] << " HZB=" << occlusionFlags[i] << '\n';
                bMatch &= frustumFlags[i] == expectedFrustum[i] && occlusionFlags[i] == expectedOcclusion[i];
            }
            GRHIApi->Unmap(frustum);
            GRHIApi->Unmap(occlusion);
            if (!bMatch)
            {
                throw std::runtime_error("GPU visibility flags differ from the expected frustum and occlusion results");
            }
            VerifySceneQueries(depth, bounds[0], bounds[1], bounds[5]);
            for (uint32_t count : {1u, 1000u, 10000u})
            {
                VerifySceneUpdates(count);
            }
            std::cout << "INSTANCE_CULLING_TEST_OK" << std::endl;
        }

        void VerifySceneUpdates(uint32_t count)
        {
            std::vector<std::unique_ptr<CullTestMesh>> objects;
            Engine::PointLightComponent point;
            Engine::SpotLightComponent spot;
            Renderer::Scene scene;
            scene.AddLight(&point);
            scene.AddLight(&spot);
            for (uint32_t i = 0; i < count; ++i)
            {
                auto& mesh = objects.emplace_back(std::make_unique<CullTestMesh>(Renderer::InstanceCullBounds{}));
                mesh->SetWorldLocation({float(i + 2), 0, 0});
                scene.AddPrimitive(mesh.get());
            }

            auto flush = [&scene]
            {
                const auto start = std::chrono::steady_clock::now();
                scene.FlushPendingUpdates();
                return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
            };
            const auto addTime = flush();
            const auto& gpu = scene.GetGPUResourceInfo();
            const auto& meshes = scene.GetStaticMeshInstances();
            const auto block = meshes.TransformBlock;
            if (!block || meshes.Instances.size() != count || !gpu.DirtyFlags.IsEmpty())
            {
                throw std::runtime_error("Initial scene update did not publish a clean instance table");
            }

            auto* buffer = block->GetInstanceDataBuffer();
            const auto upload = buffer->GetTracker().GetLastAccessFence().Value;
            const auto pointBuffer = gpu.LightResourceInfo.PointLightBuffer;
            const auto spotBuffer = gpu.LightResourceInfo.SpotLightBuffer;
            const auto emptyTime = flush();
            if (pointBuffer != gpu.LightResourceInfo.PointLightBuffer)
            {
                throw std::runtime_error("Empty scene flush replaced light data");
            }

            point.SetIntensity(point.GetIntensity() + 1.0f);
            const auto lightTime = flush();
            if (pointBuffer == gpu.LightResourceInfo.PointLightBuffer || spotBuffer != gpu.LightResourceInfo.SpotLightBuffer ||
                !gpu.DirtyFlags.IsEmpty() || block != meshes.TransformBlock || buffer != block->GetInstanceDataBuffer() ||
                upload != buffer->GetTracker().GetLastAccessFence().Value)
            {
                throw std::runtime_error("Point light edit updated unrelated scene resources");
            }

            Engine::SceneView view;
            view.ViewProjectionMatrix = Core::Mat4::Identity();
            view.BuildFrustum();
            const auto instance = meshes.Instances.back();
            auto moved = std::find_if(objects.begin(), objects.end(), [&](const auto& mesh)
            {
                return mesh.get() == instance.Mesh->GetStaticMeshComponent();
            });
            if (moved == objects.end()) throw std::runtime_error("Unknown scene instance");
            (*moved)->SetWorldLocation({0, 0, 0});
            const auto moveTime = flush();
            const auto visible = scene.GatherVisiblePrimitives(view);
            if (block != meshes.TransformBlock || buffer != block->GetInstanceDataBuffer() ||
                meshes.IDs.at(instance.Mesh) != instance.InstanceID || visible.size() != 1 || visible.front() != instance.Mesh ||
                instance.Mesh->GetLocalToWorld() != (*moved)->GetComponentTransform() || scene.GetSceneBounds().Box.Min.X != -0.1f)
            {
                throw std::runtime_error("Mesh move lost its instance, transform or BVH bounds");
            }

            (*moved)->SetVisible(false);
            flush();
            if (meshes.Instances.size() != count - 1 || !scene.GatherVisiblePrimitives(view).empty())
            {
                throw std::runtime_error("Hidden mesh stayed in scene queries");
            }
            (*moved)->SetVisible(true);
            flush();
            if (meshes.Instances.size() != count || scene.GatherVisiblePrimitives(view).size() != 1)
            {
                throw std::runtime_error("Visible mesh missing after structural rebuild");
            }
            for (auto& mesh : objects)
            {
                scene.RemovePrimitive(mesh.get());
            }
            const auto removeTime = flush();
            if (meshes.TransformBlock || !meshes.Instances.empty() || !meshes.IDs.empty() || !scene.GetSceneBounds().Box.IsEmpty())
            {
                throw std::runtime_error("Scene kept removed instances");
            }
            scene.RemoveLight(&point);
            scene.RemoveLight(&spot);
            flush();
            std::cout << "SCENE_UPDATES_OK count=" << count << " flush_us add=" << addTime << " empty=" << emptyTime
                << " point=" << lightTime << " move=" << moveTime << " remove=" << removeTime << std::endl;
        }

        void VerifySceneQueries(RenderTexture& depth, const Renderer::InstanceCullBounds& occluded,
            const Renderer::InstanceCullBounds& uncovered, const Renderer::InstanceCullBounds& outside)
        {
            CullTestMesh hidden(occluded), visible(uncovered), offscreen(outside);
            Renderer::Scene scene;
            scene.AddPrimitive(&hidden);
            scene.AddPrimitive(&visible);
            scene.AddPrimitive(&offscreen);
            scene.FlushPendingUpdates();

            Engine::SceneView view;
            view.ViewProjectionMatrix = Core::Mat4::Identity();
            view.Viewport = {0, 0, static_cast<int>(depth.GetRHI()->GetDesc().Width), static_cast<int>(depth.GetRHI()->GetDesc().Height)};
            view.BuildFrustum();

            const auto frustum = Renderer::InstanceCullingManager().CullInstancesCPU(scene, view);
            const auto hybrid = Renderer::InstanceCullingManager(depth).CullInstancesCPU(scene, view);
            std::cout << "scene CPU candidates=" << frustum.size() << " hybrid visible=" << hybrid.size() << std::endl;
            if (frustum.size() != 2 || hybrid.size() != 1 || hybrid.front().Mesh->GetStaticMeshComponent() != &visible)
            {
                throw std::runtime_error("CPU/hybrid instance culling returned the wrong scene instances");
            }

            RenderGraphBuilder graph;
            auto* pyramid = graph.RegisterExternalTexture("InstanceCullingTest.ManagerDepth", &depth);
            const auto gpu = Renderer::InstanceCullingManager(graph, pyramid).CullInstancesGPU(scene, view);
            if (gpu.InstanceCount != 3 || !gpu.VisibilityFlags)
            {
                throw std::runtime_error("GPU scene culling did not produce one flag per scene instance");
            }

            auto* params = graph.AllocateParameter<InstanceCullingReadbackParameters>();
            params->Occlusion = gpu.VisibilityFlags;
            PrepareReadback(graph, params);
            graph.Execute();
            void* mapped = ReadVisibility(nullptr, gpu.VisibilityFlags).second;
            if (!mapped)
            {
                throw std::runtime_error("GPU scene culling flags could not be read back");
            }
            const auto* flags = static_cast<const uint32_t*>(mapped);
            bool bMatch = true;
            for (const auto& instance : scene.GetStaticMeshInstances().Instances)
            {
                bMatch &= flags[instance.InstanceID] == uint32_t(instance.InstanceID == hybrid.front().InstanceID);
            }
            GRHIApi->Unmap(mapped);
            if (!bMatch)
            {
                throw std::runtime_error("GPU scene flags and hybrid CPU results disagree");
            }

            scene.RemovePrimitive(&hidden);
            scene.RemovePrimitive(&visible);
            scene.RemovePrimitive(&offscreen);
            scene.FlushPendingUpdates();
            std::cout << "INSTANCE_CULLING_SCENE_QUERIES_OK" << std::endl;
        }

        void Teardown() override
        {
            GShaderMap.Clear();
            RHIPipelineStateCache::ClearAll();
            GTransientResourceAllocator.ReleaseRHI();
            ReleaseGlobalRenderResource();
            GRHIApi->Shutdown();
            delete GRHIApi;
            GRHIApi = nullptr;
        }
    };

    REGISTER_RENDER_TEST("InstanceCullingTest", InstanceCullingTest);
}
