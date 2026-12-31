#include "TestBase.h"
#include "AssetManager.h"
#include "AssetResourceMgr.h"
#include "Camera.h"
#include "DistanceFieldMgr.h"
#include "EnvironmentLightResourceManager.h"
#include "LightComponent.h"
#include "MaterialAsset.h"
#include "MaterialShaderParameter.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphDebug.h"
#include "RenderModule.h"
#include "RenderResource.h"
#include "RHIApi.h"
#include "RHIPipelineStateCache.h"
#include "BVH.hpp"
#include "SceneInterface.h"
#include "SceneView.h"
#include "Shape.h"
#include "StaticMeshAsset.h"
#include "StaticMesh.h"
#include "PathInfo.h"
#include <filesystem>
#include "StaticMeshComponent.h"
#include "TransparencyRender.h"
#include "../Framework/Renderer/Private/Volume/AtmosphereRender.h"
#include "../Framework/Renderer/Private/Volume/WaterRender.h"
#include "../Framework/Renderer/Private/Volume/VolumeRendering.h"
#include "TextureAsset.h"
#include "Viewport.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace Test
{
    namespace
    {
        using namespace Engine;
        using namespace RenderCore;
        using namespace RHI;
        constexpr uint32_t Width = 384;
        constexpr uint32_t Height = 128;
        using Pixels = std::vector<Core::Float4>;

        class MaterialTestTarget final : public RenderTarget
        {
        public:
            MaterialTestTarget() : m_Color(MakeDesc()) { m_Color.InitRHIResource(); }
            RenderTexture* GetRenderTarget() override { return &m_Color; }

        private:
            static RHITextureDesc MakeDesc()
            {
                RHITextureDesc desc{};
                desc.Width = Width;
                desc.Height = Height;
                desc.Format = ERHIFormat::R32G32B32A32_Float;
                desc.Usage = ERHITextureCreateFlag::RenderTarget | ERHITextureCreateFlag::ShaderResource |
                    ERHITextureCreateFlag::UAV | ERHITextureCreateFlag::TransferSrc | ERHITextureCreateFlag::TransferDest;
                return desc;
            }

            RenderTexture m_Color;
        };

        void Require(bool condition, const char* message)
        {
            if (!condition)
            {
                throw std::runtime_error(message);
            }
        }

        float CenterDifference(const Pixels& a, const Pixels& b)
        {
            float difference = 0;
            for (uint32_t y = Height / 2 - 17; y < Height / 2 + 17; ++y)
            {
                for (uint32_t x = Width / 2 - 17; x < Width / 2 + 17; ++x)
                {
                    const auto index = y * Width + x;
                    const auto first = a[index], second = b[index];
                    Require(std::isfinite(first.X) && std::isfinite(first.Y) && std::isfinite(first.Z) &&
                        std::isfinite(second.X) && std::isfinite(second.Y) && std::isfinite(second.Z),
                        "Material lighting contains a non-finite RGB value");
                    difference = std::max({difference, std::abs(first.X - second.X), std::abs(first.Y - second.Y),
                        std::abs(first.Z - second.Z)});
                }
            }
            return difference;
        }

        std::shared_ptr<MaterialAsset> MakeMaterial(EShadingModel model)
        {
            auto material = std::make_unique<Material>();
            material->SetShadingModel(model);
            material->SetTwoSided(true);
            material->SetParameter("BaseColor", std::array<float, 4>{0.55f, 0.36f, 0.26f, 1.0f});
            material->SetParameter("Metallic", 0.0f);
            material->SetParameter("Roughness", 0.36f);
            return MaterialAsset::Create("", GetShadingModelName(model), std::move(material));
        }

        void SaveComparison(const Pixels& pixels, const char* path = "MaterialShadingModels.ppm")
        {
            std::ofstream file(path, std::ios::binary);
            file << "P6\n" << Width << " " << Height << "\n255\n";
            for (const auto& pixel : pixels)
            {
                for (float channel : {pixel.X, pixel.Y, pixel.Z})
                {
                    const float radiance = std::max(0.0f, channel);
                    const float display = std::pow(radiance / (1.0f + radiance), 1.0f / 2.2f);
                    file.put(static_cast<char>(uint8_t(display * 255.0f + 0.5f)));
                }
            }
        }
    }

    class MaterialSceneTestBase : public TestBase
    {
    public:
        ~MaterialSceneTestBase() override
        {
            if (m_bReady)
            {
                Teardown();
            }
        }

        void Setup() override
        {
            GRHIApi = CreateTestRHIApi();
            Require(GRHIApi->Init(), "Cannot initialize material comparison RHI");
            GDistanceFieldMgr.Initialize();
            m_Renderer = std::dynamic_pointer_cast<Renderer::RenderModule>(Core::ModuleManager::Get().GetModule("Renderer"));
            Require(bool(m_Renderer), "Material comparison requires Renderer");
            m_Renderer->StartupModule();
            m_bReady = true;
        }

        void Teardown() override
        {
            m_bReady = false;
            m_Renderer->ShutdownModule();
            RHIPipelineStateCache::ClearAll();
            AssetManager::Get().Clear();
            AssetResourceMgr::ReleaseUnused();
            GDistanceFieldMgr.Release();
            GRHIApi->Shutdown();
            delete GRHIApi;
            GRHIApi = nullptr;
        }

    protected:
        std::shared_ptr<Renderer::RenderModule> m_Renderer;

    private:
        bool m_bReady = false;
    };

    class StaticMeshImportTest final : public MaterialSceneTestBase
    {
    public:
        void Run() override
        {
            const auto dir = std::filesystem::path(Core::GetProjectDir()) / "agent_workdir/mesh-import-test";
            std::filesystem::create_directories(dir);
            const auto file = (dir / "instances.gltf").string();
            struct Vertex { float X, Y, Z; uint16_t U, V; };
            const Vertex vertices[] = {{0,0,0,0,0}, {1,0,0,65535,0}, {0,1,0,0,65535}, {1,1,0,65535,65535}};
            const uint16_t indices[] = {0,1,2, 2,1,3};
            std::ofstream data(dir / "vertices.bin", std::ios::binary);
            data.write(reinterpret_cast<const char*>(vertices), sizeof(vertices));
            data.write(reinterpret_cast<const char*>(indices), sizeof(indices));
            data.close();
            std::ofstream(file) << R"({
                "asset":{"version":"2.0"}, "buffers":[{"uri":"vertices.bin","byteLength":76}],
                "bufferViews":[{"buffer":0,"byteLength":64,"byteStride":16},{"buffer":0,"byteOffset":64,"byteLength":12}],
                "accessors":[
                    {"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
                    {"bufferView":1,"componentType":5123,"count":6,"type":"SCALAR"},
                    {"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
                    {"bufferView":0,"byteOffset":12,"componentType":5123,"normalized":true,"count":3,"type":"VEC2"}],
                "materials":[{"name":"a"},{"name":"b"}],
                "meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0},
                    {"attributes":{"POSITION":2,"TEXCOORD_0":3},"material":1}]}],
                "nodes":[{"translation":[2,0,0],"children":[1,2]},{"mesh":0},
                    {"mesh":0,"matrix":[-1,0,0,0, 0,1,0,0, 0,0,1,0, 4,0,1,1]},
                    {"mesh":0,"translation":[100,0,0]}],
                "scenes":[{"nodes":[3]},{"nodes":[0]}],"scene":1
            })";

            auto asset = AssetManager::Get().LoadSync<StaticMeshAsset>(file);
            Require(asset && asset->GetMesh() && asset->GetMesh()->GetLODCount() == 1, "Scene nodes must share LOD0");
            auto* mesh = asset->GetMesh();
            const auto& lod = mesh->GetLODResource(0);
            const auto& streams = lod.VertexBuffers;
            Require(lod.Sections.size() == 4 && streams.PositionBuffer.GetNumVertices() == 14 &&
                streams.NormalBuffer.GetNumVertices() == 14 && streams.UVBuffer.GetNumVertices() == 14, "Incomplete merged streams");
            Require(streams.UVBuffer.Vertices[2] == 0 && streams.UVBuffer.Vertices[10] == 1 &&
                streams.NormalBuffer.Vertices[23] == 1, "UV padding, normalized UV or mirrored normal incorrect");
            const std::vector<uint32_t> expected{0,1,2,2,1,3,4,5,6,7,9,8,9,10,8,11,13,12};
            Require(lod.IndexBuffer.Indices == expected, "Local indices, non-indexed triangles or mirror winding incorrect");
            for (int i = 0; i < 4; ++i)
            {
                const auto& section = lod.Sections[i];
                Require(section.FirstIndex == (i / 2) * 9 + (i % 2) * 6 && section.NumIndices == (i % 2 ? 3 : 6) &&
                    section.BaseVertexIndex == 0 && section.MaterialIndex == i % 2, "Incorrect section interval or material");
            }
            Require(mesh->GetBounds().Box.Min == Core::Float3(2,0,0) && mesh->GetBounds().Box.Max == Core::Float3(6,1,1),
                "Node transforms or scene selection incorrect");
            StaticMeshComponent object;
            object.SetStaticMesh(mesh);
            std::unique_ptr<SceneInterface> scene(m_Renderer->AllocateScene());
            scene->AddPrimitive(&object);
            scene->FlushPendingUpdates();
            ScenePickResult pick;
            Require(scene->Raycast({{5.25f,0.75f,2},{0,0,-1}}, 2, pick) && pick.SectionIndex == 2 && pick.MaterialIndex == 0,
                "Picking failed on the mirrored instance");
            scene->RemovePrimitive(&object);
            scene->FlushPendingUpdates();
            auto sphere = AssetManager::Get().LoadSync<StaticMeshAsset>(Core::GetProjectDir() + "/resources/glb/sphere.glb");
            Require(sphere && sphere->GetMesh() && sphere->GetMesh()->GetLODCount() == 1, "Existing sphere GLB import failed");
            std::cout << "STATIC_MESH_IMPORT_OK" << std::endl;
        }
    };
    REGISTER_RENDER_TEST("StaticMeshImportTest", StaticMeshImportTest);

    BEGIN_SHADER_PARAMETER_STRUCT(MaterialTableReadback)
        RDG_BUFFER_ACCESS(Buffer, ERHIResourceAccess::TransferSrc)
    END_SHADER_PARAMETER_STRUCT(MaterialTableReadback)

    class MaterialTableTest final : public MaterialSceneTestBase
    {
        static MaterialGPUData ReadSlot(RenderGraphBuilder& graph, const MaterialTableParameters& binding)
        {
            auto* read = graph.AllocateParameter<MaterialTableReadback>();
            read->Buffer = binding.MaterialBuffer->GetDesc().Buffer;
            graph.AddPass("MaterialTableTest.Read", MaterialTableReadback::GetMetaData(), read, EPassFlag::Graphic, [](RHICommandListBase&) {});
            graph.Execute();

            auto* queue = GRHIApi->GetQueue(EQueueType::Graphics);
            auto* context = queue->AcquireCommandContext();
            RHICommandListBase cmd(context);
            cmd.SetImmediate(true);
            cmd.Begin();
            auto* mapped = GRHIApi->MapReadBuffer(cmd, read->Buffer->GetRHIBuffer(), {});
            cmd.End();
            queue->WaitValue(queue->ExecuteContext(context));
            Require(mapped != nullptr, "Material table readback failed");
            auto data = static_cast<const MaterialGPUData*>(mapped)[binding.MaterialID];
            GRHIApi->Unmap(mapped);
            return data;
        }

    public:
        void Run() override
        {
            auto& manager = MaterialShaderParameterManager::Get();
            auto parent = MakeMaterial(EShadingModel::Lit);
            auto* material = parent->GetMaterial();
            auto first = std::make_unique<MaterialInstance>(parent);
            MaterialInstance second(parent);
            MaterialID id, other;
            constexpr int draws = 1000;
            {
                RenderGraphBuilder graph;
                auto* proxy = first->GetRenderProxy();
                MaterialShaderParameters legacy{};
                MaterialTableParameters parameters{};
                using Clock = std::chrono::steady_clock;
                const auto start = Clock::now();
                for (int i = 0; i < draws; ++i)
                {
                    BuildShaderParameters(proxy, graph, legacy);
                }
                const auto middle = Clock::now();
                for (int i = 0; i < draws; ++i)
                {
                    BuildShaderParameters(proxy, graph, parameters);
                }
                const auto end = Clock::now();
                id = parameters.MaterialID;
                Require(id && manager.GetStatistics().RegisteredMaterialCount == 1, "Shared material was registered repeatedly");
                other = manager.RegisterMaterial(second.GetRenderProxy(), graph);
                Require(other && other != id, "Instances alias the same material slot");
                manager.UpdateGPUResources(graph);
                const auto data = ReadSlot(graph, parameters);
                Require(data.PBRData.Y == legacy.UniformData.Roughness && data.BaseColor.X == legacy.UniformData.BaseColor.X, "Wrong material layout");
                const auto stats = manager.GetStatistics();
                Require(stats.UploadedMaterialCount == 3 && stats.UploadRanges == 1, "Adjacent slots did not coalesce");
                std::cout << "draws=" << draws << " legacyBuildUs=" << std::chrono::duration<double, std::micro>(middle - start).count()
                          << " tableBuildUs=" << std::chrono::duration<double, std::micro>(end - middle).count()
                          << " uniformSize=" << sizeof(MaterialUniformData) << " initialBytes=" << stats.UploadedBytes << std::endl;
            }
            {
                RenderGraphBuilder graph;
                MaterialTableParameters binding{};
                manager.Bind(first->GetRenderProxy(), graph, binding);
                Require(binding.MaterialID == id && ReadSlot(graph, binding).PBRData.Y == 0.36f, "Static data lost");
                Require(manager.GetStatistics().UploadedBytes == 0, "Static material was uploaded again");
            }
            {
                RenderGraphBuilder graph;
                MaterialTableParameters binding{};
                for (float roughness : {0.1f, 0.4f, 0.75f})
                {
                    first->SetParameter("Roughness", roughness);
                    manager.Bind(first->GetRenderProxy(), graph, binding);
                }
                Require(binding.MaterialID == id && ReadSlot(graph, binding).PBRData.Y == 0.75f, "Edited slot not updated");
                Require(manager.GetStatistics().UploadedBytes == sizeof(MaterialGPUData), "Single edit uploaded extra data");
            }
            {
                RenderGraphBuilder graph;
                material->SetParameter("Roughness", 0.6f);
                manager.RegisterMaterial(first->GetRenderProxy(), graph);
                MaterialTableParameters binding{};
                manager.Bind(second.GetRenderProxy(), graph, binding);
                Require(binding.MaterialID == other && ReadSlot(graph, binding).PBRData.Y == 0.6f, "Parent revision lost");
                Require(manager.GetStatistics().UploadedMaterialCount == 1, "Parent edit dirtied overridden field");
            }
            {
                RenderGraphBuilder graph;
                std::vector<std::unique_ptr<MaterialInstance>> many;
                const auto capacity = manager.GetStatistics().Capacity;
                second.SetParameter("Roughness", 0.3f);
                MaterialTableParameters previous{};
                manager.Bind(second.GetRenderProxy(), graph, previous);
                for (uint32_t i = 0; i < capacity; ++i)
                {
                    many.push_back(std::make_unique<MaterialInstance>(parent));
                    manager.RegisterMaterial(many.back()->GetRenderProxy(), graph);
                }
                MaterialTableParameters binding{};
                manager.Bind(first->GetRenderProxy(), graph, binding);
                Require(binding.MaterialID == id && ReadSlot(graph, binding).PBRData.Y == 0.75f, "Resize lost slot");
                const auto stats = manager.GetStatistics();
                Require(stats.Capacity > capacity && binding.MaterialBuffer != previous.MaterialBuffer, "Table did not grow");
                // Old generation writes the edited second instance and new slots up to its capacity.
                Require(stats.UploadedMaterialCount == stats.ActiveMaterialCount + capacity - other && stats.UploadRanges == 2,
                    "Unexpected upload ranges across table generations");
            }
            auto normal = TextureAsset::Create("normal", GlobalFlatNormalTexture);
            auto replacement = TextureAsset::Create("normal", GlobalWhiteTexture);
            auto unavailable = TextureAsset::Create("no-rhi", std::make_shared<RenderTexture>(RHITextureDesc{}));
            for (const auto& texture : {normal, replacement, unavailable, std::shared_ptr<TextureAsset>{}})
            {
                first->SetParameter("Normal", texture);
                RenderGraphBuilder graph;
                MaterialTableParameters binding{};
                manager.Bind(first->GetRenderProxy(), graph, binding);
                const auto data = ReadSlot(graph, binding);
                auto* expected = texture == replacement ? GlobalWhiteTexture.get() : GlobalFlatNormalTexture.get();
                Require(binding.TextureData.NormalTexture->GetRHITexture() == expected->GetRHI(), "Texture replacement failed");
                Require(data.TextureMask == (texture == normal || texture == replacement ? 4u : 0u), "Invalid texture mask");
                Require(binding.SamplerData.LinearWrapSampler == GlobalSampler.get(), "Material sampler changed");
                if (texture == replacement)
                {
                    Require(!manager.GetStatistics().UploadedBytes, "Descriptor-only change uploaded numeric data");
                }
            }
            first.reset();
            {
                RenderGraphBuilder graph;
                MaterialTableParameters binding{};
                manager.Bind(nullptr, graph, binding);
                Require(binding.MaterialID == 0 && ReadSlot(graph, binding).BaseColor.X == 1, "Default slot invalid");
                Require(manager.GetStatistics().ActiveMaterialCount == 2, "Deleted material remained active");
            }
            MaterialInstance recycled(parent);
            recycled.SetParameter("Roughness", 0.45f);
            {
                RenderGraphBuilder discarded;
                MaterialTableParameters binding{};
                manager.Bind(recycled.GetRenderProxy(), discarded, binding);
                Require(binding.MaterialID == id, "Released slot was not reused");
            }
            {
                RenderGraphBuilder graph;
                MaterialTableParameters binding{};
                manager.Bind(recycled.GetRenderProxy(), graph, binding);
                Require(binding.MaterialID == id && ReadSlot(graph, binding).PBRData.Y == 0.45f, "Discarded graph lost its dirty slot");
            }
            // Distinct assets with identical display names must share bindings, never the logical page range.
            const auto makeTexture = [](uint8_t red)
            {
                RHITextureDesc desc;
                desc.Format = ERHIFormat::R8G8B8A8_UNorm;
                desc.Usage = ERHITextureCreateFlag::ShaderResource | ERHITextureCreateFlag::TransferDest;
                auto texture = std::make_shared<RenderTexture>(desc);
                texture->InitRHIResource();
                const uint8_t pixel[] = {red, 128, 255, 255};
                texture->UploadData(pixel, 0, 0);
                return TextureAsset::Create("shared-name", texture);
            };
            auto a = makeTexture(64);
            auto b = makeTexture(192);
            recycled.SetParameter("BaseColor", a);
            second.SetParameter("BaseColor", b);
            recycled.SetParameter("Normal", a);
            second.SetParameter("Normal", a);
            {
                RenderGraphBuilder discarded;
                MaterialTableParameters binding{};
                manager.Bind(recycled.GetRenderProxy(), discarded, binding);
                Require(manager.GetVirtualTextureAtlases().empty(), "Unrecorded imports cannot be previewed");
            }
            for (int frame = 0; frame < 3; ++frame)
            {
                if (frame == 2)
                {
                    second.SetParameter("BaseColor", a);
                }
                RenderGraphBuilder graph;
                MaterialTableParameters left{}, right{};
                manager.Bind(recycled.GetRenderProxy(), graph, left);
                manager.Bind(second.GetRenderProxy(), graph, right);
                Require(left.TextureData.BaseColorTexture == right.TextureData.BaseColorTexture &&
                    left.TextureData.NormalTexture == right.TextureData.NormalTexture &&
                    left.TextureData.NormalTexture != left.TextureData.BaseColorTexture, "Semantic atlas binding mismatch");
                const auto value = ReadSlot(graph, right);
                const auto otherValue = manager.Inspect(recycled.GetRenderProxy()).Data;
                Require(value.BaseColorAddress.Y && value.NormalAddress.Y && value.NormalAddress.Y == otherValue.NormalAddress.Y,
                    "Normal map was not shared");
                Require((value.BaseColorAddress.Y == otherValue.BaseColorAddress.Y) == (frame == 2), "Stale or aliased base color");
                const auto stats = manager.GetStatistics();
                Require(stats.VirtualTextureCount == 2 && stats.VirtualTextureEntries == 3, "Unexpected physical/logical texture count");
                const auto atlases = manager.GetVirtualTextureAtlases();
                Require(atlases.size() == 2 && std::string_view(atlases[0].Name) == "Material.BaseColor" &&
                    std::string_view(atlases[1].Name) == "Material.Normal" && atlases[0].Texture != atlases[1].Texture &&
                    atlases[0].TextureCount == 2 && atlases[1].TextureCount == 1, "Material atlas sources are not grouped by channel");
                if (frame == 1)
                {
                    Require(!stats.UploadedBytes, "Unchanged virtual texture parameters were uploaded again");
                }
            }
            {
                RenderGraphBuilder graph;
                MaterialTableParameters binding{};
                manager.Bind(second.GetRenderProxy(), graph, binding);
                Require(manager.GetStatistics().VirtualTextureEntries == 2, "Unused texture pages were not released");
                const auto atlases = manager.GetVirtualTextureAtlases();
                Require(atlases.size() == 2 && atlases.front().TextureCount == 1, "Viewer reported released material pages");
                ReadSlot(graph, binding);
            }
            std::cout << "MATERIAL_TABLE_TEST_OK" << std::endl;
        }
    };
    REGISTER_RENDER_TEST("MaterialTableTest", MaterialTableTest);

    class MaterialShadingModelTest final : public MaterialSceneTestBase
    {
    public:
        void Run() override
        {
            MaterialTestTarget target;
            const auto sphere = StaticMeshAsset::CreateShape(EBasicMeshShape::Sphere);
            const auto lit = MakeMaterial(EShadingModel::Lit);
            const auto skin = MakeMaterial(EShadingModel::Subsurface);
            const auto lacquer = MakeMaterial(EShadingModel::ClearCoat);
            const auto brushed = MakeMaterial(EShadingModel::Anisotropic);
            const auto fabric = MakeMaterial(EShadingModel::Cloth);
            StaticMeshComponent mesh;
            mesh.SetStaticMesh(sphere->GetMesh());
            mesh.SetMaterial(0, lit->GetMaterial());
            DirectionalLightComponent directional;
            directional.SetDirection({0.80f, -0.30f, -0.50f});
            directional.SetIntensity(3);
            directional.SetCastShadow(false);
            PointLightComponent point;
            point.SetWorldLocation({-2, 1, 2});
            point.SetIntensity(12);
            point.SetAttenuationRadius(8);
            point.SetCastShadow(false);
            SpotLightComponent spot;
            spot.SetWorldLocation({2, 1, 2});
            spot.SetDirection({-2, -1, -2});
            spot.SetIntensity(16);
            spot.SetAttenuationRadius(9);
            spot.SetInnerConeAngle(18);
            spot.SetOuterConeAngle(34);
            spot.SetCastShadow(false);
            SkyLightComponent sky;
            auto& environments = EnvironmentLightResourceManager::Get();
            RHITextureDesc environmentDesc{};
            environmentDesc.Width = 16;
            environmentDesc.Height = 8;
            environmentDesc.Format = ERHIFormat::R8G8B8A8_UNorm;
            environmentDesc.Usage = ERHITextureCreateFlag::ShaderResource | ERHITextureCreateFlag::TransferDest;
            auto environmentImage = std::make_shared<RenderTexture>(environmentDesc);
            environmentImage->InitRHIResource();
            std::array<std::array<uint8_t, 4>, 16 * 8> texels;
            for (uint32_t y = 0; y < 8; ++y)
            {
                for (uint32_t x = 0; x < 16; ++x)
                {
                    texels[y * 16 + x] = x < 8 ? std::array<uint8_t, 4>{224, 180, 128, 255} :
                        std::array<uint8_t, 4>{28, 40, 72, 255};
                }
            }
            environmentImage->UploadData(texels.data(), 0, 0);
            auto environmentAsset = TextureAsset::Create("ShadingModelEnvironment", environmentImage);
            environments.ApplyEnvironment(sky, environments.Build(environmentAsset));
            std::unique_ptr<SceneInterface> scene(m_Renderer->AllocateScene());
            scene->AddPrimitive(&mesh);
            for (LightComponent* light : std::array<LightComponent*, 4>{&directional, &point, &spot, &sky})
            {
                scene->AddLight(light);
            }

            Camera camera;
            camera.SetPosition({0, 0, 5});
            camera.SetTarget({0, 0, 0});
            camera.SetUp({0, 1, 0});
            camera.SetPerspective(Core::DegToRad(39.0f), float(Width) / Height, 0.1f, 40);
            SceneView view;
            view.Viewport = {0, 0, Width, Height};
            view.RenderTargetWidth = float(Width);
            view.RenderTargetHeight = float(Height);
            view.CameraWorldPos = camera.GetPosition();
            view.CameraWorldDir = {0, 0, -1};
            view.NearClip = camera.GetNearPlane();
            view.FarClip = camera.GetFarPlane();
            view.ViewMatrix = camera.GetViewMatrix();
            view.ProjectionMatrix = camera.GetProjectionMatrix();
            view.ViewProjectionMatrix = camera.GetViewProjectionMatrix();
            view.InvViewProjectionMatrix = camera.GetInverseViewProjectionMatrix();
            view.Flags = VF_EnableShadows;
            const auto render = [&]()
            {
                scene->FlushPendingUpdates();
                SceneViewFamily family;
                family.Scene = scene.get();
                family.RenderTarget = &target;
                family.AddView(view);
                family.BuildAllViews();
                m_Renderer->BeginRender(&family);
                Pixels pixels(Width * Height);
                target.GetRenderTarget()->ReadData(pixels.data(), 0, 0);
                return pixels;
            };

            const std::array<LightComponent*, 4> lights{&directional, &point, &spot, &sky};
            for (auto* light : lights)
            {
                for (auto* candidate : lights)
                {
                    candidate->SetEnabled(candidate == light);
                }
                mesh.SetMaterial(0, lit->GetMaterial());
                const auto defaultLit = render();
                mesh.SetMaterial(0, skin->GetMaterial());
                const auto wrapped = render();
                const float difference = CenterDifference(defaultLit, wrapped);
                Require(difference > 0.002f, "Subsurface had no observable effect under one of the test lights");

                auto* instance = mesh.GetOrCreateMaterialInstance(0);
                instance->SetParameter("SubsurfaceStrength", 0.0f);
                RenderGraphBuilder parametersGraph;
                MaterialShaderParameters parameters{};
                BuildShaderParameters(instance->GetRenderProxy(), parametersGraph, parameters);
                Require(parameters.UniformData.ShadingModelData.X == 0.0f, "Instance override was not bound to the material");
                const auto noStrength = render();
                instance->ResetParameter("SubsurfaceStrength", EMaterialParameterType::Scalar);
                instance->SetParameter("SubsurfaceRadius", 0.0f);
                const float overrideDifference = CenterDifference(wrapped, noStrength);
                constexpr auto center = Height / 2 * Width + Width / 2;
                std::cout << " light=" << int(light->GetLightType()) << " difference=" << difference
                    << " override=" << overrideDifference << " center=" << defaultLit[center].X
                    << "/" << wrapped[center].X << "/" << noStrength[center].X << std::endl;
                Require(overrideDifference > 0.002f, "Instance Subsurface override did not affect lighting");
                Require(CenterDifference(noStrength, render()) < 0.001f, "Zero strength and zero radius must both remove scattering");
                mesh.ResetMaterialInstance(0);
                Require(CenterDifference(wrapped, render()) < 0.001f, "Clearing instance override must restore the shared response");
                mesh.SetMaterial(0, lacquer->GetMaterial());
                auto* coat = mesh.GetOrCreateMaterialInstance(0);
                const auto coated = render();
                coat->SetParameter("ClearCoatRoughness", 0.65f);
                const auto roughCoat = render();
                coat->SetParameter("ClearCoatStrength", 0.0f);
                const auto bare = render();
                const float coatEffect = CenterDifference(coated, bare);
                const float roughnessEffect = CenterDifference(coated, roughCoat);
                Require(coatEffect > 0.001f, "Clear coat layer did not respond to strength");
                Require(roughnessEffect > 0.0002f, "Clear coat lobe did not respond to roughness");
                mesh.ResetMaterialInstance(0);
                Require(CenterDifference(coated, render()) < 0.001f, "Clearing coat overrides did not restore the material");
                std::cout << " coatEffect=" << coatEffect << " coatRoughnessEffect=" << roughnessEffect << std::endl;

                mesh.SetMaterial(0, brushed->GetMaterial());
                auto* grain = mesh.GetOrCreateMaterialInstance(0);
                grain->SetParameter("Anisotropy", 0.85f);
                const auto alongTangent = render();
                grain->SetParameter("Anisotropy", -0.85f);
                const auto alongBitangent = render();
                grain->SetParameter("Anisotropy", 0.0f);
                const auto isotropic = render();
                const float directionEffect = CenterDifference(alongTangent, alongBitangent);
                const float grainEffect = CenterDifference(isotropic, alongTangent);
                Require(directionEffect > 0.0005f && grainEffect > 0.0005f, "Anisotropy did not respond to direction or strength");
                std::cout << " anisotropyDirectionEffect=" << directionEffect << " anisotropyStrengthEffect=" << grainEffect << std::endl;

                mesh.SetMaterial(0, fabric->GetMaterial());
                auto* cloth = mesh.GetOrCreateMaterialInstance(0);
                const auto sheen = render();
                cloth->SetParameter("SheenColor", std::array<float, 4>{0.1f, 0.35f, 1.0f, 1.0f});
                const auto dyedFibers = render();
                cloth->SetParameter("SheenStrength", 0.0f);
                const auto matte = render();
                const float clothEffect = CenterDifference(sheen, matte);
                const float sheenColorEffect = CenterDifference(sheen, dyedFibers);
                Require(clothEffect > 0.001f && sheenColorEffect > 0.0005f, "Cloth did not respond to sheen color and strength");
                mesh.ResetMaterialInstance(0);
                Require(CenterDifference(sheen, render()) < 0.001f, "Clearing sheen overrides did not restore the material");
                std::cout << " clothEffect=" << clothEffect << " sheenColorEffect=" << sheenColorEffect << std::endl;
            }

            for (auto* light : lights)
            {
                light->SetEnabled(light == &directional);
            }

            auto normalDesc = environmentDesc;
            normalDesc.Width = normalDesc.Height = 1;
            auto normalImage = std::make_shared<RenderTexture>(normalDesc);
            normalImage->InitRHIResource();
            const std::array<uint8_t, 4> angledNormal{212, 128, 222, 255};
            normalImage->UploadData(angledNormal.data(), 0, 0);
            const auto normalAsset = TextureAsset::Create("AngledTestNormal", normalImage);

            const auto cube = StaticMeshAsset::CreateShape(EBasicMeshShape::Cube);
            StaticMeshComponent blocker;
            blocker.SetStaticMesh(cube->GetMesh());
            blocker.SetWorldLocation({-1.6f, 0.6f, 1.45f});
            blocker.SetWorldScale({0.85f, 0.85f, 0.85f});
            blocker.SetMaterial(0, lit->GetMaterial());
            scene->AddPrimitive(&blocker);
            for (auto model : {lit, skin, lacquer, brushed, fabric})
            {
                directional.SetCastShadow(false);
                mesh.SetMaterial(0, model->GetMaterial());
                const auto unshadowed = render();
                auto* instance = mesh.GetOrCreateMaterialInstance(0);
                instance->SetParameter("Normal", normalAsset);
                const float normalEffect = CenterDifference(unshadowed, render());
                mesh.ResetMaterialInstance(0);
                directional.SetCastShadow(true);
                const float shadowEffect = CenterDifference(unshadowed, render());
                std::cout << " model=" << GetShadingModelName(model->GetMaterial()->GetShadingModel())
                    << " normalEffect=" << normalEffect << " shadowEffect=" << shadowEffect << std::endl;
                Require(normalEffect > 0.001f, "Lit model ignored the normal texture");
                Require(shadowEffect > 0.001f, "Lit model ignored directional shadows");
            }
            directional.SetCastShadow(false);
            scene->RemovePrimitive(&blocker);
            for (auto* light : lights)
            {
                light->SetEnabled(true);
            }
            scene->RemovePrimitive(&mesh);
            std::vector<std::shared_ptr<MaterialAsset>> materials;
            std::vector<std::unique_ptr<StaticMeshComponent>> meshes;
            const auto count = uint32_t(EShadingModel::COUNT_MAX);
            for (uint32_t id = 0; id < count; ++id)
            {
                materials.push_back(MakeMaterial(static_cast<EShadingModel>(id)));
                auto& object = meshes.emplace_back(std::make_unique<StaticMeshComponent>());
                object->SetStaticMesh(sphere->GetMesh());
                object->SetWorldScale({0.75f, 0.75f, 0.75f});
                object->SetMaterial(0, materials.back()->GetMaterial());
                object->SetWorldLocation({(float(id) - 0.5f * float(count - 1)) * 1.65f, 0, 0});
                scene->AddPrimitive(object.get());
            }
            SaveComparison(render());
            for (const auto& object : meshes)
            {
                scene->RemovePrimitive(object.get());
            }
            for (auto* light : lights)
            {
                scene->RemoveLight(light);
            }
            scene->FlushPendingUpdates();
            environments.ApplyEnvironment(sky, {});
            environments.ReleaseUnused();
            std::cout << "\nMATERIAL_SHADING_MODEL_TEST_OK visibleModels=" << count << std::endl;
        }

    };

    REGISTER_RENDER_TEST("MaterialShadingModelTest", MaterialShadingModelTest);

    class LandRenderingTest final : public MaterialSceneTestBase
    {
    public:
        void Run() override
        {
            MaterialTestTarget target;
            auto cube = StaticMeshAsset::CreateShape(EBasicMeshShape::Cube);
            auto material = MakeMaterial(EShadingModel::Lit);
            StaticMeshComponent blocker;
            blocker.SetStaticMesh(cube->GetMesh());
            blocker.SetMaterial(0, material->GetMaterial());
            blocker.SetWorldLocation({2, 2, -1});
            blocker.SetWorldScale({0.65f, 0.65f, 0.65f});
            SpotLightComponent light;
            light.SetWorldLocation({4, 4, -2});
            light.SetDirection({-4, -4, 2});
            light.SetIntensity(80);
            light.SetAttenuationRadius(15);
            light.SetInnerConeAngle(20);
            light.SetOuterConeAngle(35);
            light.SetCastShadow(true);
            std::unique_ptr<SceneInterface> scene(m_Renderer->AllocateScene());
            scene->AddLight(&light);
            auto& settings = scene->GetSceneSetting();
            settings.bEnableGlobalIllumination = false;

            Camera camera;
            camera.SetPosition({0, 4, -6});
            camera.SetTarget({0, 0, 0});
            camera.SetPerspective(0.8f, float(Width) / Height, 0.1f, 30);
            const auto render = [&]
            {
                scene->FlushPendingUpdates();
                SceneView view;
                view.CameraWorldPos = camera.GetPosition();
                view.ViewMatrix = camera.GetViewMatrix();
                view.ProjectionMatrix = camera.GetProjectionMatrix();
                view.ViewProjectionMatrix = view.ProjectionMatrix * view.ViewMatrix;
                view.InvViewProjectionMatrix = Core::Inverse(view.ViewProjectionMatrix);
                view.Viewport = {0, 0, Width, Height};
                view.NearClip = 0.1f;
                view.FarClip = 30;
                view.bDepthRangeZeroToOne = true;
                SceneViewFamily family;
                family.Scene = scene.get();
                family.RenderTarget = &target;
                family.AddView(view);
                family.BuildAllViews();
                m_Renderer->BeginRender(&family);
                Pixels pixels(Width * Height);
                target.GetRenderTarget()->ReadData(pixels.data(), 0, 0);
                return pixels;
            };

            constexpr auto center = Height / 2 * Width + Width / 2;
            const auto empty = render();
            settings.bDrawGrid = true;
            const auto grid = render();
            settings.LandHeight = 0.75f;
            Require(CenterDifference(grid, render()) > 0.01f, "Grid ignored the ground height");
            settings.LandHeight = 0;
            settings.bDrawGrid = false;
            settings.bDrawLand = true;
            settings.LandBaseColor = {0.8f, 0.05f, 0.05f};
            const auto red = render();
            settings.LandBaseColor = {0.05f, 0.8f, 0.05f};
            const auto green = render();
            Require(red[center].X > green[center].X && green[center].Y > red[center].Y, "Ground material did not update");
            settings.LandMetallic = 1;
            Require(CenterDifference(green, render()) > 0.01f, "Ground ignored metallic");
            settings.LandMetallic = 0;
            settings.LandRoughness = 0.2f;
            Require(CenterDifference(green, render()) > 0.001f, "Ground ignored roughness");
            settings.LandRoughness = 0.85f;
            settings.bDrawGrid = true;
            Require(CenterDifference(green, render()) > 0.01f, "Missing grid overlay on ground");
            settings.bDrawGrid = false;
            settings.bDrawLand = false;
            Require(CenterDifference(empty, render()) < 0.001f, "Disabled ground left visible geometry");

            settings.bDrawLand = true;
            scene->AddPrimitive(&blocker);
            const auto shadow = render();
            Require(shadow[center].Y < green[center].Y * 0.8f, "Ground did not receive the cube shadow");

            // Keep both the eye and the cube below the raised plane, with the light above it.
            blocker.SetWorldLocation({0, 0, 0});
            camera.SetPosition({0, 1.5f, -6});
            settings.LandHeight = -1;
            const auto lit = render();
            settings.LandHeight = 2;
            const auto occluded = render();
            settings.bDrawLand = false;
            const auto restored = render();
            Require(occluded[center].X < lit[center].X * 0.8f, "Raised ground did not cast a shadow");
            Require(std::abs(restored[center].X - lit[center].X) < 0.001f, "Stale shadow after disabling ground");
            scene->RemovePrimitive(&blocker);
            scene->RemoveLight(&light);
            camera.SetPosition({0, 4, -6});
            settings.LandHeight = 0;
            settings.bDrawLand = true;
            PointLightComponent point;
            point.SetWorldLocation({4, 4, -2});
            point.SetIntensity(80);
            point.SetAttenuationRadius(15);
            DirectionalLightComponent sun;
            sun.SetDirection({-4, -4, 2});
            sun.SetIntensity(2);
            for (LightComponent* source : std::array<LightComponent*, 2>{&point, &sun})
            {
                source->SetCastShadow(true);
                scene->AddLight(source);
                const auto clear = render();
                blocker.SetWorldLocation({2, 2, -1});
                scene->AddPrimitive(&blocker);
                const auto blocked = render();
                const char* type = source == &point ? "point" : "directional";
                std::cout << "Ground " << type << "=" << clear[center].Y << "->" << blocked[center].Y << std::endl;
                Require(blocked[center].Y < clear[center].Y * 0.8f, "Missing point or directional ground shadow");
                scene->RemovePrimitive(&blocker);
                scene->RemoveLight(source);
                scene->FlushPendingUpdates();
            }
            std::cout << "LAND_RENDERING_TEST_OK receiver=" << green[center].Y << "->" << shadow[center].Y
                << " caster=" << lit[center].X << "->" << occluded[center].X << "->" << restored[center].X << std::endl;
        }
    };

    REGISTER_RENDER_TEST("LandRenderingTest", LandRenderingTest);

    class SceneGlobalIlluminationTest final : public MaterialSceneTestBase
    {
    public:
        void Run() override
        {
            MaterialTestTarget target;
            auto cube = StaticMeshAsset::CreateShape(EBasicMeshShape::Cube);
            auto neutral = MakeMaterial(EShadingModel::Lit);
            neutral->GetMaterial()->SetParameter("BaseColor", std::array<float, 4>{0.65f, 0.65f, 0.65f, 1.0f});
            auto red = MakeMaterial(EShadingModel::Lit);
            red->GetMaterial()->SetParameter("BaseColor", std::array<float, 4>{0.85f, 0.03f, 0.02f, 1.0f});
            StaticMeshComponent receiver;
            receiver.SetStaticMesh(cube->GetMesh());
            receiver.SetMaterial(0, neutral->GetMaterial());
            receiver.SetWorldLocation({0, 0, 1.1f});
            receiver.SetWorldScale({2, 2, 0.25f});
            StaticMeshComponent donor;
            donor.SetStaticMesh(cube->GetMesh());
            donor.SetMaterial(0, red->GetMaterial());
            donor.SetWorldLocation({-1.05f, 0, 0});
            donor.SetWorldScale({0.20f, 2, 2.2f});
            PointLightComponent light;
            light.SetWorldLocation({-0.50f, 0.35f, -0.25f});
            light.SetIntensity(8);
            light.SetAttenuationRadius(6);
            light.SetCastShadow(false);
            std::unique_ptr<SceneInterface> scene(m_Renderer->AllocateScene());
            scene->AddPrimitive(&receiver);
            scene->AddPrimitive(&donor);
            scene->AddLight(&light);
            scene->FlushPendingUpdates();

            Camera camera;
            camera.SetPosition({0, 0, -3});
            camera.SetTarget({0, 0, 1});
            camera.SetPerspective(0.72f, float(Width) / Height, 0.1f, 30);
            auto& settings = scene->GetSceneSetting();
            uint64_t frame = 0;
            using Method = EGlobalIlluminationMethod;
            const auto submit = [&](bool enabled, Method method)
            {
                settings.bEnableGlobalIllumination = enabled;
                settings.GlobalIlluminationMethod = method;
                SceneView view;
                view.CameraWorldPos = camera.GetPosition();
                view.ViewMatrix = camera.GetViewMatrix();
                view.ProjectionMatrix = camera.GetProjectionMatrix();
                view.ViewProjectionMatrix = view.ProjectionMatrix * view.ViewMatrix;
                view.InvViewProjectionMatrix = Core::Inverse(view.ViewProjectionMatrix);
                view.Viewport = {0, 0, Width, Height};
                view.bDepthRangeZeroToOne = true;
                SceneViewFamily family;
                family.Scene = scene.get();
                family.RenderTarget = &target;
                family.AddView(view);
                family.BuildAllViews();
                BeginRenderGraphCapture(++frame);
                m_Renderer->BeginRender(&family);
                return EndRenderGraphCapture();
            };
            const auto render = [&](bool enabled, Method method)
            {
                auto graph = submit(enabled, method);
                Pixels pixels(Width * Height);
                target.GetRenderTarget()->ReadData(pixels.data(), 0, 0);
                return std::pair{std::move(graph), std::move(pixels)};
            };
            const auto hasPass = [](const std::shared_ptr<const RenderGraphDebugFrame>& frame, const char* name)
            {
                return frame && std::ranges::any_of(frame->Graphs, [name](const auto& graph)
                {
                    return std::ranges::any_of(graph.Passes, [name](const auto& pass) { return pass.Name == name; });
                });
            };
            const auto [disabledGraph, disabled] = render(false, Method::ScreenSpace);
            Require(hasPass(disabledGraph, "SceneGI.CopyBaseLighting") && !hasPass(disabledGraph, "ScreenSpaceGIPass"),
                "GI disabled should display the lighting-only result");
            const auto [screenGraph, screen] = render(true, Method::ScreenSpace);
            Require(hasPass(screenGraph, "ScreenSpaceGIPass") && !hasPass(screenGraph, "ScreenProbeIntegration"),
                "ScreenSpace mode should use the legacy GI pass only");
            const auto [firstFluxGraph, firstFlux] = render(true, Method::Flux);
            Require(hasPass(firstFluxGraph, "SurfaceCacheClear") && hasPass(firstFluxGraph, "ScreenProbeIntegration") &&
                hasPass(firstFluxGraph, "SceneGI.Composite") && !hasPass(firstFluxGraph, "ScreenSpaceGIPass"),
                "Flux should capture, gather, and composite into the main scene only once");
            Require(hasPass(firstFluxGraph, "ReflectionScreenTrace") && hasPass(firstFluxGraph, "ReflectionResolve") &&
                !hasPass(screenGraph, "ReflectionResolve") && !hasPass(disabledGraph, "ReflectionResolve"),
                "Only Flux should resolve dynamic reflections on the main scene");
            for (const auto& graph : firstFluxGraph->Graphs)
            {
                Require(std::ranges::none_of(graph.Resources, [](const auto& resource)
                {
                    return resource.Name == "ScreenProbe.DebugVisualization";
                }), "Flux must not allocate a probe visualization texture");
                Require(std::ranges::none_of(graph.Passes, [](const auto& pass)
                {
                    return pass.Name.starts_with("GIViewer.") || pass.Name == "WorldRadianceCacheDebug" || pass.Name == "VoxelLightingDebug" ||
                        pass.Name == "SurfaceCacheDebug" || pass.Name == "SurfaceCacheQueryDebug" || pass.Name == "SurfaceCacheLightingDebug";
                }), "Flux must not execute GI diagnostic passes in the main scene");
            }
            const auto [stableGraph, flux] = render(true, Method::Flux);
            Require(!hasPass(stableGraph, "SurfaceCacheClear") && hasPass(stableGraph, "ScreenProbeSpatial"),
                "Flux should reuse its capture and filter the result on the next frame");
            Require(!hasPass(stableGraph, "UploadMaterialTable"), "Stable Flux scene repeated the material upload");
            const float bounce = CenterDifference(flux, disabled);
            Require(bounce > 0.001f, "Flux should contribute visible indirect lighting to the model");

            // Keep the previous submissions in flight through relighting, recapture and shutdown.
            light.SetIntensity(4);
            scene->FlushPendingUpdates();
            const auto relit = submit(true, Method::Flux);
            Require(hasPass(relit, "SurfaceCacheDirectLighting") && !hasPass(relit, "SurfaceCacheClear"),
                "Changing only the light should reuse the Flux material capture");
            light.SetIntensity(8);
            scene->FlushPendingUpdates();
            Require(hasPass(submit(true, Method::Flux), "SurfaceCacheDirectLighting"),
                "Consecutive light edits should update Flux without an intervening readback");
            donor.SetWorldLocation({-0.95f, 0, 0});
            scene->FlushPendingUpdates();
            Require(hasPass(submit(true, Method::Flux), "SurfaceCacheClear"),
                "Moving an instance should rebuild the Flux capture");
            const auto [disabledAgainGraph, disabledAgain] = render(false, Method::Flux);
            Require(hasPass(disabledAgainGraph, "SceneGI.CopyBaseLighting") && !hasPass(disabledAgainGraph, "ScreenProbeIntegration"),
                "Disabling Flux should stop scheduling its passes");
            const auto [restartedGraph, restarted] = render(true, Method::Flux);
            Require(hasPass(restartedGraph, "SurfaceCacheClear") && CenterDifference(restarted, disabledAgain) > 0.001f,
                "Re-enabling Flux should rebuild its caches and contribute indirect lighting");

            donor.SetMaterialParameter(0, "BaseColor", std::array<float, 4>{0.02f, 0.9f, 0.02f, 1.0f});
            scene->FlushPendingUpdates();
            const auto [editedGraph, edited] = render(true, Method::Flux);
            const float editDifference = CenterDifference(restarted, edited);
            Require(hasPass(editedGraph, "UploadMaterialTable") && hasPass(editedGraph, "SurfaceCacheClear") && editDifference > 0.001f,
                "Material edit should update the table, recapture Flux and change indirect light");
            // A metallic receiver has no diffuse bounce. A lit object behind the camera must appear via SDF.
            receiver.SetMaterialParameter(0, "Metallic", 1.0f);
            receiver.SetMaterialParameter(0, "Roughness", 0.05f);
            donor.SetWorldLocation({0, 0, -4});
            donor.SetWorldScale({3, 3, 0.4f});
            light.SetAttenuationRadius(10);
            scene->FlushPendingUpdates();
            const auto mirrorBase = render(false, Method::Flux).second;
            const auto mirror = render(true, Method::Flux).second;
            const auto center = Height / 2 * Width + Width / 2;
            const float offscreen = mirror[center].Y - mirrorBase[center].Y;
            Require(offscreen > 0.001f && offscreen > mirror[center].X - mirrorBase[center].X,
                "Flux should reflect the green offscreen donor on a metal surface");

            scene->RemoveLight(&light);
            scene->RemovePrimitive(&donor);
            SkyLightComponent sky;
            auto& environments = EnvironmentLightResourceManager::Get();
            RHITextureDesc desc{};
            desc.Width = 16;
            desc.Height = 8;
            desc.Format = ERHIFormat::R8G8B8A8_UNorm;
            desc.Usage = ERHITextureCreateFlag::ShaderResource | ERHITextureCreateFlag::TransferDest;
            auto image = std::make_shared<RenderTexture>(desc);
            image->InitRHIResource();
            std::array<uint32_t, 16 * 8> texels;
            texels.fill(0xff808080u);
            image->UploadData(texels.data(), 0, 0);
            auto skyAsset = TextureAsset::Create("FluxEnvironment", image);
            environments.ApplyEnvironment(sky, environments.Build(skyAsset));
            scene->AddLight(&sky);
            scene->FlushPendingUpdates();
            const auto ibl = render(false, Method::Flux).second;
            const auto reflectedSky = render(true, Method::Flux).second;
            const float skyError = CenterDifference(ibl, reflectedSky);
            Require(ibl[center].X > 0.01f && skyError < 0.005f, "Flux misses must preserve exactly one environment highlight");

            receiver.SetMaterialParameter(0, "Metallic", 0.0f);
            receiver.SetMaterialParameter(0, "Roughness", 0.95f);
            scene->FlushPendingUpdates();
            const auto [outdoorGraph, outdoor] = render(true, Method::Flux);
            size_t rayPasses = 0;
            for (const auto& graph : outdoorGraph->Graphs)
            {
                rayPasses += std::ranges::count_if(graph.Passes, [](const auto& pass) { return pass.Name == "SurfaceCacheRadiosityRays"; });
            }
            Require(rayPasses == 1, "Sky visibility and first bounce should share the Card hemisphere trace");
            std::array<StaticMeshComponent, 5> walls;
            const Core::Float3 locations[] = {{-2, 0, -1.6f}, {2, 0, -1.6f}, {0, -2, -1.6f}, {0, 2, -1.6f}, {0, 0, -4}};
            const Core::Float3 scales[] = {{0.3f, 2, 3}, {0.3f, 2, 3}, {2, 0.3f, 3}, {2, 0.3f, 3}, {2, 2, 0.3f}};
            for (size_t i = 0; i < walls.size(); ++i)
            {
                auto& wall = walls[i];
                wall.SetStaticMesh(cube->GetMesh());
                wall.SetMaterial(0, neutral->GetMaterial());
                wall.SetWorldLocation(locations[i]);
                wall.SetWorldScale(scales[i]);
                scene->AddPrimitive(&wall);
            }
            scene->FlushPendingUpdates();
            const auto closed = render(true, Method::Flux).second;
            scene->RemovePrimitive(&walls.back());
            scene->FlushPendingUpdates();
            const auto open = render(true, Method::Flux).second;
            for (size_t i = 0; i < 4; ++i)
            {
                walls[i].SetMaterialParameter(0, "BaseColor", std::array<float, 4>{0.95f, 0.02f, 0.02f, 1.0f});
            }
            scene->FlushPendingUpdates();
            const auto colored = render(true, Method::Flux).second;
            const float bleed = colored[center].X - colored[center].Y;
            std::cout << "FLUX_SKY outdoor=" << outdoor[center].X << " closed=" << closed[center].X
                << " open=" << open[center].X << " redBounce=" << bleed << std::endl;
            Require(outdoor[center].X > 0.05f && closed[center].X < outdoor[center].X * 0.25f,
                "Enclosing the receiver should block direct sky");
            Require(open[center].X > closed[center].X + 0.01f && bleed > 0.005f,
                "Opening the room should admit sky and produce colored diffuse bounce");
            scene->RemoveLight(&sky);
            scene->FlushPendingUpdates();
            const auto [darkGraph, dark] = render(true, Method::Flux);
            Require(!hasPass(darkGraph, "SurfaceCacheClear") && hasPass(darkGraph, "SurfaceCacheDirectLighting") &&
                dark[center].X < 0.001f, "Removing the environment must invalidate lighting and history without recapture");
            for (size_t i = 0; i < 4; ++i)
            {
                scene->RemovePrimitive(&walls[i]);
            }
            scene->RemovePrimitive(&receiver);
            scene->FlushPendingUpdates();

            // A convex sphere under constant sky should receive the same light near its axis
            // and diagonal, even though only the axial probe starts outside its bounding box.
            const auto sphere = StaticMeshAsset::CreateShape(EBasicMeshShape::Sphere);
            StaticMeshComponent ball;
            ball.SetStaticMesh(sphere->GetMesh());
            ball.SetMaterial(0, neutral->GetMaterial());
            ball.SetMaterialParameter(0, "Metallic", 0.0f);
            ball.SetMaterialParameter(0, "Roughness", 0.95f);
            scene->AddPrimitive(&ball);
            scene->AddLight(&sky);
            scene->FlushPendingUpdates();
            camera.SetTarget({0, 0, 0});
            const auto axial = render(true, Method::Flux).second;
            camera.SetPosition({2, 1, -2});
            const auto diagonal = render(true, Method::Flux).second;
            std::cout << "FLUX_SPHERE axial=" << axial[center].X << " diagonal=" << diagonal[center].X << std::endl;
            Require(std::abs(axial[center].X - outdoor[center].X) < 0.04f &&
                std::abs(diagonal[center].X - outdoor[center].X) < 0.04f,
                "Sky illumination must not depend on whether a surface probe starts inside the mesh bounds");
            scene->RemoveLight(&sky);
            scene->RemovePrimitive(&ball);
            scene->FlushPendingUpdates();
            environments.ApplyEnvironment(sky, {});
            environments.ReleaseUnused();
            std::cout << "SCENE_GLOBAL_ILLUMINATION_TEST_OK fluxDifference=" << bounce << " editDifference=" << editDifference
                << " offscreen=" << offscreen << " skyError=" << skyError << std::endl;
        }
    };
    REGISTER_RENDER_TEST("SceneGlobalIlluminationTest", SceneGlobalIlluminationTest);

    class SelectionHighlightTest final : public MaterialSceneTestBase
    {
    public:
        void Run() override
        {
            constexpr auto center = Height / 2 * Width + Width / 2;
            auto front = MakeMaterial(EShadingModel::Unlit);
            front->GetMaterial()->SetBlendMode(EBlendMode::Masked);
            front->GetMaterial()->SetParameter("BaseColor", std::array<float, 4>{0.4f, 0.1f, 0.2f, 1});
            RHITextureDesc maskDesc{};
            maskDesc.Width = 2;
            maskDesc.Height = 1;
            maskDesc.Format = ERHIFormat::R8G8B8A8_UNorm;
            maskDesc.Usage = ERHITextureCreateFlag::ShaderResource | ERHITextureCreateFlag::TransferDest;
            auto maskTexture = std::make_shared<RenderTexture>(maskDesc);
            maskTexture->InitRHIResource();
            const std::array<uint8_t, 8> cutoutPixels{0, 0, 0, 255, 255, 255, 255, 255};
            maskTexture->UploadData(cutoutPixels.data(), 0, 0);
            front->GetMaterial()->SetParameter("Opacity", TextureAsset::Create("SelectionTestMask", maskTexture));

            // Both objects share geometry. The mask has a hole on the left and blocks the wall on the right.
            const auto background = MakeMaterial(EShadingModel::Unlit);
            const auto plane = StaticMeshAsset::CreateShape(EBasicMeshShape::Plane);
            StaticMeshComponent wall, cutout;
            for (auto* component : {&wall, &cutout})
            {
                component->SetStaticMesh(plane->GetMesh());
                component->SetWorldRotation({90, 0, 0});
            }
            wall.SetMaterial(0, background->GetMaterial());
            wall.SetWorldScale({5, 5, 5});
            cutout.SetWorldLocation({0, 0, 2});
            cutout.SetMaterial(0, front->GetMaterial());

            Camera camera;
            camera.SetPosition({0, 0, 5});
            camera.SetTarget({0, 0, 0});
            camera.SetUp({0, 1, 0});
            camera.SetPerspective(Core::DegToRad(39.0f), float(Width) / Height, 0.1f, 40);
            SceneView view;
            view.Viewport = {0, 0, Width, Height};
            view.RenderTargetWidth = float(Width);
            view.RenderTargetHeight = float(Height);
            view.CameraWorldPos = camera.GetPosition();
            view.CameraWorldDir = {0, 0, -1};
            view.NearClip = camera.GetNearPlane();
            view.FarClip = camera.GetFarPlane();
            view.ViewMatrix = camera.GetViewMatrix();
            view.ProjectionMatrix = camera.GetProjectionMatrix();
            view.ViewProjectionMatrix = camera.GetViewProjectionMatrix();
            view.InvViewProjectionMatrix = camera.GetInverseViewProjectionMatrix();
            view.Flags = VF_EnableShadows;

            MaterialTestTarget target;
            std::unique_ptr<SceneInterface> scene(m_Renderer->AllocateScene());
            scene->AddPrimitive(&wall);
            scene->AddPrimitive(&cutout);
            auto& settings = scene->GetSceneSetting();
            settings.bEnableGlobalIllumination = false;
            const auto render = [&]()
            {
                scene->FlushPendingUpdates();
                SceneViewFamily family;
                family.Scene = scene.get();
                family.RenderTarget = &target;
                family.AddView(view);
                family.BuildAllViews();
                m_Renderer->BeginRender(&family);
                Pixels pixels(Width * Height);
                target.GetRenderTarget()->ReadData(pixels.data(), 0, 0);
                return pixels;
            };

            const auto baseline = render();
            const Core::Float3 occludedTint{0.86f, 0.74f, 0.36f};
            const auto check = [](Core::Float4 actual, Core::Float4 before, float weight, const char* label,
                Core::Float3 tint = {1, 1, 0})
            {
                std::cout << label << " actual rgb=" << actual.X << "," << actual.Y << "," << actual.Z << std::endl;
                const float keep = 1.0f - weight;
                Require(std::abs(actual.X - before.X * keep - tint.X * weight) < 0.008f &&
                    std::abs(actual.Y - before.Y * keep - tint.Y * weight) < 0.008f &&
                    std::abs(actual.Z - before.Z * keep - tint.Z * weight) < 0.008f &&
                    std::abs(actual.W - before.W) < 0.001f, label);
            };
            settings.HighlightedObject = cutout.GetSceneObjectId();
            const auto outline = render();
            check(outline[center + 35], baseline[center + 35], 0, "Outline preserves the interior");
            const auto row = outline.begin() + Height / 2 * Width;
            const auto yellow = [](const Core::Float4& pixel)
            {
                return pixel.X > 0.99f && pixel.Y > 0.99f && pixel.Z < 0.01f;
            };
            Require(std::count_if(row, row + Width, yellow) == 4, "Expected two inner outline pixels on each edge");
            settings.SelectionHighlight = ESelectionHighlight::Fill;
            const auto fill = render();
            check(fill[center - 35], baseline[center - 35], 0, "Selected mask preserves the hole");
            check(fill[center + 35], baseline[center + 35], 0.55f, "Yellow fill");
            settings.HighlightedObject = wall.GetSceneObjectId();
            const auto behind = render();
            check(behind[center + 35], baseline[center + 35], 0.18f, "Occluded wall", occludedTint);
            check(behind[center - 35], baseline[center - 35], 0.55f, "Wall through hole");
            settings.SelectionHighlight = ESelectionHighlight::Outline;
            Require(CenterDifference(baseline, render()) < 0.001f, "Occluder created an extra outline");
            settings.HighlightedObject = 0;
            Require(CenterDifference(baseline, render()) < 0.001f, "Selection remained after clearing");

            auto glass = MakeMaterial(EShadingModel::Unlit);
            glass->GetMaterial()->SetBlendMode(EBlendMode::Translucent);
            glass->GetMaterial()->SetParameter("Opacity", 0.5f);
            cutout.SetMaterial(0, glass->GetMaterial());
            const auto transparent = render();
            settings.HighlightedObject = cutout.GetSceneObjectId();
            settings.SelectionHighlight = ESelectionHighlight::Fill;
            check(render()[center], transparent[center], 0.55f, "Transparent selection after composition");

            cutout.SetWorldLocation({0, 0, -1});
            settings.SelectionHighlight = ESelectionHighlight::Outline;
            const auto dashed = render();
            const auto wallColor = baseline[center - 35];
            for (int y = 0; y < 4; ++y)
            {
                const auto start = center + y * Width;
                const auto changed = std::count_if(dashed.begin() + start, dashed.begin() + start + Width / 4,
                    [&](const Core::Float4& pixel) { return std::abs(pixel.Z - wallColor.Z) > 0.02f; });
                Require(changed == (y < 2 ? 1 : 0), "Expected a one-pixel dashed outline behind the wall");
            }
            cutout.SetVisible(false);
            const auto hidden = render();
            scene->RemovePrimitive(&cutout);
            Require(CenterDifference(hidden, render()) < 0.001f, "Hidden or removed object was highlighted");
            scene->RemovePrimitive(&wall);
            scene->FlushPendingUpdates();
            std::cout << "SELECTION_HIGHLIGHT_TEST_OK" << std::endl;
        }
    };
    REGISTER_RENDER_TEST("SelectionHighlightTest", SelectionHighlightTest);

    class MaterialTransparencyTest final : public MaterialSceneTestBase
    {
    public:
        void Run() override
        {
            constexpr auto center = Height / 2 * Width + Width / 2;
            const auto unlit = [](Core::Float3 color, EBlendMode mode, float opacity)
            {
                auto asset = MakeMaterial(EShadingModel::Unlit);
                auto* material = asset->GetMaterial();
                material->SetBlendMode(mode);
                material->SetParameter("BaseColor", std::array<float, 4>{color.X, color.Y, color.Z, 1});
                material->SetParameter("Opacity", opacity);
                return asset;
            };
            const auto nearColor = unlit({1, 0, 0}, EBlendMode::Translucent, 0.5f);
            const auto farColor = unlit({0, 0, 1}, EBlendMode::Translucent, 0.5f);
            const auto background = unlit({0.2f, 0.4f, 0.6f}, EBlendMode::Opaque, 1);
            const auto plane = StaticMeshAsset::CreateShape(EBasicMeshShape::Plane);
            StaticMeshComponent farPlane, nearPlane, wall;
            for (auto* component : {&farPlane, &nearPlane, &wall})
            {
                component->SetStaticMesh(plane->GetMesh());
                component->SetWorldRotation({90.0f, 0, 0});
            }
            nearPlane.SetMaterial(0, nearColor->GetMaterial());
            farPlane.SetMaterial(0, farColor->GetMaterial());
            wall.SetMaterial(0, background->GetMaterial());
            wall.SetWorldLocation({0, 0, -1});
            wall.SetWorldScale({5, 5, 5});
            nearPlane.SetWorldLocation({0, 0, 1});
            farPlane.SetWorldLocation({0, 0, 0});

            Camera camera;
            camera.SetPosition({0, 0, 5});
            camera.SetTarget({0, 0, 0});
            camera.SetUp({0, 1, 0});
            camera.SetPerspective(Core::DegToRad(39.0f), float(Width) / Height, 0.1f, 40);
            SceneView view;
            view.Viewport = {0, 0, Width, Height};
            view.RenderTargetWidth = float(Width);
            view.RenderTargetHeight = float(Height);
            view.CameraWorldPos = camera.GetPosition();
            view.CameraWorldDir = {0, 0, -1};
            view.NearClip = camera.GetNearPlane();
            view.FarClip = camera.GetFarPlane();
            view.ViewMatrix = camera.GetViewMatrix();
            view.ProjectionMatrix = camera.GetProjectionMatrix();
            view.ViewProjectionMatrix = camera.GetViewProjectionMatrix();
            view.InvViewProjectionMatrix = camera.GetInverseViewProjectionMatrix();
            view.Flags = VF_EnableShadows;

            MaterialTestTarget target;
            std::unique_ptr<SceneInterface> scene(m_Renderer->AllocateScene());
            scene->AddPrimitive(&wall);
            const auto render = [&]()
            {
                scene->FlushPendingUpdates();
                SceneViewFamily family;
                family.Scene = scene.get();
                family.RenderTarget = &target;
                family.AddView(view);
                family.BuildAllViews();
                m_Renderer->BeginRender(&family);
                Pixels pixels(Width * Height);
                target.GetRenderTarget()->ReadData(pixels.data(), 0, 0);
                return pixels;
            };

            const auto check = [](const Core::Float4& value, Core::Float3 expected, const char* label)
            {
                std::cout << label << " actual rgb=" << value.X << "," << value.Y << "," << value.Z << std::endl;
                Require(std::abs(value.X - expected.X) < 0.008f && std::abs(value.Y - expected.Y) < 0.008f &&
                    std::abs(value.Z - expected.Z) < 0.008f, label);
            };

            const auto baseline = render()[center];
            // The existing deferred IBL path effectively doubles an Unlit surface's color.
            check(baseline, {0.4f, 0.8f, 1.2f}, "Opaque background");

            const auto cutoutMaterial = unlit({0.4f, 0.1f, 0.2f}, EBlendMode::Masked, 1);
            RHITextureDesc maskDesc{};
            maskDesc.Width = 2;
            maskDesc.Height = 1;
            maskDesc.Format = ERHIFormat::R8G8B8A8_UNorm;
            maskDesc.Usage = ERHITextureCreateFlag::ShaderResource | ERHITextureCreateFlag::TransferDest;
            auto maskTexture = std::make_shared<RenderTexture>(maskDesc);
            maskTexture->InitRHIResource();
            const std::array<uint8_t, 8> cutoutPixels{0, 0, 0, 255, 255, 255, 255, 255};
            maskTexture->UploadData(cutoutPixels.data(), 0, 0);
            cutoutMaterial->GetMaterial()->SetParameter("Opacity", TextureAsset::Create("TransparencyTestMask", maskTexture));
            StaticMeshComponent cutout;
            cutout.SetStaticMesh(plane->GetMesh());
            cutout.SetWorldLocation({0, 0, 2});
            cutout.SetWorldRotation({90.0f, 0, 0});
            cutout.SetMaterial(0, cutoutMaterial->GetMaterial());
            scene->AddPrimitive(&cutout);
            const auto masked = render();
            check(masked[center - 35], {baseline.X, baseline.Y, baseline.Z}, "Alpha-cut hole reveals the wall");
            check(masked[center + 35], {0.8f, 0.2f, 0.4f}, "Alpha-cut solid section covers the wall");

            scene->AddPrimitive(&nearPlane);
            scene->AddPrimitive(&farPlane);
            const auto throughCutout = render();
            Require(throughCutout[center - 35].X > baseline.X, "Cutout hole wrote opaque depth");
            check(throughCutout[center + 35], {0.8f, 0.2f, 0.4f}, "Opaque cutout surface rejects transparent draws behind it");
            scene->RemovePrimitive(&cutout);
            const auto sorted = render()[center];
            check(sorted, {0.60f, 0.20f, 0.55f}, "Sort independently of registration order");
            Require(std::abs(sorted.W - baseline.W) < 0.001f, "Alpha blending modified scene alpha");
            nearPlane.SetWorldLocation({0, 0, -0.5f});
            check(render()[center], {0.35f, 0.20f, 0.80f}, "Moving mesh changes sort order");

            auto& settings = scene->GetSceneSetting();
            settings.TransparencyMethod = ETransparencyMethod::Weighted;
            nearPlane.SetWorldLocation({0, 0, 1});
            farPlane.SetWorldLocation({0, 0, 1});
            farPlane.SetWorldRotation({90.0f, 25.0f, 0.0f});
            const auto weighted = render();
            check(weighted[center], {0.475f, 0.20f, 0.675f}, "Weighted overlap accumulates color and coverage");
            scene->RemovePrimitive(&nearPlane);
            scene->RemovePrimitive(&farPlane);
            scene->FlushPendingUpdates();
            scene->AddPrimitive(&farPlane);
            scene->AddPrimitive(&nearPlane);
            Require(CenterDifference(weighted, render()) < 0.004f, "Intersecting weighted surfaces depend on draw order");
            farPlane.SetWorldRotation({90.0f, 0, 0});
            farPlane.SetWorldLocation({0, 0, 0});
            nearColor->GetMaterial()->SetBlendMode(EBlendMode::Additive);
            check(render()[center], {0.70f, 0.40f, 1.10f}, "Weighted fallback preserves additive blend");
            settings.TransparencyMethod = ETransparencyMethod::Sorted;
            nearPlane.SetWorldLocation({0, 0, -2});
            farPlane.SetWorldLocation({0, 0, -3});
            check(render()[center], {baseline.X, baseline.Y, baseline.Z}, "Opaque depth blocks both blends");

            scene->RemovePrimitive(&farPlane);
            nearPlane.SetWorldLocation({0, 0, 1});
            nearColor->GetMaterial()->SetBlendMode(EBlendMode::Translucent);
            auto* optics = nearPlane.GetOrCreateMaterialInstance(0);
            optics->SetParameter("Opacity", 1.0f);
            optics->SetParameter("Transmission", 1.0f);
            optics->SetParameter("Thickness", 1.0f);
            optics->SetParameter("IndexOfRefraction", 1.0f);
            optics->SetParameter("Absorption", std::array<float, 4>{std::log(2.0f), 0, 0, 0});
            check(render()[center], {0.20f, 0.80f, 1.20f}, "Beer-Lambert per channel");

            optics->SetParameter("IndexOfRefraction", 1.6f);
            nearPlane.SetWorldRotation({78.0f, 0.0f, 0.0f});
            farPlane.SetWorldLocation({0, 0, 0});
            scene->AddPrimitive(&farPlane);
            settings.TransparencyMethod = ETransparencyMethod::LayeredRefraction;
            check(render()[center], {0.10f, 0.40f, 1.10f}, "Layered glass transmits the previously blended surface");
            settings.TransparencyMethod = ETransparencyMethod::Sorted;
            check(render()[center], {0.20f, 0.80f, 1.20f}, "Sorted glass uses the opaque background");
            scene->RemovePrimitive(&farPlane);
            settings.TransparencyView = ETransparencyView::Refraction;
            const auto displaced = render()[center];
            optics->SetParameter("RefractionStrength", 0.0f);
            const auto centered = render()[center];
            Require(displaced.Y > 0.02f && centered.Y < 0.001f, "Refraction strength did not change projected screen displacement");
            settings.TransparencyView = ETransparencyView::SortOrder;
            Require(render()[center].X > 0.9f, "Sort order debug view did not display the nearest draw");
            settings.TransparencyView = ETransparencyView::Classification;
            Require(render()[center].Z > 0.9f, "Classification debug view did not identify Alpha");
            settings.TransparencyView = ETransparencyView::Composite;

            const auto stripeColor = unlit({0.9f, 0.14f, 0.18f}, EBlendMode::Opaque, 1);
            StaticMeshComponent stripe;
            stripe.SetStaticMesh(plane->GetMesh());
            stripe.SetWorldRotation({90.0f, 0, 0});
            stripe.SetWorldLocation({0.5f, 0, -0.5f});
            stripe.SetWorldScale({0.5f, 1, 2});
            stripe.SetMaterial(0, stripeColor->GetMaterial());
            scene->AddPrimitive(&stripe);
            nearPlane.SetWorldRotation({90.0f, 0, 0});
            optics->SetParameter("IndexOfRefraction", 1.0f);
            optics->SetParameter("Absorption", std::array<float, 4>{0, 0, 0, 0});
            optics->SetParameter("RefractionStrength", 1.0f);
            optics->SetParameter("Roughness", 0.0f);
            const auto sharp = render();
            optics->SetParameter("Roughness", 1.0f);
            const auto blurred = render();
            Require(CenterDifference(sharp, blurred) > 0.05f, "Roughness did not filter the transmitted edge");
            optics->SetParameter("Roughness", 0.0f);
            optics->SetParameter("IndexOfRefraction", 2.5f);
            nearPlane.SetWorldRotation({90.0f, 35.0f, 0.0f});
            optics->SetParameter("Thickness", 24.0f);
            optics->SetParameter("RefractionStrength", 0.0f);
            const auto unshifted = render();
            optics->SetParameter("RefractionStrength", 1.0f);
            settings.TransparencyView = ETransparencyView::Refraction;
            const auto edgeDisplacement = render();
            Require(edgeDisplacement[center].X > 0.7f, "Offscreen refraction fixture needs a large displacement");
            settings.TransparencyView = ETransparencyView::Composite;
            const auto borderFallback = render();
            check(borderFallback[center], {unshifted[center].X, unshifted[center].Y, unshifted[center].Z},
                "Offscreen refraction falls back to the unshifted pixel");
            scene->RemovePrimitive(&stripe);
            nearPlane.SetWorldRotation({78.0f, 0.0f, 0.0f});
            optics->SetParameter("Thickness", 1.0f);

            auto depthDesc = RHITextureDesc{};
            depthDesc.Width = Width;
            depthDesc.Height = Height;
            depthDesc.Format = ERHIFormat::R32G32B32A32_Float;
            depthDesc.Usage = ERHITextureCreateFlag::ShaderResource | ERHITextureCreateFlag::TransferDest;
            RenderTexture occluderDepth(depthDesc);
            occluderDepth.InitRHIResource();
            const Pixels nearDepth(Width * Height, {0.25f, 0, 0, 0});
            occluderDepth.UploadData(nearDepth.data(), 0, 0);
            view.Flags |= VF_ExternalTransparencyPass;
            view.DrawExtensions.push_back({[&](RenderGraphBuilder& graph, const SceneView& currentView,
                RenderGraphTextureRef color, RenderGraphTextureRef depth)
            {
                auto effective = graph.RegisterExternalTexture("Test.EffectiveDepth", &occluderDepth);
                Renderer::AddTransparencyPasses(graph, *scene, currentView, color, depth, effective);
            }});
            check(render()[center], {baseline.X, baseline.Y, baseline.Z}, "Effective water depth blocks farther geometry");
            view.DrawExtensions.clear();

            // Run the same ordering as Volume Viewer with actual water, aerial perspective and froxel passes.
            view.DrawExtensions.push_back({[&](RenderGraphBuilder& graph, const SceneView& currentView,
                RenderGraphTextureRef color, RenderGraphTextureRef depth)
            {
                Renderer::AtmosphereRenderSettings atmosphere{};
                atmosphere.bEnabled = true;
                Renderer::WaterRenderSettings water{};
                water.bEnabled = true;
                water.Position.Y = -0.4f;
                Renderer::VolumeRenderSettings volume{};
                volume.View = Renderer::EVolumeView::Composite;
                const auto light = Renderer::PrepareAtmosphere(graph, atmosphere, scene.get());
                const auto effective = Renderer::AddWaterPass(graph, currentView, color, depth, water, light, scene.get());
                Renderer::AddAtmospherePass(graph, currentView, color, effective, atmosphere, light);
                Renderer::AddTransparencyPasses(graph, *scene, currentView, color, depth, effective);
                Renderer::AddVolumePasses(graph, currentView, effective, color, volume, scene.get());
            }});
            const auto integrated = render();
            Require(std::isfinite(integrated[center].X) && integrated[center].X > 0, "Water/atmosphere/volume composition is invalid");
            SaveComparison(integrated, "MaterialTransparency.ppm");
            view.DrawExtensions.clear();
            view.Flags &= ~VF_ExternalTransparencyPass;

            const auto plastic = MakeMaterial(EShadingModel::Lit);
            plastic->GetMaterial()->SetBlendMode(EBlendMode::Translucent);
            plastic->GetMaterial()->SetParameter("Opacity", 0.85f);
            nearPlane.SetMaterial(0, plastic->GetMaterial());
            nearPlane.SetWorldRotation({90.0f, 0.0f, 0.0f});
            DirectionalLightComponent directional;
            directional.SetDirection({0.8f, -0.3f, -0.5f});
            directional.SetIntensity(3);
            PointLightComponent point;
            point.SetWorldLocation({-2, 1, 3});
            point.SetIntensity(8);
            point.SetAttenuationRadius(9);
            SpotLightComponent spot;
            spot.SetWorldLocation({2, 1, 3});
            spot.SetDirection({-2, -1, -2});
            spot.SetIntensity(10);
            spot.SetAttenuationRadius(9);
            SkyLightComponent sky;
            auto& environments = EnvironmentLightResourceManager::Get();
            RHITextureDesc environmentDesc{};
            environmentDesc.Width = 4;
            environmentDesc.Height = 2;
            environmentDesc.Format = ERHIFormat::R8G8B8A8_UNorm;
            environmentDesc.Usage = ERHITextureCreateFlag::ShaderResource | ERHITextureCreateFlag::TransferDest;
            auto environment = std::make_shared<RenderTexture>(environmentDesc);
            environment->InitRHIResource();
            std::array<std::array<uint8_t, 4>, 8> skyPixels;
            skyPixels.fill({156, 124, 100, 255});
            environment->UploadData(skyPixels.data(), 0, 0);
            const auto skyAsset = TextureAsset::Create("TransparencyTestSky", environment);
            environments.ApplyEnvironment(sky, environments.Build(skyAsset));
            const std::array<LightComponent*, 4> lights{&directional, &point, &spot, &sky};
            for (auto* light : lights)
            {
                light->SetEnabled(false);
                light->SetCastShadow(false);
                scene->AddLight(light);
            }
            const auto dark = render();
            for (auto* light : lights)
            {
                light->SetEnabled(true);
                const float difference = CenterDifference(dark, render());
                std::cout << "Transparent light " << int(light->GetLightType()) << " effect=" << difference << std::endl;
                Require(difference > 0.01f, "Transparent PBR surface did not respond to a scene light");
                light->SetEnabled(false);
            }

            const auto caster = StaticMeshAsset::CreateShape(EBasicMeshShape::Cube);
            StaticMeshComponent occluder;
            occluder.SetStaticMesh(caster->GetMesh());
            occluder.SetWorldLocation({1.1f, 0.55f, 2.1f});
            occluder.SetWorldScale({0.58f, 0.58f, 0.58f});
            const auto maskedCaster = unlit({0.2f, 0.4f, 0.6f}, EBlendMode::Masked, 1);
            maskedCaster->GetMaterial()->SetParameter("OpacityMask", 0.0f);
            occluder.SetMaterial(0, maskedCaster->GetMaterial());
            spot.SetEnabled(true);
            spot.SetCastShadow(true);
            const auto unshadowed = render();
            scene->AddPrimitive(&occluder);
            const float cutoutShadow = CenterDifference(unshadowed, render());
            std::cout << "Alpha-cut hole shadow difference=" << cutoutShadow << std::endl;
            Require(cutoutShadow < 0.01f, "Alpha-cut hole casts a shadow");
            occluder.SetMaterial(0, background->GetMaterial());
            const auto opaqueShadow = render();
            const float opaqueDifference = CenterDifference(unshadowed, opaqueShadow);
            std::cout << "Opaque control shadow difference=" << opaqueDifference << std::endl;
            Require(opaqueDifference > 0.01f, "Opaque control did not shadow the transparent surface");
            maskedCaster->GetMaterial()->SetParameter("OpacityMask", 1.0f);
            occluder.SetMaterial(0, maskedCaster->GetMaterial());
            const auto solid = render();
            const float solidShadow = CenterDifference(unshadowed, solid);
            std::cout << "Solid alpha-cut shadow difference=" << solidShadow << std::endl;
            Require(solidShadow > 0.01f, "Solid alpha-cut caster did not shadow the transparent surface");
            Require(CenterDifference(opaqueShadow, solid) < 0.015f, "Solid cutout and opaque caster have different shadows");
            ScenePickResult pick;
            const Core::Ray ray{{1.1f, 0.55f, 4.1f}, {0, 0, -1}};
            Require(scene->Raycast(ray, 3, pick) && pick.Component == &occluder, "Caster missing from scene picking");
            occluder.SetWorldLocation({30, 0.55f, 2.1f});
            Require(CenterDifference(unshadowed, render()) < 0.01f, "Moved caster left a stale shadow");
            Require(!scene->Raycast(ray, 3, pick), "Moved caster remained at the old position");
            occluder.SetWorldLocation({1.1f, 0.55f, 2.1f});
            Require(CenterDifference(opaqueShadow, render()) < 0.015f, "Returning caster did not restore its shadow");
            scene->RemovePrimitive(&occluder);
            Require(CenterDifference(unshadowed, render()) < 0.01f, "Removed caster left a stale shadow");
            for (auto* light : lights)
            {
                scene->RemoveLight(light);
            }
            scene->RemovePrimitive(&wall);
            scene->RemovePrimitive(&nearPlane);
            scene->FlushPendingUpdates();
            environments.ApplyEnvironment(sky, {});
            environments.ReleaseUnused();
            std::cout << "MATERIAL_TRANSPARENCY_TEST_OK" << std::endl;
        }
    };

    REGISTER_RENDER_TEST("MaterialTransparencyTest", MaterialTransparencyTest);
}
