#include "MaterialShaderParameter.h"
#include "Material.h"
#include "VirtualTexture/VirtualTexture.h"
#include "Log.h"
#include "TextureAsset.h"
#include "RenderGraphBuilder.h"
#include "RenderResource.h"
#include "RHICommandContex.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>
#include <unordered_set>

using namespace RHI;
using namespace RenderCore;

namespace Engine
{
    namespace
    {
        using TextureSet = std::array<RenderTextureSP, 5>;

        void EvaluateUniforms(const MaterialRenderProxy& proxy, MaterialUniformData& out)
        {
            const auto scalar = [&](const char* name) {
                return std::get<float>(proxy.GetParameter(name,EMaterialParameterType::Scalar)->GetValueVariant());
            };
            const auto vector = [&](const char* name) {
                return std::get<std::array<float,4>>(proxy.GetParameter(name,EMaterialParameterType::Vector)->GetValueVariant());
            };
            const auto baseColor = vector("BaseColor");
            const auto emissive = vector("EmissiveColor");
            const auto tiling = vector("UVTiling");
            const auto offset = vector("UVOffset");
            out.BaseColor = {baseColor[0],baseColor[1],baseColor[2],baseColor[3]};
            out.EmissiveColor = {emissive[0],emissive[1],emissive[2]};
            out.Opacity = scalar("Opacity");
            out.OpacityMask = scalar("OpacityMask");
            out.Metallic = scalar("Metallic");
            out.Roughness = scalar("Roughness");
            out.Specular = scalar("Specular");
            out.AmbientOcclusion = scalar("AmbientOcclusion");
            out.NormalIntensity = scalar("NormalIntensity");
            out.UVTiling = {tiling[0],tiling[1]};
            out.UVOffset = {offset[0],offset[1]};
            out.AlphaCutoff = proxy.GetBlendMode() == EBlendMode::Masked ?
                std::clamp(scalar("AlphaCutoff"), 0.0f, 1.0f) : 0.0f;
            const auto saturate = [](float value) { return std::clamp(value, 0.0f, 1.0f); };
            out.ShadingModelData = {};
            if (proxy.GetShadingModel() == EShadingModel::Subsurface)
            {
                const auto subsurface = vector("SubsurfaceColor");
                const float strength = saturate(scalar("SubsurfaceStrength"));
                out.ShadingModelData = {saturate(subsurface[0]) * strength, saturate(subsurface[1]) * strength,
                    saturate(subsurface[2]) * strength, saturate(scalar("SubsurfaceRadius"))};
            }
            else if (proxy.GetShadingModel() == EShadingModel::ClearCoat)
            {
                out.ShadingModelData = {saturate(scalar("ClearCoatStrength")), saturate(scalar("ClearCoatRoughness")), 0.0f, 0.0f};
            }
            else if (proxy.GetShadingModel() == EShadingModel::Anisotropic)
            {
                const float anisotropy = std::clamp(scalar("Anisotropy"), -1.0f, 1.0f);
                out.ShadingModelData.Z = (std::round(anisotropy * 127.0f) + 128.0f) / 255.0f;
            }
            else if (proxy.GetShadingModel() == EShadingModel::Cloth)
            {
                const auto sheen = vector("SheenColor");
                const float strength = saturate(scalar("SheenStrength"));
                out.ShadingModelData = {saturate(sheen[0]) * strength, saturate(sheen[1]) * strength, saturate(sheen[2]) * strength, 0.0f};
            }
        }

        uint32_t ResolveTextures(const MaterialRenderProxy* proxy, TextureSet& textures)
        {
            if (!GlobalWhiteTexture || !GlobalFlatNormalTexture || !GlobalSampler)
            {
                throw std::runtime_error("Material defaults are not initialized");
            }

            constexpr const char* names[] = {"BaseColor", "Opacity", "Normal", "ORM", "Emissive"};
            uint32_t mask = 0;
            for (size_t i = 0; i < textures.size(); ++i)
            {
                const auto* parameter = proxy ? proxy->GetParameter(names[i], EMaterialParameterType::Texture) : nullptr;
                auto asset = parameter ? std::get<std::shared_ptr<TextureAsset>>(parameter->GetValueVariant()) : nullptr;
                auto texture = asset ? AssetResourceMgr::FindTexture(asset->GetResourceKey()) : nullptr;
                if (texture && texture->GetRHI())
                {
                    textures[i] = std::move(texture);
                    mask |= 1u << i;
                }
                else
                {
                    textures[i] = i == 2 ? GlobalFlatNormalTexture : GlobalWhiteTexture;
                }
            }
            return mask;
        }

