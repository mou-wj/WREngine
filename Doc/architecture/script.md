# Script 模块

Script 是 [Engine](engine.md) 上层可选用的嵌入式脚本模块。宿主通过 [ModuleManager](../../src/Framework/Core/PublicHeader/Module.h) 获取 [ScriptModule](../../src/Framework/Script/PublicHeader/ScriptModule.h)。[Script 的构建配置](../../src/Framework/Script/CMakeLists.txt) 对外依赖 Engine，私有链接 pybind11 和 CPython。现有 Editor 和 Application 的启动清单保持不变，加载 Engine 时不会自动启动 Python。

## 模块内的三层职责

| 入口 | 职责与边界 |
| --- | --- |
| [ScriptRuntime](../../src/Framework/Script/PublicHeader/ScriptRuntime.h) | 定义上下文令牌、基本值、结果、执行与回调。公开接口不包含 Python 类型。 |
| [PythonRuntime](../../src/Framework/Script/Private/Python/PythonRuntime.cpp) | 管理单个解释器、GIL、上下文表和执行边界。[Runtime.py](../../src/Framework/Script/Private/Python/Runtime.py) 处理文件、输出重定向和异常信息。 |
| [EngineScript](../../src/Framework/Script/Private/EngineScript.cpp) | 组合运行时，注册当前解释器的 `engine` 模块，创建默认上下文，维护场景绑定和 API 索引。业务映射集中在 [Bindings](../../src/Framework/Script/Private/Bindings)。 |

[ScriptModule.cpp](../../src/Framework/Script/Private/ScriptModule.cpp) 负责启动和逆序关闭。解释器启动时可没有 Engine 和场景，脚本仍可使用数学类型和普通 Python 函数。需要场景操作时，宿主通过 [EngineScript::SetScene](../../src/Framework/Script/PublicHeader/EngineScript.h) 提供现有 SceneInterface 和可选 Camera。脚本没有访问 Renderer 私有场景、图形命令或设备资源的接口。

## 场景调用链

以 `scene.add_cube()` 为例，[SceneBinding](../../src/Framework/Script/Private/Bindings/SceneBinding.cpp) 校验控制线程和场景代次，通过 [StaticMeshAsset::CreateShape](../../src/Framework/Engine/Private/Shape.cpp) 获取当前场景复用的基础形状，为每个节点创建独立 StaticMeshComponent，调用 [SceneInterface](../../src/Framework/Engine/PublicHeader/SceneInterface.h) 的 AddPrimitive 和 FlushPendingUpdates。更改材质走 [StaticMeshComponent](../../src/Framework/Engine/Private/StaticMeshComponent.cpp) 的槽位实例接口。光源、相机和设置调用各自的 Engine 公共接口。

SceneInterface 提供注册、移除和更新，未提供宿主对象目录。脚本只枚举和移除自己在当前绑定中创建的节点。已有编辑器节点的命名、选择、工程存储和撤销仍由宿主管理。脚本执行时机也由宿主安排。

## 使用与核查

- [构建、调用、Python API 和新增绑定](../specification/script_spec.md)
- [解释器、线程、对象寿命与关闭顺序](../key_implemetion/performance/09-module-build-and-startup.md#script-的解释器和场景寿命)
- [运行时及真实场景测试](../../src/Framework/Script/Tests/ScriptTests.cpp)
