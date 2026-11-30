# RDG：从参数声明到队列提交

架构：[RenderCore](../../architecture/render/rendercore.md)。源码：[RenderGraphBuilder.h](../../../src/Framework/RenderCore/PublicHeader/RenderGraphBuilder.h)、[实现](../../../src/Framework/RenderCore/Private/RenderGraphBuilder.cpp)、[Pass](../../../src/Framework/RenderCore/PublicHeader/RenderGraphPass.h)、[Tracker](../../../src/Framework/RenderCore/PublicHeader/RenderResourceTracker.h)。

## 输入和产物

AddPass 保存名称、参数指针、反射元数据、graphics/compute 标志及执行闭包。SetupPassInternal 递归扫描参数，区分 SRV/UAV、渲染目标、嵌套参数等，形成 TextureIntent/BufferIntent。它不是从 Shader 机器码自动推测资源访问。

图内纹理/缓冲以描述符创建；外部资源注册时借用 RenderTexture/RenderBuffer 的 RHI 对象、Tracker 和 ViewCache。名称缓存与原生资源身份是不同维度，当前材质绑定用实际 RHI 地址区分同名纹理替换。

## SceneView 扩展的构图与生命周期

接口：[SceneView.h](../../../src/Framework/Engine/PublicHeader/SceneView.h) 的 `SceneViewDrawExtension::Callback` 与 `SceneView::DrawExtensions`；调用方：[RenderModule::BeginRender](../../../src/Framework/Renderer/Private/RenderModule.cpp)。架构边界见 [Engine](../../architecture/engine.md) 和 [Renderer](../../architecture/render/renderer.md)。

上层在传入 SceneViewFamily 之前，将函数对象加入单个 SceneView，例如：

```cpp
view.DrawExtensions.push_back({
    [](RenderCore::RenderGraphBuilder& builder, const Engine::SceneView& sceneView,
       RenderCore::RenderGraphTextureRef sceneColor,
       RenderCore::RenderGraphTextureRef sceneDepth) {
        // AllocateParameter + resource declarations + AddPass.
        // Read view matrices/Viewport from sceneView for this frame.
    }
});
```

DrawExtensions 是视图拥有的值容器，SceneViewFamily::AddView 的复制和移动沿用标准函数对象/容器语义，不借用上层栈上的 extension 对象。空列表不做额外工作，空 Callback 被跳过。回调捕获的裸指针/引用不会因此获得所有权；扩展需要在 BeginRender 前准备好，调用期间不能修改视图、列表或与之并发修改捕获状态。

当前调用链为 BeginRender → 主体 sceneRenderer->Build → 按视图、列表顺序调用 Callback → 原有 GPU 数据更新 → builder.Execute。Callback 同步运行在调用 BeginRender 的线程上，不自动切换到名为 RenderThread 的线程。Callback 调用 AddPass 只构图；Pass 的执行闭包在 Execute 的任务录制阶段运行，可能处于其他工作线程。因此相机/矩阵等小数据应按值捕获，或放入 Builder 参数区；不能捕获回调栈上临时变量的引用，也不应直接读取正在编辑的组件/UI 容器。

颜色和深度引用属于当前图，不可保存到下一帧或其他图。多个视图可能共用附件，应按传入 SceneView::Viewport 限定绘制范围；扩展之间的资源依赖仍由参数元数据建立，不能用闭包的 CPU 调用先后来替代 GPU 顺序。叠加需保留原颜色时使用 Load_Store；深度读取/写入、SRV/UAV 和额外图内资源同样必须声明。仅捕获纹理指针不会产生依赖。当前接口在已有附件上追加绘制，不将局部替换的 texture 句柄传回 Renderer。

回调返回不代表 Pass 已录制，Execute 返回也不代表 GPU 已完成。图内资源由原瞬态分配器控制；外部场景目标与池化深度沿用既有所有权、显式 Access/Fence 和复用条件。扩展不得自行 Execute 当前图、额外提交队列或增加 WaitIdle；本次没有为扩展增加资源保活容器。视图销毁或列表清空时释放函数对象；其调用代码所在模块及捕获对象须保持有效。执行异常沿原调用栈传播，未增加吞异常或新的关闭路径；当前 BeginRender 构图异常会跳过末尾资源池 MarkUsed(false)，本轮没有修复其原有异常清理缺口。空列表每个视图仅做空遍历，新增开销随扩展数量及其 Pass/资源规模增加。

