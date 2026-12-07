#pragma once

#include <algorithm>
#include <cmath>
#include <type_traits>

namespace Core
{
    template<typename T>
    struct Quaternion
    {
        static_assert(std::is_floating_point_v<T>, "Quaternion scalar type must be floating point");

        T X = T(0);
        T Y = T(0);
        T Z = T(0);
        T W = T(1);

        constexpr Quaternion() = default;
        constexpr Quaternion(T x, T y, T z, T w) : X(x), Y(y), Z(z), W(w) {}

        // A zero or non-finite quaternion falls back to the identity rotation.
        Quaternion Normalized() const
        {
            if (!std::isfinite(X) || !std::isfinite(Y) || !std::isfinite(Z) || !std::isfinite(W))
            {
                return {};
            }
            const T scale = std::max<T>({std::abs(X), std::abs(Y), std::abs(Z), std::abs(W)});
            if (scale == T(0))
            {
                return {};
            }

            // Rescale before squaring so very large or small finite components stay usable.
            const T x = X / scale;
            const T y = Y / scale;
            const T z = Z / scale;
            const T w = W / scale;
            const T inverseLength = T(1) / std::sqrt(x * x + y * y + z * z + w * w);
            return {x * inverseLength, y * inverseLength, z * inverseLength, w * inverseLength};
        }
    };

    using Quat = Quaternion<float>;
    using Quatd = Quaternion<double>;
}
