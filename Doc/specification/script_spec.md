# Script 使用与绑定说明

[模块架构](../architecture/script.md) · [线程、GIL 和资源寿命](../key_implemetion/performance/09-module-build-and-startup.md#script-的解释器和场景寿命)

**只执行可信的本地代码。** CPython 可以访问文件、网络和操作系统。隔离启动配置用于确定库搜索路径，ScriptContext 只隔离全局变量。二者都不提供安全沙箱。

## 构建与部署

在 Windows x64 安装匹配的 CPython 开发环境，包含解释器、头文件、导入库、DLL、Lib 和 DLLs。验证使用 Python 3.11.4 和 Visual Studio 2022。按[第三方库引入约定](../ai_contract/3rd_import_rule.md)安装 pybind11 v3.1.0。可以在配置命令中用 `-DPython_ROOT_DIR=...` 指定 Python 前缀。

```powershell
python BuildDeps.py
cmake -S . -B out/build/script-debug -G "Visual Studio 17 2022" -A x64 -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CONFIGURATION_TYPES=Debug
cmake --build out/build/script-debug --config Debug --target ScriptTests Renderer RHIVulkan
Push-Location out/build/script-debug
.\ScriptTests.exe
.\ScriptTests.exe --scene
Pop-Location
```

Release 在单独的 `out/build/script-release` 目录配置和构建，同时替换两个配置参数和 `--config`。只编译模块可以指定 `--target Script`。独立测试可只编译 ScriptTests，真实场景测试额外动态加载 Renderer 和 RHIVulkan。

[模块 CMake](../../src/Framework/Script/CMakeLists.txt) 使用 FindPython 的 Interpreter 和 Development.Embed，以及 pybind11::embed。配置时复制匹配的标准库、动态扩展、许可及私有脚本 Runtime.py、SceneOperations.py 到输出目录的 Python 子目录，构建时复制 Python DLL。没有打包 site-packages。不要混用不同构建树的二进制文件，[GetExecutableDir](../../src/Framework/Core/Private/PathInfo.cpp) 使用构建时定义的可执行目录。更改这两个脚本或 Python 环境后重新配置并核对部署文件。

## 宿主调用

宿主目标链接 Script。运行时先取得已注册模块，若采用显式加载则先调用 `manager.LoadModule("Script")`。启动前声明 `manager.AddModuleDependency("Script", "Engine")`，真实场景宿主另行保证场景实现的生命周期，参照[测试入口](../../src/Framework/Script/Tests/ScriptTests.cpp)。不要在已经启动的程序里再次调用 StartupAll。

以下片段在模块启动后、宿主允许修改场景的控制线程阶段调用。scene 和 camera 是宿主现有的共享对象，不能用借用裸指针伪造所有权。

```cpp
auto module = std::dynamic_pointer_cast<Script::ScriptModule>(
    Core::ModuleManager::Get().GetModule("Script"));
if (!module || !module->IsInitialized())
{
    return;
}
auto& script = module->GetEngineScript();
if (!script.SetScene(scene, camera, "Preview"))
{
    return;
}
auto result = script.ExecuteString(R"(
import engine
cube = engine.get_current_scene().add_cube()
cube.set_position(2, 1, 0)
print(cube.get_bounds())
)");
if (!result.bSuccess)
{
    LOG_ERROR("%s", (result.Message + result.Traceback).c_str());
}
```

每次 SetScene 都会清理上次绑定的脚本节点并切换代次，绑定一次即可。后续可通过 ExecuteFile 执行脚本。替换或释放场景前在安全阶段调用 `script.SetScene(nullptr)`，再按依赖逆序关闭模块。ResetContext 清空默认全局变量，已创建节点继续存在。需要删除节点时显式调用 remove_object、remove_objects 或 clear。

## 执行结果与查询

- [ScriptRuntime.h](../../src/Framework/Script/PublicHeader/ScriptRuntime.h) 定义 CreateContext、ResetContext、DestroyContext、SetVariable、GetVariable、CallFunction 和执行接口。用 `script.GetContext()` 取得默认令牌。调用函数时参数按顺序传递，跨边界值支持 None、bool、int64、double 和 UTF-8 字符串。句柄留在 Python 上下文中使用。
- ScriptResult 的 Status 区分不可用、上下文失效、脚本错误和成功。Output 和 Error 保存标准流，异常另有 ExceptionType、Message、Traceback、FileName 和 LineNumber。返回值为 Value，ExecutionTime 单位为毫秒。可设置输出和错误回调，异常回调附带栈或错误消息。
- 文件路径相对进程工作目录或使用绝对路径。UTF-8 文件每次重新读取，执行期间允许导入同目录模块。导入缓存由解释器共享，重读入口文件不会自动重新加载它导入的模块。
- Python 用 `help(engine.Scene.add_cube)` 查看签名。C++ 的 GetAvailableFunctions、GetTypeDocumentation("Scene")、GetAPIDocumentation 从绑定实际签名与说明生成索引。运行 ScriptTests 会把完整 Markdown 写到该构建目录的 `ScriptTestData/engine.md`。

### 查询绑定及合法调用方式

Python 可以先列出业务分组，再按组查阅。下面的代码只读取描述，无需挂接场景。

```python
import engine
print(engine.list_bindings())
light = engine.describe_binding("Light")
print(light["Summary"], light["Rules"], light["Example"])
print(light["Members"]["Object.set_cone_angles"]["Declaration"])
add = light["Operations"]["AddLight"]
print(add["Parameters"], add["SupportedParameters"]["SpotLight"], add["Example"])
```

每次查询返回独立字典，未知组抛出 KeyError。C++ 在模块初始化后使用 `GetBindingDescriptions()` 读取只读索引，`GetBindingDescription("Light")` 返回组指针，未知组返回 nullptr。引用和指针只在本次模块存活期间使用。示例中的 scene 和 camera 要由可信宿主先挂接，部分示例会创建或修改对象。

| 字段 | 含义 |
| --- | --- |
| Summary、Rules、Example | 绑定职责、前置条件、量纲和本地 Python 示例 |
| Members | 以实际类型和成员名索引。Declaration 包含签名、重载或属性说明，Kind 区分函数和属性。Access 的 read、write、destructive 供阅读，不能据此授权。 |
| Operations | 只列宿主允许派发的操作。Parameters 定义输入结构，Example 给出参数对象，AddLight 的 SupportedParameters 按光源列出可选字段。 |

[AgentViewer](agentviewer_spec.md) 使用 `CallSceneOperation(host, name, arguments)` 调用固定的 [invoke](../../src/Framework/Script/Private/Python/SceneOperations.py)。成功时 ScriptResult.Value 保存 JSON 字符串，失败查看 Message 和 Traceback。仅可在模块启动线程同步调用。创建回调必须在返回前完成组件配置，返回宿主拥有的 ProjectNode。禁止保留临时组件句柄。

## Python API 导览

所有入口均位于 `import engine`。查询方法返回基本值、数学副本或需要再次校验的句柄。名称以 get、find、is 开头的接口只读。add、create、set 和属性赋值会修改状态。remove_object、clear、替换网格或替换材质会删除节点或丢弃相关覆盖，使用前确认对象范围。

| 入口 | 用法与约定 |
| --- | --- |
| [数学](../../src/Framework/Script/Private/Bindings/MathBinding.cpp) | Vector2/3/4、Color（Vector4 别名）、Quaternion、Matrix4、Transform。向量支持序列、加减、右乘标量、length、normalized、dot，Vector3 支持 cross。Quaternion.from_axis_angle 用度，分量顺序 xyzw。Matrix4.at 从零索引。 |
| [场景](../../src/Framework/Script/Private/Bindings/SceneBinding.cpp) | get_current_scene() 无绑定返回 None。get_name、get_objects、get_object_count、find_by_id、find_by_name 只查询当前脚本节点，重名返回创建较早者。add_cube、add_sphere、add_plane、add_cylinder、add_static_mesh 接受可选 Transform。remove_object 和 clear 范围同上。 |
| [节点](../../src/Framework/Script/Private/Bindings/ObjectBinding.cpp) | get_id、get_type、is_valid、get/set_name、get/set_position、get/set_rotation、get/set_scale、get/set_transform、is_visible、set_visible、get_bounds。Y 向上，位置沿用场景单位（网格以米标记），局部欧拉角按度输入，矩阵为 Rz × Ry × Rx。get_bounds 返回世界空间网格 AABB。 |
| [资产和网格](../../src/Framework/Script/Private/Bindings/AssetBinding.cpp) | load_asset(path) 根据扩展名交给已有加载器处理 glTF、GLB、材质 JSON 和图片。find_asset、get_loaded_assets 只查驻留项。Asset 支持 get_path、get_name、get_type、is_valid 和身份比较。网格资产和网格节点的 get_mesh_info(lod=0) 返回 LOD 数、顶点数、三角形数、分区、材质槽、本地包围盒和虚拟几何 Cluster 数。节点 set_mesh 更换网格。 |
| [材质](../../src/Framework/Script/Private/Bindings/MaterialBinding.cpp) | get_material(slot=0) 读取槽位，create_material_instance 显式建立局部实例。set_material(asset, slot=0) 更换基础材质。槽位支持 get_name、is_instance、get/set_scalar、get/set_vector、set_color、set_texture、get_texture_path。颜色为线性 RGBA，set_vector 也接受 RGB。首次写入通过组件实例覆盖，不会修改共享基础材质。 |
| [光源](../../src/Framework/Script/Private/Bindings/LightBinding.cpp) | add_directional_light、add_point_light、add_spot_light。get/set_color 使用线性 RGB，get/set_intensity、is_enabled、set_enabled、casts_shadow、set_cast_shadow 控制照明。visible 控制提示。局部光支持 get/set_radius，平行光与聚光支持 get/set_direction，聚光支持 get/set_cone_angles（内外半角，度）。 |
| [相机](../../src/Framework/Script/Private/Bindings/CameraBinding.cpp) | get_current_camera() 可返回 None。get/set_position、look_at、get_direction、get/set_rotation（四元数，本地负 Z 朝前）、set_perspective(fov_y, aspect, near, far)、get_clip_planes、get_view_matrix 和 get_projection_matrix。垂直视场角以度输入。 |
| [设置](../../src/Framework/Script/Private/Bindings/RenderSettingBinding.cpp) | Scene 可读写 gi_enabled、gi_method（GI.ScreenSpace 或 GI.Flux）、draw_grid、resolution（Resolution 预设）与 transparency_view（TransparencyView 枚举）。 |
| 运行信息与日志 | is_running() 查询 Engine，log、log_warning、log_error 进入现有日志系统。 |

批处理使用 `scene.add_static_mesh_batch(mesh, transforms)`、`scene.add_cubes_batch(transforms)`、`scene.add_point_lights_batch([dict(position=(0, 4, 0), color=(1, 1, 1), intensity=20, radius=8)])`、`scene.set_transforms_batch(objects, transforms)` 和 `scene.remove_objects(objects)`。先检查句柄及参数，再通过引擎批量接口提交。重复传入同一个有效删除句柄只移除一次。场景树由[场景事件](../key_implemetion/performance/Delegate.md#场景树与选择)刷新。C++ 循环创建独立组件，未承诺 GPU Instancing。参见 [ScriptTests.cpp 中的批量创建测试](../../src/Framework/Script/Tests/ScriptTests.cpp)。

## 如何新增绑定

例如给节点增加已有的世界位置查询。在 [RegisterObjectBindings](../../src/Framework/Script/Private/Bindings/ObjectBinding.cpp) 的 object 注册链加入下列代码。此片段仅演示扩展方法。

```cpp
.def("get_world_position", [](const ObjectHandle& obj)
{
    return obj.Get().Component->GetWorldLocation();
}, "Read the component world position.")
```

使用 obj.Get() 复用线程、场景及节点有效性检查，按值返回数学类型。新业务类型在 Private/Bindings 下提供注册函数，在依赖的值类型注册完成后调用。注册函数返回 BindingInfo，在 EngineScript 的 capture 中列明扩展的类型。需要授权模型执行时，在 SceneOperations.py 的 OPERATIONS 显式定义参数、示例及处理函数，并核查宿主支持和输入校验。新增普通 Python 方法不自动开放给模型。补充正常、错误类型和失效访问测试，重新生成 API 索引并核对 help 输出。

## 范围与验证

Engine 没有全局可枚举的当前场景节点表。基础形状枚举没有圆锥和自定义细分参数。当前没有向脚本提供全局帧号、帧耗时、独立材质实例资产、全局阴影开关、虚拟纹理或虚拟几何开关、Volume、Atmosphere、Water 设置。约束与后续接入条件见[接口边界记录](../dev/optimize/优化点-2026-12-18.md)。

2026-12-18 在 Windows x64 上运行 BuildDeps 并配置、编译 Debug 和 Release。两个配置的独立 ScriptTests 和 Vulkan `ScriptTests --scene` 均正常退出，脚本检查失败数均为 0。测试使用无效 PYTHONHOME 和 PYTHONPATH，覆盖上下文隔离、中文、函数、导入、重读、标准流、错误行号、线程拒绝、绑定文档、重启、场景增删、四种形状、三种灯光、400 个立方体、球形 GLB 复用、材质与纹理覆盖、相机、设置、解绑和带有效引用关闭。真实场景检查读取组件和宿主状态，没有执行画面像素验收。

2026-12-18 的 Debug Langcher 对照启动默认 Editor，当时未加载 Script，提交场景和 GUI 首帧后通过窗口关闭消息正常退出。两种配置的真实场景测试与该编辑器对照均记录已有的 `ScreenSpaceReflectionDepthPyramidCS` 编译错误，未修改 Shader 或渲染流程。未运行其他后端。

2026-12-19 在 Windows x64 的 Debug 和 Release 构建 ScriptTests、AgentViewer，并分别运行 Vulkan `ScriptTests --scene`。两次均正常退出，脚本失败数为 0。检查涵盖十组绑定、实际示例执行、签名及属性说明、只读描述副本、拒绝未知成员派发、场景隔离和宿主范围。Editor 启动、模型操作及验证边界见[本地验证](../key_implemetion/performance/22-agent-viewer.md#本地验证)。
