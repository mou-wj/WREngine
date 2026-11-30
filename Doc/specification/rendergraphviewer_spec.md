# RenderGraphViewer 使用与实现约定

## 捕获与选择

在编辑器的 **View → Render graph viewer** 打开窗口，点击 **Capture Frame** 捕获下一次包含完整 Graph 的编辑器绘制帧。**Auto Capture** 默认为关闭。启用后以最新的完整帧替换旧帧，关闭窗口终止连续捕获。**Clear Capture** 清掉当前显示及本帧未发布的数据，仍开启的自动捕获会在下一帧重新填充。关闭和重开窗口可以继续查看上一次完成的捕获。

顶部的 **Graph** 下拉按本帧各 Graph 发布顺序独立展示。标签包括图序号和最后一个已排程的 Pass 名称。重新捕获时用最后一个 Pass 名和 View 数量尽量保持选中图。Overview 中的 View 列表用于区分同图内公共场景入口提供的 View。该入口提供视口与 View 的帧字段，当前没有每个 Pass 的 View 归属。自行创建 Graph 的预览调用没有提交这个字段时，界面显示 `Unavailable`。此时仍可在顶部切换该预览图。

## 页面

| 页面 | 操作 |
| --- | --- |
| Overview | 看 Pass、逻辑资源、依赖、Barrier 数量以及已知的逻辑资源大小估算和 RHI 对象数。 |
| Passes | 按名称、Graphics 或 Compute 队列筛选，点击 Pass 查看访问意图、前后依赖和 Barrier。关联按钮跳转到对应 Pass 或 Resource。 |
| Resources | 按名称、类型与 External/Transient 筛选，查看描述、调度前后使用点、分配器使用的声明序号、读者、写者及状态历史。图内 RHI 对象编号相同的资源可相互跳转。 |
| Graph | 节点按拓扑批次自动排布。灰线表示 Pass 前后关系，绿色箭头指向读取该资源的 Pass，橙色箭头指向被该 Pass 写入的资源。中键平移，滚轮以鼠标位置为锚缩放，双击节点跳转。选中一个节点后可只显示它的直接关系。 |
| Lifetime | 横轴是逻辑 Pass 序号，纵轴是资源。颜色区分资源类型及读、写、读写访问。选择资源可高亮关联 Pass，点击序号跳转。悬停资源名可查看图内 RHI 对象编号。支持筛选、缩放和横向滚动。 |
| Barriers | 按 Pass、资源或 RAW/WAR/WAW 筛选。查看 RenderGraph 生成的前后访问状态及范围。声明范围与实际生成的范围不同时，在范围列悬停查看声明值。 |

Graphics 与 Compute 是当前实际存在的两种 RDG 队列。图内上传 Pass 会显示在其所在队列。External 表示通过注册借用的资源，其中可能包括其他模块持有的跨帧对象。Transient 表示由图内申请的资源。调度次序、资源生命周期、逻辑占用估计与 RHI 对象编号均为当前图快照数据。后端显存、Native Barrier、GPU 时间、独立 Copy 队列和 Pass 裁剪状态没有对应快照数据。

## 实现位置

- [RenderGraphDebug.h](../../src/Framework/RenderCore/PublicHeader/RenderGraphDebug.h)、[RenderGraphDebug.cpp](../../src/Framework/RenderCore/Private/RenderGraphDebug.cpp) 和 [RenderGraphDebugCapture.h](../../src/Framework/RenderCore/Private/RenderGraphDebugCapture.h) 定义快照和捕获交接。
- [RenderGraphBuilder](../../src/Framework/RenderCore/Private/RenderGraphBuilder.cpp) 在既有成边、Barrier 生成和提交路径采集数据。[RenderModule](../../src/Framework/Renderer/Private/RenderModule.cpp) 在公共场景绘制入口附上 View 元数据。
- [RenderGraphViewer.h](../../src/Editor/RenderGraphViewer/PublicHeader/RenderGraphViewer.h)、[RenderGraphViewer.cpp](../../src/Editor/RenderGraphViewer/Private/RenderGraphViewer.cpp)、[RenderGraphViewerModule.cpp](../../src/Editor/RenderGraphViewer/Private/RenderGraphViewerModule.cpp) 和 [Viewer CMakeLists](../../src/Editor/RenderGraphViewer/CMakeLists.txt) 提供独立窗口与模块注册。
- [EditorApplication](../../src/Editor/Editor/Private/EditorApplication.cpp) 持有窗口并划定捕获帧，[EditorViewToolbar](../../src/Editor/SceneEditor/Private/EditorScenePanel.cpp) 提供入口。[Editor CMake](../../src/Editor/CMakeLists.txt)、[Editor 目标](../../src/Editor/Editor/CMakeLists.txt) 和 [apps.json](../../src/Lancher/apps.json) 按现有方式构建和加载模块。
- [RenderGraphSnapshotTest](../../src/Tests/RenderGraphSnapshotTest.cpp) 是独立的快照回归测试入口。运行 `Tests.exe -test=RenderGraphSnapshotTest -rhi=Vulkan` 检查多图隔离、多 View 元数据、访问与依赖、计划范围和 Barrier，以及 Builder 生命周期结束后的快照可读性。

## 验证与范围

Windows x64 Debug 下，Vulkan、OpenGL、DirectX12 的快照回归均正常退出。每个后端的测试在一个捕获帧内生成两张独立图，每图包含 6 个 Pass、3 个资源、5 条依赖和 6 个 Barrier。测试覆盖同一帧中的不同线程发布、上传 Pass、RAW/WAR/WAW、显式依赖，以及结束捕获后保留旧快照。

Vulkan Launcher 在空场景和包含球体与光源的工程中验证六个页面、Pass/Resource 跳转、邻域图、资源时间轴、单次捕获、连续捕获、清空与关闭重开。同帧捕获了主视口、Virtual Geometry 材质解析与延迟光照、GI 的 `ScreenProbeIntegration`、Volume 的 `VolumeCopyComposite`。Volume 图中可查看 `ShadowMapPass` 的写入、延迟光照对阴影贴图的读取及中间 Barrier。关闭工程后仍可检查原来四张图的数据。编辑器验证为 Vulkan，其他后端覆盖独立快照回归用例。

添加 Virtual Geometry 预览后重新捕获，图从两张增至三张，`VolumeCopyComposite` 从序号 2 变为 3 并保持选中。通过系统关闭按钮退出编辑器，退出码为 0。Vulkan 下还运行了 `VirtualGeometryMaterialResolveTest`、`VolumePipelineTest`、`MaterialShadingModelTest`、`ScreenProbeFilterTest` 和 `SurfaceCacheDirectLightingTest`。本次未做长时间资源泄漏检测或性能基准。启动日志仍有旧版 GlobalDiffuseLightMap、SSR 和 HZB 的 Shader 编译诊断。 [既有 Shader 问题](../dev/optimize/优化点-2026-11-23.md)

锁、录制线程及资源所有权边界详见 [RDG 调试快照](../key_implemetion/performance/03-rdg-execution-and-state.md#只读调试快照)。已定位的范围差异见 [故障记录](../dev/bugfix/故障与修复记录-2026-11-30.md)。可补齐的范围见 [开发优化记录](../dev/optimize/优化点-2026-11-30.md)。