2026-10-28 已通过真实 Renderer 的 Vulkan 扩展回调/纹理读回检查，默认 Launcher 亦已启动。只读深度附件仍触发既有 Vulkan RenderPass 布局不一致，DirectX12/OpenGL 的 Renderer 启动未完成；具体检查与限制见 [验证记录](../../dev/bugfix/故障与修复记录-2026-10-28.md)。这些结果不代表三后端全部通过。

## 半透明快照与附件

`AddTransparencyPasses` 在当前构图线程收集区段，读取场景设置并解析不可变材质代理。绘制闭包复制区段、PSO 与 Shader 引用，材质代理由区段值保存，网格缓冲区仍由现有静态网格资源拥有。每个透明图元只在当前图使用，关闭视图时没有跨帧快照待清理。无透明区段时不创建资源或 Pass。 [Pass 实现](../../../src/Framework/Renderer/Private/TransparencyRender.cpp)

仅当存在透射区段或指定了水面有效深度时，`Transparency.SnapshotBackground` 读取最终背景颜色和对应深度的 SRV，写一张 RGBA32F 瞬态纹理。每像素 16 字节，1920×1080 约 31.6 MiB。RGB 是线性背景，A 是原始窗口深度。后续透明 Pass 读取此快照、加载并写回场景 RGB。快照读写和颜色附件均在参数元数据里声明，RDG 负责在 Compute 与 Graphics 提交之间插入资源转换及 Fence，并按首次使用和最后使用分配、回收快照。没有额外的 CPU 等待。

分层折射按排序让每个透射区段读取自己的快照。RDG 依次调度前一 Graphics Pass 写场景色、Compute Pass 读场景色和当前 Graphics Pass 读快照。加权透明使用两个 RGBA16F 瞬态颜色附件，每像素合计 16 字节。收集前清零，累积使用 Load_Store，最后一个 Graphics Pass 通过 SRV 读取并写回场景 RGB。

深度附件沿现有 Load_Store RenderPass 的附件布局绑定。PSO 禁用深度写入，原深度内容继续供后续 Pass 使用。水面有效深度不兼作深度附件，通过快照判断是否遮挡。每个区段建立一条渲染图 Pass，排序后按同一颜色附件读写形成依赖。此实现的额外提交成本与可见透明区段数成正比。 [排序与混合](../algorithm/25-transparency-rendering.md)

## Execute 的真实顺序

```mermaid
flowchart LR
 A[AnalyzeUpload] --> B[AnalyzePasses]
 B --> C[AllocateResources]
 C --> D[ExecutaPasses]
 D --> E[ApplyFinalStates]
 E --> F[TransientAllocator GarbageCollect]
```

AddUploadBuffer 在构图线程将数据复制进 Builder arena，PendingBufferUpload 只保存图内缓冲、arena 地址、大小和队列；调用者的局部 vector 返回后仍能录制上传。AnalyzeUpload 按队列合并并建立上传 Pass。立即/延迟上传策略不是 GPU 的同步/异步开关。

2026-10-31 分块网格验证发现旧 AddUploadPass 在 lambda 捕获时先 `std::move(uploadInfo)`，下方再遍历原 vector 登记 TransferDest，实际依赖为空。当前捕获改为复制 PendingBufferUpload 描述符：仅复制缓冲指针、arena 地址、大小和队列，不重复复制上传数据。原列表保留到 TransferDest 登记完成后再 clear，维持“消费列表”的语义；否则 Immediate 分支会把已经插入的上传再次加入 m_PendingBufferUploads。描述符复制成本随上传条目数线性增长，不随每项负载大小增长。

只把上传 Pass 插入列表前端不足以保证顺序：拓扑分组取决于资源意向，独立节点顺序不稳定。读取 Pass 还必须声明正确的 RDGBuffer_SRV 类型；原 ShaderParameterTypeInfo<RenderGraphBufferSRV> 误标为 RDGTexture_UAV，现已改回 RDGBuffer_SRV，使 SetupPassInternal 进入缓冲读取分支、生成上传到读取的依赖和 TransferDest→SRV 转换。相同枚举也用于 SetShaderParameters 的 RHI SRV 绑定。完整复现和验证见 [当日故障记录](../../dev/bugfix/故障与修复记录-2026-10-31.md)。

## 依赖、屏障和生命周期分析

每个纹理键使用“RDG Texture 指针 + 精确 SubresourceRange”，缓冲键使用指针。遍历声明顺序时记录 LastVisitor、LastAccess、FirstPass、LastPass 和 begin/end 序号。