        constexpr uint32_t TileSize = 128;
        constexpr uint32_t Border = 1;
        constexpr uint32_t Columns = 32;
        constexpr uint32_t AtlasSide = Columns * (TileSize + 2 * Border);
        constexpr const char* AtlasNames[] = {"Material.BaseColor", "Material.Opacity", "Material.Normal", "Material.ORM", "Material.Emissive"};

        struct MaterialAtlas
        {
            struct Entry
            {
                VirtualTextureHandle Handle;
                RHITexture* Resource = nullptr;
                bool bUsed = false;
            };

            VirtualTexture Texture;
            std::unordered_map<RenderTexture*, Entry> Entries;

            static bool Changed(RenderTexture* source, RHITexture* resource)
            {
                if (source->GetRHI() != resource)
                {
                    return true;
                }
                for (uint32_t mip = 0; mip < resource->GetDesc().MipLevels; ++mip)
                {
                    if (source->GetTracker().GetSubresourceAccess({mip, 0, 0}) == ERHIResourceAccess::TransferDest)
                    {
                        return true;
                    }
                }
                return false;
            }

            void Collect()
            {
                std::erase_if(Entries, [&](const auto& pair)
                {
                    const auto& entry = pair.second;
                    // Only active material slots still own their source. An unrecorded import belongs to a discarded graph.
                    if (!entry.bUsed || Texture.GetPageState({entry.Handle}) == VirtualTexturePageState::Uploading ||
                        Changed(pair.first, entry.Resource))
                    {
                        Texture.Free(entry.Handle);
                        return true;
                    }
                    return false;
                });
            }

            Core::UInt2 Resolve(RenderGraphBuilder& builder, RenderTexture* source, size_t channel)
            {
                const auto& desc = source->GetRHI()->GetDesc();
                if (source == GlobalWhiteTexture.get() || source == GlobalFlatNormalTexture.get() ||
                    desc.Usage.HasAny(ERHITextureCreateFlag::RenderTarget | ERHITextureCreateFlag::UAV | ERHITextureCreateFlag::Dynamic) ||
                    (desc.Format != ERHIFormat::R8G8B8A8_UNorm && desc.Format != ERHIFormat::B8G8R8A8_UNorm &&
                     desc.Format != ERHIFormat::R8G8B8A8_SRGB && desc.Format != ERHIFormat::B8G8R8A8_SRGB && desc.Format != ERHIFormat::R8_UNorm))
                {
                    return {};
                }

                auto it = Entries.find(source);
                if (it == Entries.end())
                {
                    if (!Texture.GetPhysicalTexture())
                    {
                        VirtualTextureDesc config;
                        config.TileSize = TileSize;
                        config.BorderSize = Border;
                        config.PhysicalTextureWidth = config.PhysicalTextureHeight = AtlasSide;
                        config.MaxVirtualPages = config.MaxAllocations = Columns * Columns;
                        config.bAllowResidentImport = true;
                        config.DebugName = AtlasNames[channel];
                        if (!Texture.Initialize(config))
                        {
                            LOG_WARN("%s atlas creation failed, using source texture", AtlasNames[channel]);
                            return {};
                        }
                    }
                    auto handle = Texture.ImportResidentTexture(builder, *source);
                    if (!handle.IsValid())
                    {
                        LOG_WARN("%s cannot import %ux%u into resident pages, using source texture", AtlasNames[channel], desc.Width, desc.Height);
                        return {};
                    }
                    it = Entries.emplace(source, Entry{handle, source->GetRHI(), true}).first;
                }
                const auto first = Texture.GetVirtualPageInfo({it->second.Handle}).PhysicalPageIndex;
                return {desc.Width | (desc.Height << 16), first | (desc.MipLevels << 16)};
            }
        };

        MaterialTextureParameters BindTextures(RenderGraphBuilder& builder, const TextureSet& textures, uint32_t mask)
        {
            const auto bind = [&](const RenderTextureSP& texture)
            {
                const auto name = "MaterialTexture#" + std::to_string(reinterpret_cast<uintptr_t>(texture->GetRHI()));
                return builder.RegisterExternalTexture(name, texture.get());
            };
            MaterialTextureParameters result{};
            result.TextureMask = mask;
            result.BaseColorTexture = bind(textures[0]);
            result.OpacityTexture = bind(textures[1]);
            result.NormalTexture = bind(textures[2]);
            result.ORMTexture = bind(textures[3]);
            result.EmissiveTexture = bind(textures[4]);
            return result;
        }

