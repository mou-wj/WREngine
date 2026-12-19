#include "ScriptModule.h"
#include "AssetManager.h"
#include "Camera.h"
#include "Engine.h"
#include "EngineGlobal.h"
#include "SceneInterface.h"
#include "ProjectArchive.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

namespace
{
    int Failures = 0;

    void Check(bool condition, const std::string& test)
    {
        if (!condition)
        {
            ++Failures;
            std::cerr << "FAILED " << test << std::endl;
        }
    }

    void Success(const Script::ScriptResult& result, const std::string& test)
    {
        Check(result.bSuccess, test + "\n" + result.Message + "\n" + result.Traceback);
    }

    void TestRuntime(Script::ScriptModule& module)
    {
        auto& runtime = module.GetRuntime();
        auto& script = module.GetEngineScript();
        auto context = script.GetContext();
        std::string output, errors;
        runtime.SetOutputCallback([&](const std::string& value) { output += value; });
        runtime.SetErrorCallback([&](const std::string& value) { errors += value; });
        Success(script.ExecuteString("import engine\nprint('你好，Engine！')\nengine.log('Python is ready')"), "import engine");
        Check(output.find("你好，Engine！") != std::string::npos, "UTF-8 output");
        Check(script.ExecuteString("help(engine.Scene.add_cube)").Output.find("add_cube") != std::string::npos, "Python help");
        const auto& groups = script.GetBindingDescriptions();
        Check(groups.size() == 10 && !script.GetBindingDescription("Unknown"), "binding lookup");
        for (const auto& [name, group] : groups.items())
        {
            Check(!group.at("Summary").empty() && !group.at("Rules").empty() && !group.at("Example").empty() &&
                !group.at("Members").empty(), name + " reference");
        }
        Success(script.ExecuteString(R"(
assert set(engine.list_bindings()) == {"Engine", "Math", "Asset", "Mesh", "Object", "Light", "Scene", "RenderSetting", "Material", "Camera"}
scene_help = engine.describe_binding("Scene")
assert scene_help["Members"]["Scene.clear"]["Access"] == "destructive"
assert scene_help["Members"]["Scene.remove_objects"]["Access"] == "destructive"
assert "Scene.__init__" not in scene_help["Members"]
assert "Scene.gi_method" not in scene_help["Members"]
assert engine.describe_binding("RenderSetting")["Members"]["Scene.gi_method"]["Access"] == "write"
for binding in engine.list_bindings():
    for member, entry in engine.describe_binding(binding)["Members"].items():
        assert entry["Declaration"], member
assert "Object.set_color" in engine.describe_binding("Light")["Members"]
assert "set_position" in engine.describe_binding("Object")["Members"]["Object.set_position"]["Declaration"]
assert "Sphere" in scene_help["Operations"]["AddShape"]["Parameters"]["properties"]["ShapeType"]["enum"]
scene_help["Operations"].clear()
assert "AddShape" in engine.describe_binding("Scene")["Operations"]
assert "_host_add" not in str(engine.describe_binding("Engine"))
)"), "Python binding reference and detached descriptions");
        Check(!script.ExecuteString("engine.describe_binding('Unknown')").bSuccess, "reject unknown binding");
        Check(!script.ExecuteString("engine._host_info()").bSuccess, "no implicit Editor host");
        Success(runtime.SetVariable(context, "value", int64_t(100)), "set");
        Success(script.ExecuteString(R"(
import sys, math, random
assert engine.get_current_scene() is None
assert engine.get_current_camera() is None
a = engine.Vector3(1, 0, 0)
assert a.cross((0, 1, 0)).z == 1 and a.dot([3, 2, 1]) == 3
assert abs(engine.Quaternion.from_axis_angle([0, 0, 1], 90).rotate(a).y - 1) < .001
assert engine.Transform(rotation=(0, 0, 90)).matrix().transform_vector(a).y > .999
print('警告', file=sys.stderr)
def add(n):
    return value + n
)"), "builtins, math and streams");
        auto sum = runtime.CallFunction(context, "add", {int64_t(7)});
        Check(sum.bSuccess && sum.Value == Script::ScriptValue(int64_t(107)), "function call");
        Check(errors.find("警告") != std::string::npos, "stderr callback");
        auto other = runtime.CreateContext();
        Check(!runtime.GetVariable(other, "value").bSuccess, "isolated globals");
        Success(runtime.SetVariable(other, "value", std::string("中文")), "set string");
        Check(runtime.GetVariable(other, "value").Value == Script::ScriptValue(std::string("中文")), "get string");
        Check(runtime.ResetContext(other) && !runtime.GetVariable(other, "value").bSuccess, "reset");
        Check(runtime.DestroyContext(other) && runtime.ExecuteString(other, "1").Status == Script::EScriptStatus::InvalidContext, "destroy");

        auto exception = script.ExecuteString("print('before')\n1/0");
        Check(!exception.bSuccess && exception.Output == "before\n" && exception.ExceptionType == "ZeroDivisionError" &&
            exception.LineNumber == 2 && exception.FileName == "<string>" && !exception.Traceback.empty(), "traceback");
        Check(script.ExecuteString("if :").ExceptionType == "SyntaxError", "syntax");
        Check(script.ExecuteString("import __no_module__").ExceptionType == "ModuleNotFoundError", "missing module");
        Check(script.ExecuteFile("missing.py").ExceptionType == "FileNotFoundError", "missing script");
        Check(script.ExecuteString("raise SystemExit()").ExceptionType == "SystemExit", "script exit");
        Check(!runtime.GetVariable(context, "engine").bSuccess, "unsupported value");
        Check(script.ExecuteString("print(value)").Output == "100\n", "state after error");

        auto directory = std::filesystem::path(Core::GetExecutableDir()) / "ScriptTestData";
        std::filesystem::create_directories(directory);
        auto file = directory / "reload.py";
        std::ofstream(directory / "local_helper.py") << "message = '本地'\n";
        std::ofstream(file) << "from local_helper import message\nprint(message)\n";
        Check(script.ExecuteFile(file.string()).Output == "本地\n", "sibling import");
        std::ofstream(file) << "x = 0\nraise ValueError('修改')\n";
        auto reload = script.ExecuteFile(file.string());
        std::error_code error;
        Check(std::filesystem::remove(file, error), "remove temporary script");
        Check(std::filesystem::remove(directory / "local_helper.py", error), "remove temporary helper");
        Check(reload.FileName.ends_with("reload.py") && reload.LineNumber == 2 && reload.Message == "修改", "file reload and traceback");
        Success(script.ExecuteString("assert '__file__' not in globals() and not any('ScriptTestData' in p for p in sys.path)"), "path restoration");

        Script::ScriptResult wrongThread;
        std::thread worker([&] { wrongThread = script.ExecuteString("print(1)"); });
        worker.join();
        Check(wrongThread.Status == Script::EScriptStatus::Unavailable, "C++ thread rejection");
        Check(!script.GetAvailableFunctions().empty() && script.GetTypeDocumentation("Scene").find("add_cube") != std::string::npos, "API");
        std::ofstream(directory / "engine.md") << script.GetAPIDocumentation();
        runtime.SetOutputCallback({});
        runtime.SetErrorCallback({});
        Check(script.ResetContext() && !runtime.GetVariable(context, "value").bSuccess, "default reset");
        Check(runtime.DestroyContext(context) && script.ResetContext() && context.Id != script.GetContext().Id, "recreate default");
        std::cout << "Script runtime checks completed" << std::endl;
    }

    void TestScene(Script::ScriptModule& module)
    {
        auto& script = module.GetEngineScript();
        auto scene = std::shared_ptr<Engine::SceneInterface>(Engine::GetRenderModuleInstance()->AllocateScene());
        auto camera = std::make_shared<Engine::Camera>();
        Check(script.SetScene(scene, camera, "ScriptTest"), "attach");
        Success(script.ExecuteString(R"(
import engine
import random
scene = engine.get_current_scene()
cube = scene.add_cube()
cube.set_name("立方体")
cube.set_rotation(0, 45, 0)
sphere = scene.add_sphere(engine.Transform(position=(3, 0, 0)))
plane = scene.add_plane(engine.Transform(position=(0, -1, 0), scale=(8, 1, 8)))
cylinder = scene.add_cylinder()
cylinder.set_position(-3, 0, 0)

sun = scene.add_directional_light()
sun.set_direction(0.5, -1, 0)
sun.set_cast_shadow(True)
point = scene.add_point_light()
point.set_position(0, 5, 0)
point.set_radius(12)
point.set_color(1, 0.8, 0.6)
point.set_intensity(1000)
spot = scene.add_spot_light()
spot.set_position(4, 5, 0)
spot.set_direction((-1, -1, 0))
spot.set_cone_angles(15, 35)

painted = scene.add_cube(engine.Transform(position=(0, 0, -4)))
paint = painted.get_material()
paint.set_vector("BaseColor", (1, 0.1, 0.05))
paint.set_scalar("Roughness", 0.5)
paint.set_scalar("Metallic", 0.8)

camera = engine.get_current_camera()
camera.set_position((5, 4, 12))
camera.look_at((0, 0, 0))
camera.set_perspective(fov_y=55, aspect=16 / 9, near=0.1, far=1000)

rng = random.Random(12345)
transforms = []
for x in range(20):
    for z in range(20):
        height = rng.uniform(1, 10)
        # Engine cube coordinates run from -1 to +1.
        transforms.append(engine.Transform(position=(x * 3, height / 2, z * 3),
                                           scale=(1, height / 2, 1)))
buildings = scene.add_cubes_batch(transforms)
)"), "create scene fixtures");

        auto root = Core::GetProjectDir() + "/resources/";
        auto meshPath = root + "glb/sphere.glb";
        Success(module.GetRuntime().SetVariable(script.GetContext(), "root", root), "asset root");
        Success(script.ExecuteString(R"(
import threading
assert scene.get_name() == "ScriptTest"
assert scene.find_by_name("立方体").get_id() == cube.get_id()
assert scene.find_by_id(point.get_id()).get_type() == "PointLight"
assert len(scene.get_objects()) == scene.get_object_count() == 408
assert cube.get_mesh_info()["triangles"] == 12 and cube.get_bounds()[0].x < -1
assert cube.get_rotation().y == 45 and cylinder.get_position().x == -3
cube.set_visible(False)
assert not cube.is_visible()
cube.set_visible(True)
assert sun.casts_shadow() and point.get_radius() == 12 and point.get_intensity() == 1000
assert abs(spot.get_cone_angles()[0] - 15) < 0.01
assert paint.is_instance() and not cube.get_material().is_instance()
assert paint.get_vector("BaseColor").y < 0.11 and cube.get_material().get_vector("BaseColor").y == 1
assert len(buildings) == 400 and buildings[-1].get_position().z == 57
scene.set_transforms_batch([cube], [engine.Transform(position=[3, 2, 1])])
assert cube.get_position().y == 2
lamps = scene.add_point_lights_batch([dict(position=(1,2,3), intensity=12, radius=10), dict(color=[1,0,0])])
assert lamps[0].get_intensity() == 12 and lamps[1].get_color().y == 0
rotation = camera.get_rotation()
camera.set_rotation(rotation)
assert camera.get_direction().z < -0.8 and camera.get_projection_matrix().at(0, 0) > 0
scene.gi_method = engine.GI.Flux
scene.gi_enabled = False
scene.draw_grid = True
blocked = []
def other_thread():
    try:
        scene.add_cube()
    except RuntimeError:
        blocked.append(True)
thread = threading.Thread(target=other_thread)
thread.start()
thread.join()
assert blocked
)"), "Engine bindings");
        Check(scene->GetSceneSetting().bDrawGrid && !scene->GetSceneSetting().bEnableGlobalIllumination &&
            camera->GetPosition().X == 5, "host state");
        Success(script.ExecuteString(R"(
mesh = engine.load_asset(root + "glb/sphere.glb")
assert mesh == engine.load_asset(mesh.get_path()) == engine.find_asset(mesh.get_path())
assert mesh.get_mesh_info()["triangles"] > 0 and mesh in engine.get_loaded_assets()
obj = scene.add_static_mesh(mesh)
copies = scene.add_static_mesh_batch(mesh, [engine.Transform(), engine.Transform(position=(2,0,0))])
assert len(copies) == 2
cube.set_mesh(mesh)
base = engine.load_asset(root + "material/DefaultWhite/material.json")
painted.set_material(base)
new_paint = painted.create_material_instance()
image = engine.load_asset(root + "pic/OIP.jpg")
new_paint.set_texture("BaseColor", image)
assert new_paint.get_texture_path("BaseColor") == image.get_path()
)"), "asset reuse and material assignment");
        Engine::AssetManager::Get().Unload(meshPath);
        Success(script.ExecuteString("assert not mesh.is_valid() and obj.get_mesh_info()['vertices'] > 0"), "unloaded asset");
        Check(script.ExecuteString("paint.get_name()").ExceptionType == "RuntimeError", "expired material");
        Check(!script.ExecuteString("point.set_radius(-1)").bSuccess, "invalid input");
        Check(!script.ExecuteString("scene.set_transforms_batch([point], [])").bSuccess, "batch size mismatch");
        Check(!script.ExecuteString("engine.load_asset(root + 'missing.glb')").bSuccess, "missing asset");
        Check(!script.ExecuteString("scene.add_point_lights_batch([{}, dict(radius=0)])").bSuccess, "invalid batch");
        Success(script.ExecuteString("assert scene.get_object_count() == 413"), "no partial batch");
        Success(script.ExecuteString("scene.remove_object(cube)\nassert not cube.is_valid()"), "remove");
        Check(script.ExecuteString("cube.set_position(1,2,3)").ExceptionType == "RuntimeError", "expired node");
        Success(script.ExecuteString("scene.clear()\nassert scene.get_object_count() == 0 and not point.is_valid()"), "clear scene");
        auto& events = scene->GetDelegates();
        std::vector<size_t> added, removed, transformed;
        int renames = 0;
        auto onAdd = events.OnObjectsAdded.AddLambda([&](Engine::SceneObjectIds ids) { added.push_back(ids.size()); });
        auto onRemove = events.OnObjectsRemoved.AddLambda([&](Engine::SceneObjectIds ids) { removed.push_back(ids.size()); });
        auto onChange = events.OnObjectsChanged.AddLambda([&](Engine::SceneObjectIds ids, Engine::EObjectChange change)
        {
            if (change == Engine::EObjectChange::Transform)
            {
                transformed.push_back(ids.size());
            }
            if (change == Engine::EObjectChange::Name)
            {
                ++renames;
            }
        });
        Success(script.ExecuteString(R"(
batch = scene.add_cubes_batch([engine.Transform()] * 3)
batch[0].set_name("First")
assert scene.find_by_name("First").get_name() == "First"
scene.set_transforms_batch(batch, [engine.Transform(position=(1, 2, 3))] * 3)
scene.remove_objects(batch + [batch[0]])
scene.add_point_lights_batch([{}, {}])
scene.clear()
)"), "script batch notifications");
        Check(added == std::vector<size_t>{3, 2} && removed == added && transformed == std::vector<size_t>{3} && renames == 1,
            "one notification per effective script operation");
        events.OnObjectsAdded.Remove(onAdd);
        events.OnObjectsRemoved.Remove(onRemove);
        events.OnObjectsChanged.Remove(onChange);

        Success(script.ExecuteString("parent = scene.add_point_light()\nchild = scene.add_point_light()"), "create hierarchy");
        const auto& registered = scene->GetRegisteredObjects();
        auto* child = registered.rbegin()->second;
        child->AttachTo(registered.begin()->second);
        scene->RemoveObject(child);
        scene->FlushPendingUpdates();
        Success(script.ExecuteString("assert parent.is_valid() and not child.is_valid()\nscene.clear()"), "detached child handle");
        Check(script.SetScene(scene, camera), "reattach");
        Check(!script.ExecuteString("scene.add_cube()").bSuccess && !script.ExecuteString("camera.get_position()").bSuccess, "stale scene");
        for (const auto& [name, group] : script.GetBindingDescriptions().items())
        {
            Success(script.ExecuteString("scene = engine.get_current_scene()\n" + group.at("Example").get<std::string>()),
                name + " binding example");
        }

        const std::string project = "Host";
        const std::vector<Engine::ProjectNode> nodes;
        Script::SceneHost host{project, nodes, {}};
        Check(!script.CallSceneOperation(host, "Scene.clear", nlohmann::json::object()).bSuccess, "reject unlisted method");
        Check(!script.CallSceneOperation(host, "AddLight", {{"LightType", "PointLight"}, {"Rotation", {1, 0, 0}}}).bSuccess,
            "invalid host light parameters");
        const auto info = script.CallSceneOperation(host, "GetSceneInfo", nlohmann::json::object());
        Success(info, "query host after rejected operation");
        if (info.bSuccess)
        {
            Check(nlohmann::json::parse(std::get<std::string>(info.Value)).at("ObjectCount") == 0, "separate scene ownership");
        }
        Check(!script.ExecuteString("engine._host_info()").bSuccess, "host expires after dispatch");
        Success(script.ExecuteString("last = engine.get_current_scene().add_cube()"), "shutdown with live object");
        std::cout << "Script scene checks completed" << std::endl;
    }
}

int main(int argc, char** argv)
{
    auto& manager = Core::ModuleManager::Get();
    auto module = std::dynamic_pointer_cast<Script::ScriptModule>(manager.GetModule("Script"));
    if (!module)
    {
        return 1;
    }
    module->StartupModule();
    if (!module->IsInitialized())
    {
        return 1;
    }
    TestRuntime(*module);
    module->ShutdownModule();
    Check(!module->IsInitialized(), "interpreter shutdown");

    if (argc > 1 && std::string(argv[1]) == "--scene")
    {
        manager.LoadModule("RHIVulkan");
        manager.LoadModule("Renderer");
        if (!manager.GetModule("RHIVulkan") || !manager.GetModule("Renderer"))
        {
            std::cerr << "Build RHIVulkan and Renderer for --scene" << std::endl;
            return 1;
        }
        manager.AddModuleDependency("Engine", "RHIVulkan");
        manager.AddModuleDependency("Renderer", "Engine");
        manager.AddModuleDependency("Script", "Engine");
        manager.AddModuleDependency("Script", "Renderer");
        manager.StartupAll();
        if (module->IsInitialized() && Engine::GetEngineInstance() && Engine::GetRenderModuleInstance())
        {
            TestScene(*module);
        }
        else
        {
            Check(false, "restart with Engine");
        }
        manager.ShutdownAll();
        Check(!module->IsInitialized() && !Engine::GetEngineInstance(), "shutdown order");
    }
    std::cout << "Script failures: " << Failures << std::endl;
    return Failures ? 1 : 0;
}