当前实现将同一键的连续访问者串联，包含只读访问；并非完整的多 reader 并发调度器。Unknown→已知、访问变化及 UAV 相关访问决定是否创建 transition。不同但重叠的子资源 range 没有统一拆成不相交区间，所以不能声称任意混合 range 都精确合并。

随后按入度做分层拓扑分组。若没有零入度节点，源码选择一个剩余节点继续，而不是明确拒绝环；因此“形成分组”不是无环依赖已经被证明。独立节点遍历来自 unordered 容器，不能依赖稳定顺序表达隐藏副作用。

图的 begin/end 是逻辑 Pass 序号，不是跨帧、跨队列的物理内存可复用证明。

## 只读调试快照

[RenderGraphDebug.h](../../../src/Framework/RenderCore/PublicHeader/RenderGraphDebug.h) 定义了 Frame、Graph、Pass、Resource、Access、Dependency 和 Barrier 的值类型。Frame 保存编辑器帧序号及这一捕获窗口内提交完成的各个 Graph。各 Graph 保留独立编号空间，Pass 和 Resource 的 ID 是各自数组下标。公共场景绘制入口为 Graph 附上原 SceneViewFamily 的视口矩形及每个 View 自身的帧字段。未提供 View 元数据的图仍作为独立 Graph 显示。 [Renderer 接入](../../../src/Framework/Renderer/Private/RenderModule.cpp)

[RenderGraphBuilder::Execute](../../../src/Framework/RenderCore/Private/RenderGraphBuilder.cpp) 读取原子捕获标记。未激活时只经过条件判断，不分配快照，也不锁调试状态。激活时在 AnalyzeUpload 之后登记 Pass 和已声明资源，因此内部上传 Pass 同样能纳入捕获。在 AnalyzePasses 添加 begin barrier 及 LastVisitor 依赖边的原位置复制数据。显式依赖来自进入分析前的 producer 列表。RAW、WAR、WAW 是对实际成边访问对的分类，UAV 具有读写语义，可同时得到多个标记。只读排序边和首次从 Unknown 进入有效状态的 Barrier 可以没有 Hazard。

Execute 完成命令录制、提交和 ApplyFinalStates 后，[DebugCapture::Finish](../../../src/Framework/RenderCore/Private/RenderGraphDebug.cpp) 按现有拓扑组次序抄录 Pass 列表和声明的访问意图。每个组内可横跨逻辑队列，顺序是 Viewer 中的逻辑序号。资源访问史按此顺序排列，分析期给分配器使用的声明序号另外保留。Barrier 直接复制交给 BarrierBatchBegin 的前后状态及范围。Process 只绑定实物资源，随后按原流程在组开始合并和提交。后端生成的原生 Barrier、实际 GPU 时间和 Queue Ownership 都超出此接口的观察范围。

构图、采集与 UI 各自使用值数据。[EditorApplication::TickFrame](../../../src/Editor/Editor/Private/EditorApplication.cpp) 在各预览 Tick 和窗口 Draw 之前开始捕获，在 Draw 返回后取得完整帧。现有场景图和预览图在它们各自的调用端同步执行，Execute 内的录制任务沿用既有 CPU WaitAll。每个 Graph 都在 Execute 调用线程构造局部记录，发布时持有短时 CPU 互斥锁。Begin 与 End 用同一把锁移交帧所有权，发布方用捕获序号验证仍属当前帧。超出边界的异步图会被丢弃，采集不会等待 GPU 或额外等待渲染工作线程。异常未完成的图不会发布。窗口关闭或清空会结束并丢弃在途捕获，正常关闭保留最后一份已完成快照供重新打开时查看。

RHI 对象地址只用作 Execute 内的临时映射键，离开捕获代码时只剩图内对象编号。快照不持有 Pass、逻辑资源、RHI 句柄或所有权引用，也不会延长它们的生命周期。编号相等表示同一快照中的同一个 RHI 对象。原生分配占用、不同对象间底层内存别名、跨帧池复用与显存用量均未导出。纹理逻辑字节估算按描述的每层像素数、格式字节数、数组层数和采样数求和，缓冲区使用描述中的字节数。统计会分别计入每个逻辑资源。

