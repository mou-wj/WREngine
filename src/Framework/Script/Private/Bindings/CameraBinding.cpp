#include "Bindings.h"
#include "Engine.h"
#include "Camera.h"
#include "Quaternion.hpp"

namespace Script
{
    struct CameraHandle
    {
        SceneHandle Scene;
        Engine::Camera& Get() const { return *Scene.Get().Camera; }
    };

    static void CheckView(Float3 position, Float3 target, Float3 up)
    {
        ValidateVector(position);
        ValidateVector(target);
        ValidateVector(up);
        if ((target - position).Length() < 1e-6f || Core::Cross(target - position, up).Length() < 1e-6f)
        {
            throw py::value_error("Invalid camera target or parallel up vector");
        }
    }

    BindingInfo RegisterCameraBindings(py::module_& module, const WeakState& state)
    {
        py::class_<CameraHandle>(module, "Camera")
            .def("get_position", [](const CameraHandle& h) { return h.Get().GetPosition(); }, "Read eye position.")
            .def("set_position", [](const CameraHandle& h, Float3 position)
            {
                auto& camera = h.Get();
                CheckView(position, camera.GetTarget(), camera.GetUp());
                camera.SetPosition(position);
            }, "position"_a, "Move the eye with a fixed target.")
            .def("look_at", [](const CameraHandle& h, Float3 target, Float3 up)
            {
                auto& camera = h.Get();
                CheckView(camera.GetPosition(), target, up);
                camera.SetTarget(target);
                camera.SetUp(Core::Normalize(up));
            }, "target"_a, py::arg_v("up", Float3(0, 1, 0), "(0, 1, 0)"), "Set target and up direction.")
            .def("get_direction", [](const CameraHandle& h)
            {
                return Core::Normalize(h.Get().GetTarget() - h.Get().GetPosition());
            }, "Read world-space forward.")
            .def("get_rotation", [](const CameraHandle& h)
            {
                auto& camera = h.Get();
                return Core::Quat::LookRotation(camera.GetPosition() - camera.GetTarget(), camera.GetUp());
            }, "Read camera orientation. Local -Z faces the target.")
            .def("set_rotation", [](const CameraHandle& h, Core::Quat rotation)
            {
                if (!rotation.TryNormalize())
                {
                    throw py::value_error("Invalid orientation");
                }
                auto& camera = h.Get();
                float distance = (camera.GetTarget() - camera.GetPosition()).Length();
                camera.SetTarget(camera.GetPosition() + rotation.RotateVector({0, 0, -distance}));
                camera.SetUp(rotation.RotateVector({0, 1, 0}));
            }, "rotation"_a, "Orient the camera while preserving target distance.")
            .def("set_perspective", [](const CameraHandle& h, float fov, float aspect, float nearPlane, float farPlane)
            {
                if (!(fov > 0 && fov < 180 && aspect > 0 && nearPlane > 0 && farPlane > nearPlane) ||
                    !std::isfinite(aspect) || !std::isfinite(farPlane))
                {
                    throw py::value_error("Invalid perspective projection");
                }
                h.Get().SetPerspective(Core::DegToRad(fov), aspect, nearPlane, farPlane);
            }, "fov_y"_a, "aspect"_a, "near"_a, "far"_a, "Set vertical FOV in degrees and clipping planes.")
            .def("get_clip_planes", [](const CameraHandle& h) { return py::make_tuple(h.Get().GetNearPlane(), h.Get().GetFarPlane()); },
                "Read near and far distances.")
            .def("get_view_matrix", [](const CameraHandle& h) { return h.Get().GetViewMatrix(); }, "Copy the view matrix.")
            .def("get_projection_matrix", [](const CameraHandle& h) { return h.Get().GetProjectionMatrix(); }, "Copy the projection matrix.");

        module.def("get_current_camera", [state]
        {
            auto& current = CheckState(state, false);
            return current.Camera && Engine::GetEngineInstance() ?
                py::cast(CameraHandle{{state, current.SceneRevision}}) : py::none();
        }, "Read the attached camera or None.");
        return {"Camera", "Control the attached camera, look direction and projection.",
            "Requires a camera. Use a distinct target and nonparallel up vector. Local -Z faces forward. 0 < vertical FOV < 180 degrees, aspect > 0, 0 < near < far.",
            "camera = engine.get_current_camera(); camera.set_perspective(55, 1.6, 0.1, 1000)"};
    }
}
