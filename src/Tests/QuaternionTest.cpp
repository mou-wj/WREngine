#include "Quaternion.hpp"
#include "TestBase.h"
#include "Transform.hpp"
#include <iostream>
#include <random>

namespace Test
{
    namespace
    {
        void Check(bool condition, const char* message)
        {
            if (!condition)
            {
                throw std::runtime_error(message);
            }
        }

        template<typename Function>
        void CheckDomainError(Function&& call)
        {
            try
            {
                call();
            }
            catch (const std::domain_error&)
            {
                return;
            }
            throw std::runtime_error("Expected quaternion domain error");
        }

        template<typename T>
        void CheckVector(const Core::Vec3<T>& actual, const Core::Vec3<T>& expected, T tolerance, const char* message)
        {
            Check((actual - expected).Length() <= tolerance, message);
        }

        template<typename T>
        void TestQuaternion()
        {
            using Q = Core::Quaternion<T>;
            using V = Core::Vec3<T>;
            using Order = Core::EEulerOrder;
            static_assert(sizeof(Q) == 4 * sizeof(T) && offsetof(Q, W) == 3 * sizeof(T));
            static_assert(std::is_trivially_copyable_v<Q>);
            constexpr T tolerance = std::is_same_v<T, float> ? T(3e-5) : T(2e-12);
            constexpr T pi = Core::Pi<T>();
            const auto identity = Q::Identity();
            const auto zero = Q::Zero();
            const V x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
            const Q i{0, x}, j{0, y}, k{0, z};
            const Q a{1, 2, 3, 4}, b{-2, 1, 3, 2}, c{2, 5, 1, -2};

            Check(Q{} == identity && identity.IsIdentity() && zero.IsZero() && !(-identity).IsIdentity(), "Identity and zero");
            Check(Q::FromWXYZ(4, 1, 2, 3) == a && a.GetReal() == 4, "Named real/imaginary constructors");
            CheckVector(a.GetImaginary(), V{1, 2, 3}, tolerance, "Imaginary components");
            const auto converted = Q(Core::Quaternion<double>{1, 2, 3, 4});
            Check(converted == a && a.Data()[0] == 1 && a[3] == 4, "Quaternion conversion or XYZW order");
            auto copy = a;
            copy.Data()[1] = 7;
            copy[2] = 9;
            Check(copy.Y == 7 && copy.Z == 9, "Mutable contiguous XYZW components");
            Check(a.LengthSquared() == 30 && std::abs(a.Length() - std::sqrt(T(30))) <= tolerance, "Quaternion length");
            Check(a.Dot(b) == 17 && a.Conjugate() == Q{-1, -2, -3, 4}, "Dot or conjugate");
            Check(i * j == k && j * i == -k && i * i == -identity, "Hamilton product and noncommutativity");
            Check((a * b) * c == a * (b * c) && a * (b + c) == a * b + a * c, "Quaternion algebra laws");
            Check(a + b - b == a && +a == a && T(2) * a == a * T(2), "Component arithmetic and scalar left product");
            copy = a;
            copy += b;
            copy -= b;
            copy *= T(2);
            copy /= T(2);
            copy *= b;
            copy /= b;
            Check(copy.NearlyEqual(a, tolerance) && ((a / b) * b).NearlyEqual(a, tolerance), "Right division and assignment");
            Check((a * a.Inverse()).NearlyEqual(identity, tolerance), "General quaternion inverse");
            Check(a.Normalized().IsNormalized(tolerance), "General normalization");

            const auto rx = Q::RotationX(pi / 2), ry = Q::RotationY(pi / 2), rz = Q::RotationZ(pi / 2);
            CheckVector(rx * y, z, tolerance, "Positive X rotation");
            CheckVector(ry * z, x, tolerance, "Positive Y rotation");
            CheckVector(rz * x, y, tolerance, "Positive Z rotation");
            const std::array axes{x, y, z};
            const std::array perpendicular{y, z, x};
            for (std::size_t index = 0; index < axes.size(); ++index)
            {
                CheckVector(Q::FromAxisAngle(axes[index], pi) * perpendicular[index], perpendicular[index] * T(-1), tolerance, "Half turn");
                Check(Q::FromAxisAngle(axes[index], pi * T(2)).IsSameRotation(identity, tolerance), "Full turn");
            }
            CheckVector((rx * T(4)).InverseRotateVector(rx * V{1, 2, 3}), V{1, 2, 3}, tolerance, "Inverse vector rotation");
            Check(rx.IsSameRotation(-rx, tolerance) && !rx.NearlyEqual(-rx, tolerance), "Rotation double cover");
            Check((-rx).Canonicalized() == rx && (-rx).AlignedHemisphere(rx) == rx, "Quaternion sign convention");
            Check(Q::FromToRotation(x, x).IsIdentity(tolerance), "Parallel directions");
            CheckVector(Q::FromToRotation(x, -x) * x, -x, tolerance, "Antiparallel directions");
            const auto almostOpposite = V{-1, std::numeric_limits<T>::epsilon() * T(4), 0};
            CheckVector(Q::FromToRotation(x, almostOpposite) * x, almostOpposite, tolerance, "Almost-antiparallel directions");
            const auto look = Q::LookRotation(z, z);
            CheckVector(look.GetForward(), z, tolerance, "Parallel look directions");
            Check(look.GetRight().Length() > T(0.99) && look.GetUp().Length() > T(0.99), "Look basis degeneracy");
            CheckVector(identity.GetRotationAxis(), x, tolerance, "Identity rotation axis");
            Check(Q::FromAxisAngle(x * T(9), pi / 2).IsSameRotation(rx, tolerance), "Nonunit axis");
            Check(Q::FromAxisAngle({}, 0).IsIdentity(tolerance), "Undefined axis with zero angle");

            const auto orientation = rx.ApplyLocalRotation(ry);
            Check(orientation.IsSameRotation(rx * ry, tolerance) && rx.ApplyWorldRotation(ry).IsSameRotation(ry * rx, tolerance), "World/local rotation");
            Check(rx.ApplyWorldRotation(Q::GetWorldDelta(rx, orientation)).IsSameRotation(orientation, tolerance), "World delta");
            Check(rx.ApplyLocalRotation(Q::GetLocalDelta(rx, orientation)).IsSameRotation(orientation, tolerance), "Local delta");
            const auto world = Q::LocalToWorld(ry, rx);
            Check(Q::WorldToLocal(world, rx).IsSameRotation(ry, tolerance), "Parent-to-local round trip");
            Check(Q::TransformOrientation(ry, rx).IsSameRotation(world, tolerance), "Orientation space conversion");
            CheckVector(Q::ChangeRotationBasis(ry, rx) * (rx * z), rx * (ry * z), tolerance, "Rotation operator basis conversion");

            Check(Q::Lerp(zero, a, T(0.5)) == a * T(0.5), "Raw Lerp");
            Check(Q::Nlerp(identity, -rx, T(0.5)).IsNormalized(tolerance), "Nlerp normalization");
            CheckDomainError([&] { Q::Nlerp(identity, -identity, T(0.5), false); });
            Check(Q::Slerp(identity, rx, 0).IsIdentity(tolerance) && Q::Slerp(identity, rx, 1).IsSameRotation(rx, tolerance), "Slerp endpoints");
            Check(Q::Slerp(identity, -rx, T(0.5)).IsSameRotation(Q::RotationX(pi / 4), tolerance), "Slerp shortest path");
            Check(std::abs(Q::AngularDistance(identity, Q::Slerp(identity, -identity, T(0.5), false)) - pi) <= tolerance, "Slerp long antipodal path");
            Check(Q::Slerp(rx, -rx, T(0.37)).IsSameRotation(rx, tolerance), "Slerp same rotation");
            Check(Q::Slerp(identity, rx, T(2)).IsSameRotation(Q::RotationX(pi), tolerance), "Slerp extrapolation");
            const auto tinyRotation = Q::RotationX(tolerance / T(32));
            Check(Q::AngularDistance(identity, Q::Slerp(identity, tinyRotation, T(0.5))) > T(0), "Slerp tiny angle");
            for (int step = 1; step <= 4; ++step)
            {
                const auto from = Q::Slerp(identity, rx, T(step - 1) / T(4));
                const auto to = Q::Slerp(identity, rx, T(step) / T(4));
                Check(std::abs(Q::AngularDistance(from, to) - pi / T(8)) <= tolerance, "Slerp constant angular velocity");
            }
            Check(Q::RotateTowards(identity, rx, pi).IsSameRotation(rx, tolerance), "RotateTowards overshoot");
            Check(std::abs(Q::RotateTowards(identity, rx, T(0.2)).GetRotationAngle() - T(0.2)) <= tolerance, "RotateTowards maximum step");

            const auto qa = Q::RotationX(T(0.3)), qb = Q::RotationY(T(-0.5)), qc = Q::RotationZ(T(0.6)), qd = Q::RotationX(T(0.7));
            const auto ca = Q::ComputeSquadControl(qa, qa, qb);
            const auto cb = Q::ComputeSquadControl(qa, qb, qc);
            const auto cc = Q::ComputeSquadControl(qb, qc, qd);
            const T dt = T(0.001);
            const auto before = Q::Squad(qa, qb, ca, cb, T(1) - dt);
            const auto after = Q::Squad(qb, qc, cb, cc, dt);
            CheckVector(Q::ComputeWorldAngularVelocity(before, qb, dt), Q::ComputeWorldAngularVelocity(qb, after, dt), T(0.015), "SQUAD tangent continuity");

            Check(a.Log().Exp().NearlyEqual(a, tolerance), "General Exp(Log(q))");
            const Q logarithm(T(0.3), {T(0.1), T(-0.2), T(0.4)});
            Check(logarithm.Exp().Log().NearlyEqual(logarithm, tolerance), "General Log(Exp(q)) principal branch");
            Check(a.Pow(T(2)).NearlyEqual(a * a, tolerance * T(10)), "Quaternion power");
            Check((a.Sqrt() * a.Sqrt()).NearlyEqual(a, tolerance), "Quaternion square root");
            Check(Q(T(-4), {}).Sqrt().NearlyEqual(i * T(2), tolerance), "Negative real square root");
            Check(zero.Sqrt() == zero && zero.Exp() == identity, "Zero special cases");
            Check(rx.ScaleRotationAngle(T(0.5)).IsSameRotation(Q::RotationX(pi / T(4)), tolerance), "Rotation angle scaling");
            Check(rx.Pow(T(0.5)).IsSameRotation(rx.ScaleRotationAngle(T(0.5)), tolerance), "Rotation power on principal branch");

            const auto mixed = Q::RotationZ(T(0.5)) * Q::RotationX(T(-0.7));
            Q swing, twist;
            mixed.DecomposeSwingTwist(x, swing, twist);
            Check((swing * twist).IsSameRotation(mixed, tolerance), "Swing/twist reconstruction");
            CheckVector(twist * x, x, tolerance, "Twist has a fixed axis");
            Check(std::abs(mixed.GetTwistAngle(x) + T(0.7)) <= tolerance, "Signed twist angle");
            Check(Q::RotationY(pi).GetTwist(x).IsIdentity(tolerance), "Orthogonal half-turn twist");

            const V velocity{T(0.1), T(0.2), T(0.9)};
            const auto worldStep = rx.IntegrateWorldAngularVelocity(velocity, T(0.25));
            const auto localStep = rx.IntegrateLocalAngularVelocity(velocity, T(0.25));
            const auto delta = Q::FromRotationVector(velocity * T(0.25));
            Check(worldStep.IsSameRotation(delta * rx, tolerance) && localStep.IsSameRotation(rx * delta, tolerance), "Exponential angular integration");
            CheckVector(Q::ComputeWorldAngularVelocity(rx, worldStep, T(0.25)), velocity, tolerance, "World angular velocity recovery");
            CheckVector(Q::ComputeLocalAngularVelocity(rx, localStep, T(0.25)), velocity, tolerance, "Local angular velocity recovery");
            const Q omega{0, velocity};
            Check(rx.GetWorldDerivative(velocity).NearlyEqual(omega * rx * T(0.5), tolerance) &&
                rx.GetLocalDerivative(velocity).NearlyEqual(rx * omega * T(0.5), tolerance), "Quaternion derivatives");
            Check(rx.IntegrateWorldAngularVelocity({}, T(0.25)).IsSameRotation(rx, tolerance), "Zero angular velocity");
            CheckVector(Q::ComputeLocalAngularVelocity(identity, identity, std::numeric_limits<T>::min()), V{}, tolerance, "Tiny time step");

            const std::array rotations{rx, -rx, zero};
            const std::array weights{std::numeric_limits<T>::max(), std::numeric_limits<T>::max(), T(0)};
            Check(Q::WeightedBlend(rotations.data(), weights.data(), 3).IsSameRotation(rx, tolerance), "Blend extreme weights and sign");
            Check(Q::Average(rotations.data(), 2).IsSameRotation(rx, tolerance), "Average opposite quaternion signs");
            const std::array negativeWeights{T(1), T(-1), T(0)};
            const std::array<T, 3> zeroWeights{};
            CheckDomainError([&] { Q::WeightedBlend(rotations.data(), negativeWeights.data(), 3); });
            CheckDomainError([&] { Q::WeightedBlend(rotations.data(), zeroWeights.data(), 3); });
            CheckDomainError([&] { Q::Average(nullptr, 0); });

            const T infinity = std::numeric_limits<T>::infinity();
            const T nan = std::numeric_limits<T>::quiet_NaN();
            const T tiny = std::numeric_limits<T>::denorm_min();
            auto tinyQ = Q{tiny, tiny, tiny, tiny};
            auto invalid = zero;
            Q inverse = identity;
            Check(!invalid.TryNormalize() && invalid == zero && !tinyQ.TryInverse(inverse) && inverse == identity, "Try failure state");
            Check(tinyQ.TryNormalize() && tinyQ.IsNormalized(tolerance), "Subnormal normalization");
            Check(Q{infinity, 0, 0, 1}.HasInf() && Q{0, nan, 0, 1}.HasNaN(), "Non-finite detection");
            CheckDomainError([&] { zero.Normalized(); });
            CheckDomainError([&] { Q{infinity, 0, 0, 1}.Inverse(); });
            CheckDomainError([&] { Q{nan, 0, 0, 1}.Normalized(); });
            CheckDomainError([&] { zero.Log(); });
            CheckDomainError([&] { zero.Pow(0); });
            CheckDomainError([&] { a / T(0); });
            CheckDomainError([&] { Q::FromAxisAngle({}, T(1)); });
            CheckDomainError([&] { Q::FromToRotation({}, x); });
            CheckDomainError([&] { Q::LookRotation(z, {}); });
            CheckDomainError([&] { Q::FromBasis(x, y, -z); });
            CheckDomainError([&] { Q::FromBasis(x, x + y, z); });
            CheckDomainError([&] { Q::FromBasis(x * T(2), y, z); });
            CheckDomainError([&] { Q::ComputeWorldAngularVelocity(rx, ry, T(0)); });

            constexpr std::array orders{Order::XYZ, Order::XZY, Order::YXZ, Order::YZX, Order::ZXY, Order::ZYX};
            constexpr std::array middleAxes{1, 2, 0, 2, 0, 1};
            for (std::size_t index = 0; index < orders.size(); ++index)
            {
                for (T sign : {T(-1), T(1)})
                {
                    V angles{T(0.37), T(-0.98), T(0.29)};
                    angles[middleAxes[index]] = sign * pi / T(2);
                    const auto q = Q::FromEuler(angles, orders[index]);
                    Check(Q::FromEuler(q.ToEuler(orders[index]), orders[index]).IsSameRotation(q, tolerance), "Gimbal lock");
                }
            }

            std::mt19937_64 generator(0x7f46);
            std::uniform_real_distribution<double> distribution(-1, 1);
            const auto sample = [&] { return static_cast<T>(distribution(generator)); };
            for (int trial = 0; trial < 2000; ++trial)
            {
                const auto q = Q(sample(), sample(), sample(), sample()).Normalized();
                const auto other = Q(sample(), sample(), sample(), sample()).Normalized();
                const auto matrix = q.ToMatrix3();
                const auto homogeneous = q.ToMatrix4();
                const V v{sample(), sample(), sample()};
                const auto result = matrix * v.Data;
                CheckVector(q * v, V{result[0], result[1], result[2]}, tolerance, "Matrix and quaternion agree");
                Check(std::abs((q * v).Length() - v.Length()) <= tolerance, "Vector length preserved");
                Check(Q::FromRotationMatrix(matrix).IsSameRotation(q, tolerance), "Matrix3 round trip");
                Check(Q::FromRotationMatrix(homogeneous).IsSameRotation(q, tolerance), "Matrix4 round trip");
                Check(Q::FromRotationVector(q.ToRotationVector()).IsSameRotation(q, tolerance), "Rotation-vector round trip");
                CheckVector((q * other) * v, q * (other * v), tolerance, "Rotation composition");
                for (auto order : orders)
                {
                    Check(Q::FromEuler(q.ToEuler(order), order).IsSameRotation(q, tolerance), "Six Euler order round trips");
                }
            }

            const V degrees{25, -35, 60};
            const auto matrix = Core::MakeRotationMatrix(degrees);
            const auto q = Q::FromEuler({Core::DegToRad(degrees.X), Core::DegToRad(degrees.Y), Core::DegToRad(degrees.Z)}, Order::XYZ);
            // The legacy degree conversion constant is stored at float precision even for double matrices.
            const T legacyTolerance = std::max(tolerance, T(std::numeric_limits<float>::epsilon()));
            Check(Q::FromRotationMatrix(matrix).IsSameRotation(q, legacyTolerance), "Match existing Transform Euler order");
        }
    }

    class QuaternionTest final : public TestBase
    {
    public:
        void Setup() override {}
        void Teardown() override {}
        void Run() override
        {
            TestQuaternion<float>();
            TestQuaternion<double>();
            std::cout << "QuaternionTest passed (float and double, 4000 randomized rotations)\n";
        }
    };

    REGISTER_RENDER_TEST("QuaternionTest", QuaternionTest);
}