        MaterialGPUData Pack(const MaterialRenderProxy& proxy, TextureSet& textures)
        {
            MaterialUniformData u{};
            EvaluateUniforms(proxy, u);
            MaterialGPUData data{};
            data.BaseColor = u.BaseColor;
            data.EmissiveOpacity = {u.EmissiveColor.X, u.EmissiveColor.Y, u.EmissiveColor.Z, u.Opacity};
            data.PBRData = {u.Metallic, u.Roughness, u.Specular, u.AmbientOcclusion};
            data.UVTransform = {u.UVTiling.X, u.UVTiling.Y, u.UVOffset.X, u.UVOffset.Y};
            data.SurfaceData = {u.NormalIntensity, u.OpacityMask, u.AlphaCutoff, 0};
            data.ShadingModelData = u.ShadingModelData;
            data.TextureMask = ResolveTextures(&proxy, textures);
            data.TileLayout = {TileSize | (Border << 16), Columns};
            data.ShadingModelID = static_cast<uint32_t>(proxy.GetShadingModel());
            if (IsTransparentBlend(proxy.GetBlendMode()))
            {
                const auto scalar = [&](const char* name)
                {
                    return std::get<float>(proxy.GetParameter(name, EMaterialParameterType::Scalar)->GetValueVariant());
                };
                const auto absorption = std::get<std::array<float, 4>>(
                    proxy.GetParameter("Absorption", EMaterialParameterType::Vector)->GetValueVariant());
                data.SurfaceData.W = std::clamp(scalar("IndexOfRefraction"), 1.0f, 3.0f);
                data.Transmission = proxy.GetBlendMode() == EBlendMode::Additive ? 0.0f : std::clamp(scalar("Transmission"), 0.0f, 1.0f);
                data.RefractionStrength = std::clamp(scalar("RefractionStrength"), 0.0f, 1.0f);
                data.AbsorptionThickness = {std::max(0.0f, absorption[0]), std::max(0.0f, absorption[1]),
                                            std::max(0.0f, absorption[2]), std::max(0.0f, scalar("Thickness"))};
            }
            return data;
        }

        bool Complete(RHIFence fence)
        {
            return !fence.Value || GRHIApi->GetQueue(fence.QueueType)->GetSyncPoint()->GetCurrentValue() >= fence.Value;
        }

        void WaitForAccess(RHIFence fence)
        {
            if (!Complete(fence))
            {
                GRHIApi->GetQueue(fence.QueueType)->WaitValue(fence.Value);
            }
        }

        // Separate graphs may read the same generation on independent queues.
        struct MaterialAccess
        {
            RHIFence Graphics;
            RHIFence Compute;

            bool IsComplete() const { return Complete(Graphics) && Complete(Compute); }
        };

        BEGIN_SHADER_PARAMETER_STRUCT(MaterialUploadParameters)
            RDG_BUFFER_ACCESS(Buffer, ERHIResourceAccess::TransferDest)
        END_SHADER_PARAMETER_STRUCT(MaterialUploadParameters)

        struct MaterialUpload
        {
            std::map<MaterialID, MaterialGPUData> Records;
            std::shared_ptr<MaterialUpload> PreviousGeneration;
            uint32_t Ranges = 0;
            bool bScheduled = false;
            bool bRecorded = false;

            void Record(RHICommandListBase& cmd, RHIBuffer* buffer)
            {
                std::vector<MaterialGPUData> range;
                for (auto it = Records.begin(); it != Records.end();)
                {
                    const auto first = it->first;
                    range.clear();
                    do
                    {
                        range.push_back(it->second);
                        ++it;
                    } while (it != Records.end() && it->first == first + range.size());

                    RHIUpdateBufferRegion region;
                    region.Offset = first * sizeof(MaterialGPUData);
                    region.Size = static_cast<uint32_t>(range.size() * sizeof(MaterialGPUData));
                    GRHIApi->UpdateBuffer(cmd, buffer, range.data(), region);
                    ++Ranges;
                }
                bRecorded = true;
            }
        };

