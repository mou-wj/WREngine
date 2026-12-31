#include "EditorScenePanel.h"
#include "SceneInterface.h"
#include "EditorScene.h"
#include "StaticMeshComponent.h"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace Editor
{
    using Controls = ImGUISlate::ImPropertyControls;
    void EditorSceneViewportWidget::SetOnResourceDropped(std::function<void(const std::filesystem::path&)> callback)
    { m_OnResourceDropped = std::move(callback); }
    void EditorSceneViewportWidget::SetOnMaterialDropped(std::function<void(const std::filesystem::path&, const Core::Float2&)> callback)
    { m_OnMaterialDropped = std::move(callback); }
    void EditorSceneViewportWidget::Draw()
    {
        const auto& geometry=GetGeometry();
        const auto mouse=ImGui::GetIO().MousePos;
        // This only refreshes hover presentation. Mouse events and capture still
        // follow Window; another GUI window over the viewport suppresses hover.
        if (m_Scene) m_Scene->UpdateViewportHover(ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) ? Core::Float2{-1,-1} :
            Core::Float2{mouse.x-geometry.X,mouse.y-geometry.Y});
        SlateWidget::Draw();

        constexpr float fpsMargin = 8.0f;
        const ImVec2 fpsPadding{6.0f, 4.0f};
        char fpsText[32];
        std::snprintf(fpsText, sizeof(fpsText), "%.0f FPS", ImGui::GetIO().Framerate);
        const auto fpsTextSize = ImGui::CalcTextSize(fpsText);
        if (geometry.Width >= fpsTextSize.x + 2.0f * (fpsMargin + fpsPadding.x) &&
            geometry.Height >= fpsTextSize.y + 2.0f * (fpsMargin + fpsPadding.y))
        {
            ImGui::SetNextWindowPos({geometry.X + fpsMargin, geometry.Y + fpsMargin});
            ImGui::SetNextWindowBgAlpha(0.7f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, fpsPadding);
            constexpr auto fpsFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus;
            if (ImGui::Begin("##SceneViewportFPS", nullptr, fpsFlags))
            {
                ImGui::TextUnformatted(fpsText);
            }
            ImGui::End();
            ImGui::PopStyleVar();
        }

        const auto* payload = ImGui::GetDragDropPayload();
        if (!payload || (!payload->IsDataType("EDITOR_ASSET_PATH") && !payload->IsDataType("EDITOR_MATERIAL_PATH"))) return;
        const bool material = payload->IsDataType("EDITOR_MATERIAL_PATH");
        if (geometry.Width <= 0 || geometry.Height <= 0) return;
        ImGui::SetNextWindowPos({geometry.X,geometry.Y}); ImGui::SetNextWindowSize({geometry.Width,geometry.Height});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0,0});
        const auto flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
            ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar;
        if (ImGui::Begin("Scene resource drop target", nullptr, flags))
        {
            ImGui::InvisibleButton("Drop resource", {geometry.Width,geometry.Height});
            if (ImGui::BeginDragDropTarget())
            {
                if (const auto* accepted = ImGui::AcceptDragDropPayload(material ? "EDITOR_MATERIAL_PATH" : "EDITOR_ASSET_PATH"))
                    if (accepted->DataSize > 0 && static_cast<const char*>(accepted->Data)[accepted->DataSize-1] == '\0')
                    {
                        const auto path = std::filesystem::u8path(static_cast<const char*>(accepted->Data));
                        if (material && m_OnMaterialDropped)
                        {
                            const auto mouse = ImGui::GetIO().MousePos;
                            m_OnMaterialDropped(path, {(mouse.x-geometry.X)/geometry.Width, (mouse.y-geometry.Y)/geometry.Height});
                        }
                        else if (!material && m_OnResourceDropped) m_OnResourceDropped(path);
                    }
                ImGui::EndDragDropTarget();
            }
        }
        ImGui::End(); ImGui::PopStyleVar();
    }
    EditorViewToolbar::EditorViewToolbar(EditorScene& scene) : m_Scene(scene) {}
    void EditorViewToolbar::SetOnOpenMeshViewer(std::function<void()> callback)
    { m_OnOpenMeshViewer=std::move(callback); }
    void EditorViewToolbar::SetOnOpenVirtualGeometryViewer(std::function<void()> callback)
    {
        m_OnOpenVirtualGeometryViewer = std::move(callback);
    }
    void EditorViewToolbar::SetOnOpenTextureViewer(std::function<void()> callback)
    { m_OnOpenTextureViewer=std::move(callback); }
    void EditorViewToolbar::SetOnOpenGIViewer(std::function<void()> callback)
    {
        m_OnOpenGIViewer = std::move(callback);
    }

    void EditorViewToolbar::SetOnOpenVolumeViewer(std::function<void()> callback)
    {
        m_OnOpenVolumeViewer = std::move(callback);
    }
    void EditorViewToolbar::SetOnOpenRenderGraphViewer(std::function<void()> callback)
    {
        m_OnOpenRenderGraphViewer = std::move(callback);
    }
    void EditorViewToolbar::SetOnOpenAgentViewer(std::function<void()> callback)
    {
        m_OnOpenAgentViewer = std::move(callback);
    }
    void EditorViewToolbar::Draw()
    {
        const auto& geometry = GetGeometry();
        if (GetVisibility() != SlateCore::EVisibility::Visible || geometry.Width <= 0 || geometry.Height <= 0) return;
        ImGui::SetNextWindowPos({geometry.X, geometry.Y}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({geometry.Width, geometry.Height}, ImGuiCond_Always);
        const auto flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_HorizontalScrollbar;
        if (ImGui::Begin("EditorRibbon", nullptr, flags))
        {
            if (ImGui::BeginTabBar("Ribbon tabs"))
            {
                if (ImGui::BeginTabItem("View"))
                {
                    struct ViewButton { const char* Label; const char* Hint; EEditorViewDirection Direction; };
                    constexpr ViewButton buttons[] = {
                        {"Top\n+Y", "Look down from +Y; screen up is -Z", EEditorViewDirection::Top},
                        {"Bottom\n-Y", "Look up from -Y; screen up is +Z", EEditorViewDirection::Bottom},
                        {"Left\n-X", "Look from -X toward +X", EEditorViewDirection::Left},
                        {"Right\n+X", "Look from +X toward -X", EEditorViewDirection::Right},
                        {"Front\n+Z", "Look from +Z toward -Z", EEditorViewDirection::Front},
                        {"Back\n-Z", "Look from -Z toward +Z", EEditorViewDirection::Back}
                    };
                    ImGui::BeginGroup();
                    for (size_t index = 0; index < std::size(buttons); ++index)
                    {
                        if (index) ImGui::SameLine();
                        const auto& button = buttons[index];
                        const bool selected = m_Scene.GetViewDirection() == button.Direction;
                        if (selected) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                        if (ImGui::Button(button.Label, {66, 44})) m_Scene.SetViewDirection(button.Direction);
                        if (selected) ImGui::PopStyleColor();
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", button.Hint);
                    }
                    ImGui::TextDisabled("Standard views");
                    ImGui::EndGroup();
                    ImGui::SameLine(0, 24);
                    ImGui::BeginGroup();
                    if (ImGui::Button("Orbit\n3D", {72, 44})) m_Scene.SetViewDirection(EEditorViewDirection::Orbit);
                    ImGui::SameLine();
                    ImGui::BeginDisabled(!m_Scene.GetSelected());
                    if (ImGui::Button("Focus\nselected", {88, 44})) m_Scene.FocusSelected();
                    ImGui::EndDisabled();
                    ImGui::TextDisabled("Camera | Perspective");
                    ImGui::EndGroup();
                    ImGui::SameLine(0,24);
                    ImGui::BeginGroup();
                    ImGui::BeginDisabled(!m_OnOpenAgentViewer);
                    if (ImGui::Button("Agent\nViewer", {80, 44}))
                    {
                        m_OnOpenAgentViewer();
                    }
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    ImGui::BeginDisabled(!m_OnOpenMeshViewer);
                    if (ImGui::Button("Mesh\nviewer",{80,44})) m_OnOpenMeshViewer();
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    ImGui::BeginDisabled(!m_OnOpenTextureViewer);
                    if (ImGui::Button("Texture\nviewer",{80,44})) m_OnOpenTextureViewer();
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    ImGui::BeginDisabled(!m_OnOpenVirtualGeometryViewer);
                    if (ImGui::Button("Virtual geometry\nviewer", {130, 44}))
                    {
                        m_OnOpenVirtualGeometryViewer();
                    }
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    ImGui::BeginDisabled(!m_OnOpenGIViewer);
                    if (ImGui::Button("Flux GI\nViewer", {100, 44}))
                    {
                        m_OnOpenGIViewer();
                    }
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    ImGui::BeginDisabled(!m_OnOpenVolumeViewer);
                    if (ImGui::Button("Volume\nviewer", {86, 44}))
                    {
                        m_OnOpenVolumeViewer();
                    }
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    ImGui::BeginDisabled(!m_OnOpenRenderGraphViewer);
                    if (ImGui::Button("Render graph\nviewer", {108, 44}))
                    {
                        m_OnOpenRenderGraphViewer();
                    }
                    ImGui::EndDisabled();
                    ImGui::EndGroup();
                    ImGui::SameLine(0, 24);
                    ImGui::BeginGroup();
                    ImGui::TextDisabled("Viewport controls");
                    ImGui::TextUnformatted("Left click: select / clear | Light diamond: select light\n"
                        "Right drag: orbit | Middle drag: pan\nWheel: zoom");
                    ImGui::EndGroup();
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
        }
        ImGui::End();
    }

    void EditorViewToolbar::DrawViewportRenderingSettings(bool& open)
    {
        ImGui::SetNextWindowSize({540, 425}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Viewport Rendering", &open, ImGuiWindowFlags_NoCollapse))
        {
            if (auto* scene = m_Scene.GetSceneInterface())
            {
                auto& settings = scene->GetSceneSetting();
                ImGui::PushItemWidth(245);

                ImGui::SeparatorText("Selection");
                const char* highlightModes[]{"Outline", "Fill"};
                int highlight = static_cast<int>(settings.SelectionHighlight);
                if (ImGui::Combo("Highlight", &highlight, highlightModes, IM_ARRAYSIZE(highlightModes)))
                {
                    settings.SelectionHighlight = static_cast<Engine::ESelectionHighlight>(highlight);
                }

                ImGui::SeparatorText("Ground");
                ImGui::Checkbox("Ground surface", &settings.bDrawLand);
                ImGui::SameLine();
                ImGui::Checkbox("Grid", &settings.bDrawGrid);
                ImGui::DragFloat("Height (Y)", &settings.LandHeight, 0.05f, 0, 0, "%.2f m");
                if (settings.bDrawLand)
                {
                    auto& color = settings.LandBaseColor;
                    float rgb[] = {color.X, color.Y, color.Z};
                    if (ImGui::ColorEdit3("Base color", rgb))
                    {
                        color = {rgb[0], rgb[1], rgb[2]};
                    }
                    ImGui::SliderFloat("Roughness", &settings.LandRoughness, 0.0f, 1.0f);
                    ImGui::SliderFloat("Metallic", &settings.LandMetallic, 0.0f, 1.0f);
                }

                ImGui::SeparatorText("Transparency");
                const char* transparencyViews[]{"Composite", "Classification", "Sort order", "Refraction"};
                int transparencyView = static_cast<int>(settings.TransparencyView);
                if (ImGui::Combo("Debug view##Transparency", &transparencyView, transparencyViews, IM_ARRAYSIZE(transparencyViews)))
                {
                    settings.TransparencyView = static_cast<Engine::ETransparencyView>(transparencyView);
                }
                const char* methods[]{"Sorted", "Weighted OIT", "Layered refraction"};
                int method = static_cast<int>(settings.TransparencyMethod);
                if (ImGui::Combo("Blend method", &method, methods, IM_ARRAYSIZE(methods)))
                {
                    settings.TransparencyMethod = static_cast<Engine::ETransparencyMethod>(method);
                }
                ImGui::SetItemTooltip("Weighted OIT uses sorted blending when additive or refractive surfaces are visible."
                    "\nLayered refraction includes previously drawn transparent surfaces.");

                ImGui::SeparatorText("Super Resolution");
                auto& superResolution = settings.SuperResolution;
                ImGui::Checkbox("Enable", &superResolution.bEnabled);
                ImGui::BeginDisabled(!superResolution.bEnabled);
                const char* presets[]{"Native", "Quality", "Balanced", "Performance", "Custom"};
                int preset = static_cast<int>(superResolution.Preset);
                if (ImGui::Combo("Preset", &preset, presets, IM_ARRAYSIZE(presets)))
                {
                    superResolution.Preset = static_cast<Engine::ESuperResolutionPreset>(preset);
                }
                if (superResolution.Preset == Engine::ESuperResolutionPreset::Custom)
                {
                    ImGui::SliderFloat("Render scale", &superResolution.RenderScale, 0.25f, 1.0f);
                }
                ImGui::Checkbox("Use temporal history", &superResolution.bTemporal);
                ImGui::SliderFloat("History weight", &superResolution.HistoryWeight, 0.0f, 0.98f);
                ImGui::SliderFloat("Sharpening", &superResolution.Sharpening, 0.0f, 1.0f);
                const char* superResolutionViews[]{"Final", "Low resolution", "Reconstructed", "Reprojected history",
                    "History weight", "Disocclusion", "Reactive"};
                int superResolutionView = static_cast<int>(superResolution.View);
                if (ImGui::Combo("Debug view##SuperResolution", &superResolutionView, superResolutionViews, IM_ARRAYSIZE(superResolutionViews)))
                {
                    superResolution.View = static_cast<Engine::ESuperResolutionView>(superResolutionView);
                }
                ImGui::EndDisabled();

                ImGui::SeparatorText("Frame Interpolation Preview");
                ImGui::Checkbox("Preview", &settings.bPreviewFrameInterpolation);
                ImGui::BeginDisabled(!settings.bPreviewFrameInterpolation);
                const char* frameInterpolationViews[]{"Generated", "Previous", "Current", "Camera motion", "Forward flow",
                    "Backward flow", "Confidence", "Occlusion", "Warped"};
                int frameInterpolationView = static_cast<int>(settings.FrameInterpolationView);
                if (ImGui::Combo("View", &frameInterpolationView, frameInterpolationViews, IM_ARRAYSIZE(frameInterpolationViews)))
                {
                    settings.FrameInterpolationView = static_cast<Engine::EFrameInterpolationView>(frameInterpolationView);
                }
                ImGui::EndDisabled();

                ImGui::PopItemWidth();
            }
            else
            {
                ImGui::TextDisabled("No scene available.");
            }
        }
        ImGui::End();
    }

    EditorScenePanel::EditorScenePanel(EditorScene& scene) : ImPanelWidget("Scene"), m_Scene(scene)
    {
        m_Objects.SetOnSelectionChanged([this](int index)
        {
            m_Scene.SelectObject(m_Rows[index]);
        });
        m_Objects.SetOnItemActions([this](int index)
        {
            if (ImGui::BeginPopupContextItem("Scene node actions"))
            {
                const int projectIndex = m_Scene.GetSelectedIndex();
                const bool canDelete = projectIndex >= 0 && m_Rows[index] == m_Scene.GetSelectedObjectId();
                if (ImGui::MenuItem("Delete", nullptr, false, canDelete && m_bCreationEnabled && m_OnDeleteObject))
                {
                    m_OnDeleteObject(projectIndex);
                }
                ImGui::EndPopup();
            }
        });
    }
    void EditorScenePanel::SetOnAddObject(std::function<void(EEditorSceneObject)> callback)
    { m_OnAddObject = std::move(callback); }
    void EditorScenePanel::SetOnDeleteObject(std::function<void(int)> callback)
    { m_OnDeleteObject = std::move(callback); }
    void EditorScenePanel::RefreshTree()
    {
        m_TreeRevision = m_Scene.GetTreeRevision();
        m_Rows.clear();
        std::vector<std::string> names;
        auto* scene = m_Scene.GetSceneInterface();
        if (scene)
        {
            // Scene registrations include script-owned nodes. Never retain their component pointers between frames.
            const auto& objects = scene->GetRegisteredObjects();
            names.reserve(objects.size());
            m_Rows.reserve(objects.size());
            std::vector<std::pair<Engine::SceneComponent*, size_t>> pending;
            for (const auto& [id, root] : objects)
            {
                auto* parent = root->GetAttachParent();
                if (parent && parent->GetSceneObjectId() && parent->GetSceneOwner() == scene)
                {
                    continue;
                }
                pending.emplace_back(root, 0);
                while (!pending.empty())
                {
                    auto [component, depth] = pending.back();
                    pending.pop_back();
                    m_Rows.push_back(component->GetSceneObjectId());
                    const auto& name = component->GetName();
                    names.push_back(std::string(depth * 2, ' ') + (name.empty() ? "Object #" + std::to_string(m_Rows.back()) : name));
                    const auto& children = component->GetAttachChildren();
                    for (auto it = children.rbegin(); it != children.rend(); ++it)
                    {
                        if ((*it)->GetSceneObjectId() && (*it)->GetSceneOwner() == scene)
                        {
                            pending.emplace_back(*it, depth + 1);
                        }
                    }
                }
            }
        }
        m_Objects.SetItems(std::move(names));
    }

    void EditorScenePanel::DrawContent()
    {
        ImGui::TextUnformatted("Scene objects");
        const bool refresh = m_TreeRevision != m_Scene.GetTreeRevision();
        if (refresh)
        {
            RefreshTree();
        }
        if (refresh || m_SelectedId != m_Scene.GetSelectedObjectId())
        {
            m_SelectedId = m_Scene.GetSelectedObjectId();
            const auto it = std::ranges::find(m_Rows, m_SelectedId);
            m_Objects.SetSelectedIndex(it == m_Rows.end() ? -1 : static_cast<int>(it - m_Rows.begin()));
        }
        if (ImGui::BeginChild("Objects", {0, 0}, ImGuiChildFlags_Borders))
        {
            m_Objects.Draw();
            // Only the unoccupied tree area opens the creation menu; rows keep
            // their existing selection behavior. Mutations are deferred by the host.
            if (ImGui::BeginPopupContextWindow("Scene creation", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
            {
                const bool enabled = m_bCreationEnabled && static_cast<bool>(m_OnAddObject);
                if (!enabled) ImGui::TextDisabled("Open a project to add objects.");
                if (ImGui::BeginMenu("Add light", enabled))
                {
                    struct Entry { const char* Label; EEditorSceneObject Type; };
                    constexpr Entry lights[] = {{"Point light",EEditorSceneObject::PointLight},
                        {"Spot light",EEditorSceneObject::SpotLight},{"Directional light",EEditorSceneObject::DirectionalLight},
                        {"Sky light",EEditorSceneObject::SkyLight}};
                    for (const auto& entry : lights)
                        if (ImGui::MenuItem(entry.Label,nullptr,false,m_Scene.CanAddObject(entry.Type))) m_OnAddObject(entry.Type);
                    ImGui::EndMenu();
                }
                if (ImGui::BeginMenu("Add mesh", enabled))
                {
                    struct Entry { const char* Label; EEditorSceneObject Type; };
                    constexpr Entry shapes[] = {{"Cube",EEditorSceneObject::Cube},{"Sphere",EEditorSceneObject::Sphere},
                        {"Plane",EEditorSceneObject::Plane},{"Cylinder",EEditorSceneObject::Cylinder}};
                    for (const auto& entry : shapes)
                        if (ImGui::MenuItem(entry.Label)) m_OnAddObject(entry.Type);
                    ImGui::EndMenu();
                }
                ImGui::EndPopup();
            }
        }
        ImGui::EndChild();
    }
}
