# 构建依赖、模块注册与启动顺序

架构：[overall](../../architecture/overall.md)、[Core](../../architecture/core.md)。源码：[BuildDeps.py](../../../BuildDeps.py)、[CMakeLists.txt](../../../CMakeLists.txt)、[Functions.cmake](../../../cmake/Functions.cmake)、[Module.h](../../../src/Framework/Core/PublicHeader/Module.h)、[Loop.cpp](../../../src/Lancher/Loop.cpp)。

## 两张依赖图不能混用

[第三方库引入约定](../../ai_contract/3rd_import_rule.md)说明配置字段和安装规则。BuildDeps.py 根据第三方元数据准备源代码或预编译文件，并生成 CMake 导入信息；CMake 描述编译/链接和 DLL 拷贝。运行时 ModuleManager 的依赖图控制模块 Startup/Shutdown 的先后，不等于链接器依赖图。

一个 DLL 能链接、被 LoadLibrary 找到、完成静态注册、成功 Startup，是四个分别需要验证的步骤。

## 构建准备的数据流

BuildDeps.py 读取依赖元信息，展开安装路径占位符，按依赖拓扑处理不同来源：源码导入、远端源码构建安装、手工导入的系统/文件路径等。外部 CMake 使用各配置的构建目录，最后生成 `cmake/Find3rdsGenerated.cmake`。

元信息位于 [config/3rds](../../../config/3rds)，其中 imgui 元信息仍列有官方 opengl3 后端源码。被构建/安装的第三方文件不代表当前 ImGUISlate 正在调用它；运行时接口接入应以调用链为准。[extern/glad](../../../extern/glad) 是外部 GL loader 代码，不在自有算法推导范围。

该生成文件是构建前置产物，不应将开发者机器上的绝对路径复制为正式架构约定。初始化失败应核查元数据、编译器/生成器、实际安装目录和生成文件，不能只因 VS 能运行就假定 VS Code 使用了同一构建树。

根 CMake 将 runtime/library/archive 输出定位为 BINARY_DIR，并用生成器表达式避免多配置生成器再附加 Debug/Release。_define_export_macro 为 DLL 生产者定义 dllexport、使用者导入 dllimport；runtime 拷贝助手负责第三方 DLL 到可执行目录。运行时资源路径还有 PathInfo 的约定，输出目录与工作目录不是一个概念。

## DLL 静态注册和依赖 DFS

IMPLEMENT_SIMPLE_MODULE 创建 registrar，构造时建立模块 shared_ptr 并 RegisterModule。它明确不直接 Startup，防止静态初始化时依赖尚未齐备。LoadModule 通过可执行目录构造 DLL 路径触发加载。

StartupAll 的 DFS 先 visiting 标记，在依赖返回后加入 sorted 序列，visited 避免重复访问；逆序 ShutdownAll 保证依赖者先关闭。理想复杂度 O(V+E)，哈希容器遍历不保证独立模块的固定顺序。

目前存在这些限制：LoadModule 不返回可供调用方核查的加载结果；AddModuleDependency 未持 manager 锁；缺失依赖和重复调用 StartupAll 的排序状态没有完整验证/重置协议。recursive_mutex 允许启动回调再次访问 manager，但不证明任意回调线程都能安全变更模块图。

## Script 的解释器和场景寿命

[Script 架构](../../architecture/script.md)与[使用说明](../../specification/script_spec.md)分别描述模块边界和调用示例。以下约束适用于 [ScriptModule](../../../src/Framework/Script/Private/ScriptModule.cpp) 的启动线程。

### 解释器与执行边界

