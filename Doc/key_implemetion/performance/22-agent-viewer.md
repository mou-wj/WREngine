# AgentViewer 通信与线程归属

EditorApplication 拥有 AgentViewer，Inspector 借用该实例绘制标签。AgentViewer 负责 ImGui 控件及 UTF-8 字符串显示，Agent 持有本地会话和请求状态，OllamaClient 持有每次网络操作的地址和 WinHTTP 协议实现。Editor 的模块清单加载 AgentViewer，平台依赖是 WinHTTP，JSON 复用工程已有的 nlohmann/json。[使用说明](../../specification/agentviewer_spec.md)

## 请求、流式数据与取消

一次连接、模型查询或对话最多占用一个 `std::jthread`。UI 把设置和请求内容复制给 worker。WinHTTP 回调只更新本次句柄的操作状态、错误和字节计数，等待发生在 worker。关闭请求句柄后等到 `HANDLE_CLOSING` 再销毁回调上下文，因此取消时读缓冲仍然有效。应用退出时先请求停止，然后由 `jthread` 析构等待 worker 完成。 [OllamaClient](../../../src/Editor/AgentViewer/Private/OllamaClient.cpp)

流式读取把字节追加到缓冲区，以换行分隔 NDJSON，保留读包末尾的半条消息。收到 `done` 后才接收本轮 assistant 消息进入请求上下文。未完成的回复可以显示，已执行的工具结果按下节的规则保留。Worker 通过互斥队列发出消息增量和终止事件，Editor 每帧在绘制前消费事件。Stop 设定取消状态并唤醒等待，主线程丢弃取消请求的后续增量，收到终止事件后恢复发送控件。模型状态按连接、切换、推理完成与用户要求查询。卸载接口返回后短时复查 `/api/ps`，以实际驻留状态为准。 [Agent](../../../src/Editor/AgentViewer/Private/Agent.cpp)

## 原生工具调用

AgentToolRegistry 保存在 Agent 内部。一个工具的参数描述同时用于生成 Ollama 的 `tools` Schema 和运行时校验，校验包含必选项、默认值、未知字段、类型、数组长度和取值范围。工具调用失败返回结构化结果，网络线程继续只负责传输。

`Agent::ReadToolCalls` 收集 assistant 消息中的原生 `tool_calls`，按调用 ID 或索引识别重传，兼容 Ollama 首条调用省略索引的形式。收到完整回复后，`CompleteChatRound` 才安排执行。Editor 每次 Tick 推进一步，普通工具执行一次调用，批量场景工具最多处理 16 个节点。待处理和执行结果均由 Editor 线程维护。收到 Stop 后取消当前批次未执行的对象及后续调用。已完成的对象 ID 和取消数量随结果保留在会话中。

每一批实际结果作为 `role=tool` 消息写入本轮对话，经原来的 HTTP worker 返回模型。用户请求最多执行六轮、十六次工具调用。达到限额或流中断时停止派发。 [Agent](../../../src/Editor/AgentViewer/Private/Agent.cpp) [AgentToolRegistry](../../../src/Editor/AgentViewer/Private/AgentToolRegistry.cpp)

## 场景操作与工程切换

[EngineTools](../../../src/Editor/AgentViewer/Private/EngineTools.cpp) 从 Script 读取各组的 Operations，注册 GetSceneInfo、AddShape、AddLight。类型查询和批量准备从相同的参数定义读取枚举、可用字段及范围。DescribeBinding 可按组查摘要，也可按成员查重载和属性说明，避免把整份 Python API 发给每一轮对话。模型不能通过查询签名获得新权限。

1. Editor 线程校验注册工具的名称和 JSON 参数，确认当前工程与场景仍可用，为本次调用构造 SceneHost。网络线程不接触解释器或场景。
2. [CallSceneOperation](../../../src/Framework/Script/Private/EngineScript.cpp) 拒绝重入、未登记的操作和非宿主线程调用。它只向固定的 [invoke](../../../src/Framework/Script/Private/Python/SceneOperations.py) 传入操作名和序列化参数。Python 执行形状缩放、光源适用字段等检查。输入的名称始终作为数据处理。
3. [HostBinding](../../../src/Framework/Script/Private/Bindings/HostBinding.cpp) 的计数操作扫描当前工程节点。创建时由 EditorScene 回调提供尚未注册的组件，Python 使用 Object 和 Light 绑定设置属性。临时句柄仅有配置期间有效的弱引用。返回时读取实际节点名、ID 与组件属性。即使调用失败，作用域结束也会清除宿主指针。

工具通过 `EditorScene::AddObject` 在注册渲染代理前应用名称和组件属性，沿用原场景所有权、选择、Flush 及工程快照流程，返回原生 `uint64_t` ID。已有同类基础形状时，EditorScene 查找其存活节点并共享网格、默认材质及局部距离场，每个组件独立保有变换和材质覆盖。每类几何首次创建仍执行构建、SDF 生成和上传。

