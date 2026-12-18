#include "Bindings.h"

namespace Script
{
    void RegisterRenderSettingBindings(py::module_& module, py::class_<SceneHandle>& scene)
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
            "Enable global illumination.")
            .def_property("gi_method",
                [](const SceneHandle& s) { return s.Get().Scene->GetSceneSetting().GlobalIlluminationMethod; },
                [](const SceneHandle& s, GI method) { s.Get().Scene->GetSceneSetting().GlobalIlluminationMethod = method; },
                "Select GI method.")
            .def_property("draw_grid",
                [](const SceneHandle& s) { return s.Get().Scene->GetSceneSetting().bDrawGrid; },
                [](const SceneHandle& s, bool enabled) { s.Get().Scene->GetSceneSetting().bDrawGrid = enabled; },
                "Show or hide the ground grid.")
            .def_property("transparency_view",
                [](const SceneHandle& s) { return s.Get().Scene->GetSceneSetting().TransparencyView; },
                [](const SceneHandle& s, View view) { s.Get().Scene->GetSceneSetting().TransparencyView = view; },
                "Select transparency debug output.")
            .def_property("resolution",
                [](const SceneHandle& s) { return s.Get().Scene->GetSceneSetting().SuperResolution.Preset; },
                [](const SceneHandle& s, Preset preset)
                {
                    auto& settings = s.Get().Scene->GetSceneSetting().SuperResolution;
                    settings.Preset = preset;
                    settings.bEnabled = preset != Preset::Native;
                }, "Select a super resolution preset.");
    }
}
