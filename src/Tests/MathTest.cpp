// MathTest.cpp
// 测试数学接口功能
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include "TestBase.h"
#include "Math.hpp"
#include "Transform.hpp"
using namespace Core;
namespace Test {

    class MathTest : public TestBase {
    public:
        void Setup() override {

        }


        void Run() override {
            TestLookAt();
            TestPerspective();
            TestViewProjection();
            TestQuaternionRotation();
        }

        void Teardown() override {

        }

    private:
        void TestQuaternionRotation()
        {
            const auto verify = []<typename T>(const Quaternion<T>& q, const Vec3<T>& euler)
            {
                const auto rotation = MakeRotationMatrix(q);
                const auto expected = MakeRotationMatrix(euler);
                const auto recovered = GetQuaternionRotation(rotation);
                const auto normalized = q.Normalized();
                const T alignment = recovered.X * normalized.X + recovered.Y * normalized.Y +
                    recovered.Z * normalized.Z + recovered.W * normalized.W;
                if (std::abs(std::abs(alignment) - T(1)) > T(1e-6))
                {
                    throw std::runtime_error("Quaternion round trip changed the rotation");
                }
                for (std::size_t i = 0; i < rotation.Elements.size(); ++i)
                {
                    if (std::abs(rotation.Elements[i] - expected.Elements[i]) > T(1e-6))
                    {
                        throw std::runtime_error("Quaternion rotation differs from the Euler convention");
                    }
                }
            };

            verify(Quat{}, Float3{0, 0, 0});
            verify(Quat{0, 0, 2, 2}, Float3{0, 0, 90});
            verify(Quat{1, 0, 0, 0}, Float3{180, 0, 0});
            verify(Quat{0, 1, 0, 0}, Float3{0, 180, 0});
            verify(Quatd{0, 0, 1, 0}, Double3{0, 0, 180});

            const Mat3 quarterTurn{0, -1, 0, 1, 0, 0, 0, 0, 1};
            const auto quaternion = GetQuaternionRotation(quarterTurn);
            if ((TransformVector(MakeRotationMatrix(quaternion), Float3{1, 0, 0}) - Float3{0, 1, 0}).Length() > 1e-6f)
            {
                throw std::runtime_error("Positive Z rotation must map +X to +Y");
            }

            const auto mixed = MakeRotationMatrix(Float3{37, -22, 121});
            const auto translated = MakeTranslationMatrix(Float3{2, 3, 4}) * mixed;
            const auto roundTrip = MakeRotationMatrix(GetQuaternionRotation(translated));
            for (std::size_t i = 0; i < mixed.Elements.size(); ++i)
            {
                if (std::abs(roundTrip.Elements[i] - mixed.Elements[i]) > 1e-6f)
                {
                    throw std::runtime_error("Rotation extraction was affected by translation");
                }
            }

            const float large = (std::numeric_limits<float>::max)();
            verify(Quat{0, 0, large, large}, Float3{0, 0, 90});
            const float infinity = std::numeric_limits<float>::infinity();
            if (MakeRotationMatrix(Quat{0, 0, 0, 0}).Elements != Mat4::Identity().Elements ||
                MakeRotationMatrix(Quat{0, 0, 0, infinity}).Elements != Mat4::Identity().Elements)
            {
                throw std::runtime_error("Invalid quaternion must produce the identity matrix");
            }
        }

        // --------------------------------------------
       // helper
       // --------------------------------------------

        static void PrintVec4(
            const std::array<float, 4>& v,
            const char* name)
        {
            std::cout
                << name
                << " = ("
                << v[0] << ", "
                << v[1] << ", "
                << v[2] << ", "
                << v[3] << ")\n";
        }

        static std::array<float, 4>
            MakeVec4(
                float x,
                float y,
                float z,
                float w)
        {
            return { x,y,z,w };
        }

        // --------------------------------------------
        // LookAt
        // --------------------------------------------

        void TestLookAt()
        {
            std::cout
                << "\n========== LookAt Test ==========\n";

            Float3 eye =
            {
                0.0f,
                0.0f,
                -5.0f
            };

            Float3 target =
            {
                0.0f,
                0.0f,
                0.0f
            };

            Float3 up =
            {
                0.0f,
                1.0f,
                0.0f
            };

            Mat4 view =
                LookAtRH(
                    eye,
                    target,
                    up);
            view.Print(std::cout);

            // world origin
            auto worldOrigin =
                MakeVec4(
                    0,
                    0,
                    0,
                    1);

            auto viewPos =
                view *
                worldOrigin;

            PrintVec4(
                viewPos,
                "Origin In View");

            std::cout
                << "Expected: z ≈ -5\n";
        }

        // --------------------------------------------
        // Projection
        // --------------------------------------------

        void TestPerspective()
        {
            std::cout
                << "\n========== Projection Test ==========\n";

            Mat4 proj =
                PerspectiveRhNo(
                    DegToRad(45.0f),
                    1.0f,
                    0.1f,
                    100.0f);
            proj.Print(std::cout);


            auto cameraForward =
                MakeVec4(
                    0,
                    0,
                    -5,
                    1);

            auto clip =
                proj *
                cameraForward;

            PrintVec4(
                clip,
                "Projected Point");

            std::cout
                << "Expected:\n";
            std::cout
                << "x≈0 y≈0\n";
            std::cout
                << "w>0\n";
        }

        // --------------------------------------------
        // VP
        // --------------------------------------------

        void TestViewProjection()
        {
            std::cout
                << "\n========== VP Test ==========\n";

            Float3 eye =
            {
                0.0f,
                0.0f,
                -5.0f
            };

            Float3 target =
            {
                0.0f,
                0.0f,
                0.0f
            };

            Float3 up =
            {
                0.0f,
                1.0f,
                0.0f
            };

            Mat4 view =
                LookAtRH(
                    eye,
                    target,
                    up);

            Mat4 proj =
                PerspectiveRhNo(
                    DegToRad(45.0f),
                    1.0f,
                    0.1f,
                    100.0f);

            Mat4 vp =
                proj *
                view;
            vp.Print(std::cout);

            // 原点
            auto worldOrigin =
                MakeVec4(
                    0,
                    0,
                    0,
                    1);

            auto clip =
                vp *
                worldOrigin;

            PrintVec4(
                clip,
                "Origin Clip");

            // NDC
            if (std::abs(clip[3]) > 1e-6f)
            {
                std::array<float, 3> ndc =
                {
                    clip[0] / clip[3],
                    clip[1] / clip[3],
                    clip[2] / clip[3]
                };

                std::cout
                    << "NDC = ("
                    << ndc[0]
                    << ", "
                    << ndc[1]
                    << ", "
                    << ndc[2]
                    << ")\n";

                std::cout
                    << "Expected:\n";
                std::cout
                    << "center => x≈0 y≈0\n";
            }
            else
            {
                std::cout
                    << "ERROR: w == 0\n";
            }

            // 前方一点
            auto frontPoint =
                MakeVec4(
                    0,
                    0,
                    1,
                    1);

            auto clip2 =
                vp *
                frontPoint;

            PrintVec4(
                clip2,
                "Front Point Clip");
        }
    };

    REGISTER_RENDER_TEST("MathTest", MathTest);
}