`AddSceneObjects` 将每批最多 128 个对象的类型、数量、候选池、位置范围和固定属性展开成有序列表。具体类型由 `Type`、`ShapeType` 或 `LightType` 提供。模型同时发送同类随机选择器和具体类型时，创建以具体类型为准。类型确定后复用 AddShape 和 AddLight 的 Script 分发和属性校验。每步用 PrepareObject 配置一组节点，复用已登记和本组中同类网格。AddObjects 将成功节点交给工程持有后一次性注册，场景树通过[委托](Delegate.md#场景树与选择)感知变化。准备和执行都在 Editor 线程，Ollama worker 只传输 JSON。执行阶段个别创建失败后继续下一项，最终返回所有成功节点的 ID、类型计数和少量创建及失败示例。Stop 在两步之间取消余项，工程切换取消未执行的部分并清除旧请求的模型上下文。

EditorApplication 负责在打开、关闭或另存为其他工程时调用 `AgentViewer::SetSceneProject`。这一步在同一线程的工具派发前取消旧请求，清除其模型上下文，并更新当前工程。后续 Tick 会丢弃旧网络事件或取消队列中的场景操作。已实际创建的节点由原工程管理，Stop 无撤销语义。窗口释放时先完成既有绘制生命周期，AgentViewer 随后停止 worker，最后销毁 EditorScene。 [EngineTools](../../../src/Editor/AgentViewer/Private/EngineTools.cpp) [EditorScene](../../../src/Editor/SceneEditor/Private/EditorScene.cpp) [EditorApplication](../../../src/Editor/Editor/Private/EditorApplication.cpp)

## 本地验证

Windows x64 Debug 构建 `Langcher` 后，以 `-app=Editor` 启动 Vulkan 编辑器。从 View 打开 AgentViewer、连接 Ollama 0.6.5 并用 `deepseek-coder:6.7b` 得到中文回复，生成期间视口继续绘制，关闭窗口后进程正常退出。用同一份 Agent 和 OllamaClient 源码连接真实服务，检查了端口连接失败、`deepseek-r1:7b` 中文两轮上下文、推理取消以及卸载后 `/api/ps` 不再列出该模型。

原生工具调用使用 Ollama 0.6.5 和 `qwen2.5:3b` 复测。Editor 展开 Add 记录显示输入 7369、9445 和 C++ 结果 16814，随后退出。独立协议测试复用实际 Agent、AgentToolRegistry 与 WinHTTP 客户端，覆盖 NDJSON 分包、同轮多个调用、多轮结果回传、重复调用事件、默认值、未注册工具、非法类型及范围、流中断、停止、禁用和轮数限制。另以真实 Ollama 核对了同一次对话的两个求和结果及 UTC 时间。

场景集成测试通过 Launcher 的模块初始化启动 Vulkan，并用真实 `qwen2.5:3b` 调用五工具注册表。分别核对了单球、(10,0,0) 的立方体、两倍缩放球、点光、投影方向光、红色聚光、三球两点光、原点球与其上方点光，八条指令共创建七个网格和六盏光。异常测试检查空工程、无效类型、参数范围、失败前未登记节点、重复天空光，以及 Stop、禁用工具和切换工程时的待执行请求。随后在 `Langcher -app=Editor` 中用 `qwen2.5:7b` 真正创建并显示球、立方体及两盏光，在 Node Properties 核对方向光强度 4 和投影开关，保存后检查快照坐标和节点类型。启动日志仍出现已记录的 HZB、反射深度金字塔及全局光照贴图 Shader 编译报错，涉及的渲染代码不在 AgentViewer 改动范围。 [既有故障记录](../../dev/bugfix/故障与修复记录-2026-12-08.md)

批量场景集成复测覆盖固定和随机位置、随机类型、同类网格复用、部分失败、分帧执行及工程切换。使用本地 `qwen2.5:7b` 检查了三条中文请求实际创建的节点。 [批量创建故障及复测记录](../../dev/bugfix/故障与修复记录-2026-12-11.md)

### Script 工具链验证（2026-12-19）

Windows x64 Debug 构建 Langcher，使用 `-app=Editor` 启动 Vulkan。编辑器提交场景和 GUI 首帧后经窗口关闭消息正常退出。仍有既有 ScreenSpaceReflectionDepthPyramidCS 编译错误。本轮没有逐项点击检查 ImGui 折叠面板，也没有做画面验收。

在相同模块清单下用真实 EditorScene、Agent 和注册表执行下列检查。验证程序放在本地工作目录，不随仓库分发。可在 [AgentViewer](../../specification/agentviewer_spec.md) 中启用工具，按相同输入复查工具记录、场景树和保存后的工程。

- 查询 Object.set_position 得到两个重载。拒绝未知执行工具、零缩放及点光旋转。球体名称中含 Python 语句片段时按原字符串保存。创建球和聚光灯后检查场景计数、方向、半径与强度，调用 ProjectArchive 保存和重载，核对球的 ID、名称、Y 坐标和聚光灯类型。
- 固定种子生成 24 个基础形状和 6 盏局部光，核对位置范围和同形状网格复用。重复天空光、非法聚光半角只使对应项失败。场景登记按 16、14 两组通知。模拟服务发出 38 个节点的批次，创建 16 个后分别停止或切换工程，余下 22 个取消，新工程对话不携带旧结果。
- 本机 Ollama `qwen2.5:7b` 在三个独立场景中分别生成地面范围 ±10 米内的 20 个随机形状、范围 ±8 米内的 12 个球和 6 盏关闭阴影的点光（球 Y=0，光 Y=3）、默认范围内的 4 个球。第二和第三条首次请求将 RandomShape 填入 ShapeType，校验拒绝且未创建节点，模型收到错误后改用 Sphere，最终节点符合要求。
