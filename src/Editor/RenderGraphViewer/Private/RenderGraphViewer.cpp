#include "RenderGraphViewer.h"
#include "RenderGraphDebug.h"
#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <string_view>
#include <utility>

namespace Editor
{
    using namespace RenderCore;

    namespace
    {
        const char* QueueName(RHI::EQueueType queue)
        {
            return queue == RHI::EQueueType::Graphics ? "Graphics" : "Compute";
        }

        const char* ResourceTypeName(const RenderGraphDebugResource& resource)
        {
            return resource.bTexture ? "Texture" : "Buffer";
        }

        const char* OriginName(const RenderGraphDebugResource& resource)
        {
            return resource.bExternal ? "External" : "Transient";
        }

        bool Matches(std::string_view name, std::string_view filter)
        {
            return filter.empty() || std::search(name.begin(), name.end(), filter.begin(), filter.end(),
                [](unsigned char left, unsigned char right) { return std::tolower(left) == std::tolower(right); }) != name.end();
        }

        template <typename T, size_t N>
        std::string FlagNames(uint32_t flags, const std::pair<T, const char*> (&names)[N])
        {
            std::string result;
            for (const auto& [flag, name] : names)
            {
                const auto bit = static_cast<uint32_t>(flag);
                if (flags & bit)
                {
                    if (!result.empty())
                    {
                        result += " | ";
                    }
                    result += name;
                    flags &= ~bit;
                }
            }
            if (flags)
            {
                char text[16];
                std::snprintf(text, sizeof(text), "0x%X", flags);
                if (!result.empty())
                {
                    result += " | ";
                }
                result += text;
            }
            return result;
        }

        std::string AccessName(RHI::ERHIResourceAccess access)
        {
            using A = RHI::ERHIResourceAccess;
            static constexpr std::pair<A, const char*> names[]{
                {A::CPURead, "CPU read"}, {A::Present, "Present"}, {A::IndirectArgs, "Indirect"},
                {A::VertexOrIndexBuffer, "Vertex/Index"}, {A::SRV, "SRV"}, {A::TransferSrc, "Transfer source"},
                {A::ResolveSrc, "Resolve source"}, {A::DSVRead, "Depth read"}, {A::ShadingRateSource, "Shading rate"},
                {A::UAV, "UAV"}, {A::RenderTargetView, "Render target"}, {A::TransferDest, "Transfer destination"},
                {A::ResolveDst, "Resolve destination"}, {A::DSVWrite, "Depth write"},
                {A::BVHRead, "BVH read"}, {A::BVHWrite, "BVH write"}};
            auto name = FlagNames(static_cast<uint32_t>(access), names);
            return name.empty() ? "Unknown" : name;
        }

        std::string UsageName(const RenderGraphDebugResource& resource)
        {
            if (resource.bTexture)
            {
                using T = RHI::ERHITextureCreateFlag;
                static constexpr std::pair<T, const char*> names[]{
                    {T::ShaderResource, "SRV"}, {T::RenderTarget, "Render target"}, {T::DepthStencil, "Depth/stencil"},
                    {T::UAV, "UAV"}, {T::Presentable, "Presentable"}, {T::Dynamic, "Dynamic"},
                    {T::CPUReadback, "CPU readback"}, {T::Memoryless, "Memoryless"},
                    {T::TransferSrc, "Transfer source"}, {T::TransferDest, "Transfer destination"}};
                return resource.Usage ? FlagNames(resource.Usage, names) : "None";
            }
            using B = RHI::ERHIBufferUsageFlag;
            static constexpr std::pair<B, const char*> names[]{
                {B::Vertex, "Vertex"}, {B::Index, "Index"}, {B::Constant, "Constant"}, {B::Structured, "Structured"},
                {B::RawBuffer, "Raw"}, {B::Indirect, "Indirect"}, {B::Staging, "Staging"}, {B::Texel, "Texel"},
                {B::AccelerationStructureBuildInput, "AS input"}, {B::ShaderResource, "SRV"},
                {B::UnorderedAccess, "UAV"}, {B::TransferSrc, "Transfer source"}, {B::TransferDst, "Transfer destination"}};
            return resource.Usage ? FlagNames(resource.Usage, names) : "None";
        }

        const char* TextureTypeName(RHI::ERHITextureType type)
        {
            using T = RHI::ERHITextureType;
            switch (type)
            {
            case T::Texture1D: return "1D";
            case T::Texture2D: return "2D";
            case T::Texture3D: return "3D";
            case T::TextureCube: return "Cube";
            case T::Texture2DArray: return "2D array";
            case T::TextureCubeArray: return "Cube array";
            }
            return "Unavailable";
        }

        std::string HazardName(ERenderGraphDebugHazard hazard)
        {
            using H = ERenderGraphDebugHazard;
            static constexpr std::pair<H, const char*> names[]{
                {H::ReadAfterWrite, "RAW"}, {H::WriteAfterRead, "WAR"}, {H::WriteAfterWrite, "WAW"}};
            return hazard == H::None ? "None" : FlagNames(static_cast<uint32_t>(hazard), names);
        }

        std::string RangeName(const RHI::RHISubresourceRange& range, bool texture)
        {
            if (!texture)
            {
                return "Whole buffer";
            }
            if (range.IsWholeResource())
            {
                return "Whole texture";
            }
            const auto part = [](uint32_t index)
            {
                return index == RHI::RHISubresourceRange::KAllSubresources ? std::string("all") : std::to_string(index);
            };
            return "Mip " + part(range.MipIndex) + ", slice " + part(range.ArraySlice) + ", plane " + part(range.PlaneSlice);
        }

        std::string ScheduleName(const RenderGraphDebugGraph& graph, uint32_t passId)
        {
            const auto& pass = graph.Passes[passId];
            const auto order = pass.ScheduleIndex == InvalidRenderGraphDebugId ? "-" : std::to_string(pass.ScheduleIndex);
            return order + "  " + pass.Name;
        }

        std::string_view LastPassName(const RenderGraphDebugGraph& graph)
        {
            return graph.Schedule.empty() ? std::string_view{} : std::string_view(graph.Passes[graph.Schedule.back()].Name);
        }

        std::string GraphName(const RenderGraphDebugGraph& graph, size_t graphIndex)
        {
            std::string label = "Graph " + std::to_string(graphIndex + 1);
            if (const auto last = LastPassName(graph); !last.empty())
            {
                label += " | ";
                label += last;
            }
            return label;
        }

        constexpr ImU32 TextureColor = IM_COL32(100, 191, 201, 255);
        constexpr ImU32 BufferColor = IM_COL32(195, 144, 230, 255);
        constexpr ImU32 GraphicsColor = IM_COL32(98, 156, 236, 255);
        constexpr ImU32 ComputeColor = IM_COL32(239, 171, 97, 255);
        constexpr ImU32 SelectedColor = IM_COL32(255, 221, 122, 255);
        constexpr ImU32 ReadColor = IM_COL32(116, 224, 169, 255);
        constexpr ImU32 WriteColor = IM_COL32(252, 163, 108, 255);
        constexpr ImU32 ReadWriteColor = IM_COL32(248, 218, 120, 255);

