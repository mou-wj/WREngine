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

    // Interpolate rotations along the shorter arc for alpha in [0, 1].
    template<typename T>
    Quaternion<T> Slerp(const Quaternion<T>& from, const Quaternion<T>& to, T alpha)
    {
        const auto start = from.Normalized();
        auto target = to.Normalized();
        T cosine = start.X * target.X + start.Y * target.Y + start.Z * target.Z + start.W * target.W;
        if (cosine < T(0))
        {
            target = {-target.X, -target.Y, -target.Z, -target.W};
            cosine = -cosine;
        }

        T startWeight = T(1) - alpha;
        T targetWeight = alpha;
        // Near identical rotations, the normalized linear blend avoids dividing by a small sine.
        if (cosine < T(0.9995))
        {
            const T angle = std::acos(cosine);
            const T inverseSine = T(1) / std::sin(angle);
            startWeight = std::sin(startWeight * angle) * inverseSine;
            targetWeight = std::sin(targetWeight * angle) * inverseSine;
        }

        return Quaternion<T>{start.X * startWeight + target.X * targetWeight,
            start.Y * startWeight + target.Y * targetWeight, start.Z * startWeight + target.Z * targetWeight,
            start.W * startWeight + target.W * targetWeight}.Normalized();
    }

    using Quat = Quaternion<float>;
    using Quatd = Quaternion<double>;
}
