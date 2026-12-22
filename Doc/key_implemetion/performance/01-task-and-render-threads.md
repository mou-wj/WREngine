# CPU 任务池与渲染线程

架构入口：[Core](../../architecture/core.md)、[RenderCore](../../architecture/render/rendercore.md)。源码核对，不代表并发压力测试通过。

## 入口和线程归属

| 源码 | 关键符号 | 执行者 |
| --- | --- | --- |
| [TaskPool.h](../../../src/Framework/Core/PublicHeader/TaskPool.h)、[TaskPool.cpp](../../../src/Framework/Core/Private/TaskPool.cpp) | AddTask、WorkerLoop、WaitAll | 池拥有的 CPU worker |
| [RenderThread.cpp](../../../src/Framework/RenderCore/Private/RenderThread.cpp) | Instance、ExecuteSync、EnqueueRenderCommand | Engine 启动的单个渲染 worker |
| [ThreadInfo.cpp](../../../src/Framework/Core/Private/ThreadInfo.cpp) | InitRenderThreadId、IsInRenderThread | 渲染 worker 在线程局部状态中登记身份 |
| [RenderGraphBuilder.cpp](../../../src/Framework/RenderCore/Private/RenderGraphBuilder.cpp) | ExecutaPasses | 每次执行临时创建的 TaskPool |

RenderThread、RDG 录制 TaskPool 和 OpenGL 的 context worker 分别负责渲染编排、并行录制和原生上下文执行。独立 RHI 线程未启动，`EnqueueRHICommand` 明确拒绝命令。

## TaskPool 的生产、消费和完成

1. AddTask 为任务创建 promise 与 shared_future，分配单调 ID。
2. 在 m_QueueMutex 内入队并增加 m_PendingTasks，notify_one 唤醒 worker。
3. worker 在同一互斥量下等待“停止或队列非空”，取出任务后释放锁再执行，避免长任务阻塞生产者。
4. 成功 set_value；异常被捕获并 set_exception。随后 pending 减一、通知等待者。
5. 析构先置 shutdown、唤醒，再 join。worker 仅在 shutdown 且队列为空时退出，所以已排队工作会继续执行。

TaskHandle::IsCompleted 查询 future 是否就绪；Wait、WaitAll(handles) 使用 wait 而非 get。因此它们只等待执行结束，**不会重新抛出任务异常**。异常保存在公开的 Future 中，调用方若需要错误结果，应意识到 wait 返回并不表示任务成功。

WaitAll() 等 pending=0，不只是队列为空：正在执行的任务也计入。它没有建立“此刻起禁止再添加”的提交屏障；并发提交与等待的边界仍由控制方决定。AddTask 也没有停止后的拒绝检查，不能在析构同时继续投递。

### 距离场切片任务

[EngineModule](../../../src/Framework/Engine/Private/EngineModule.cpp) 在渲染线程初始化 [GDistanceFieldMgr](../../../src/Framework/Engine/Private/DistanceFieldMgr.cpp)。构造时传入的池由外部持有，必须覆盖全部使用期。没有传入时，`Initialize` 创建自有池，工作线程数取硬件并发数，最少 1 个，最多为局部距离场的 Z 分辨率。各网格、各 LOD 复用该池。未配置池时保留串行计算分支，上传仍需有效的 Atlas。