        ImU32 AccessColor(ERenderGraphDebugAccessMode mode)
        {
            switch (mode)
            {
            case ERenderGraphDebugAccessMode::Read: return ReadColor;
            case ERenderGraphDebugAccessMode::Write: return WriteColor;
            case ERenderGraphDebugAccessMode::ReadWrite: return ReadWriteColor;
            default: return IM_COL32(170, 170, 170, 255);
            }
        }
    }

    RenderGraphViewer::~RenderGraphViewer()
    {
        if (m_bCapturing)
        {
            EndRenderGraphCapture();
        }
    }

    void RenderGraphViewer::Open()
    {
        m_bOpen = true;
        m_bFocusOnOpen = true;
    }

    void RenderGraphViewer::BeginFrame()
    {
        ++m_FrameIndex;
        if (m_bOpen && (m_bAutoCapture || m_bCaptureRequested))
        {
            m_bCaptureRequested = false;
            m_bCapturing = true;
            BeginRenderGraphCapture(m_FrameIndex);
        }
    }

    void RenderGraphViewer::EndFrame()
    {
        if (!std::exchange(m_bCapturing, false))
        {
            return;
        }
        auto snapshot = EndRenderGraphCapture();
        if (!snapshot || snapshot->Graphs.empty())
        {
            m_bCaptureRequested = m_bOpen;
            return;
        }
        if (m_Snapshot)
        {
            const auto& previous = m_Snapshot->Graphs[m_GraphIndex];
            const auto matchesGraph = [&](const auto& graph)
            {
                return LastPassName(graph) == LastPassName(previous) && graph.Views.size() == previous.Views.size();
            };
            if (m_GraphIndex >= snapshot->Graphs.size() || !matchesGraph(snapshot->Graphs[m_GraphIndex]))
            {
                const auto candidate = std::find_if(snapshot->Graphs.begin(), snapshot->Graphs.end(), matchesGraph);
                if (candidate == snapshot->Graphs.end() || std::find_if(candidate + 1, snapshot->Graphs.end(), matchesGraph) != snapshot->Graphs.end())
                {
                    m_GraphIndex = 0;
                    ResetSelection();
                }
                else
                {
                    m_GraphIndex = static_cast<size_t>(candidate - snapshot->Graphs.begin());
                }
            }
            const auto& current = snapshot->Graphs[m_GraphIndex];
            const auto keepSelection = [](int& id, const auto& oldItems, const auto& newItems)
            {
                if (id >= 0 && (static_cast<size_t>(id) >= newItems.size() || oldItems[id].Name != newItems[id].Name))
                {
                    id = -1;
                }
            };
            keepSelection(m_SelectedPass, previous.Passes, current.Passes);
            keepSelection(m_SelectedResource, previous.Resources, current.Resources);
        }
        m_Snapshot = std::move(snapshot);
    }

    void RenderGraphViewer::Draw()
    {
        m_bVisible = false;
        if (!m_bOpen)
        {
            return;
        }

        ImGui::SetNextWindowSize({1080, 640}, ImGuiCond_FirstUseEver);
        if (std::exchange(m_bFocusOnOpen, false))
        {
            ImGui::SetNextWindowCollapsed(false);
            ImGui::SetNextWindowFocus();
        }
        const bool expanded = ImGui::Begin("Render Graph Viewer", &m_bOpen);
        m_bVisible = m_bOpen;
        const auto position = ImGui::GetWindowPos();
        const auto size = ImGui::GetWindowSize();
        m_WindowGeometry = {position.x, position.y, size.x, size.y};
        if (expanded && m_bOpen)
        {
            if (ImGui::Button("Capture Frame"))
            {
                m_bCaptureRequested = true;
            }
            ImGui::SameLine();
            ImGui::Checkbox("Auto Capture", &m_bAutoCapture);
            ImGui::SameLine();
            ImGui::BeginDisabled(!m_Snapshot && !m_bCaptureRequested && !m_bCapturing);
            if (ImGui::Button("Clear Capture"))
            {
                if (std::exchange(m_bCapturing, false))
                {
                    EndRenderGraphCapture();
                }
                m_Snapshot.reset();
                m_bCaptureRequested = false;
                m_GraphIndex = 0;
                ResetSelection();
            }
            ImGui::EndDisabled();
            if (m_bCaptureRequested)
            {
                ImGui::SameLine();
                ImGui::TextDisabled("Waiting for the next frame");
            }

            if (m_Snapshot)
            {
                ImGui::Text("Editor frame %llu | Graphs %zu",
                    static_cast<unsigned long long>(m_Snapshot->FrameIndex), m_Snapshot->Graphs.size());
                ImGui::SetNextItemWidth(360);
                if (ImGui::BeginCombo("Graph", GraphName(m_Snapshot->Graphs[m_GraphIndex], m_GraphIndex).c_str()))
                {
                    for (size_t index = 0; index < m_Snapshot->Graphs.size(); ++index)
                    {
                        if (ImGui::Selectable(GraphName(m_Snapshot->Graphs[index], index).c_str(), m_GraphIndex == index))
                        {
                            m_GraphIndex = index;
                            ResetSelection();
                        }
                    }
                    ImGui::EndCombo();
                }
                const auto& graph = m_Snapshot->Graphs[m_GraphIndex];
                const EPage next = std::exchange(m_NextPage, EPage::None);
                if (ImGui::BeginTabBar("Render graph pages"))
                {
                    const auto tab = [this, &graph, next](EPage page, const char* label, auto draw)
                    {
                        if (ImGui::BeginTabItem(label, nullptr, page == next ? ImGuiTabItemFlags_SetSelected : 0))
                        {
                            (this->*draw)(graph);
                            ImGui::EndTabItem();
                        }
                    };
                    tab(EPage::Overview, "Overview", &RenderGraphViewer::DrawOverview);
                    tab(EPage::Passes, "Passes", &RenderGraphViewer::DrawPasses);
                    tab(EPage::Resources, "Resources", &RenderGraphViewer::DrawResources);
                    tab(EPage::Graph, "Graph", &RenderGraphViewer::DrawGraph);
                    tab(EPage::Lifetime, "Lifetime", &RenderGraphViewer::DrawLifetime);
                    tab(EPage::Barriers, "Barriers", &RenderGraphViewer::DrawBarriers);
                    ImGui::EndTabBar();
                }
            }
            else
            {
                ImGui::TextDisabled("Use Capture Frame to inspect an editor frame.");
            }
        }
        ImGui::End();

        if (!m_bOpen)
        {
            m_bAutoCapture = false;
            m_bCaptureRequested = false;
            if (std::exchange(m_bCapturing, false))
            {
                EndRenderGraphCapture();
            }
        }
    }