        // Only the graph arena owns RDG handles. Each buffer generation has its own upload pass.
        struct GraphBindings
        {
            RenderGraphBuilder* Builder = nullptr;
            RenderGraphBufferSRVRef View = nullptr;
            std::unordered_map<MaterialID, MaterialTextureParameters> Textures;
        };
    }

    struct MaterialShaderParameterManager::State
    {
        struct Slot
        {
            std::weak_ptr<MaterialShaderSlot> Owner;
            MaterialRevisions Revisions;
            MaterialGPUData Data{};
            TextureSet Textures;
            uint64_t LastUpload = 0;
            bool bActive = false;
        };

        std::array<MaterialAtlas, 5> Atlases;
        std::vector<Slot> Slots;
        std::vector<MaterialID> Free;
        std::vector<std::pair<MaterialID, MaterialAccess>> Pending;
        RenderBufferSP Buffer;
        std::vector<std::pair<RenderBufferSP, MaterialAccess>> OldBuffers;
        std::vector<std::pair<RenderTextureSP, MaterialAccess>> OldTextures;
        std::weak_ptr<GraphBindings> Current;
        std::shared_ptr<MaterialUpload> Upload;
        MaterialTableStats Stats;
        MaterialAccess LastAccess;
        RHIFence LastGraphicsUpload;

        State()
        {
            auto& fallback = Slots.emplace_back();
            fallback.Data = Pack(*Material().GetRenderProxyShared(), fallback.Textures);
            fallback.bActive = true;
        }

        void Collect()
        {
            const auto retired = [](const auto& entry)
            {
                return entry.second.IsComplete() && Complete(entry.first->GetTracker().GetLastAccessFence());
            };
            std::erase_if(OldTextures, retired);
            std::erase_if(OldBuffers, retired);

            for (auto& atlas : Atlases)
            {
                for (auto& [texture, entry] : atlas.Entries)
                {
                    entry.bUsed = false;
                }
            }
            for (MaterialID id = 1; id < Slots.size(); ++id)
            {
                auto& slot = Slots[id];
                if (slot.bActive && slot.Owner.expired())
                {
                    slot.bActive = false;
                    Pending.emplace_back(id, LastAccess);
                    if (Upload)
                    {
                        Upload->Records.erase(id);
                        if (Upload->Records.empty())
                        {
                            Upload.reset();
                        }
                    }
                }
                if (slot.bActive && slot.Data.TextureMask)
                {
                    for (size_t i = 0; i < Atlases.size(); ++i)
                    {
                        if (!(slot.Data.TextureMask & (1u << i)))
                        {
                            continue;
                        }
                        auto& entries = Atlases[i].Entries;
                        if (auto it = entries.find(slot.Textures[i].get()); it != entries.end())
                        {
                            it->second.bUsed = true;
                        }
                    }
                }
            }
            for (auto& atlas : Atlases)
            {
                atlas.Collect();
            }
            std::erase_if(Pending, [&](const auto& entry)
            {
                if (!entry.second.IsComplete())
                {
                    return false;
                }
                for (auto& texture : Slots[entry.first].Textures)
                {
                    if (!Complete(texture->GetTracker().GetLastAccessFence()))
                    {
                        OldTextures.emplace_back(std::move(texture), LastAccess);
                    }
                }
                Slots[entry.first] = {};
                Free.push_back(entry.first);
                return true;
            });
        }

        std::shared_ptr<GraphBindings> Begin(RenderGraphBuilder& builder)
        {
            auto graph = Current.lock();
            if (graph && graph->Builder == &builder)
            {
                return graph;
            }

            if (Buffer)
            {
                const auto fence = Buffer->GetTracker().GetLastAccessFence();
                if (fence.QueueType == EQueueType::Compute)
                {
                    LastAccess.Compute = fence;
                }
                else
                {
                    LastAccess.Graphics = fence;
                    if (Upload && Upload->bRecorded)
                    {
                        LastGraphicsUpload = fence;
                    }
                }
            }
            // A graph discarded before execution must leave its dirty slots pending.
            if (Upload && Upload->bRecorded)
            {
                for (const auto& [id, data] : Upload->Records)
                {
                    Slots[id].LastUpload = Stats.GraphNumber;
                }
                Upload.reset();
            }
            if (Upload)
            {
                Upload->bScheduled = false;
                Upload->PreviousGeneration.reset();
            }
            Collect();
            ++Stats.GraphNumber;
            auto* owner = builder.AllocateParameter<std::shared_ptr<GraphBindings>>();
            *owner = std::make_shared<GraphBindings>();
            (*owner)->Builder = &builder;
            Current = *owner;
            return *owner;
        }