1. 创建模块实例只分配 C++ 运行时和 EngineScript。StartupModule 调用 [PythonRuntime::Initialize](../../../src/Framework/Script/Private/Python/PythonRuntime.cpp)。发现进程已有解释器时拒绝接管。通过隔离配置指定 Python home，关闭环境变量、site 自动加载、信号安装和字节码写回。若读取辅助文件或启动失败，模块保持未初始化。注册绑定失败时销毁本次初始化的资源。
2. 在 GIL 保护下加载 [Runtime.py](../../../src/Framework/Script/Private/Python/Runtime.py) 并保存 run 函数。PyEval_SaveThread 释放 GIL 并记录初始化线程状态。后续 [EngineScript::Initialize](../../../src/Framework/Script/Private/EngineScript.cpp) 在当前解释器创建模块对象，分组注册并记录签名后写入 sys.modules。在专用上下文中执行 [SceneOperations.py](../../../src/Framework/Script/Private/Python/SceneOperations.py)，读取操作描述并合入绑定索引，随后创建默认上下文。重置默认上下文不会删除宿主派发函数。没有进程常驻的 Python 对象或重复追加的内建模块注册项。
3. 同一模块实例的上下文 ID 单调分配，哈希表平均常数时间查找。每个 PythonContext 持有自己的 globals，重置时换新字典，销毁时移除表项。其他模块、函数或 Python 引用仍可能保留旧字典，普通全局变量隔离不承诺立即回收所有对象。脚本模块缓存、导入副作用和系统流在单解释器中共享。
4. Run 在获取 GIL 前拒绝错误线程和无效上下文。调用 Python 时重定向 stdout 和 stderr，异常转换为类型、消息、调用栈和行号。文件执行期间临时添加脚本目录，退出时恢复路径和原 __file__。转换 C++ 值和释放临时 Python 引用后离开 GIL 作用域，再调用宿主输出回调。ExecutionTime 以毫秒计，包含执行和结果转换，不包含回调。输出全部保存在内存中，开销随输出量增长。
5. 宿主在控制线程串行设置回调、执行脚本、变更场景、关闭模块。Python 工作线程调用 Engine 业务接口会被拒绝。GIL 不能替代场景同步，脚本须结束自身后台任务，宿主不要持有脚本或工作线程会反向获取的锁进入关闭过程。

### 场景所有权与退出

[BindingState](../../../src/Framework/Script/Private/Bindings/Bindings.h) 由 EngineScript 持有。SetScene 保存宿主传入的共享场景、相机和当前绑定的节点。Python 的 Scene 和 Camera 只持状态弱引用和场景代次，节点额外使用递增 ID。每次访问核查控制线程、Engine、场景代次、节点表及组件归属。节点查找为有序表 O(log n)，按名字扫描为 O(n)。[材质槽代理](../../../src/Framework/Script/Private/Bindings/MaterialBinding.cpp) 在换网格或重新赋材质后通过节点修订号失效，再次读取可获取新代理。修改参数不替换句柄。

[资产代理](../../../src/Framework/Script/Private/Bindings/AssetBinding.cpp) 通过弱引用和 AssetManager 驻留列表核对同一对象。当前每次核对会拷贝并扫描驻留列表，代价 O(驻留数)。Unload 移除驻留时旧代理无法继续访问，已持有资源的组件可以继续使用。若引擎将同一仍存活的资产重新驻留，代理会重新有效。不会用路径替换成另一个对象。

在宿主允许写场景且上一轮绘制已结束借用的阶段调用 SetScene、执行脚本及关闭。注册一批组件后调用一次 FlushPendingUpdates。移除前先消费可能挂起的更新，调用 RemovePrimitive 或 RemoveLight，再消费移除命令，最后销毁借用指针指向的组件。这里刷新的是 Scene 的 CPU 命令，GPU 资源更新和完成点继续由原有渲染线程和资源访问机制负责。脚本不等待设备空闲。批量入口预检变换或描述，底层资源分配失败时没有事务回滚。