    bool RenderGraphViewer::HitTest(float x, float y) const
    {
        return m_bVisible && x >= m_WindowGeometry.X && y >= m_WindowGeometry.Y &&
            x < m_WindowGeometry.X + m_WindowGeometry.Width && y < m_WindowGeometry.Y + m_WindowGeometry.Height;
    }

    void RenderGraphViewer::SelectPass(uint32_t id, bool navigate)
    {
        m_SelectedPass = static_cast<int>(id);
        m_SelectedNodeType = ENodeType::Pass;
        if (navigate)
        {
            m_NextPage = EPage::Passes;
            m_PassFilter.fill(0);
            m_QueueFilter = 0;
        }
    }

    void RenderGraphViewer::SelectResource(uint32_t id, bool navigate)
    {
        m_SelectedResource = static_cast<int>(id);
        m_SelectedNodeType = ENodeType::Resource;
        if (navigate)
        {
            m_NextPage = EPage::Resources;
            m_ResourceFilter.fill(0);
            m_ResourceTypeFilter = 0;
            m_OriginFilter = 0;
        }
    }

    void RenderGraphViewer::ResetSelection()
    {
        m_SelectedPass = -1;
        m_SelectedResource = -1;
    }

    void RenderGraphViewer::DrawPassLink(const RenderGraphDebugGraph& graph, uint32_t id)
    {
        const auto label = ScheduleName(graph, id) + "##pass";
        if (ImGui::SmallButton(label.c_str()))
        {
            SelectPass(id, true);
        }
    }

    void RenderGraphViewer::DrawResourceLink(const RenderGraphDebugGraph& graph, uint32_t id)
    {
        const auto label = graph.Resources[id].Name + "##resource";
        if (ImGui::SmallButton(label.c_str()))
        {
            SelectResource(id, true);
        }
    }

    void RenderGraphViewer::DrawOverview(const RenderGraphDebugGraph& graph) const
    {
        const auto graphics = std::count_if(graph.Passes.begin(), graph.Passes.end(),
            [](const auto& pass) { return pass.Queue == RHI::EQueueType::Graphics; });
        const auto textures = std::count_if(graph.Resources.begin(), graph.Resources.end(),
            [](const auto& resource) { return resource.bTexture; });
        const auto external = std::count_if(graph.Resources.begin(), graph.Resources.end(),
            [](const auto& resource) { return resource.bExternal; });
        size_t unknownSize = 0;
        double logicalBytes = 0;
        uint32_t objectCount = 0;
        for (const auto& resource : graph.Resources)
        {
            logicalBytes += static_cast<double>(resource.LogicalBytes.value_or(0));
            if (!resource.LogicalBytes)
            {
                ++unknownSize;
            }
            if (resource.ObjectId != InvalidRenderGraphDebugId)
            {
                objectCount = std::max(objectCount, resource.ObjectId + 1);
            }
        }

        ImGui::Text("Passes %zu | Graphics %zu | Compute %zu", graph.Passes.size(),
            static_cast<size_t>(graphics), graph.Passes.size() - graphics);
        ImGui::Text("Resources %zu | Textures %zu | Buffers %zu", graph.Resources.size(),
            static_cast<size_t>(textures), graph.Resources.size() - textures);
        ImGui::Text("Transient %zu | External %zu", graph.Resources.size() - external, static_cast<size_t>(external));
        ImGui::Text("Dependencies %zu | Barriers %zu", graph.Dependencies.size(), graph.Barriers.size());
        ImGui::Text("Known logical resource size estimate %.2f MiB | Unknown size %zu",
            logicalBytes / (1024.0 * 1024.0), unknownSize);
        ImGui::Text("Distinct RHI objects in this graph %u", objectCount);
        ImGui::TextDisabled("Physical allocation bytes, GPU memory usage, pool totals and pass culling: Unavailable");

        ImGui::SeparatorText("Views");
        if (graph.Views.empty())
        {
            ImGui::TextDisabled("View metadata: Unavailable");
        }
        for (size_t index = 0; index < graph.Views.size(); ++index)
        {
            const auto& view = graph.Views[index];
            ImGui::Text("View %zu | %d x %d at (%d, %d) | Scene view frame %llu", index, view.Width, view.Height,
                view.X, view.Y, static_cast<unsigned long long>(view.FrameIndex));
        }
    }

