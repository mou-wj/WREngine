# 核心实现阅读指南

2026-11-13 非 Shader 的纹理/缓冲访问改由 RDG_TEXTURE_ACCESS、RDG_BUFFER_ACCESS 参数宏声明，Builder 统一解析，相关元数据及 HLSL 排除规则见 [RDG 实现](performance/03-rdg-execution-and-state.md#显式非-shader-访问与只读状态转换)。回归中修正的 DirectX12 上下文池同步见 [队列实现](performance/02-rhi-queues-and-sync.md)。

2026-11-13 增加 [Virtual Geometry Material Resolve](algorithm/12-virtual-geometry-material-resolve.md)，保留独立 Pass 的三角形属性恢复、透视校正、材质槽映射及 GBuffer 接口。同日按要求回退 RenderModule 的场景集成与公共材质采样 Helper 改动，主场景恢复传统渲染；Compute 显式梯度采样尚未接通，回退前的测试结果仅代表当时版本。

2026-11-12 增加 Virtual Geometry VertexFactory、Visibility Raster 和 Cluster Debug 显示。2026-11-13 已撤销场景启用开关，当前由调用方显式编排独立 Pass。ID 映射、整数清屏、RDG 访问和后端修正见 [Visibility 实现](algorithm/11-virtual-geometry-visibility.md)，运行结果见 [开发记录](../dev/bugfix/故障与修复记录-2026-11-12.md) 及 [2026-11-13 验证与回退记录](../dev/bugfix/故障与修复记录-2026-11-13.md)。

2026-11-12 为 VirtualGeometryResource 增加显式 InitializeResources/ReleaseResources，并由 StaticMeshRenderData::VirtualGeometryData 持有。CPU 构建与 GPU 上传分开，传统 LOD 绘制不变；缓冲布局、所有权及 Fence 前置条件见 [资源生命周期](performance/05-assets-materials-and-instance-data.md#虚拟几何的-rhi-资源生命周期)，三后端读回验证见 [开发记录](../dev/bugfix/故障与修复记录-2026-11-12.md)。

2026-11-11 增加 VirtualGeometryResource 的 CPU 构建：拓扑区域生长、Group 整体 QEM 简化、重新分簇、替换 DAG 及独立几何误差，详见 [算法与边界](algorithm/10-virtual-geometry-cpu-build.md)。当前只生成 CPU 数据，不改变传统 StaticMesh 绘制；过程和实际验证见 [开发记录](../dev/bugfix/故障与修复记录-2026-11-11.md)。

2026-11-05 收窄 TextureViewer 来源：仅列出 Content 纹理资产和已生成的环境光输出，不再列举场景/快照及环境输入的运行时副本。路径身份、所有权和边界见 [来源与所有者](performance/08-ui-rendering-and-window-lifetime.md#来源与所有者)，实际复现与验证见 [修正记录](../dev/bugfix/故障与修复记录-2026-11-05.md#来源列表仅保留资产与环境光输出)。

2026-11-04 完成工程基础层快照和 IBL 初始化完成点续验：存储与所有权见 [工程快照](performance/10-project-snapshots.md)，缩图和色彩空间见 [Mip 重建算法](algorithm/05-pbr-ibl-and-sampling.md#工程纹理的普通-mip-重建)，实际通过范围与已知限制见 [续验记录](../dev/bugfix/故障与修复记录-2026-11-04.md)。

同日移除 SkyLightAsset，将环境光生成结果交给 Engine 的 [EnvironmentLightResourceManager](performance/05-assets-materials-and-instance-data.md#环境光计算产物管理)；默认环境无文件依赖，通用 TextureAsset 属性支持应用资源面板输入，工程保存输入基础层并在加载时重新生成。界面、所有权和实际验证见 [编辑器架构](../architecture/app/editor.md)、[开发记录](../dev/bugfix/故障与修复记录-2026-11-04.md#环境光计算产物改由-engine-管理)。

同日增加独立 TextureViewer：多来源二维画布、中心/拖动/滚轮锚点、红蓝主轴、中键平移和网格分级见 [画布算法](algorithm/09-texture-viewer-canvas.md)，来源引用、预览图与实际访问完成点见 [生命周期](performance/08-ui-rendering-and-window-lifetime.md#textureviewer-来源与资源生命周期)。初版覆盖 TextureAsset 及已生成环境光贴图，实际验证范围见 [开发记录](../dev/bugfix/故障与修复记录-2026-11-04.md#textureviewer-多纹理画布与来源选择)。场景网格世界原点的红 X/绿 Z 轴和坐标重定位补偿见 [提示几何](algorithm/03-transforms-frustum-and-depth.md#xz-地面网格与光源提示几何)，中键/主轴续验见 [同日记录](../dev/bugfix/故障与修复记录-2026-11-04.md#纹理画布主轴中键平移与场景坐标主轴)。

同日补充资源目录创建/删除、文件与目录拖放、重命名、材质/glTF 本地依赖重写及路径缓存迁移；图片和自包含文件不再保留额外包目录。执行时序、所有权和失败边界见 [资源文件操作](performance/05-assets-materials-and-instance-data.md#资源文件移动重命名与删除)，实际 UI、资产复用和源删除后的 GPU 像素验证见 [开发记录](../dev/bugfix/故障与修复记录-2026-11-04.md#资源目录操作与单文件导入)。

本目录回答“具体怎样实现、依赖哪些条件、哪里尚不可靠”。模块职责与接口关系仍以 [architecture](../architecture/README.md) 的既有结构组织。目录名沿用需求首次指定的 `key_implemetion`。

2026-11-02 补充了组件类型化属性描述、通用 NodeEditor、网格可见性与光源照明/范围独立开关、对象右键删除的执行时序，见 [UI 工程实现](performance/08-ui-rendering-and-window-lifetime.md#组件属性参数与通用编辑界面)。

同日修正聚光锥角的弧度/余弦边界及阴影访问数据更新，见 [聚光算法](algorithm/05-pbr-ibl-and-sampling.md#聚光锥角的单位与衰减)、[阴影实现](algorithm/06-shadow-mapping-and-cascades.md#阴影访问数据必须随光源更新) 和 [故障记录](../dev/bugfix/故障与修复记录-2026-11-02.md#聚光灯启停无画面变化)。

2026-11-03 完成聚光修复后的通用节点回归、后端 Shader 复查和主目录 Launcher 重启，实际范围及未通过项见 [续验记录](../dev/bugfix/故障与修复记录-2026-11-03.md)。

同日增加独立 MeshViewer 并补充法线方向箭头：模块边界见 [编辑器架构](../architecture/app/editor.md#meshviewer-单网格检查)，几何/Phong 与箭头计算见 [预览算法](algorithm/05-pbr-ibl-and-sampling.md#meshviewer-的-phong-预览)，纹理合成、切换和资源完成点见 [工程实现](performance/08-ui-rendering-and-window-lifetime.md#meshviewer-预览与检查)。

2026-11-01 补充实体优先拾取、场景树右键创建、基础几何资产与 VF 切线组合；界面操作、所有权和后端 Shader 编译的实际范围见 [开发记录](../dev/bugfix/故障与修复记录-2026-11-01.md)。

首次整理完成于 2026-10-26，原始基线为 `04f910d`；随后按 `5bb415e` 及本次 Editor 工作区实现同步启动、UI、场景更新和顶点流缓存说明。首轮文档整理没有运行测试；Editor 调整的实际检查另见 [当日记录](../dev/bugfix/故障与修复记录-2026-10-26.md)。下文“已接入”来自实际调用方，“存在实现”不代表所有路径验证通过。

## 工程实现：performance

这里的 performance 按项目约定包含并发、内存和工程机制，并不表示已经做过性能优化或基准测试。

| 专题 | 要解决的阅读问题 |
| --- | --- |
| [任务池和渲染线程](performance/01-task-and-render-threads.md) | 谁执行 CPU 工作，等待什么，异常如何传播？ |
| [RHI 队列与同步](performance/02-rhi-queues-and-sync.md) | 录制、提交、worker 执行和 GPU 完成有什么区别？ |
| [RDG 执行与资源状态](performance/03-rdg-execution-and-state.md) | SceneView 扩展怎样添加 Pass，[整图和局部访问](performance/03-rdg-execution-and-state.md#整图和局部访问)怎样生成依赖和屏障，[分析阶段](performance/03-rdg-execution-and-state.md#访问声明与分析阶段的合批)和[录制时的屏障合批](performance/03-rdg-execution-and-state.md#录制时的屏障合批)与调试快照的粒度有何区别？[颜色附件 Resolve](performance/03-rdg-execution-and-state.md#颜色附件-resolve) 怎样接入同一条链路？ |
| [内存、资源池与瞬态资源](performance/04-memory-and-transient-resources.md) | 对齐、切分、复用、回收分别由谁负责？ |
| [资产、材质与实例数据](performance/05-assets-materials-and-instance-data.md) | 如何合并文件加载请求、通过 Key 管理运行时资源、导入工程依赖，以及按 [MaterialID 增量上传 GPU 参数](performance/05-assets-materials-and-instance-data.md#全局材质参数表)？ |
| [Shader 编译与绑定](performance/06-shader-compilation-and-binding.md) | C++ 参数怎样进入 HLSL、反射和各后端绑定，布局缓存怎样保持 CPU 参数信息一致？ |
| [光追 AS 与 SBT](performance/07-ray-tracing-as-and-sbt.md) | AS、scratch 与 SBT 怎样衔接？GIViewer 如何复用 BLAS、更新 TLAS 和安排追踪？ |
| [UI 合成与窗口生命周期](performance/08-ui-rendering-and-window-lifetime.md) | 当前鼠标事件怎样分发，ImGui 怎样共用 RHI，纹理与窗口完成点怎样维护？ |
| [Delegate 事件通知](performance/Delegate.md) | 场景、组件、资产和材质如何通知上层，怎样在重入及批量操作中安全管理回调？ |
| [构建与模块启动](performance/09-module-build-and-startup.md) | 依赖准备、DLL 注册、拓扑启动和逆序关闭怎样串起来？[Script 怎样管理解释器、GIL 和场景句柄？](performance/09-module-build-and-startup.md#script-的解释器和场景寿命) |
| [工程快照与二进制数据](performance/10-project-snapshots.md) | 如何保存运行时节点、层级及资源，脱离源文件恢复，并保持多文件一致和 GPU 状态？ |
| [软件虚拟纹理](performance/VirtualTexture.md) | 逻辑纹理如何在独立实例内寻址、管理页面，并[按用途共享材质纹理](performance/05-assets-materials-and-instance-data.md#按用途共享材质纹理)？ |
| [Virtual Geometry 流送](performance/11-virtual-geometry-streaming.md) | 如何管理有限 Page Cache、异步读取/上传、缺页合法 Cut、去重、预算、淘汰和完成点？ |
| [Surface Cache 材质与光照资源](performance/12-surface-cache-material.md) | 材质/直接光照 Atlas 如何分离、持久更新、失效并维护 RDG 与来源资源的完成点？ |
| [Screen Probe 与 Radiosity 工程实现](performance/13-screen-probe-gather.md) | 预览图如何持有缓存、管理图集和屏幕历史的 Ping-Pong 及 Pass 依赖？ |
| [AgentViewer 通信与线程归属](performance/22-agent-viewer.md) | Ollama 流式响应如何进入 Editor 会话，如何按 Script 绑定描述调用场景操作、跨帧创建和取消？ |

## 原理与算法：algorithm

| 专题 | 要解决的阅读问题 |
| --- | --- |
| [射线求交与三角形距离](algorithm/01-ray-triangle-and-distance.md) | 屏幕射线怎样返回最近对象/材质槽，编辑器怎样优先拾取实体，t、重心坐标和最近点怎样求？ |
| [BVH、八叉树与场景查询](algorithm/02-bvh-octree-and-scene-query.md) | 如何分割、剪枝，候选集和精确命中有什么区别？ |
| [矩阵、视锥与深度](algorithm/03-transforms-frustum-and-depth.md) | 父子变换如何处理镜像、剪切和世界空间写入？四元数如何转换、插值和积分？NO/ZO 深度如何区分？如何实现方向球、变换工具、地面网格及光源提示？ |
| [距离场与 Jump Flood](algorithm/04-distance-fields-and-jump-flood.md) | 有符号距离怎样生成、存储、合并和步进？[切片如何并行执行？](performance/01-task-and-render-threads.md#距离场切片任务) |
| [PBR、IBL 与采样](algorithm/05-pbr-ibl-and-sampling.md) | BRDF 项、采样 PDF、环境预滤波怎样对应？ |
| [阴影与级联](algorithm/06-shadow-mapping-and-cascades.md) | 光源投影、CSM 分割、Atlas 与 PCF 怎样衔接？ |
| [屏幕空间与抗锯齿](algorithm/07-screen-space-and-antialiasing.md) | HZB、SSR、SSGI、FXAA、TAA 当前做到哪一步？如何区分[选中网格可见与遮挡轮廓](algorithm/07-screen-space-and-antialiasing.md#选中网格的轮廓和填充)？ |
| [网格导入与几何生成](algorithm/08-mesh-import-and-geometry.md) | 顶点访问、法线切线、实例索引和程序化网格怎样组织？ |
| [TextureViewer 画布与预览](algorithm/09-texture-viewer-canvas.md) | 多图片如何居中、选中、拖动和围绕鼠标缩放，网格如何分级，Cube/Mip/数组层如何显示？怎样查看[材质虚拟纹理图集](performance/08-ui-rendering-and-window-lifetime.md#材质虚拟纹理图集)？ |
| [CPU 虚拟几何构建](algorithm/10-virtual-geometry-cpu-build.md) | 拓扑分簇、组内 QEM、边界合法性、多对多 DAG、几何误差和有限终止怎样实现？ |
| [Virtual Geometry CPU / GPU 动态 LOD](algorithm/13-virtual-geometry-lod-selection.md) | 如何投影误差、并行求值多对多 DAG Cut、视锥剔除并生成间接参数，怎样与 CPU 和 Raster/Resolve 对照？ |
| [Virtual Geometry GPU 软件光栅化](algorithm/14-virtual-geometry-software-rasterization.md) | 如何按投影大小分流、用两阶段原子维持深度与 ID 一致，并合并硬件结果、统计和验证？ |
| [Virtual Geometry Page 压缩](algorithm/15-virtual-geometry-page-compression.md) | 如何组织根页与普通页、无损编码顶点/索引、独立校验与恢复物理地址？ |
| [Surface Card 材质与直接光照查询](algorithm/16-surface-cache-material.md) | 六向捕获、离屏阴影和出射 Radiance 怎样计算，SDF 如何定位实例与同一 Atlas 采样？ |
| [Screen Probe Gather](algorithm/17-screen-probe-gather.md) | 探针如何布置、查询缓存并重建屏幕间接光照？ |
| [Surface Cache Radiosity](algorithm/18-surface-cache-radiosity.md) | Card 半球采样如何传播多次漫反射，固定采样与反射率如何影响收敛？ |
| [World Space Radiance Cache](algorithm/19-world-radiance-cache.md) | 两级网格如何跨帧复用节点，方向光照怎样表示，何时可截短屏幕射线？ |
| [GI 时空滤波](algorithm/20-gi-temporal-spatial-filter.md) | 如何用深度法线重投影、亮度方差和多尺度滤波降低噪声并保留光照边界？ |
| [Flux 与 GIViewer 混合反射](algorithm/21-hybrid-reflections.md) | 屏幕深度、Mesh SDF 与 Vulkan 硬件如何提供命中？怎样恢复交点并完成镜面着色？ |
| [GI Voxel Lighting](algorithm/22-voxel-lighting.md) | 如何将世界探针重采样为六轴辐射，安全地进行远场查询并在必要时回退？ |
| [Froxel 体积渲染](algorithm/23-volume-rendering.md) | 如何离散化视锥、按场景深度积分，并用空间重建和帧间历史稳定体积光？ |
| [天空大气与水面](algorithm/24-atmosphere-and-water.md) | 如何积分大气散射，求出波面交点并合成反射与折射？ |
| [半透明与屏幕空间折射](algorithm/25-transparency-rendering.md) | 如何排序混合、加权处理相交透明面、采样已绘制的透射层并计算材质吸收？ |
| [双向光流与中间帧预览](algorithm/26-frame-interpolation.md) | 如何用亮度金字塔、前后向一致性与深度约束重建中间帧？ |

## 如何阅读和核查

模块功能使用约定按需查阅 Doc/specification。Virtual Geometry 的独立场景构图入口、SceneDepth/GBuffer 要求及当前限制见 [renderer_spec](../specification/renderer_spec.md#virtual-geometry-场景绘制入口)，具体算法仍由上述核心实现专题说明。

独立 [VirtualGeometryViewer](../specification/virtualgeometryviewer_spec.md) 在 View Ribbon 中检查生成层与材质光照预览；Compute 显式梯度及独立场景参数准备见 [Material Resolve](algorithm/12-virtual-geometry-material-resolve.md)。主场景流程保持独立。

先读对应架构文档，再沿专题“源码入口 → 数据/公式 → 执行步骤 → 约束/限制 → 验证入口”查看。文档中的源码链接为相对仓库路径，关键函数名称供 IDE 搜索；不将易变行号当成永久定位方式。

[源码覆盖清单](source-coverage.md) 记录本次全量文件枚举和归类。范围包括自有 `src`、全部 `shaders`、构建脚本与现有文档；第三方 `deps`、生成文件、构建产物、二进制资产和 `temp` 中实验不作为自有实现逐项讲解。引用第三方的接口边界会记录，但不声称审计了 DXC、SPIRV-Cross、ImGui、tinygltf 或图形驱动内部算法。

清单表示检索覆盖，不等于对每行代码做了正确性审计。专题对核心调用链进行源码核对；普通知识、未接入的实验和已知缺口分别标注。此前运行结果仍查 [当日故障记录](../dev/bugfix/故障与修复记录-2026-10-25.md)，不能将其自动推广为本次文档中所有路径已通过测试。

文档检查包括：覆盖清单与实际文件集合一致、逐文件内容摘要核对、本文档集的本地链接解析、UTF-8 解码与差异空白检查。这些静态检查不替代编译、运行或算法数值验证。后续实现调整必须同步相关专题，当前 Editor 入口见 [架构说明](../architecture/app/editor.md)。

2026-10-29 补充了 Vulkan 管线布局缓存的 CPU 反射信息与复用条件；模型和方向轴共同绘制的故障、修复及实际验证范围见 [故障记录](../dev/bugfix/故障与修复记录-2026-10-29.md)。

2026-10-30 补充了局部缩放与旋转编辑工具、连续角度/扇形、Euler 转换和组件代理更新；模型独立读回、完整 Editor UI 与 Launcher 验证范围见 [故障记录](../dev/bugfix/故障与修复记录-2026-10-30.md)。

2026-10-31 补充了光源节点/代理更新、HintRender 的光源范围几何、XZ 网格可见区域 AABB 与单位网格细分、SceneSetting 控制提示绘制与编辑器依赖解耦、光源旋转/Direction 同步和单天空光注册约束，以及深度状态缓存字段抵消的复现与修复。随后将地面网格改为 100×100 控制顶点、逐块距离细分和远处透明度衰减，修复上传描述符提前 move 导致的依赖漏记和 BufferSRV 元数据分类，并验证 Immediate 只上传一次。后续又统一了 SceneView 屏幕射线、SceneInterface 最近几何查询与材质投放复用，补充光源图标命中和方向球黄色交互/中心标签。工程和算法细节分别见 [UI 生命周期](performance/08-ui-rendering-and-window-lifetime.md)、[射线拾取](algorithm/01-ray-triangle-and-distance.md)、[状态缓存](performance/06-shader-compilation-and-binding.md)、[提示几何](algorithm/03-transforms-frustum-and-depth.md)；真实 UI、三后端 Shader/缓存及 Launcher 的实际范围见 [故障记录](../dev/bugfix/故障与修复记录-2026-10-31.md)。

## 阅读时应特别留意的现状

以下是源码核对中需要开发者掌握的限制，本轮只记录，没有修改实现或新增运行验证：

- [队列同步](performance/02-rhi-queues-and-sync.md)：OpenGL 的逻辑完成值是 worker 执行完成，不能直接等同 GPU 完成；Vulkan/D3D12 的 QueueType/Value 等待已在虚拟几何流送验证中修正为原生同步点等待，具体边界仍须核对。
- [RDG 与资源回收](performance/03-rdg-execution-and-state.md)：Pass 析构已补齐，混合队列 Fence 更新和重叠子资源范围仍存在限制；[内存专题](performance/04-memory-and-transient-resources.md) 另外区分实际等待、延后删除与精确完成点回收。
- [几何与距离场](algorithm/04-distance-fields-and-jump-flood.md)：现有符号判断不严格等于奇偶规则，GPU mask/JFA 的数据契约也不能直接拼成已验证流程。
- [投影与屏幕算法](algorithm/03-transforms-frustum-and-depth.md)：NO/ZO 近面公式、深度金字塔 min/max 与实际深度约定需要联合核查；[屏幕效果](algorithm/07-screen-space-and-antialiasing.md) 中还标出了缺失 Shader 和未完整接入的路径。
- [网格导入](algorithm/08-mesh-import-and-geometry.md)：多 primitive、交错属性与切线 handedness 的支持存在边界，单模型显示正常不足以证明任意资产都可用。

维护时同步改专题和本索引：新增工程机制进 performance，新增数学/图形算法进 algorithm；总体职责改变则同时更新 architecture。不要为文档分类创造新的运行时概念或修改代码。

2026-10-31 后续补充光源范围/箭头拾取、查询过滤及平行光位置编辑，修正网格最后合成和不透明 Alpha。解析球/有限锥/有限射线与线段距离见 [矩阵和提示几何](algorithm/03-transforms-frustum-and-depth.md)，查询接口见 [射线拾取](algorithm/01-ray-triangle-and-distance.md)，混合状态与真实三后端读回、完整编辑器验证见 [当日记录](../dev/bugfix/故障与修复记录-2026-10-31.md)。
