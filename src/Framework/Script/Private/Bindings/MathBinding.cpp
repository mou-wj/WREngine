#include "Bindings.h"
#include "Transform.hpp"
#include <pybind11/operators.h>

namespace Script
{
    void ValidateVector(const Float3& vector)
    {
        if (!std::isfinite(vector.X) || !std::isfinite(vector.Y) || !std::isfinite(vector.Z))
        {
            throw py::value_error("Expected finite vector components");
        }
    }

    void Transform::Validate() const
    {
        ValidateVector(Position);
        ValidateVector(Rotation);
        ValidateVector(Scale);
        if (Scale.X == 0 || Scale.Y == 0 || Scale.Z == 0)
        {
            throw py::value_error("Transform scale cannot be zero");
        }
    }

    void Transform::Apply(Engine::SceneComponent& component) const
    {
        Validate();
        component.SetLocalLocation(Position);
        component.SetLocalRotation(Rotation);
        component.SetLocalScale(Scale);
    }

    template<typename T, size_t N>
    static void BindVector(py::class_<T>& type)
    {
        type.def(py::init([](std::array<float, N> values)
            {
                T vector;
                for (size_t i = 0; i < N; ++i)
                {
                    vector[i] = values[i];
                }
                return vector;
            }), "values"_a)
            .def_readwrite("x", &T::X, "Float component.")
            .def_readwrite("y", &T::Y, "Float component.")
            .def("length", &T::Length, "Euclidean length.")
            .def("normalized", [](const T& v)
            {
                float length = v.Length();
                if (!(length > 0) || !std::isfinite(length))
                {
                    throw py::value_error("Cannot normalize this vector");
                }
                return v / length;
            }, "Return a unit vector.")
            .def("dot", [](const T& v, const T& other)
            {
                float sum = 0;
                for (size_t i = 0; i < N; ++i)
                {
                    sum += v.Data[i] * other.Data[i];
                }
                return sum;
            }, "other"_a, "Dot product.")
            .def(py::self + py::self).def(py::self - py::self)
            .def(py::self * float()).def(py::self == py::self);
        py::implicitly_convertible<py::tuple, T>();
        py::implicitly_convertible<py::list, T>();
    }

    BindingInfo RegisterMathBindings(py::module_& module)
    {
        auto vec2 = py::class_<Core::Float2>(module, "Vector2");
        vec2.def(py::init<float, float>(), "x"_a = 0, "y"_a = 0);
        BindVector<Core::Float2, 2>(vec2);

        auto vec3 = py::class_<Float3>(module, "Vector3");
        vec3.def(py::init<float, float, float>(), "x"_a = 0, "y"_a = 0, "z"_a = 0)
            .def_readwrite("z", &Float3::Z, "Float component.")
            .def("__repr__", [](Float3 v) { return py::str("Vector3({}, {}, {})").format(v.X, v.Y, v.Z); })
            .def("cross", &Core::Cross<float>, "other"_a, "Cross product.");
        BindVector<Float3, 3>(vec3);

        auto vec4 = py::class_<Core::Float4>(module, "Vector4");
        vec4.def(py::init<float, float, float, float>(), "x"_a = 0, "y"_a = 0, "z"_a = 0, "w"_a = 1)
            .def_readwrite("z", &Core::Float4::Z, "Float component.")
            .def_readwrite("w", &Core::Float4::W, "Float component.");
        BindVector<Core::Float4, 4>(vec4);
        module.attr("Color") = vec4;

        using Core::Quat;
        py::class_<Quat>(module, "Quaternion")
            .def(py::init<float, float, float, float>(), "x"_a = 0, "y"_a = 0, "z"_a = 0, "w"_a = 1)
            .def_readwrite("x", &Quat::X, "Float component.").def_readwrite("y", &Quat::Y, "Float component.")
            .def_readwrite("z", &Quat::Z, "Float component.").def_readwrite("w", &Quat::W, "Float component.")
            .def_static("from_axis_angle", [](Float3 axis, float degrees)
            {
                return Quat::FromAxisAngle(axis, Core::DegToRad(degrees));
            }, "axis"_a, "degrees"_a, "Construct a rotation in degrees.")
            .def("rotate", &Quat::RotateVector, "vector"_a, "Rotate a vector.")
            .def("normalized", &Quat::Normalized, "Return a unit quaternion.")
            .def(py::self * py::self);

        py::class_<Core::Mat4>(module, "Matrix4")
            .def(py::init([] { return Core::Mat4::Identity(); }))
            .def("at", [](const Core::Mat4& matrix, unsigned row, unsigned column)
            {
                if (row >= 4 || column >= 4)
                {
                    throw py::index_error("Expected indices 0..3");
                }
                return matrix(row, column);
            }, "row"_a, "column"_a, "Read an element.")
            .def("transform_vector", [](const Core::Mat4& matrix, Float3 v) { return Core::TransformVector(matrix, v); },
                "vector"_a, "Transform a direction without translation.")
            .def(py::self * py::self);

        py::class_<Transform>(module, "Transform", "Local translation, XYZ Euler degrees, scale.")
            .def(py::init<Float3, Float3, Float3>(), "position"_a = Float3(0, 0, 0),
                "rotation"_a = Float3(0, 0, 0), "scale"_a = Float3(1, 1, 1))
            .def_readwrite("position", &Transform::Position, "Vector3 local position in meters.")
            .def_readwrite("rotation", &Transform::Rotation, "Vector3 Euler rotation in degrees.")
            .def_readwrite("scale", &Transform::Scale, "Vector3 local scale factors.")
            .def("matrix", [](const Transform& t) { return Core::MakeTransformMatrix(t.Position, t.Rotation, t.Scale); },
                "Compose the Engine transform.");
        return {"Math", "Vector2/3/4, linear Color (Vector4), Quaternion, Matrix4 and Transform values.",
            "Use matching tuple/list lengths. XYZ Euler and axis angles are degrees. Quaternion order is xyzw. Do not normalize zero vectors.",
            "engine.Quaternion.from_axis_angle((0, 1, 0), 90).rotate((1, 0, 0))"};
    }
}