    void RenderGraphViewer::DrawPasses(const RenderGraphDebugGraph& graph)
    {
        ImGui::SetNextItemWidth(220);
        ImGui::InputTextWithHint("##pass-search", "Search passes", m_PassFilter.data(), m_PassFilter.size());
        ImGui::SameLine();
        ImGui::SetNextItemWidth(130);
        ImGui::Combo("Queue", &m_QueueFilter, "All\0Graphics\0Compute\0");

        const float width = std::max(155.0f, ImGui::GetContentRegionAvail().x * 0.31f);
        if (ImGui::BeginChild("Pass list", {width, 0}, ImGuiChildFlags_Borders))
        {
            for (uint32_t id : graph.Schedule)
            {
                const auto& pass = graph.Passes[id];
                if (!Matches(pass.Name, m_PassFilter.data()) ||
                    (m_QueueFilter && m_QueueFilter - 1 != static_cast<int>(pass.Queue)))
                {
                    continue;
                }
                ImGui::PushID(static_cast<int>(id));
                if (ImGui::Selectable(ScheduleName(graph, id).c_str(), m_SelectedPass == static_cast<int>(id)))
                {
                    SelectPass(id, false);
                }
                ImGui::SetItemTooltip("%s", pass.Name.c_str());
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        ImGui::SameLine();
        if (ImGui::BeginChild("Pass inspector", {0, 0}, ImGuiChildFlags_Borders))
        {
            if (m_SelectedPass < 0)
            {
                ImGui::TextDisabled("Select a pass.");
            }
            else
            {
                const auto& pass = graph.Passes[m_SelectedPass];
                ImGui::TextWrapped("%s", pass.Name.c_str());
                ImGui::Text("ID %d | Schedule %u | Group %u | %s queue", m_SelectedPass,
                    pass.ScheduleIndex, pass.ScheduleGroup, QueueName(pass.Queue));
                ImGui::TextDisabled("Culling state: Unavailable");

                using Mode = ERenderGraphDebugAccessMode;
                const auto drawAccesses = [&](const char* label, Mode mode)
                {
                    ImGui::PushID(label);
                    if (ImGui::CollapsingHeader(label, ImGuiTreeNodeFlags_DefaultOpen))
                    {
                        bool found = false;
                        for (const auto accessId : pass.AccessIds)
                        {
                            const auto& access = graph.Accesses[accessId];
                            if (GetRenderGraphDebugAccessMode(access.Access) != mode)
                            {
                                continue;
                            }
                            found = true;
                            ImGui::PushID(static_cast<int>(accessId));
                            DrawResourceLink(graph, access.ResourceId);
                            ImGui::SameLine();
                            ImGui::TextWrapped("%s | %s", AccessName(access.Access).c_str(),
                                RangeName(access.Range, graph.Resources[access.ResourceId].bTexture).c_str());
                            ImGui::PopID();
                        }
                        if (!found)
                        {
                            ImGui::TextDisabled("None");
                        }
                    }
                    ImGui::PopID();
                };
                drawAccesses("Read Resources", Mode::Read);
                drawAccesses("Write Resources", Mode::Write);
                drawAccesses("Read/Write Resources", Mode::ReadWrite);
                if (std::any_of(pass.AccessIds.begin(), pass.AccessIds.end(), [&](uint32_t id)
                    { return GetRenderGraphDebugAccessMode(graph.Accesses[id].Access) == Mode::Unknown; }))
                {
                    drawAccesses("Unknown Access", Mode::Unknown);
                }

                const auto drawEdges = [&](const char* label, const auto& edges, bool predecessors)
                {
                    if (!ImGui::CollapsingHeader(label, ImGuiTreeNodeFlags_DefaultOpen))
                    {
                        return;
                    }
                    if (edges.empty())
                    {
                        ImGui::TextDisabled("None");
                    }
                    for (uint32_t edgeId : edges)
                    {
                        const auto& edge = graph.Dependencies[edgeId];
                        ImGui::PushID(static_cast<int>(edgeId));
                        DrawPassLink(graph, predecessors ? edge.FromPassId : edge.ToPassId);
                        ImGui::SameLine();
                        if (edge.ResourceId != InvalidRenderGraphDebugId)
                        {
                            DrawResourceLink(graph, edge.ResourceId);
                            ImGui::SameLine();
                            ImGui::TextWrapped("%s | %s", HazardName(edge.Hazard).c_str(),
                                RangeName(edge.Range, graph.Resources[edge.ResourceId].bTexture).c_str());
                        }
                        else
                        {
                            ImGui::TextUnformatted("Explicit ordering");
                        }
                        ImGui::PopID();
                    }
                };
                drawEdges("Dependencies", pass.PredecessorEdges, true);
                drawEdges("Dependents", pass.SuccessorEdges, false);
                if (ImGui::CollapsingHeader("Resource Barriers", ImGuiTreeNodeFlags_DefaultOpen))
                {
                    DrawBarrierTable(graph, &pass.BarrierIds, "Pass barriers");
                }
            }
        }
        ImGui::EndChild();
    }

    void RenderGraphViewer::DrawResourceFilters(const char* id)
    {
        ImGui::PushID(id);
        ImGui::SetNextItemWidth(200);
        ImGui::InputTextWithHint("##search", "Search resources", m_ResourceFilter.data(), m_ResourceFilter.size());
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120);
        ImGui::Combo("Type", &m_ResourceTypeFilter, "All\0Texture\0Buffer\0");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(125);
        ImGui::Combo("Origin", &m_OriginFilter, "All\0Transient\0External\0");
        ImGui::PopID();
    }

    bool RenderGraphViewer::MatchesResource(const RenderGraphDebugGraph& graph, uint32_t id) const
    {
        const auto& resource = graph.Resources[id];
        return Matches(resource.Name, m_ResourceFilter.data()) &&
            (!m_ResourceTypeFilter || resource.bTexture == (m_ResourceTypeFilter == 1)) &&
            (!m_OriginFilter || resource.bExternal == (m_OriginFilter == 2));
    }

    void RenderGraphViewer::DrawResources(const RenderGraphDebugGraph& graph)
    {
        DrawResourceFilters("Resource filters");
        const float width = std::max(155.0f, ImGui::GetContentRegionAvail().x * 0.31f);
        if (ImGui::BeginChild("Resource list", {width, 0}, ImGuiChildFlags_Borders))
        {
            for (uint32_t id = 0; id < graph.Resources.size(); ++id)
            {
                if (!MatchesResource(graph, id))
                {
                    continue;
                }
                ImGui::PushID(static_cast<int>(id));
                if (ImGui::Selectable(graph.Resources[id].Name.c_str(), m_SelectedResource == static_cast<int>(id)))
                {
                    SelectResource(id, false);
                }
                ImGui::SetItemTooltip("%s", graph.Resources[id].Name.c_str());
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        ImGui::SameLine();
        if (ImGui::BeginChild("Resource inspector", {0, 0}, ImGuiChildFlags_Borders))
        {
            if (m_SelectedResource < 0)
            {
                ImGui::TextDisabled("Select a resource.");
            }
            else
            {
                const auto& resource = graph.Resources[m_SelectedResource];
                ImGui::TextWrapped("%s", resource.Name.c_str());
                ImGui::Text("ID %d | %s | %s", m_SelectedResource, ResourceTypeName(resource), OriginName(resource));
                if (resource.bTexture)
                {
                    const auto format = RHI::GFormatInfoMap.find(resource.Format);
                    ImGui::Text("%s | %u x %u x %u | %s", TextureTypeName(resource.TextureType), resource.Width,
                        resource.Height, resource.Depth, format == RHI::GFormatInfoMap.end() ? "Unknown format" : format->second.Name.c_str());
                    ImGui::Text("Mips %u | Array slices %u | Samples %u", resource.MipCount, resource.ArraySize, resource.SampleCount);
                }
                else
                {
                    ImGui::Text("Stride %u bytes", resource.Stride);
                }
                ImGui::TextWrapped("Usage %s", UsageName(resource).c_str());
                if (resource.LogicalBytes)
                {
                    ImGui::Text("%s %llu bytes", resource.bTexture ? "Logical size estimate" : "Buffer size",
                        static_cast<unsigned long long>(*resource.LogicalBytes));
                }
                else
                {
                    ImGui::TextDisabled("Logical size estimate: Unavailable");
                }
                if (resource.ObjectId != InvalidRenderGraphDebugId)
                {
                    ImGui::Text("RHI object #%u in this graph", resource.ObjectId);
                    size_t aliases = 0;
                    for (const auto& other : graph.Resources)
                    {
                        if (&other != &resource && other.ObjectId == resource.ObjectId)
                        {
                            ++aliases;
                        }
                    }
                    if (aliases)
                    {
                        ImGui::Text("%zu other logical resources mapped to this object", aliases);
                        for (uint32_t id = 0; id < graph.Resources.size(); ++id)
                        {
                            if (id == static_cast<uint32_t>(m_SelectedResource) || graph.Resources[id].ObjectId != resource.ObjectId)
                                continue;
                            ImGui::PushID(static_cast<int>(id));
                            DrawResourceLink(graph, id);
                            ImGui::PopID();
                        }
                    }
                }
                else
                {
                    ImGui::TextDisabled("RHI object: Unallocated");
                }
                ImGui::TextDisabled("Native allocation and cross-frame pool reuse: Unavailable");

                ImGui::SeparatorText("Lifetime");
                if (!resource.AccessIds.empty())
                {
                    ImGui::TextUnformatted("First use");
                    ImGui::SameLine();
                    ImGui::PushID("first-use");
                    DrawPassLink(graph, graph.Accesses[resource.AccessIds.front()].PassId);
                    ImGui::PopID();
                    ImGui::TextUnformatted("Last use");
                    ImGui::SameLine();
                    ImGui::PushID("last-use");
                    DrawPassLink(graph, graph.Accesses[resource.AccessIds.back()].PassId);
                    ImGui::PopID();
                    ImGui::Text("Analysis declaration indices %u to %u", resource.AllocationBegin, resource.AllocationEnd);
                }
                else
                {
                    ImGui::TextDisabled("No analyzed use");
                }

                const auto drawUses = [&](const char* label, ERenderGraphDebugAccessMode mode)
                {
                    if (!ImGui::CollapsingHeader(label))
                    {
                        return;
                    }
                    ImGui::PushID(label);
                    uint32_t last = InvalidRenderGraphDebugId;
                    for (auto accessId : resource.AccessIds)
                    {
                        const auto& access = graph.Accesses[accessId];
                        const auto actual = GetRenderGraphDebugAccessMode(access.Access);
                        if (access.PassId == last || (actual != mode && actual != ERenderGraphDebugAccessMode::ReadWrite))
                        {
                            continue;
                        }
                        last = access.PassId;
                        ImGui::PushID(static_cast<int>(accessId));
                        DrawPassLink(graph, access.PassId);
                        ImGui::PopID();
                    }
                    if (last == InvalidRenderGraphDebugId)
                    {
                        ImGui::TextDisabled("None");
                    }
                    ImGui::PopID();
                };
                drawUses("Readers", ERenderGraphDebugAccessMode::Read);
                drawUses("Writers", ERenderGraphDebugAccessMode::Write);
                if (ImGui::CollapsingHeader("Access History", ImGuiTreeNodeFlags_DefaultOpen))
                {
                    for (auto accessId : resource.AccessIds)
                    {
                        const auto& access = graph.Accesses[accessId];
                        ImGui::PushID(static_cast<int>(accessId));
                        DrawPassLink(graph, access.PassId);
                        ImGui::SameLine();
                        ImGui::TextWrapped("%s | %s", AccessName(access.Access).c_str(), RangeName(access.Range, resource.bTexture).c_str());
                        ImGui::PopID();
                    }
                    if (resource.AccessIds.empty())
                    {
                        ImGui::TextDisabled("None");
                    }
                }
                if (ImGui::CollapsingHeader("Barrier History"))
                {
                    DrawBarrierTable(graph, &resource.BarrierIds, "Resource barriers");
                }
            }
        }
        ImGui::EndChild();
    }

    void RenderGraphViewer::DrawBarriers(const RenderGraphDebugGraph& graph)
    {
        ImGui::SetNextItemWidth(180);
        ImGui::InputTextWithHint("##barrier-pass", "Search passes", m_BarrierPassFilter.data(), m_BarrierPassFilter.size());
        ImGui::SameLine();
        ImGui::SetNextItemWidth(180);
        ImGui::InputTextWithHint("##barrier-resource", "Search resources", m_BarrierResourceFilter.data(), m_BarrierResourceFilter.size());
        ImGui::SameLine();
        ImGui::SetNextItemWidth(115);
        ImGui::Combo("Hazard", &m_HazardFilter, "All\0RAW\0WAR\0WAW\0None\0");
        ImGui::TextDisabled("RenderGraph begin barriers | Native queue ownership and backend barriers: Unavailable");
        DrawBarrierTable(graph, nullptr, "All barriers");
    }

    void RenderGraphViewer::DrawBarrierTable(const RenderGraphDebugGraph& graph,
        const std::vector<uint32_t>* subset, const char* id)
    {
        if ((subset && subset->empty()) || graph.Barriers.empty())
        {
            ImGui::TextDisabled("No barriers.");
            return;
        }
        auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
            ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
        float innerWidth = 0;
        if (!subset)
        {
            flags |= ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX;
            innerWidth = std::max(720.0f, ImGui::GetContentRegionAvail().x);
        }
        if (!ImGui::BeginTable(id, 7, flags, {0, 0}, innerWidth))
        {
            return;
        }
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 35);
        ImGui::TableSetupColumn("Pass", ImGuiTableColumnFlags_WidthStretch, 2.2f);
        ImGui::TableSetupColumn("Resource", ImGuiTableColumnFlags_WidthStretch, 2.6f);
        ImGui::TableSetupColumn("Previous", ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableSetupColumn("Current", ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableSetupColumn("Hazard", ImGuiTableColumnFlags_WidthStretch, 0.9f);
        ImGui::TableSetupColumn("Range", ImGuiTableColumnFlags_WidthStretch, 1.4f);
        if (!subset)
        {
            ImGui::TableSetupScrollFreeze(0, 1);
        }
        ImGui::TableHeadersRow();

        const auto drawRow = [&](uint32_t barrierId)
        {
            const auto& barrier = graph.Barriers[barrierId];
            const auto& pass = graph.Passes[barrier.PassId];
            const auto& resource = graph.Resources[barrier.ResourceId];
            if (!subset)
            {
                const auto hazardBits = static_cast<uint32_t>(barrier.Hazard);
                const bool hazardMatches = m_HazardFilter == 0 || (m_HazardFilter == 4
                    ? hazardBits == 0 : (hazardBits & (1u << (m_HazardFilter - 1))) != 0);
                if (!hazardMatches || !Matches(pass.Name, m_BarrierPassFilter.data()) ||
                    !Matches(resource.Name, m_BarrierResourceFilter.data())) return;
            }
            ImGui::PushID(static_cast<int>(barrierId));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("%u", pass.ScheduleIndex);
            ImGui::TableNextColumn();
            DrawPassLink(graph, barrier.PassId);
            ImGui::SetItemTooltip("%s", pass.Name.c_str());
            ImGui::TableNextColumn();
            DrawResourceLink(graph, barrier.ResourceId);
            ImGui::SetItemTooltip("%s", resource.Name.c_str());
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", AccessName(barrier.Before).c_str());
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", AccessName(barrier.After).c_str());
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", HazardName(barrier.Hazard).c_str());
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", RangeName(barrier.Range, resource.bTexture).c_str());
            if (!(barrier.Range == barrier.IntentRange))
            {
                ImGui::SetItemTooltip("Declared access: %s", RangeName(barrier.IntentRange, resource.bTexture).c_str());
            }
            ImGui::PopID();
        };
        if (subset)
        {
            for (auto barrierId : *subset)
            {
                drawRow(barrierId);
            }
        }
        else
        {
            for (uint32_t passId : graph.Schedule)
            {
                for (auto barrierId : graph.Passes[passId].BarrierIds)
                {
                    drawRow(barrierId);
                }
            }
        }
        ImGui::EndTable();
    }

    void RenderGraphViewer::DrawLifetime(const RenderGraphDebugGraph& graph)
    {
        DrawResourceFilters("Lifetime filters");
        ImGui::SetNextItemWidth(145);
        ImGui::SliderFloat("Timeline zoom", &m_LifetimeZoom, 0.45f, 3.0f, "%.2fx");
        ImGui::SameLine();
        ImGui::TextDisabled("Logical pass order");
        ImGui::SameLine();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ReadColor), "Read");
        ImGui::SameLine();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(WriteColor), "Write");
        ImGui::SameLine();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ReadWriteColor), "Read/write");
        if (graph.Schedule.empty())
        {
            ImGui::TextDisabled("No scheduled passes.");
            return;
        }

