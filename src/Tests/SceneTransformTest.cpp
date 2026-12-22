#include "TestBase.h"
#include "PathInfo.h"
#include "ProjectArchive.h"
#include "Transform.hpp"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace Test
{
    class SceneTransformTest final : public TestBase
    {
        static void Check(bool condition, const char* message)
        {
            if (!condition)
            {
                throw std::runtime_error(message);
            }
        }

        static void Compare(const Core::Mat4& actual, const Core::Mat4& expected, const char* message)
        {
            for (int i = 0; i < 16; ++i)
            {
                Check(std::abs(actual.Elements[i] - expected.Elements[i]) < 0.0002f, message);
            }
        }

    public:
        void Setup() override {}
        void Teardown() override {}

        void Run() override
        {
            using namespace Engine;
            using namespace Core;
            for (float y : {-90.0f, -42.0f, 0.0f, 32.0f, 90.0f, 120.0f})
            {
                const auto r = MakeRotationMatrix(Float3(13, y, 57));
                Compare(MakeRotationMatrix(GetEulerRotation(r)), r, "XYZ Euler round trip failed");
            }

            std::vector<ProjectNode> nodes;
            nodes.push_back({"parent", std::make_unique<SceneComponent>(), 1});
            nodes.push_back({"child", std::make_unique<SceneComponent>(), 2});
            auto& parent = *nodes[0].Component;
            auto& child = *nodes[1].Component;
            parent.SetLocalTransform({3, -2, 8}, {13, 19, -35}, {-2, 2, 2});
            child.AttachTo(&parent);
            const Float3 position(1, 2, -3), rotation(20, 35, -27), scale(2, -3, 4);
            child.SetWorldLocation(position);
            child.SetWorldScale(scale);
            child.SetWorldRotation(rotation);
            const auto expected = MakeTransformMatrix(position, rotation, scale);
            Compare(child.GetComponentTransform(), expected, "World setters lost parent inverse or scale signs");
            Compare(MakeTransformMatrix(child.GetWorldLocation(), child.GetWorldRotation(), child.GetWorldScale()),
                expected, "World getter round trip failed");

            child.Detach(true);
            Compare(child.GetComponentTransform(), expected, "Detach did not preserve world transform");
            child.AttachTo(&parent, true);
            Compare(child.GetComponentTransform(), expected, "Reparent lost mirrored transform");
            parent.AttachTo(&child);
            Check(!parent.GetAttachParent(), "Cycle accepted");

            const auto dir = std::filesystem::path(GetProjectDir()) / "agent_workdir/scene-transform-test";
            std::filesystem::create_directories(dir / "Content");
            std::ofstream(dir / "RenderingLearn.project.json") << R"({"version":1,"contentDirectory":"Content"})";
            ProjectArchive::Save(dir, nodes);
            const auto loaded = ProjectArchive::Load(dir);
            Check(loaded.Nodes.size() == 2 && loaded.Nodes[1].Component->GetAttachParent() == loaded.Nodes[0].Component.get(),
                "Archive lost parent link");
            Compare(loaded.Nodes[1].Component->GetComponentTransform(), expected, "Archive lost the child world transform");

            parent.SetLocalTransform({0, 0, 0}, {0, 0, 0}, {2, 3, 4});
            child.SetLocalTransform({0, 0, 0}, {0, 0, 0}, {1, 1, 1});
            child.SetWorldRotation({0, 0, 90});
            Compare(child.GetComponentTransform(), MakeTransformMatrix(Float3(), Float3(0, 0, 90), Float3(2, 3, 4)),
                "Axis permutation under non-uniform parent changed world scale");
            child.SetWorldScale({4, 5, 6});
            const auto before = MakeTransformMatrix(Float3(), Float3(0, 0, 90), Float3(4, 5, 6));
            Compare(child.GetComponentTransform(), before, "World scale ignored rotated axes");
            child.SetWorldRotation({0, 0, 45});
            Compare(child.GetComponentTransform(), before, "Unrepresentable shear partially changed the component");
            child.SetLocalRotation({0, 0, 45});
            const auto sheared = child.GetComponentTransform();
            child.Detach(true);
            Check(child.GetAttachParent() == &parent, "Failed keep-world detach broke hierarchy");
            Compare(child.GetComponentTransform(), sheared, "Rejected detach changed the world transform");

            parent.SetLocalScale({0, 1, 1});
            const auto collapsed = child.GetComponentTransform();
            child.SetWorldLocation({1, 2, 3});
            child.SetWorldRotation({0, 0, 10});
            child.SetWorldScale({3, 4, 5});
            Compare(child.GetComponentTransform(), collapsed, "Singular parent accepted a world edit");
            parent.SetLocalScale({1, 1, 1});
            Check(child.GetWorldLocation() == Float3(0, 0, 0), "Invalid inverse corrupted local position");
            SceneComponent grandchild;
            grandchild.AttachTo(&child);
            grandchild.SetLocalLocation({0, 2, 0});
            grandchild.GetComponentTransform();
            parent.SetWorldLocation({2, 3, -4});
            grandchild.SetWorldLocation({-1, 6, 5});
            Check((grandchild.GetWorldLocation() - Float3(-1, 6, 5)).Length() < 0.0001f, "Nested world position failed");
            parent.SetWorldLocation({4, 3, -4});
            Check((grandchild.GetWorldLocation() - Float3(1, 6, 5)).Length() < 0.0001f, "Grandchild transform was stale");
            std::cout << "SCENE_TRANSFORM_TEST_OK" << std::endl;
        }
    };
    REGISTER_RENDER_TEST("SceneTransformTest", SceneTransformTest);
}