        void Queue(MaterialID id)
        {
            if (!Upload)
            {
                Upload = std::make_shared<MaterialUpload>();
            }
            Upload->Records.insert_or_assign(id, Slots[id].Data);
        }

        MaterialTextureParameters BindSlot(MaterialID id, RenderGraphBuilder& builder, EQueueType reader)
        {
            auto& slot = Slots[id];
            auto data = slot.Data;
            Core::UInt2* addresses[] = {&data.BaseColorAddress, &data.OpacityAddress, &data.NormalAddress, &data.ORMAddress, &data.EmissiveAddress};
            MaterialTextureParameters result{};
            result.TextureMask = data.TextureMask;
            RenderGraphTextureRef* bindings[] = {&result.BaseColorTexture, &result.OpacityTexture, &result.NormalTexture,
                                                 &result.ORMTexture, &result.EmissiveTexture};
            for (size_t i = 0; i < Atlases.size(); ++i)
            {
                auto* source = slot.Textures[i].get();
                *addresses[i] = (data.TextureMask & (1u << i)) ? Atlases[i].Resolve(builder, source, i) : Core::UInt2{};
                if (addresses[i]->Y)
                {
                    *bindings[i] = Atlases[i].Texture.BindResidentTexture(builder, reader);
                }
                else
                {
                    *bindings[i] = builder.RegisterExternalTexture("MaterialTexture#" + std::to_string(reinterpret_cast<uintptr_t>(source->GetRHI())), source);
                }
            }
            if (std::memcmp(&slot.Data, &data, sizeof(data)) != 0)
            {
                slot.Data = data;
                if (!Upload || !Upload->bScheduled || id < Stats.Capacity)
                {
                    Queue(id);
                }
            }
            return result;
        }

        void Grow(GraphBindings& graph)
        {
            uint32_t capacity = Stats.Capacity ? Stats.Capacity : 64;
            while (capacity < Slots.size())
            {
                capacity *= 2;
            }
            RHIBufferDesc desc;
            desc.Stride = sizeof(MaterialGPUData);
            desc.Size = uint64_t(capacity) * desc.Stride;
            desc.Usage = ERHIBufferUsageFlag::Structured | ERHIBufferUsageFlag::ShaderResource |
                         ERHIBufferUsageFlag::TransferDst | ERHIBufferUsageFlag::TransferSrc;
            desc.DebugName = "MaterialTable";
            auto next = std::make_shared<RenderBuffer>(desc);
            next->InitRHIResource();
            if (Buffer)
            {
                OldBuffers.emplace_back(std::move(Buffer), LastAccess);
                ++Stats.ResizeCount;
            }
            Buffer = std::move(next);
            Stats.Capacity = capacity;
            graph.View = nullptr;
            auto previous = std::move(Upload);
            for (MaterialID id = 0; id < Slots.size(); ++id)
            {
                if (Slots[id].bActive)
                {
                    Queue(id);
                }
            }
            if (previous && previous->bScheduled)
            {
                Upload->PreviousGeneration = std::move(previous);
            }
        }
    };

    MaterialShaderParameterManager& MaterialShaderParameterManager::Get()
    {
        static MaterialShaderParameterManager manager;
        return manager;
    }

    MaterialShaderParameterManager::MaterialShaderParameterManager() = default;
    MaterialShaderParameterManager::~MaterialShaderParameterManager() = default;

    void MaterialShaderParameterManager::Release()
    {
        if (!m_State)
        {
            return;
        }
        WaitForAccess(m_State->LastAccess.Graphics);
        WaitForAccess(m_State->LastAccess.Compute);
        if (m_State->Buffer)
        {
            WaitForAccess(m_State->Buffer->GetTracker().GetLastAccessFence());
        }
        for (const auto& [buffer, access] : m_State->OldBuffers)
        {
            WaitForAccess(buffer->GetTracker().GetLastAccessFence());
        }
        for (const auto& [texture, access] : m_State->OldTextures)
        {
            WaitForAccess(texture->GetTracker().GetLastAccessFence());
        }
        for (const auto& atlas : m_State->Atlases)
        {
            if (auto* texture = atlas.Texture.GetPhysicalTexture())
            {
                WaitForAccess(texture->GetTracker().GetLastAccessFence());
            }
        }
        m_State.reset();
    }