        std::vector<uint32_t> rows;
        for (uint32_t id = 0; id < graph.Resources.size(); ++id)
        {
            if (MatchesResource(graph, id))
            {
                rows.push_back(id);
            }
        }
        std::vector<bool> highlightedPasses(graph.Schedule.size(), false);
        if (m_SelectedResource >= 0)
        {
            for (uint32_t id : graph.Resources[m_SelectedResource].AccessIds)
            {
                highlightedPasses[graph.Passes[graph.Accesses[id].PassId].ScheduleIndex] = true;
            }
        }

        constexpr float labelWidth = 210.0f;
        const float columnWidth = 42.0f * m_LifetimeZoom;
        const float rowHeight = ImGui::GetTextLineHeightWithSpacing() + 7;
        const float canvasWidth = labelWidth + columnWidth * static_cast<float>(graph.Schedule.size()) + 8;
        const float canvasHeight = rowHeight * static_cast<float>(rows.size() + 1);
        ImGui::SetNextWindowContentSize({canvasWidth, canvasHeight});
        if (ImGui::BeginChild("Lifetime timeline", {0, 0}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar))
        {
            const auto origin = ImGui::GetCursorScreenPos();
            auto* draw = ImGui::GetWindowDrawList();
            const auto clipMin = draw->GetClipRectMin();
            const auto clipMax = draw->GetClipRectMax();
            const float fixedX = std::max(clipMin.x, origin.x);
            const float headerY = std::max(clipMin.y, origin.y);
            const float timelineLeft = fixedX + labelWidth;
            const float startX = origin.x + labelWidth;
            const auto passX = [&](uint32_t passId)
            {
                return startX + (static_cast<float>(graph.Passes[passId].ScheduleIndex) + 0.5f) * columnWidth;
            };

            ImGui::InvisibleButton("Lifetime canvas", {canvasWidth, canvasHeight});
            const bool hovered = ImGui::IsItemHovered();
            const auto mouse = ImGui::GetIO().MousePos;
            const auto filterColor = IM_COL32(33, 39, 50, 255);
            const auto gridColor = IM_COL32(155, 169, 188, 44);
            const auto textColor = ImGui::GetColorU32(ImGuiCol_Text);
            const auto dimColor = ImGui::GetColorU32(ImGuiCol_TextDisabled);
            const size_t firstColumn = static_cast<size_t>(std::max(0.0f, std::floor((timelineLeft - startX) / columnWidth)));
            const size_t lastColumn = static_cast<size_t>(std::max(0.0f, std::ceil((clipMax.x - startX) / columnWidth)));
            const size_t firstRow = static_cast<size_t>(std::max(0.0f, std::floor((headerY - origin.y) / rowHeight)));
            const size_t lastRow = static_cast<size_t>(std::max(0.0f, std::ceil((clipMax.y - origin.y) / rowHeight)));

            if (timelineLeft < clipMax.x)
            {
                draw->PushClipRect({timelineLeft, headerY}, clipMax, true);
                for (size_t order = firstColumn; order < std::min(graph.Schedule.size(), lastColumn); ++order)
                {
                    const float x = startX + static_cast<float>(order) * columnWidth;
                    if (highlightedPasses[order])
                    {
                        draw->AddRectFilled({x, headerY}, {x + columnWidth, clipMax.y}, IM_COL32(255, 218, 117, 31));
                    }
                    draw->AddLine({x, headerY}, {x, clipMax.y}, gridColor);
                }
            }
            for (size_t row = firstRow; row < std::min(rows.size(), lastRow); ++row)
            {
                const uint32_t id = rows[row];
                const auto& resource = graph.Resources[id];
                const float y = origin.y + static_cast<float>(row + 1) * rowHeight;
                if (hovered && mouse.y >= y && mouse.y < y + rowHeight && mouse.y >= headerY + rowHeight &&
                    ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                {
                    SelectResource(id, ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left));
                }
                if (timelineLeft >= clipMax.x)
                {
                    continue;
                }
                draw->AddLine({timelineLeft, y}, {clipMax.x, y}, gridColor);
                if (resource.AccessIds.empty())
                {
                    draw->AddText({timelineLeft + 5, y + 3}, dimColor, "Unused");
                    continue;
                }
                const float first = passX(graph.Accesses[resource.AccessIds.front()].PassId);
                const float last = passX(graph.Accesses[resource.AccessIds.back()].PassId);
                const float centerY = y + rowHeight * 0.5f;
                const ImU32 color = resource.bTexture ? TextureColor : BufferColor;
                draw->AddRectFilled({first - 6, centerY - 4}, {last + 6, centerY + 4}, color, 3);
                uint32_t previous = InvalidRenderGraphDebugId;
                for (uint32_t accessId : resource.AccessIds)
                {
                    const auto& access = graph.Accesses[accessId];
                    const float x = passX(access.PassId);
                    if (x < timelineLeft - 6 || x > clipMax.x + 6 || access.PassId == previous)
                    {
                        continue;
                    }
                    previous = access.PassId;
                    auto accessBits = RHI::ERHIResourceAccessFlags(access.Access);
                    // A single marker summarizes all subresource intents at this pass.
                    for (auto current = accessId + 1; current < graph.Accesses.size() &&
                        graph.Accesses[current].PassId == access.PassId; ++current)
                    {
                        if (graph.Accesses[current].ResourceId == id)
                        {
                            accessBits |= graph.Accesses[current].Access;
                        }
                    }
                    const auto mode = GetRenderGraphDebugAccessMode(accessBits.ToEnum());
                    draw->AddCircleFilled({x, centerY}, 5, AccessColor(mode));
                    if (hovered && mouse.x >= timelineLeft && std::abs(mouse.x - x) <= 6 && std::abs(mouse.y - centerY) <= 7)
                    {
                        ImGui::SetTooltip("%s\n%s\n%s", resource.Name.c_str(), ScheduleName(graph, access.PassId).c_str(),
                            AccessName(accessBits.ToEnum()).c_str());
                    }
                }
            }
            if (timelineLeft < clipMax.x)
            {
                draw->AddRectFilled({timelineLeft, headerY}, {clipMax.x, headerY + rowHeight}, filterColor);
                for (size_t order = firstColumn; order < std::min(graph.Schedule.size(), lastColumn); ++order)
                {
                    const float x = startX + static_cast<float>(order) * columnWidth;
                    draw->AddText({x + 3, headerY + 3}, highlightedPasses[order] ? SelectedColor : textColor,
                        std::to_string(order).c_str());
                    if (hovered && mouse.y >= headerY && mouse.y < headerY + rowHeight && mouse.x >= timelineLeft &&
                        mouse.x >= x && mouse.x < x + columnWidth)
                    {
                        ImGui::SetTooltip("%s", graph.Passes[graph.Schedule[order]].Name.c_str());
                        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                        {
                            SelectPass(graph.Schedule[order], true);
                        }
                    }
                }
                draw->PopClipRect();
            }
            draw->PushClipRect({fixedX, headerY}, {std::min(timelineLeft, clipMax.x), clipMax.y}, true);
            draw->AddRectFilled({fixedX, headerY}, {timelineLeft, clipMax.y}, filterColor);
            for (size_t row = firstRow; row < std::min(rows.size(), lastRow); ++row)
            {
                const uint32_t id = rows[row];
                const float y = origin.y + static_cast<float>(row + 1) * rowHeight;
                if (y < headerY + rowHeight)
                {
                    continue;
                }
                if (static_cast<int>(id) == m_SelectedResource)
                {
                    draw->AddRectFilled({fixedX, y}, {timelineLeft, y + rowHeight}, IM_COL32(93, 108, 130, 255));
                }
                const auto& resource = graph.Resources[id];
                draw->AddText({fixedX + 4, y + 3}, resource.bTexture ? TextureColor : BufferColor, resource.Name.c_str());
                if (hovered && mouse.x < timelineLeft && mouse.y >= y && mouse.y < y + rowHeight)
                {
                    if (resource.ObjectId == InvalidRenderGraphDebugId)
                    {
                        ImGui::SetTooltip("%s | %s\nRHI object: Unallocated", resource.Name.c_str(), ResourceTypeName(resource));
                    }
                    else
                    {
                        ImGui::SetTooltip("%s | %s\nRHI object #%u in this graph", resource.Name.c_str(),
                            ResourceTypeName(resource), resource.ObjectId);
                    }
                }
            }
            draw->AddText({fixedX + 4, headerY + 3}, textColor, "Resource");
            draw->PopClipRect();
        }
        ImGui::EndChild();
    }

    void RenderGraphViewer::DrawGraph(const RenderGraphDebugGraph& graph)
    {
        const bool neighborhoodChanged = ImGui::Checkbox("Selected neighborhood", &m_bLocalGraph);
        ImGui::SameLine();
        if (ImGui::Button("Reset View") || neighborhoodChanged)
        {
            m_GraphZoom = 1.0f;
            m_GraphPanX = 20.0f;
            m_GraphPanY = 20.0f;
        }
        ImGui::SameLine();
        ImGui::TextDisabled("Middle drag to pan | Scroll to zoom | Double-click to inspect");
        const bool selectedPass = m_SelectedNodeType == ENodeType::Pass && m_SelectedPass >= 0;
        const bool selectedResource = m_SelectedNodeType == ENodeType::Resource && m_SelectedResource >= 0;
        if (selectedPass)
        {
            DrawPassLink(graph, static_cast<uint32_t>(m_SelectedPass));
            ImGui::SameLine();
        }
        if (selectedResource)
        {
            DrawResourceLink(graph, static_cast<uint32_t>(m_SelectedResource));
            ImGui::SameLine();
        }
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(GraphicsColor), "Graphics");
        ImGui::SameLine();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ComputeColor), "Compute");
        ImGui::SameLine();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(TextureColor), "Texture");
        ImGui::SameLine();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(BufferColor), "Buffer");

        struct Node
        {
            int Column = 0;
            ImVec2 Position{};
            bool bVisible = false;
            bool bRelated = false;
        };
        std::vector<Node> passes(graph.Passes.size());
        std::vector<Node> resources(graph.Resources.size());
        const bool local = m_bLocalGraph && (selectedPass || selectedResource);
        if (selectedPass)
        {
            const auto& pass = graph.Passes[m_SelectedPass];
            passes[m_SelectedPass].bRelated = true;
            for (uint32_t edge : pass.PredecessorEdges)
            {
                passes[graph.Dependencies[edge].FromPassId].bRelated = true;
            }
            for (uint32_t edge : pass.SuccessorEdges)
            {
                passes[graph.Dependencies[edge].ToPassId].bRelated = true;
            }
            for (uint32_t access : pass.AccessIds)
            {
                resources[graph.Accesses[access].ResourceId].bRelated = true;
            }
        }
        if (selectedResource)
        {
            resources[m_SelectedResource].bRelated = true;
            for (uint32_t access : graph.Resources[m_SelectedResource].AccessIds)
            {
                passes[graph.Accesses[access].PassId].bRelated = true;
            }
        }
        std::map<int, std::vector<Node*>> columns;
        for (uint32_t id : graph.Schedule)
        {
            auto& node = passes[id];
            if (!local || node.bRelated)
            {
                node.Column = static_cast<int>(graph.Passes[id].ScheduleGroup) * 2 + 1;
                columns[node.Column].push_back(&node);
                node.bVisible = true;
            }
        }
        for (uint32_t id = 0; id < graph.Resources.size(); ++id)
        {
            auto& node = resources[id];
            const auto& uses = graph.Resources[id].AccessIds;
            if (!local || node.bRelated)
            {
                node.Column = uses.empty() ? 0 : static_cast<int>(graph.Passes[graph.Accesses[uses.front()].PassId].ScheduleGroup) * 2;
                columns[node.Column].push_back(&node);
                node.bVisible = true;
            }
        }
        constexpr float nodeWidth = 180;
        constexpr float nodeHeight = 40;
        size_t visibleColumn = 0;
        for (auto& [column, nodes] : columns)
        {
            for (size_t row = 0; row < nodes.size(); ++row)
            {
                nodes[row]->Position = {static_cast<float>(visibleColumn) * (nodeWidth + 54), static_cast<float>(row) * (nodeHeight + 22)};
            }
            ++visibleColumn;
        }

        if (ImGui::BeginChild("Dependency canvas", {0, 0}, ImGuiChildFlags_Borders,
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
        {
            const auto origin = ImGui::GetCursorScreenPos();
            const auto available = ImGui::GetContentRegionAvail();
            ImGui::InvisibleButton("Pan and select", {std::max(1.0f, available.x), std::max(1.0f, available.y)},
                ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
            const bool hovered = ImGui::IsItemHovered();
            const auto& io = ImGui::GetIO();
            if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle))
            {
                m_GraphPanX += io.MouseDelta.x;
                m_GraphPanY += io.MouseDelta.y;
            }
            if (hovered && io.MouseWheel != 0)
            {
                const float zoom = std::clamp(m_GraphZoom * std::pow(1.15f, io.MouseWheel), 0.22f, 2.5f);
                const float factor = zoom / m_GraphZoom;
                const ImVec2 mouse = {io.MousePos.x - origin.x, io.MousePos.y - origin.y};
                m_GraphPanX = mouse.x - (mouse.x - m_GraphPanX) * factor;
                m_GraphPanY = mouse.y - (mouse.y - m_GraphPanY) * factor;
                m_GraphZoom = zoom;
            }

            auto* draw = ImGui::GetWindowDrawList();
            const auto point = [&](const Node& node, float x, float y)
            {
                return ImVec2{origin.x + m_GraphPanX + (node.Position.x + x) * m_GraphZoom,
                    origin.y + m_GraphPanY + (node.Position.y + y) * m_GraphZoom};
            };
            const auto arrow = [&](const Node& from, const Node& to, ImU32 color, float port)
            {
                if (!from.bVisible || !to.bVisible)
                {
                    return;
                }
                const bool forward = from.Position.x < to.Position.x;
                const auto start = point(from, forward ? nodeWidth : 0, nodeHeight * 0.5f + port);
                const auto end = point(to, forward ? 0 : nodeWidth, nodeHeight * 0.5f + port);
                const float span = std::abs(end.x - start.x);
                const float bend = std::max(20.0f, span * 0.38f) * (forward ? 1.0f : -1.0f);
                const float arc = span > (nodeWidth + 54.0f) * m_GraphZoom
                    ? std::min(120.0f * m_GraphZoom, span * 0.24f) * (forward ? 1.0f : -1.0f) : 0.0f;
                const ImVec2 control2{end.x - bend, end.y + arc};
                draw->AddBezierCubic(start, {start.x + bend, start.y + arc}, control2, end, color, 1.5f);
                const float directionScale = 1.0f / std::hypot(bend, arc);
                const ImVec2 direction{bend * directionScale, -arc * directionScale};
                const ImVec2 head{end.x - direction.x * 7, end.y - direction.y * 7};
                draw->AddTriangleFilled(end, {head.x + direction.y * 4, head.y - direction.x * 4},
                    {head.x - direction.y * 4, head.y + direction.x * 4}, color);
            };

            std::set<std::pair<uint32_t, uint32_t>> pairs;
            for (const auto& edge : graph.Dependencies)
            {
                if (pairs.emplace(edge.FromPassId, edge.ToPassId).second)
                {
                    const bool related = selectedPass && (edge.FromPassId == static_cast<uint32_t>(m_SelectedPass) ||
                        edge.ToPassId == static_cast<uint32_t>(m_SelectedPass));
                    arrow(passes[edge.FromPassId], passes[edge.ToPassId], related ? SelectedColor : IM_COL32(158, 165, 184, 100), 0);
                }
            }
            std::map<std::pair<uint32_t, uint32_t>, RHI::ERHIResourceAccessFlags> links;
            for (const auto& access : graph.Accesses)
            {
                if (passes[access.PassId].bVisible && resources[access.ResourceId].bVisible)
                {
                    links[{access.PassId, access.ResourceId}] |= access.Access;
                }
            }
            for (const auto& [key, flags] : links)
            {
                const auto [passId, resourceId] = key;
                const auto mode = GetRenderGraphDebugAccessMode(flags.ToEnum());
                const bool related = (selectedPass && passId == static_cast<uint32_t>(m_SelectedPass)) ||
                    (selectedResource && resourceId == static_cast<uint32_t>(m_SelectedResource));
                const auto readColor = related ? ReadColor : IM_COL32(116, 224, 169, 95);
                const auto writeColor = related ? WriteColor : IM_COL32(252, 163, 108, 95);
                if (mode == ERenderGraphDebugAccessMode::Read || mode == ERenderGraphDebugAccessMode::ReadWrite)
                {
                    arrow(resources[resourceId], passes[passId], readColor, -6);
                }
                if (mode == ERenderGraphDebugAccessMode::Write || mode == ERenderGraphDebugAccessMode::ReadWrite)
                {
                    arrow(passes[passId], resources[resourceId], writeColor, 6);
                }
            }

            const auto drawNode = [&](const Node& node, ENodeType type, uint32_t id, ImU32 color, const std::string& label)
            {
                if (!node.bVisible)
                {
                    return;
                }
                const auto min = point(node, 0, 0);
                const auto max = point(node, nodeWidth, nodeHeight);
                if (!ImGui::IsRectVisible(min, max))
                {
                    return;
                }
                const bool pass = type == ENodeType::Pass;
                const bool selected = pass ? selectedPass && id == static_cast<uint32_t>(m_SelectedPass)
                    : selectedResource && id == static_cast<uint32_t>(m_SelectedResource);
                draw->AddRectFilled(min, max, IM_COL32(42, 49, 61, 255), 4);
                draw->AddRect(min, max, selected ? SelectedColor : color, 4, 0, node.bRelated ? 2.5f : 1.0f);
                if (m_GraphZoom >= 0.35f)
                {
                    draw->PushClipRect(min, max, true);
                    draw->AddText(ImGui::GetFont(), std::clamp(ImGui::GetFontSize() * m_GraphZoom, 9.0f, 22.0f),
                        point(node, 6, 10), color, label.c_str());
                    draw->PopClipRect();
                }
                if (hovered && ImGui::IsMouseHoveringRect(min, max))
                {
                    ImGui::SetTooltip("%s", label.c_str());
                    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                    {
                        const bool navigate = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
                        if (pass)
                        {
                            SelectPass(id, navigate);
                        }
                        else
                        {
                            SelectResource(id, navigate);
                        }
                    }
                }
            };
            for (uint32_t id : graph.Schedule)
            {
                drawNode(passes[id], ENodeType::Pass, id, graph.Passes[id].Queue == RHI::EQueueType::Graphics ?
                    GraphicsColor : ComputeColor, ScheduleName(graph, id));
            }
            for (uint32_t id = 0; id < graph.Resources.size(); ++id)
            {
                const auto& resource = graph.Resources[id];
                drawNode(resources[id], ENodeType::Resource, id, resource.bTexture ? TextureColor : BufferColor, resource.Name);
            }
        }
        ImGui::EndChild();
    }
}