1. 加载方调用 `BuildMeshDistanceField → BuildCPUData`，逐个 LOD 分配输出，构建 BVH。每次 `GenerateDistanceCPU` 提交 64 个任务，按值捕获 Z，按引用共享只读 BVH 和已分配的距离数据。
2. `GenerateDistanceSlice` 仅写当前片。[GetIndex](../../../src/Framework/Engine/PublicHeader/DistanceFieldData.h) 的线性下标为 `x + yX + zXY`，相邻片的写区间互不重叠。执行中不改变数组大小，射线扰动使用[切片独立的随机序列](../algorithm/04-distance-fields-and-jump-flood.md#当前默认-cpu-路径)。
3. 加载方用 `WaitAll(tasks)` 等本批任务全部结束，再逐个 `Future.get()`。即使某个任务失败，传播异常时其他切片也已停止访问局部 BVH，不会继续上传本批结果。成功后由原有 `ExecuteSync` 在渲染线程分配并上传 Atlas。切片完成只代表 CPU 计算结束，GPU 完成点沿用原资源管理逻辑。
4. 关闭时先由资产管理停止并等待加载，再在渲染线程调用 `Release`，回收自有线程池和 Atlas。外部池不会被销毁。再次初始化可重建自有池。

## RenderThread 的队列协议

生命周期锁串行化启动和停止，队列锁保护 FIFO 和停止谓词。停止先拒收新命令，唤醒 worker，排空已入队工作后 join。命令在锁外执行，渲染线程直接运行自身的同步嵌套请求。异步命令异常会记录命令名和错误，后续命令可以继续。

`ExecuteSync` 使用 `std::packaged_task` 和 `future.get()` 传回成功或异常。全局线程在 `NotStarted` 状态允许独立工具执行同步调用，`Running` 时从外部提交到 FIFO，`Stopping` 或 `Stopped` 时拒绝外部同步和异步提交。工作线程内的同步调用直接执行，确保已经接受的命令能够完成。

旧版 `ThreadFunc` 在队列锁之外读取 `m_CommandQueue.empty()`，可能与生产者的 `push` 同时访问容器。旧版 `ExecuteSync` 从渲染线程调用时仍会排队并等待自己处理下一条命令，命令异常也没有通过 future 返回。旧版关闭与入队之间没有拒收条件，生产者可能在 worker 退出后继续把命令放入队列。启动时曾同时启动两个 worker，并用同一个线程 ID 变量登记。当前实现以锁内谓词排空 FIFO、以线程局部变量登记身份，并保留原有提交接口。

```mermaid
sequenceDiagram
    participant C as 调用线程
    participant Q as CPU 队列
    participant W as RenderThread
    C->>Q: 包装命令并入队
    W->>Q: 加锁取命令
    W->>W: 锁外执行
    W-->>C: 返回结果或异常
```

这张图只表示 CPU 函数完成。若函数提交了 GPU 命令，仍须使用 RHI 队列完成点判断 GPU 是否完成。

## Launcher 的帧内交接与关闭

| 阶段 | 执行位置 |
| --- | --- |
| 初始化 | EngineModule 在 RHI 后端之后启动工作线程并初始化距离场。RenderModule 在该线程初始化全局渲染资源、Shader Map、瞬态分配器、IBL LUT 和常用几何。 |
| 场景和预览 | 控制线程编辑组件和准备视图。`Scene::FlushPendingUpdates` 在渲染线程重建场景代理查询和 GPU 表，`BeginRender` 在同一线程构图并提交。Editor 脏场景帧把两步合进一次派发。Mesh、Texture、Virtual Geometry、GI 预览同步派发自己的构图，材质和 Volume 预览走 BeginRender。GI 重建请求并入下一次预览绘制。 |
| 资源 | 资产管理、工程读写、视口和 Viewer 在调用处派发。RenderTexture 与 RenderBuffer 的接口直接执行，粒度由各调用方决定。加载方组织距离场构建并等待切片完成。GPU 状态、提交完成值和回收继续由原 RHI Tracker 和资源访问完成点处理。 |
| 窗口 | 窗口线程处理消息、交换链获取和 Present。渲染线程借用最终 ImDrawData，录制、提交 UI 并在采样处登记 Fence。窗口呈现后的完成标记仍用于缩放和关闭。 |
| 关闭 | 应用先释放窗口并等待对应提交完成，再把已脱离调用方的主视口和场景交给渲染队列销毁。Renderer 等待后台资产任务并在渲染线程释放瞬态资源管理器，沿用后端管理器自身的 GPU 完成点，随后清空共享目标池。Engine 停止后台加载，把运行时资源清理排入同一 FIFO，随后由 Stop 排空并 join。后端最后关闭。 |

控制线程在命令返回前保持视图、组件、ImDrawData 和输出纹理的生存期。现有路径没有跨帧队列。RDG 内部仍由任务池录制 Pass，录制回调应使用构图准备好的资源，避免同步派发回等待该录制任务的渲染线程。 [场景入口](../../../src/Framework/Renderer/Private/RenderModule.cpp) · [窗口线程](08-ui-rendering-and-window-lifetime.md)

资产任务可能等待渲染线程执行资源操作，因此 `AssetManager::WaitForLoads` 和 `Shutdown` 由控制线程调用，再派发资源清理。[AssetResourceMgr](../../../src/Framework/Engine/Private/AssetResourceMgr.cpp) 在加载线程用 stb_image 解码，像素由局部智能指针持有到同步命令返回。[CreateTextureRGBA8](../../../src/Framework/RenderCore/Private/RenderResource.cpp) 创建资源并显式提交一次上传，记录 Graphics Fence 与 TransferDest，不把像素指针保存在描述符。命令返回只表示提交完成，后续访问仍须遵循资源跟踪。全局默认纹理继续使用 CreateTexture(path)。保存和恢复工程时，磁盘读写仍由调用线程负责，每个纹理子资源的读回或上传与状态恢复合在一个命令里。距离场图集沿用现有分配表，分配、写入和释放共用渲染队列。 [资产调用边界](../../../src/Framework/Engine/Private/AssetResourceMgr.cpp) · [工程纹理调用边界](../../../src/Framework/Engine/Private/ProjectArchive.cpp) · [距离场图集调用](../../../src/Framework/Engine/Private/DistanceFieldMgr.cpp)

视口和场景的异步销毁命令独占被移交的对象，不捕获正在析构的界面实例。组件仍需等 `Remove` 对应的 `FlushPendingUpdates` 完成才释放。默认环境输入上传与 IBL 生成合为一次派发，无引用的环境贴图合批释放并在返回时释放对输入资产的引用，使紧接着的资产回收能看到正确的引用计数。 [Editor 关闭顺序](../../../src/Editor/Editor/Private/EditorApplication.cpp) · [场景交付](../../../src/Editor/SceneEditor/Private/EditorScene.cpp) · [环境光资源](../../../src/Framework/Engine/Private/EnvironmentLightResourceManager.cpp)

## 验证记录

- Windows x64 Debug 编译 `Langcher` 与 `Tests`。正式 Vulkan Launcher 显示主视口、ImGui 和 Volume Viewer 的示例画面，点击窗口关闭后退出码为 0。
- 在 Vulkan、OpenGL 和 DirectX12 上启动 Editor，读取同一工程，绘制三帧并关闭工程。用 `SceneViewDrawExtension` 记录三帧构图线程，确认其线程 ID 与调用方不同。验证离屏颜色目标读回、后台文件纹理上传和已知 RGBA 像素读回。三个后端均完成队列排空、重启和模块关闭，退出码为 0。辅助程序和输出在忽略目录 `out/diagnostics/render-thread-integration`。
- 派发移回调用方后，重新编译 `Langcher`、`Tests`，并重复正式 Vulkan Launcher 的主视口、Volume Viewer 和退出验证。三个后端均将工程另存为临时副本、关闭后重开并绘制，节点数一致，纹理像素读回和线程关闭仍通过。`AssetOwnershipTest`、`MaterialShadingModelTest` 和 `RenderGraphSnapshotTest` 在三个后端均以 0 退出。
- 合并同步点后，重新编译 `Langcher`、`Tests`。正式 Vulkan Launcher 的 Application 模式显示带光照的网格并以 0 退出，Editor 打开 `pro2` 并在 Surface Cache 重建后继续显示 12 张 Mesh Cards。三个后端的专项检查均确认新加网格在脏场景帧绘制后可拾取，`AssetOwnershipTest` 和 `MaterialShadingModelTest` 共六组通过。
- 同一轮专项检查确认 Engine 关闭返回前已释放距离场图集。OpenGL 在连续绘制两个独立场景的附加对照中，前一场景启用网格时，后续离屏清除的 Alpha 异常。关闭前一场景网格后读回和退出通过。 [故障与对照](../../dev/bugfix/故障与修复记录-2026-12-12.md#opengl-网格绘制后离屏背景-alpha-异常)
- 独立测试可用 `Tests.exe -test=RenderGraphBuildTest -rhi=Vulkan` 检查原有 RDG 路径，OpenGL 和 DirectX12 的独立测试退出异常见 [故障记录](../../dev/bugfix/故障与修复记录-2026-12-12.md)。

### 距离场并行验证

2026-12-16，x64 Debug 构建 `Langcher`、`Tests` 成功。运行 [SurfaceCacheMaterialTest](../../../src/Tests/SurfaceCacheMaterialTest.cpp)（`Tests.exe -test=SurfaceCacheMaterialTest -rhi=Vulkan`，再换 OpenGL、DirectX12），三个后端各两帧、每帧 41 次查询均无错误并正常退出。DirectX12 有清除值不匹配的性能警告。Vulkan 的 SurfaceCacheDirectLightingTest、SurfaceCacheRadiosityTest 也通过。编辑器首帧提交并正常关闭，仍报告[已记录的 SSR 编译错误](../../dev/bugfix/故障与修复记录-2026-12-15.md)。

专项对照复用上述测试的盒网格。保存首次构建的距离数组，释放 Atlas 槽位，分别以外部单线程池、默认池、释放后重新初始化的默认池重建。每次比较全部 262144 个值并检查槽位有效。Vulkan、OpenGL 均一致，外部池释放管理器后仍能提交任务，下一任务 ID 为 65。硬件并发数为 24 的测试机上，释放和重建默认池时进程线程数分别减少和增加 24。该对照验证调度一致性，未验证任意网格的距离符号。

## 当前限制与审查重点

- TaskPool worker 减少 m_PendingTasks 并通知 m_PendingCv 时没有持 m_QueueMutex，而 WaitAll() 在该锁内检查谓词再等待。若最后一次完成恰好落在“谓词检查失败”和“进入等待”之间，存在丢失唤醒窗口；atomic 计数不等于条件变量协议已经完整。这是源码层面的时序风险，本轮没有运行复现。
- RDG 每次 ExecutaPasses 构造线程池，每个拓扑组投递一个任务；并非组内每个 Pass 一个任务，也不是持久 worker 池。频繁线程创建与组内串行成本都真实存在。

MaterialContractTest 与 AssetOwnershipTest 覆盖部分资源契约。上述验证覆盖同步派发和关闭的基本流程，并发压力测试尚未执行。检查死锁时应核对谁持锁、谁等待哪个 worker，以及该 worker 能否继续执行。
