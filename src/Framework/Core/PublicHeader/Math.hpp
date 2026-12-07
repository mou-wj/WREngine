#pragma once

#include "Matrix.hpp"
#include "Vector.hpp"
#include <type_traits>

namespace Core {

    template<typename V>
    V Normalize(const V& v)
    {
        auto len = v.Length();

        if (len <= 0)
        {
            return v;
        }

        return v / len;
    }

    template<typename V>
    auto Distance(
        const V& a,
        const V& b)
    {
        return (a - b).Length();
    }

    template<typename V, typename T>
    V Lerp(
        const V& a,
        const V& b,
        T t)
    {
        return a * (T(1) - t)
            + b * t;
    }

    using Float4x4 = Mat4;


    template<typename T>
    constexpr T Pi()
    {
        static_assert(
            std::is_floating_point_v<T>,
            "Pi only supports floating point types");

        return static_cast<T>(
            3.1415926535897932384626433832795);
    }

    template<typename T>
    constexpr T DegToRad(T degree)
    {
        static_assert(
            std::is_floating_point_v<T>,
            "DegToRad only supports floating point types");

        return degree *
            (Pi<T>() / static_cast<T>(180.0));
    }

    template<typename T>
    constexpr T RadToDeg(T radian)
    {
        static_assert(
            std::is_floating_point_v<T>,
            "RadToDeg only supports floating point types");

        return radian *
            (static_cast<T>(180.0) / Pi<T>());
    }

} // namespace Core