主动捕获的开销来自复制名称、访问、边、Barrier 和每图整理，以及资源按名称排序。窗口只保留最近一帧，连续捕获时最多另有一帧正在构造。图节点布局只在相应页面绘制时进行。 [Viewer 操作](../../specification/rendergraphviewer_spec.md) · [RenderCore 架构](../../architecture/render/rendercore.md#3-渲染图核心rendergraphbuilder)

## 分配、录制和提交

仅为实际使用的图内资源向 GTransientResourceAllocator 申请资源，创建视图使用相应 ViewCache。外部对象跳过物理分配。allocator 和 backend 复用条件见 [内存专题](04-memory-and-transient-resources.md)。

每个拓扑组作为一个 CPU task 录制，在组内按 Pass 顺序执行闭包，按逻辑队列维护命令列表。该组各 Pass 的 begin barriers 先收集并合并到组开始；录制全部 task 后等待 CPU 完成，再顺序提交 recordedGroups。

提交时将之前各其他逻辑队列的最新 timeline 值作为等待，策略较保守，不是只针对精确依赖边提交等待。后端是否兑现 QueueType-only 等待必须结合 [队列专题](02-rhi-queues-and-sync.md) 核对。

## 状态记录与完成记录必须分开

ExecuteContext 返回后，代码在实际提交处对 m_PassLastUseResources 更新 UpdateLastAccessFence；ApplyFinalStates 再写最终资源访问状态。Tracker 记录“已声明/提交到何处”，其写入本身不等待 GPU。

当前每个队列提交后会遍历整个 Pass 组的最后使用资源，需注意混合 graphics/compute 组可能把其他队列资源写入当前 fence；本轮仅记录实际代码，未修正。用户要求的显式状态转换仍应在正确队列/访问点维护，不能另加一个全局 retained 列表替代它。

TextureSubresourceStateContainer 有 whole 默认状态与按键覆盖；对 whole 范围查询不会计算所有覆盖的并集。调用方不能把 whole 查询解释为“所有子资源都处于这个状态”。

## RHITransition 对象与原生屏障

[RHITransition.h](../../../src/Framework/RHI/PublicHeader/RHITransition.h) 用“公共头 + 按偏移放置的后端私有数据”表达一次显式转换。G_RHITransition_TotalSize/PrivateDataOffset 在后端初始化时设定；调用方分配相应空间、placement-new，再调用 RHICreateTransition 构造私有数据。释放私有对象与释放外层字节空间也是两个步骤，不能混用 delete 类型或提前释放延迟命令仍引用的 transition。

MarkBegin/MarkEnd 用 atomic.exchange 保证各阶段首次触发；这只约束 CPU 对象的 Begin/End 调用，不是 GPU 已完成转换的信号。每条 info 的 AccessBefore/After、QueueTypeBefore/After 和子资源范围才是原生 stage/access/layout 与队列所有权转换的输入。

Vulkan 中即使还存在 ImageLayoutManager 相关代码，也不能将其当成当前主链自动维护布局的依据。项目显式 RHITransition 与 Tracker 约定仍由实际访问方维护；不能为跑通路径擅自重新接入另一套隐式布局管理。

## 颜色附件 Resolve

`RenderTargetBinding::ResolveTexture` 声明当前图形 Pass 的单采样输出。`SetupPassInternal` 将它和 MSAA 源一起记录为 `RenderTargetView`，沿用附件的整资源粒度，因此瞬态输出会分配物理纹理，后续读取也会形成依赖，并由原有提交点更新 Fence。`GetBoundRenderTarget` 将物理纹理交给 `ColorAttachment::ResolveTarget`。直接使用 RHI 的调用者应先显式转换两个附件到 `RenderTargetView`。 [Builder](../../../src/Framework/RenderCore/Private/RenderGraphBuilder.cpp) · [参数绑定](../../../src/Framework/RenderCore/PublicHeader/ShaderParameter.h)

`RHIGraphicCommandList::BeginRenderPass` 记录命令，由 `RHICommandBeginRenderPass::Execute` 在分发给后端前校验。源为多采样，目标为单采样，二者须有相同的归一化或浮点颜色格式、相同的附件尺寸及有效的 `RenderArea`。源和目标沿用相同的 Mip 0 及数组层，支持 2D 和 2D Array。颜色槽填了目标即执行解析。`Store` 保留源，`Resolve` 要求目标且不保证保留源。同一子资源只能作为一次解析的目标。深度、模板与整数颜色格式当前不支持这套解析语义。 [公共校验](../../../src/Framework/RHI/Private/RHICommandList.cpp)

- Vulkan 使用 subpass 的 `pResolveAttachments`，缺少目标的槽使用 `VK_ATTACHMENT_UNUSED`。Framebuffer 和 ClearValue 采用 layout 的真实附件索引。源和目标由显式转换进入颜色附件布局。MSAA 颜色 Pass 使用一致的颜色附件外部依赖，对布局相同的连续写入进行同步，供带或不带解析附件的单 subpass 兼容。缓存 framebuffer 同时记录解析图像以便随图像删除而失效。 [VulkanRenderPass](../../../src/Framework/RHIVulkan/Private/VulkanRenderPass.cpp)
- OpenGL 在持有上下文的 worker 中分配真正的多采样纹理，依次选择各个源颜色槽并通过单采样 FBO 完成 `glBlitNamedFramebuffer`。每个有解析的 Pass 建一个临时目标 FBO，依次挂接该 Pass 的所有解析目标，结束时在同一线程删除。 [OpenGLResource](../../../src/Framework/RHIOpenGL/Private/OpenGLResource.cpp) · [OpenGLContext](../../../src/Framework/RHIOpenGL/Private/OpenGLContext.cpp)
- DirectX12 在解除 OM 绑定后，把对应子资源暂时转换到原生 `RESOLVE_SOURCE`、`RESOLVE_DEST`。整幅使用 `ResolveSubresource`，子区域使用 `ResolveSubresourceRegion`。命令记录随后恢复两个原生 RenderTarget 状态，供上层原有访问声明继续使用。 [DirectX12Context](../../../src/Framework/RHIDirectX12/Private/DirectX12Context.cpp)

解析与绘制在同一图形命令流中完成，沿用既有资源所有权及提交 Fence。Vulkan 的 framebuffer 与 image view 使用原有缓存和延迟销毁，OpenGL 的临时对象和 DirectX12 的状态转换都不增加 GPU 等待。 [队列与完成点](02-rhi-queues-and-sync.md)

验证入口为 `Tests.exe -test=RHIResolveTargetTest -rhi=Vulkan`，可将后端改为 `OpenGL` 或 `DirectX12`。 [回归用例](../../../src/Tests/RHIResolveTargetTest.cpp)

Windows Debug 三后端均通过。用例读回第 1 个数组层的 4× RGBA8 解析结果，覆盖三槽中两槽解析、深度附件共存、局部解析保留矩形之外的输出，以及瞬态目标的后续读取。三角形边缘读回的部分覆盖像素数分别为 Vulkan 35、OpenGL 34、DirectX12 35。测试要求边缘同时存在部分覆盖像素和栅格内部的全覆盖像素，样本位置由后端决定。 [故障与复测记录](../../dev/bugfix/故障与修复记录-2026-11-30.md#resolvetarget-未进入附件执行路径)

## CPU arena 与已知释放问题

RenderGraphAllocator 复用页面，按对齐分配；Allocate<T> 记录非平凡对象析构，Reset 逆序析构后重置页游标，析构再 free 页面。对齐在页内处理，并不等价于为任意过大/过度对齐请求提供专门页面。

AddPass 使用 new 创建 Pass，Builder 的 m_Passes 是这些对象的拥有者，其他分组列表只借用指针。2026-11-03 工程恢复验证确认原析构仅 clear 列表，导致 Pass 与按值捕获的 MeshBatch/MaterialRenderProxy 无法释放，继而持有旧工程纹理至设备关闭。现在析构逐项 delete Pass，再清空列表；RenderGraphPass 的虚析构会析构 lambda 及其捕获。独立 weak_ptr 反例在修复前失败，修复后用于检查 CPU 所有权释放。

ExecutaPasses 在 WaitAll 后完成闭包录制并提交，Execute 返回后没有仍在访问 Pass 的 CPU 录制任务，因此在 Builder 析构释放这些 CPU 对象。此时 GPU 不一定完成，外部 GPU 资源仍由调用方及原显式 Fence 约定负责；此次没有把 CPU 捕获当成 GPU 生命周期机制，也没有新增 m_PassOwners/retained 容器或等待。工程纹理的实际故障、复查和范围见 [快照实现](10-project-snapshots.md) 与 [开发记录](../../dev/bugfix/故障与修复记录-2026-11-03.md)。

验证入口：RenderGraphBuildTest 覆盖纹理 compute copy 与呈现；既往运行完成 1000 帧但有 Shader 生成/校验错误。Launcher 经过更多场景 Pass，但仍不是资源别名、循环依赖、混合队列和销毁压力的完备验证。
