#pragma once

#include "Math.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace Core
{
    // Apply the named fixed axes in the written order (extrinsic rotation).
    enum class EEulerOrder { XYZ, XZY, YXZ, YZX, ZXY, ZYX };

    template<typename T>
    struct Quaternion
    {
        static_assert(std::is_floating_point_v<T>, "Quaternion scalar type must be floating point");

        // Same packed XYZW layout and component access convention as Core::Vec4.
        union
        {
            std::array<T, 4> Components;
            struct { T X, Y, Z, W; };
        };

        constexpr Quaternion() : Quaternion(0, 0, 0, 1) {}
        constexpr Quaternion(T x, T y, T z, T w) : X(x), Y(y), Z(z), W(w) {}
        constexpr Quaternion(T real, const Vec3<T>& imaginary) : Quaternion(imaginary.X, imaginary.Y, imaginary.Z, real) {}

        template<typename U>
        explicit constexpr Quaternion(const Quaternion<U>& q)
            : Quaternion(static_cast<T>(q.X), static_cast<T>(q.Y), static_cast<T>(q.Z), static_cast<T>(q.W)) {}

        static constexpr Quaternion FromWXYZ(T w, T x, T y, T z) { return {x, y, z, w}; }
        static constexpr Quaternion Identity() { return {}; }
        // The mathematical zero has no orientation.
        static constexpr Quaternion Zero() { return {0, 0, 0, 0}; }

        constexpr T GetReal() const { return W; }
        Vec3<T> GetImaginary() const { return {X, Y, Z}; }
        T* Data() { return Components.data(); }
        const T* Data() const { return Components.data(); }
        T& operator[](std::size_t index) { return Components[index]; }
        const T& operator[](std::size_t index) const { return Components[index]; }

        // Addition, subtraction, and scalar products operate on raw components.
        constexpr Quaternion operator+() const { return *this; }
        constexpr Quaternion operator-() const { return {-X, -Y, -Z, -W}; }
        constexpr Quaternion operator+(const Quaternion& rhs) const { return {X + rhs.X, Y + rhs.Y, Z + rhs.Z, W + rhs.W}; }
        constexpr Quaternion operator-(const Quaternion& rhs) const { return {X - rhs.X, Y - rhs.Y, Z - rhs.Z, W - rhs.W}; }

        // Hamilton product. In a rotation composition, the right operand acts first.
        constexpr Quaternion operator*(const Quaternion& rhs) const
        {
            return {W * rhs.X + X * rhs.W + Y * rhs.Z - Z * rhs.Y,
                W * rhs.Y - X * rhs.Z + Y * rhs.W + Z * rhs.X,
                W * rhs.Z + X * rhs.Y - Y * rhs.X + Z * rhs.W,
                W * rhs.W - X * rhs.X - Y * rhs.Y - Z * rhs.Z};
        }

        // Right division, A / B = A * B^-1.
        Quaternion operator/(const Quaternion& rhs) const { return *this * rhs.Inverse(); }
        constexpr Quaternion operator*(T scalar) const { return {X * scalar, Y * scalar, Z * scalar, W * scalar}; }
        friend constexpr Quaternion operator*(T scalar, const Quaternion& q) { return q * scalar; }

        Quaternion operator/(T scalar) const
        {
            if (scalar == T(0) || !std::isfinite(scalar))
            {
                throw std::domain_error("Quaternion division requires a finite nonzero scalar");
            }
            return {X / scalar, Y / scalar, Z / scalar, W / scalar};
        }

        constexpr Quaternion& operator+=(const Quaternion& rhs) { return *this = *this + rhs; }
        constexpr Quaternion& operator-=(const Quaternion& rhs) { return *this = *this - rhs; }
        constexpr Quaternion& operator*=(const Quaternion& rhs) { return *this = *this * rhs; }
        Quaternion& operator/=(const Quaternion& rhs) { return *this = *this / rhs; }
        constexpr Quaternion& operator*=(T scalar) { return *this = *this * scalar; }
        Quaternion& operator/=(T scalar) { return *this = *this / scalar; }

        constexpr bool operator==(const Quaternion& rhs) const { return X == rhs.X && Y == rhs.Y && Z == rhs.Z && W == rhs.W; }
        constexpr bool operator!=(const Quaternion& rhs) const { return !(*this == rhs); }
        constexpr T Dot(const Quaternion& rhs) const { return X * rhs.X + Y * rhs.Y + Z * rhs.Z + W * rhs.W; }
        constexpr T LengthSquared() const { return Dot(*this); }
        T Length() const { return std::hypot(std::hypot(X, Y), std::hypot(Z, W)); }
        constexpr Quaternion Conjugate() const { return {-X, -Y, -Z, W}; }

        // Scale before squaring to retain small or large finite inputs. Failure leaves the input unchanged.
        bool TryNormalize()
        {
            const T scale = MaxComponent();
            if (scale == T(0) || !IsFinite())
            {
                return false;
            }
            const auto scaled = *this / scale;
            *this = scaled * (T(1) / std::sqrt(scaled.LengthSquared()));
            return true;
        }

        // Zero and non-finite inputs are domain errors.
        Quaternion Normalized() const
        {
            auto result = *this;
            if (!result.TryNormalize())
            {
                throw std::domain_error("Cannot normalize a zero or non-finite quaternion");
            }
            return result;
        }
        void Normalize() { *this = Normalized(); }

        // Compute conjugate / squared length without overflowing the intermediate square.
        // Failure leaves result unchanged.
        bool TryInverse(Quaternion& result) const
        {
            const T scale = MaxComponent();
            if (scale == T(0) || !IsFinite())
            {
                return false;
            }
            const auto scaled = *this / scale;
            const auto inverse = (scaled.Conjugate() / scaled.LengthSquared()) / scale;
            if (!inverse.IsFinite())
            {
                return false;
            }
            result = inverse;
            return true;
        }

        Quaternion Inverse() const
        {
            Quaternion inverse;
            if (!TryInverse(inverse))
            {
                throw std::domain_error("Quaternion inverse is undefined or outside the scalar range");
            }
            return inverse;
        }

        // Component tolerances are absolute. IsNormalized uses squared-length error.
        static constexpr T DefaultTolerance() { return T(32) * std::numeric_limits<T>::epsilon(); }
        bool IsZero(T tolerance = DefaultTolerance()) const { return IsFinite() && MaxComponent() <= tolerance; }
        bool IsIdentity(T tolerance = DefaultTolerance()) const { return NearlyEqual(Identity(), tolerance); }
        bool IsNormalized(T tolerance = DefaultTolerance()) const { return IsFinite() && std::abs(LengthSquared() - T(1)) <= tolerance; }
        bool IsFinite() const { return std::isfinite(X) && std::isfinite(Y) && std::isfinite(Z) && std::isfinite(W); }
        bool HasNaN() const { return std::isnan(X) || std::isnan(Y) || std::isnan(Z) || std::isnan(W); }
        bool HasInf() const { return std::isinf(X) || std::isinf(Y) || std::isinf(Z) || std::isinf(W); }
        bool NearlyEqual(const Quaternion& rhs, T tolerance = DefaultTolerance()) const { return (*this - rhs).IsZero(tolerance); }

        // Angle tolerance is in radians. Q and -Q are equivalent here.
        bool IsSameRotation(const Quaternion& rhs, T angleTolerance = DefaultTolerance()) const
        {
            auto a = *this;
            auto b = rhs;
            return a.TryNormalize() && b.TryNormalize() && UnitAngularDistance(a, b) <= angleTolerance;
        }

        // Prefer positive W, then the first nonzero positive X, Y, or Z at an exact half turn.
        constexpr Quaternion Canonicalized() const
        {
            const T first = W != 0 ? W : X != 0 ? X : Y != 0 ? Y : Z;
            return first < 0 ? -*this : *this;
        }
        constexpr void Canonicalize() { *this = Canonicalized(); }
        constexpr Quaternion AlignedHemisphere(const Quaternion& reference) const { return Dot(reference) < 0 ? -*this : *this; }

        // Rotation methods accept finite nonzero orientations and normalize as needed. Angles are radians.
        // A zero axis is only meaningful with a zero angle.
        static Quaternion FromAxisAngle(const Vec3<T>& axis, T angle)
        {
            if (!std::isfinite(angle) || !IsFiniteVector(axis))
            {
                throw std::domain_error("Axis-angle rotation requires finite inputs");
            }
            if (angle == T(0))
            {
                return Identity();
            }
            const T half = angle / T(2);
            return {std::cos(half), UnitVector(axis) * std::sin(half)};
        }

        static Quaternion RotationX(T angle) { return FromAxisAngle({1, 0, 0}, angle); }
        static Quaternion RotationY(T angle) { return FromAxisAngle({0, 1, 0}, angle); }
        static Quaternion RotationZ(T angle) { return FromAxisAngle({0, 0, 1}, angle); }

        // The angle components always identify X/Y/Z, independent of the order.
        static Quaternion FromEuler(const Vec3<T>& angles, EEulerOrder order)
        {
            const auto [i, j, k] = EulerAxes(order);
            const std::array<Quaternion, 3> rotations{RotationX(angles.X), RotationY(angles.Y), RotationZ(angles.Z)};
            return (rotations[k] * rotations[j] * rotations[i]).Normalized();
        }

        // Read a proper rotation block. In a 4x4 matrix, translation and the last row are ignored.
        template<std::size_t N>
            requires (N == 3 || N == 4)
        static Quaternion FromRotationMatrix(const Matrix<T, N, N>& matrix)
        {
            return FromBasis({matrix(0, 0), matrix(1, 0), matrix(2, 0)}, {matrix(0, 1), matrix(1, 1), matrix(2, 1)},
                {matrix(0, 2), matrix(1, 2), matrix(2, 2)});
        }

        // The three columns must form a finite, orthonormal right-handed basis.
        static Quaternion FromBasis(const Vec3<T>& x, const Vec3<T>& y, const Vec3<T>& z)
        {
            const T tolerance = DefaultTolerance() * T(4);
            if (!IsFiniteVector(x) || !IsFiniteVector(y) || !IsFiniteVector(z) ||
                std::abs(x.LengthSquared() - T(1)) > tolerance || std::abs(y.LengthSquared() - T(1)) > tolerance ||
                std::abs(z.LengthSquared() - T(1)) > tolerance || std::abs(Core::Dot(x, y)) > tolerance ||
                std::abs(Core::Dot(y, z)) > tolerance || std::abs(Core::Dot(z, x)) > tolerance ||
                Core::Dot(Cross(x, y), z) <= T(0))
            {
                throw std::domain_error("Quaternion conversion requires a proper orthonormal rotation basis");
            }
            // At a half turn W vanishes. Recover the largest imaginary component first.
            const T trace = x.X + y.Y + z.Z;
            Quaternion q;
            if (trace > T(0))
            {
                const T s = T(2) * std::sqrt(T(1) + trace);
                q = {(y.Z - z.Y) / s, (z.X - x.Z) / s, (x.Y - y.X) / s, s / T(4)};
            }
            else if (x.X >= y.Y && x.X >= z.Z)
            {
                const T s = T(2) * std::sqrt(T(1) + x.X - y.Y - z.Z);
                q = {s / T(4), (y.X + x.Y) / s, (z.X + x.Z) / s, (y.Z - z.Y) / s};
            }
            else if (y.Y >= z.Z)
            {
                const T s = T(2) * std::sqrt(T(1) + y.Y - x.X - z.Z);
                q = {(y.X + x.Y) / s, s / T(4), (z.Y + y.Z) / s, (z.X - x.Z) / s};
            }
            else
            {
                const T s = T(2) * std::sqrt(T(1) + z.Z - x.X - y.Y);
                q = {(z.X + x.Z) / s, (z.Y + y.Z) / s, s / T(4), (x.Y - y.X) / s};
            }
            return q.Normalized();
        }

        // Shortest rotation between two nonzero directions. Antiparallel inputs use a deterministic transverse axis.
        static Quaternion FromToRotation(const Vec3<T>& from, const Vec3<T>& to)
        {
            const auto a = UnitVector(from);
            const auto b = UnitVector(to);
            const auto axis = Cross(a, b);
            const T sine = VectorLength(axis);
            const T cosine = std::clamp(Core::Dot(a, b), T(-1), T(1));
            if (sine == T(0))
            {
                return cosine >= T(0) ? Identity() : Quaternion(0, UnitVector(Cross(a, LeastAlignedAxis(a))));
            }
            const T half = std::atan2(sine, cosine) / T(2);
            return Quaternion(std::cos(half), UnitVector(axis) * std::sin(half)).Normalized();
        }

        // Local +Z forward, +Y as close to up as possible. Parallel inputs use a transverse fallback up.
        static Quaternion LookRotation(const Vec3<T>& forward, const Vec3<T>& up)
        {
            const auto z = UnitVector(forward);
            auto right = Cross(UnitVector(up), z);
            if (VectorLength(right) <= DefaultTolerance())
            {
                right = Cross(LeastAlignedAxis(z), z);
            }
            const auto x = UnitVector(right);
            return FromBasis(x, Cross(z, x), z);
        }

        // Active rotation acting on column vectors. Matrix4 adds the homogeneous identity row and column.
        Matrix<T, 3, 3> ToMatrix3() const
        {
            const auto q = Normalized();
            const T x = q.X, y = q.Y, z = q.Z, w = q.W;
            const T two = T(2);
            return {T(1) - two * (y * y + z * z), two * (x * y - w * z), two * (x * z + w * y),
                two * (x * y + w * z), T(1) - two * (x * x + z * z), two * (y * z - w * x),
                two * (x * z - w * y), two * (y * z + w * x), T(1) - two * (x * x + y * y)};
        }

        Matrix<T, 4, 4> ToMatrix4() const
        {
            const auto r = ToMatrix3();
            return {r(0, 0), r(0, 1), r(0, 2), 0, r(1, 0), r(1, 1), r(1, 2), 0,
                r(2, 0), r(2, 1), r(2, 2), 0, 0, 0, 0, 1};
        }

        // One equivalent extrinsic solution. At gimbal lock, the last applied angle is zero.
        Vec3<T> ToEuler(EEulerOrder order) const
        {
            const auto q = Normalized();
            const auto [i, j, k] = EulerAxes(order);
            const T sign = (i + 1) % 3 == j ? T(1) : T(-1);
            // Express the imaginary part in the permuted XYZ axes, preserving handedness.
            const T x = sign * q[i], y = sign * q[j], z = sign * q[k];
            const T sinSum = x + z, cosSum = q.W - y;
            const T sinDifference = x - z, cosDifference = q.W + y;
            const T sumLength = std::hypot(sinSum, cosSum);
            const T differenceLength = std::hypot(sinDifference, cosDifference);

            // The pairs encode (first +/- last) / 2, scaled by cos(middle/2) -/+ sin(middle/2).
            Vec3<T> angles;
            angles[j] = sign * T(2) * std::atan2(differenceLength - sumLength, differenceLength + sumLength);
            const T period = T(2) * Pi<T>();
            constexpr T lockTolerance = T(4) * std::numeric_limits<T>::epsilon();
            if (std::min(sumLength, differenceLength) <= lockTolerance)
            {
                const T observable = sumLength > differenceLength ? std::atan2(sinSum, cosSum) : std::atan2(sinDifference, cosDifference);
                angles[i] = sign * std::remainder(T(2) * observable, period);
            }
            else
            {
                const T sum = std::atan2(sinSum, cosSum);
                const T difference = std::atan2(sinDifference, cosDifference);
                angles[i] = sign * std::remainder(sum + difference, period);
                angles[k] = sign * std::remainder(sum - difference, period);
            }
            return angles;
        }

        // Principal axis-angle in [0, Pi]. Identity uses +X as its arbitrary axis.
        void ToAxisAngle(Vec3<T>& axis, T& angle) const
        {
            const auto q = Normalized().Canonicalized();
            const auto imaginary = q.GetImaginary();
            const T sine = VectorLength(imaginary);
            axis = sine == T(0) ? Vec3<T>{1, 0, 0} : UnitVector(imaginary);
            angle = T(2) * std::atan2(sine, q.W);
        }

        Vec3<T> GetRotationAxis() const
        {
            Vec3<T> axis;
            T angle;
            ToAxisAngle(axis, angle);
            return axis;
        }
        T GetRotationAngle() const
        {
            Vec3<T> axis;
            T angle;
            ToAxisAngle(axis, angle);
            return angle;
        }

        // Rotate the local unit axes. Right, Up, and Forward denote +X, +Y, and +Z.
        Vec3<T> GetAxisX() const { return RotateVector({1, 0, 0}); }
        Vec3<T> GetAxisY() const { return RotateVector({0, 1, 0}); }
        Vec3<T> GetAxisZ() const { return RotateVector({0, 0, 1}); }
        Vec3<T> GetRight() const { return GetAxisX(); }
        Vec3<T> GetUp() const { return GetAxisY(); }
        Vec3<T> GetForward() const { return GetAxisZ(); }

        // Rotation-vector length is the angle in radians. Its direction is the rotation axis.
        Vec3<T> ToRotationVector() const
        {
            Vec3<T> axis;
            T angle;
            ToAxisAngle(axis, angle);
            return axis * angle;
        }
        static Quaternion FromRotationVector(const Vec3<T>& vector) { return FromAxisAngle(vector, VectorLength(vector)); }

        // Q * P * Q^-1 using cross products with a normalized orientation.
        Vec3<T> RotateVector(const Vec3<T>& vector) const { return RotateUnit(Normalized(), vector); }
        Vec3<T> InverseRotateVector(const Vec3<T>& vector) const { return RotateUnit(Normalized().Conjugate(), vector); }
        Vec3<T> operator*(const Vec3<T>& vector) const { return RotateVector(vector); }

        // World deltas pre-multiply and local deltas post-multiply.
        Quaternion ApplyWorldRotation(const Quaternion& delta) const { return LocalToWorld(*this, delta); }
        Quaternion ApplyLocalRotation(const Quaternion& delta) const { return LocalToWorld(delta, *this); }

        static Quaternion GetWorldDelta(const Quaternion& from, const Quaternion& to)
        {
            return (to.Normalized() * from.Normalized().Conjugate()).Normalized();
        }

        static Quaternion GetLocalDelta(const Quaternion& from, const Quaternion& to) { return WorldToLocal(to, from); }

        // Shortest orientation separation in [0, Pi], measured in radians.
        static T AngularDistance(const Quaternion& a, const Quaternion& b)
        {
            return UnitAngularDistance(a.Normalized(), b.Normalized());
        }

        // Convert orientations between pure-rotation spaces.
        static Quaternion LocalToWorld(const Quaternion& local, const Quaternion& parent)
        {
            return (parent.Normalized() * local.Normalized()).Normalized();
        }
        static Quaternion WorldToLocal(const Quaternion& world, const Quaternion& parent)
        {
            return (parent.Normalized().Conjugate() * world.Normalized()).Normalized();
        }
        static Quaternion TransformOrientation(const Quaternion& orientation, const Quaternion& spaceRotation)
        {
            return LocalToWorld(orientation, spaceRotation);
        }

        // Re-express the rotation operator under a basis change using conjugation.
        static Quaternion ChangeRotationBasis(const Quaternion& rotation, const Quaternion& spaceRotation)
        {
            const auto basis = spaceRotation.Normalized();
            return (basis * rotation.Normalized() * basis.Conjugate()).Normalized();
        }

        // Interpolators support finite alpha outside [0,1]. Lerp acts on the raw components.
        static Quaternion Lerp(const Quaternion& a, const Quaternion& b, T alpha)
        {
            if (!std::isfinite(alpha))
            {
                throw std::domain_error("Quaternion interpolation requires finite alpha");
            }
            return Core::Lerp(a, b, alpha);
        }

        // A zero linear blend (e.g. unaligned antipodes at alpha=0.5) is undefined.
        static Quaternion Nlerp(const Quaternion& a, const Quaternion& b, T alpha, bool bShortestPath = true)
        {
            const auto start = a.Normalized();
            const auto target = b.Normalized();
            return Lerp(start, bShortestPath ? target.AlignedHemisphere(start) : target, alpha).Normalized();
        }

        // Constant angular speed. Exact long-path antipodes use a deterministic transverse direction.
        static Quaternion Slerp(const Quaternion& a, const Quaternion& b, T alpha, bool bShortestPath = true)
        {
            if (!std::isfinite(alpha))
            {
                throw std::domain_error("Quaternion interpolation requires finite alpha");
            }
            const auto start = a.Normalized();
            const auto end = b.Normalized();
            const auto target = bShortestPath ? end.AlignedHemisphere(start) : end;
            if (alpha == T(0) || start == target)
            {
                return start;
            }
            if (alpha == T(1))
            {
                return target;
            }

            const T cosine = std::clamp(start.Dot(target), T(-1), T(1));
            // Project the closer signed endpoint difference to avoid cancellation near either pole.
            const auto difference = cosine >= T(0) ? target - start : target + start;
            auto tangent = difference - start * start.Dot(difference);
            const T sine = tangent.Length();
            T angle = std::atan2(sine, cosine);
            if (target == -start)
            {
                auto axis = Zero();
                std::size_t index = 0;
                for (std::size_t i = 1; i < 4; ++i)
                {
                    if (std::abs(start[i]) < std::abs(start[index]))
                    {
                        index = i;
                    }
                }
                axis[index] = T(1);
                tangent = axis - start * start[index];
                angle = Pi<T>();
            }
            else if (sine <= DefaultTolerance() && cosine >= T(0) && alpha >= T(0) && alpha <= T(1))
            {
                return Lerp(start, target, alpha).Normalized();
            }
            tangent.Normalize();
            const T phase = alpha * angle;
            return (start * std::cos(phase) + tangent * std::sin(phase)).Normalized();
        }

        // Spherical cubic interpolation with a control orientation at each endpoint.
        static Quaternion Squad(const Quaternion& a, const Quaternion& b, const Quaternion& controlA,
            const Quaternion& controlB, T alpha)
        {
            return Slerp(Slerp(a, b, alpha), Slerp(controlA, controlB, alpha), T(2) * alpha * (T(1) - alpha));
        }

        // Align neighboring signs, then average their logarithms in the current key's local space.
        static Quaternion ComputeSquadControl(const Quaternion& previous, const Quaternion& current, const Quaternion& next)
        {
            const auto q = current.Normalized();
            const auto inverse = q.Conjugate();
            const auto before = (inverse * previous.Normalized().AlignedHemisphere(q)).Log();
            const auto after = (inverse * next.Normalized().AlignedHemisphere(q)).Log();
            return (q * ((before + after) * T(-0.25)).Exp()).Normalized();
        }

        // Move along the shortest arc by at most maxAngleDelta radians, without overshoot.
        static Quaternion RotateTowards(const Quaternion& from, const Quaternion& to, T maxAngleDelta)
        {
            if (!std::isfinite(maxAngleDelta) || maxAngleDelta < T(0))
            {
                throw std::domain_error("Maximum rotation step must be finite and nonnegative");
            }
            const T angle = AngularDistance(from, to);
            return angle <= maxAngleDelta ? to.Normalized() : Slerp(from, to, maxAngleDelta / angle);
        }

        // General exponential, without normalization. Non-representable finite inputs raise overflow_error.
        Quaternion Exp() const
        {
            if (!IsFinite())
            {
                throw std::domain_error("Quaternion exponential requires finite inputs");
            }
            const auto imaginary = GetImaginary();
            const T angle = VectorLength(imaginary);
            const T magnitude = std::exp(W);
            const auto direction = angle == T(0) ? Vec3<T>{} : UnitVector(imaginary);
            const Quaternion result(magnitude * std::cos(angle), direction * (magnitude * std::sin(angle)));
            if (!result.IsFinite())
            {
                throw std::overflow_error("Quaternion exponential exceeds the scalar range");
            }
            return result;
        }

        // Principal logarithm. Negative real numbers choose +X for the imaginary Pi branch.
        Quaternion Log() const
        {
            const T scale = MaxComponent();
            if (scale == T(0) || !IsFinite())
            {
                throw std::domain_error("Quaternion logarithm requires a finite nonzero quaternion");
            }
            const auto scaled = *this / scale;
            const auto imaginary = GetImaginary();
            const T angle = std::atan2(VectorLength(scaled.GetImaginary()), scaled.W);
            const auto axis = X == 0 && Y == 0 && Z == 0 ? Vec3<T>{1, 0, 0} : UnitVector(imaginary);
            return {std::log(scale) + std::log(scaled.Length()), axis * angle};
        }

        // Principal power. Zero raised to a positive exponent is zero. Other zero powers are undefined.
        Quaternion Pow(T exponent) const
        {
            if (!std::isfinite(exponent) || !IsFinite())
            {
                throw std::domain_error("Quaternion power requires finite inputs");
            }
            if (MaxComponent() == T(0) && exponent > T(0))
            {
                return Zero();
            }
            return exponent == T(1) ? *this : (Log() * exponent).Exp();
        }
        Quaternion Sqrt() const { return Pow(T(0.5)); }

        // Scale the principal rotation angle about the same axis.
        Quaternion ScaleRotationAngle(T scale) const
        {
            Vec3<T> axis;
            T angle;
            ToAxisAngle(axis, angle);
            return FromAxisAngle(axis, angle * scale);
        }

        // Q = swing * twist. A degenerate projection at an orthogonal half turn uses identity twist.
        void DecomposeSwingTwist(const Vec3<T>& twistAxis, Quaternion& swing, Quaternion& twist) const
        {
            const auto axis = UnitVector(twistAxis);
            const auto q = Normalized();
            Quaternion projected(q.W, axis * Core::Dot(q.GetImaginary(), axis));
            if (projected.IsZero())
            {
                projected = Identity();
            }
            else
            {
                projected.Normalize();
            }
            swing = (q * projected.Conjugate()).Normalized();
            twist = projected;
        }

        Quaternion GetSwing(const Vec3<T>& axis) const
        {
            Quaternion swing, twist;
            DecomposeSwingTwist(axis, swing, twist);
            return swing;
        }
        Quaternion GetTwist(const Vec3<T>& axis) const
        {
            Quaternion swing, twist;
            DecomposeSwingTwist(axis, swing, twist);
            return twist;
        }

        // Signed principal twist angle in [-Pi, Pi] relative to the supplied axis.
        T GetTwistAngle(const Vec3<T>& axis) const
        {
            const auto twist = GetTwist(axis).Canonicalized();
            return T(2) * std::atan2(Core::Dot(twist.GetImaginary(), UnitVector(axis)), twist.W);
        }

        // Derivatives in quaternion coordinates for angular velocity in radians per second.
        Quaternion GetWorldDerivative(const Vec3<T>& angularVelocity) const
        {
            return (PureAngularVelocity(angularVelocity) * T(0.5)) * Normalized();
        }
        Quaternion GetLocalDerivative(const Vec3<T>& angularVelocity) const
        {
            return Normalized() * (PureAngularVelocity(angularVelocity) * T(0.5));
        }

        // Exact orientation step for constant angular velocity over a finite signed interval in seconds.
        Quaternion IntegrateWorldAngularVelocity(const Vec3<T>& angularVelocity, T deltaTime) const
        {
            return ApplyWorldRotation(AngularVelocityStep(angularVelocity, deltaTime));
        }
        Quaternion IntegrateLocalAngularVelocity(const Vec3<T>& angularVelocity, T deltaTime) const
        {
            return ApplyLocalRotation(AngularVelocityStep(angularVelocity, deltaTime));
        }

        // Shortest-arc equivalent average velocity over a positive finite time interval.
        static Vec3<T> ComputeWorldAngularVelocity(const Quaternion& previous, const Quaternion& current, T deltaTime)
        {
            return ToAngularVelocity(GetWorldDelta(previous, current), deltaTime);
        }
        static Vec3<T> ComputeLocalAngularVelocity(const Quaternion& previous, const Quaternion& current, T deltaTime)
        {
            return ToAngularVelocity(GetLocalDelta(previous, current), deltaTime);
        }

        // Normalized weighted sum, with finite nonnegative weights and zero-weight entries ignored.
        // Empty and all-zero inputs are undefined.
        static Quaternion WeightedBlend(const Quaternion* quaternions, const T* weights, std::size_t count)
        {
            if (!weights)
            {
                throw std::domain_error("Weighted quaternion blend requires a weight array");
            }
            return Blend(quaternions, weights, count);
        }
        // Equal-weight approximation with hemisphere alignment.
        static Quaternion Average(const Quaternion* quaternions, std::size_t count) { return Blend(quaternions, nullptr, count); }

    private:
        T MaxComponent() const { return std::max({std::abs(X), std::abs(Y), std::abs(Z), std::abs(W)}); }
        static bool IsFiniteVector(const Vec3<T>& v) { return std::isfinite(v.X) && std::isfinite(v.Y) && std::isfinite(v.Z); }
        static T VectorLength(const Vec3<T>& v) { return std::hypot(v.X, v.Y, v.Z); }

        static Vec3<T> UnitVector(const Vec3<T>& v)
        {
            const T scale = std::max({std::abs(v.X), std::abs(v.Y), std::abs(v.Z)});
            if (scale == T(0) || !IsFiniteVector(v))
            {
                throw std::domain_error("Quaternion rotation requires a finite nonzero direction");
            }
            const auto scaled = v / scale;
            return scaled / std::sqrt(scaled.LengthSquared());
        }

        static Vec3<T> LeastAlignedAxis(const Vec3<T>& v)
        {
            const T x = std::abs(v.X), y = std::abs(v.Y), z = std::abs(v.Z);
            if (x <= y && x <= z)
            {
                return {1, 0, 0};
            }
            return y <= z ? Vec3<T>{0, 1, 0} : Vec3<T>{0, 0, 1};
        }

        static std::array<std::size_t, 3> EulerAxes(EEulerOrder order)
        {
            switch (order)
            {
            case EEulerOrder::XYZ: return {0, 1, 2};
            case EEulerOrder::XZY: return {0, 2, 1};
            case EEulerOrder::YXZ: return {1, 0, 2};
            case EEulerOrder::YZX: return {1, 2, 0};
            case EEulerOrder::ZXY: return {2, 0, 1};
            case EEulerOrder::ZYX: return {2, 1, 0};
            }
            throw std::domain_error("Unknown Euler rotation order");
        }

        static Vec3<T> RotateUnit(const Quaternion& unit, const Vec3<T>& vector)
        {
            const auto imaginary = unit.GetImaginary();
            const auto twiceCross = Cross(imaginary, vector) * T(2);
            return vector + twiceCross * unit.W + Cross(imaginary, twiceCross);
        }

        static T UnitAngularDistance(const Quaternion& a, const Quaternion& b)
        {
            const auto aligned = b.AlignedHemisphere(a);
            return T(4) * std::atan2((a - aligned).Length(), (a + aligned).Length());
        }

        static Quaternion PureAngularVelocity(const Vec3<T>& angularVelocity)
        {
            if (!IsFiniteVector(angularVelocity))
            {
                throw std::domain_error("Angular velocity must be finite");
            }
            return {T(0), angularVelocity};
        }

        static Quaternion AngularVelocityStep(const Vec3<T>& angularVelocity, T deltaTime)
        {
            if (!std::isfinite(deltaTime) || !IsFiniteVector(angularVelocity))
            {
                throw std::domain_error("Angular velocity integration requires a finite velocity and time");
            }
            return FromRotationVector(angularVelocity * deltaTime);
        }

        static Vec3<T> ToAngularVelocity(const Quaternion& delta, T deltaTime)
        {
            if (!std::isfinite(deltaTime) || deltaTime <= T(0))
            {
                throw std::domain_error("Angular velocity estimation requires positive finite time");
            }
            const auto result = delta.ToRotationVector() / deltaTime;
            if (!IsFiniteVector(result))
            {
                throw std::overflow_error("Angular velocity exceeds the scalar range");
            }
            return result;
        }

        static Quaternion Blend(const Quaternion* quaternions, const T* weights, std::size_t count)
        {
            if (!quaternions || count == 0)
            {
                throw std::domain_error("Quaternion blend requires at least one rotation");
            }
            std::size_t referenceIndex = 0;
            T largestWeight = weights ? T(0) : T(1);
            if (weights)
            {
                for (std::size_t i = 0; i < count; ++i)
                {
                    const T weight = weights[i];
                    if (!std::isfinite(weight) || weight < T(0))
                    {
                        throw std::domain_error("Quaternion blend weights must be finite and nonnegative");
                    }
                    if (weight > largestWeight)
                    {
                        largestWeight = weight;
                        referenceIndex = i;
                    }
                }
            }
            if (largestWeight == T(0))
            {
                throw std::domain_error("Quaternion blend requires at least one positive weight");
            }
            const auto reference = quaternions[referenceIndex].Normalized().Canonicalized();
            auto sum = Zero();
            for (std::size_t i = 0; i < count; ++i)
            {
                if (!weights || weights[i] > T(0))
                {
                    const auto q = quaternions[i].Normalized().Canonicalized().AlignedHemisphere(reference);
                    sum += q * (weights ? weights[i] / largestWeight : T(1));
                }
            }
            return sum.Normalized();
        }
    };

    // Legacy free-function entry point retains its invalid-orientation fallback.
    template<typename T>
    Quaternion<T> Slerp(const Quaternion<T>& from, const Quaternion<T>& to, T alpha)
    {
        auto start = from;
        auto target = to;
        if (!start.TryNormalize())
        {
            start = Quaternion<T>::Identity();
        }
        if (!target.TryNormalize())
        {
            target = Quaternion<T>::Identity();
        }
        return Quaternion<T>::Slerp(start, target, alpha);
    }

    using Quat = Quaternion<float>;
    using Quatd = Quaternion<double>;
}
