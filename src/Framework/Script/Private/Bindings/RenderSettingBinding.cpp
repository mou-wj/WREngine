#include "Bindings.h"

namespace Script
{
    BindingInfo RegisterRenderSettingBindings(py::module_& module, py::class_<SceneHandle>& scene)
    {
        using GI = Engine::EGlobalIlluminationMethod;
        using Preset = Engine::ESuperResolutionPreset;
        using View = Engine::ETransparencyView;
        py::enum_<GI>(module, "GI")
            .value("ScreenSpace", GI::ScreenSpace).value("Flux", GI::Flux);
        py::enum_<Preset>(module, "Resolution")
            .value("Native", Preset::Native).value("Quality", Preset::Quality)
            .value("Balanced", Preset::Balanced).value("Performance", Preset::Performance);
        py::enum_<View>(module, "TransparencyView")
            .value("Composite", View::Composite).value("Classification", View::Classification)
            .value("SortOrder", View::SortOrder).value("Refraction", View::Refraction);

        scene.def_property("gi_enabled",
            [](const SceneHandle& s) { return s.Get().Scene->GetSceneSetting().bEnableGlobalIllumination; },
            [](const SceneHandle& s, bool enabled) { s.Get().Scene->GetSceneSetting().bEnableGlobalIllumination = enabled; },
            "bool. Enable global illumination.")
            .def_property("gi_method",
                [](const SceneHandle& s) { return s.Get().Scene->GetSceneSetting().GlobalIlluminationMethod; },
                [](const SceneHandle& s, GI method) { s.Get().Scene->GetSceneSetting().GlobalIlluminationMethod = method; },
                "engine.GI. Select GI method.")
            .def_property("draw_grid",
                [](const SceneHandle& s) { return s.Get().Scene->GetSceneSetting().bDrawGrid; },
                [](const SceneHandle& s, bool enabled) { s.Get().Scene->GetSceneSetting().bDrawGrid = enabled; },
                "bool. Show or hide the ground grid.")
            .def_property("transparency_view",
                [](const SceneHandle& s) { return s.Get().Scene->GetSceneSetting().TransparencyView; },
                [](const SceneHandle& s, View view) { s.Get().Scene->GetSceneSetting().TransparencyView = view; },
                "engine.TransparencyView. Select transparency debug output.")
            .def_property("resolution",
                [](const SceneHandle& s) { return s.Get().Scene->GetSceneSetting().SuperResolution.Preset; },
                [](const SceneHandle& s, Preset preset)
                {
                    auto& settings = s.Get().Scene->GetSceneSetting().SuperResolution;
                    settings.Preset = preset;
                    settings.bEnabled = preset != Preset::Native;
                }, "engine.Resolution. Select a super resolution preset.");
        return {"RenderSetting", "Scene GI, grid, super resolution and transparency debug settings.",
            "Use engine.GI, engine.Resolution and engine.TransparencyView enum values. These settings apply to the attached scene.",
            "scene.gi_method = engine.GI.Flux; scene.gi_enabled = True"};
    }
}