[Editor 启动清单](../../../src/Lancher/apps.json) 中 Script 依赖 Engine，AgentViewer 同时依赖 SceneEditor 和 Script。场景工具借用宿主节点及创建回调的期限仅为一次同步调用，详情见[场景操作与工程切换](22-agent-viewer.md#场景操作与工程切换)。关闭时 Editor 先释放 AgentViewer 面板和工具回调，随后才释放 Script 的绑定描述。

ShutdownModule 先解绑场景并使弱引用失效，销毁操作上下文和默认上下文，再恢复初始化线程状态，清空其余上下文、运行函数与回调，在 Python 引用已释放后关闭解释器。按模块依赖逆序，Script 应早于 Engine 关闭。若使用 Renderer 分配的场景，宿主应先解绑或保证 Script 在 Renderer 前关闭。[ScriptTests](../../../src/Framework/Script/Tests/ScriptTests.cpp) 的真实场景模式验证解释器重启和仍持有节点句柄时的关闭路径。

## 当前 Launcher

Loop::Init(argc, argv) 读取 `Core::GetExecutableDir()/apps.json`。源码配置在 [src/Lancher/apps.json](../../../src/Lancher/apps.json)，CMake configure 用 COPYONLY 拷贝到 BINARY_DIR；修改源码 JSON 后须重新 configure。defaultApp 当前为 Editor，`-app=Application` 可选择旧应用，`-help` 列出名称。只有输入参数和配置参与选择，不读取环境变量。

选中条目含 modules 数组与 dependencies 对象。加载前检查空/重复模块、未选择的依赖端点，并用 visiting/visited DFS 拒绝循环；期望 O(V+E) 工作和 O(V) 访问状态。LoadModule 后 GetModule 核对注册，防止原 void 接口隐藏 DLL 缺失。注册成功后才登记依赖、StartupAll，并要求 ApplicationBase 非空。解析/启动异常由 main 输出并按已启动模块状态关闭；没有修改 Core 的通用模块管理机制。

Langcher 链接 Engine/SlateCore/Core，但对 Application/Editor 只使用 CMake add_dependencies 作为构建前置，不链接两者的 import library。否则进程启动时 DLL 静态导入可能注册两个应用，StartupAll 会同时创建两套 ApplicationBase。公共启动主干为 RHIVulkan → Engine → Renderer → SlateRHIRenderer；Editor 条目另包含 SceneEditor、AssetEditor、MaterialEditor、NodeEditor（显式启动依赖均为 Engine），Editor 依赖四个功能模块和 SlateRHIRenderer。SceneEditor 通过 SceneInterface 的 SceneSetting 请求 Hint，不再直接链接 Renderer；Renderer 仍由应用配置加载并实现 RenderInterface，在 Editor 创建场景前经 SlateRHIRenderer 的依赖启动。Application 条目不包含这些编辑功能模块。关闭逆序，先销毁应用中的面板和场景，再关闭功能模块。配置声明的 DLL（及它们的必要链接依赖）仍需位于运行目录；JSON 并不生成编译目标或下载模块。

Run 每次先 Engine Tick，再所选 ApplicationBase::TickFrame。Editor 的窗口/场景/面板边界见 [Editor 架构](../../architecture/app/editor.md)。

Engine Shutdown 会收束资产加载、释放距离场；Renderer Shutdown 清池、ShaderMap、公共资源并停止渲染线程。排序图和各模块内部的释放顺序必须一起检查，单看“逆拓扑”无法证明未声明的跨模块资源引用已消失。

测试程序与 Launcher 不一定共享模块 Startup 全流程。例如直接加载网格的测试若没有初始化距离场 Atlas，会在模型导入时触发空纹理访问；这与材质 Shader 是否编译成功不同，已有 [故障记录](../../dev/bugfix/故障与修复记录-2026-10-25.md)。

本篇最初来自源码整理；2026-10-26 的 JSON 启动与 Editor 调整执行了构建和定向检查，实际结果见 [当日记录](../../dev/bugfix/故障与修复记录-2026-10-26.md)。没有重新运行 BuildDeps。仍需分开记录 configure、build、启动、画面和退出。