    MaterialID MaterialShaderParameterManager::RegisterMaterial(const MaterialRenderProxy* proxy, RenderGraphBuilder& builder)
    {
        if (!m_State)
        {
            m_State = std::make_unique<State>();
        }
        auto& state = *m_State;
        auto graph = state.Begin(builder);
        if (!proxy)
        {
            return 0;
        }
        const auto& owner = proxy->m_ShaderSlot;
        auto& id = owner->ID;
        const bool existing = id && id < state.Slots.size() && state.Slots[id].Owner.lock() == owner;
        if (existing && state.Slots[id].Revisions == proxy->GetRevisions())
        {
            return id;
        }

        TextureSet textures;
        const auto data = Pack(*proxy, textures);
        if (!existing)
        {
            if (state.Free.empty())
            {
                id = static_cast<MaterialID>(state.Slots.size());
                state.Slots.emplace_back();
            }
            else
            {
                id = state.Free.back();
                state.Free.pop_back();
            }
            ++state.Stats.RegisteredMaterialCount;
        }

        auto& slot = state.Slots[id];
        slot.Owner = owner;
        slot.bActive = true;
        slot.Revisions = proxy->GetRevisions();
        // The previous binding can still be referenced by a submitted draw or by this graph.
        for (size_t i = 0; i < textures.size(); ++i)
        {
            auto& previous = slot.Textures[i];
            if (previous && previous != textures[i])
            {
                state.OldTextures.emplace_back(std::move(previous), state.LastAccess);
            }
        }
        slot.Textures = std::move(textures);
        graph->Textures.erase(id);
        if (!existing || std::memcmp(&slot.Data, &data, sizeof(data)) != 0)
        {
            slot.Data = data;
            // A scheduled pass still targets the old allocation. Grow repacks all live slots before the next bind.
            if (!state.Upload || !state.Upload->bScheduled || id < state.Stats.Capacity)
            {
                state.Queue(id);
            }
        }
        return id;
    }

    RenderGraphBufferSRVRef MaterialShaderParameterManager::UpdateGPUResources(RenderGraphBuilder& builder, EQueueType reader)
    {
        if (!m_State)
        {
            m_State = std::make_unique<State>();
        }
        auto& state = *m_State;
        auto graph = state.Begin(builder);
        if (state.Stats.Capacity < state.Slots.size())
        {
            state.Grow(*graph);
        }

        if (!graph->View)
        {
            const auto name = "MaterialTable." + std::to_string(state.Stats.Capacity);
            RenderGraphBufferSRVDesc desc;
            desc.Buffer = builder.RegisterExternalBuffer(name, state.Buffer.get());
            desc.Stride = sizeof(MaterialGPUData);
            desc.NumElements = state.Stats.Capacity;
            graph->View = builder.CreateBufferSRV(name + ".SRV", desc);
        }
        if (state.Upload && !state.Upload->bScheduled)
        {
            // RDG orders queues within this graph. A write must also retire earlier compute reads.
            WaitForAccess(state.LastAccess.Compute);
            state.LastAccess.Compute = {};
            auto* params = builder.AllocateParameter<MaterialUploadParameters>();
            params->Buffer = graph->View->GetDesc().Buffer;
            builder.AddPass("UploadMaterialTable", MaterialUploadParameters::GetMetaData(), params, EPassFlag::Graphic,
                [params, upload = state.Upload](RHICommandListBase& cmd)
                {
                    upload->Record(cmd, params->Buffer->GetRHIBuffer());
                });
            state.Upload->bScheduled = true;
        }
        else if (!state.Upload && reader == EQueueType::Compute && state.LastGraphicsUpload.Value)
        {
            WaitForAccess(state.LastGraphicsUpload);
            state.LastGraphicsUpload = {};
        }
        return graph->View;
    }

    void MaterialShaderParameterManager::Bind(const MaterialRenderProxy* proxy, RenderGraphBuilder& builder,
                                              MaterialTableParameters& out, EQueueType reader)
    {
        out.MaterialID = RegisterMaterial(proxy, builder);
        auto graph = m_State->Current.lock();
        auto [it, inserted] = graph->Textures.try_emplace(out.MaterialID);
        if (inserted)
        {
            it->second = m_State->BindSlot(out.MaterialID, builder, reader);
        }
        out.MaterialBuffer = UpdateGPUResources(builder, reader);
        out.TextureData = it->second;
        out.SamplerData.LinearWrapSampler = GlobalSampler.get();
    }

    MaterialTableStats MaterialShaderParameterManager::GetStatistics() const
    {
        if (!m_State)
        {
            return {};
        }
        auto stats = m_State->Stats;
        for (auto upload = m_State->Upload; upload; upload = upload->PreviousGeneration)
        {
            if (upload->bRecorded)
            {
                stats.UploadedMaterialCount += static_cast<uint32_t>(upload->Records.size());
                stats.UploadRanges += upload->Ranges;
            }
            else if (upload == m_State->Upload)
            {
                stats.DirtyMaterialCount = static_cast<uint32_t>(upload->Records.size());
            }
        }
        std::unordered_set<RenderTexture*> textures;
        for (const auto& slot : m_State->Slots)
        {
            if (slot.bActive)
            {
                ++stats.ActiveMaterialCount;
                for (const auto& texture : slot.Textures)
                {
                    textures.insert(texture.get());
                }
            }
        }
        for (const auto& atlas : m_State->Atlases)
        {
            if (atlas.Texture.GetPhysicalTexture())
            {
                ++stats.VirtualTextureCount;
                stats.VirtualTextureEntries += static_cast<uint32_t>(atlas.Entries.size());
                stats.VirtualTextureBytes += atlas.Texture.GetStats().PhysicalTextureMemory;
            }
        }
        stats.TextureResourceCount = static_cast<uint32_t>(textures.size());
        stats.SamplerResourceCount = GlobalSampler ? 1 : 0;
        stats.PendingReleaseCount = static_cast<uint32_t>(m_State->Pending.size());
        stats.UploadedBytes = stats.UploadedMaterialCount * sizeof(MaterialGPUData);
        stats.BufferBytes = stats.Capacity * sizeof(MaterialGPUData);
        stats.UsedBytes = stats.ActiveMaterialCount * sizeof(MaterialGPUData);
        return stats;
    }

    std::vector<MaterialVirtualTextureAtlas> MaterialShaderParameterManager::GetVirtualTextureAtlases() const
    {
        std::vector<MaterialVirtualTextureAtlas> result;
        if (!m_State)
        {
            return result;
        }

        for (size_t i = 0; i < m_State->Atlases.size(); ++i)
        {
            auto& atlas = m_State->Atlases[i];
            // Resident imports record the complete mip chain together. A discarded graph leaves it uploading.
            const auto count = std::ranges::count_if(atlas.Entries, [&](const auto& pair)
            {
                return atlas.Texture.GetPageState({pair.second.Handle}) == VirtualTexturePageState::Resident;
            });
            if (count)
            {
                result.push_back({AtlasNames[i], &atlas.Texture, static_cast<uint32_t>(count), TileSize + 2 * Border});
            }
        }
        return result;
    }

    MaterialSlotInfo MaterialShaderParameterManager::Inspect(const MaterialRenderProxy* proxy) const
    {
        if (!proxy || !m_State)
        {
            return {};
        }
        const auto id = proxy->m_ShaderSlot->ID;
        if (!id || id >= m_State->Slots.size() || m_State->Slots[id].Owner.lock() != proxy->m_ShaderSlot)
        {
            return {};
        }
        const auto& slot = m_State->Slots[id];
        MaterialSlotInfo info{id, slot.Data, slot.Revisions.Parameters, slot.LastUpload};
        if (m_State->Upload && m_State->Upload->Records.contains(id))
        {
            info.bDirty = !m_State->Upload->bRecorded;
            if (!info.bDirty)
            {
                info.LastUploadGraph = m_State->Stats.GraphNumber;
            }
        }
        return info;
    }

    void BuildShaderParameters(const MaterialRenderProxy* proxy, RenderGraphBuilder& builder, MaterialTableParameters& out)
    {
        MaterialShaderParameterManager::Get().Bind(proxy, builder, out);
    }

    void BuildShaderParameters(const MaterialRenderProxy* proxy, RenderGraphBuilder& builder, MaterialShaderParameters& out)
    {
        if (!proxy)
        {
            throw std::invalid_argument("Material proxy is missing");
        }
        EvaluateUniforms(*proxy, out.UniformData);
        TextureSet textures;
        const auto mask = ResolveTextures(proxy, textures);
        out.TextureData = BindTextures(builder, textures, mask);
        out.SamplerData.LinearWrapSampler = GlobalSampler.get();
    }
}
