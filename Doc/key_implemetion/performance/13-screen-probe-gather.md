# Screen Probe Gather 的资源所有权与执行时序

Screen Probe 的算法与估计公式见 [算法专题](../algorithm/17-screen-probe-gather.md)。本文件说明 GIViewer 与主场景 Flux 的构图入口、缓存所有权、RDG 生命周期与理论内存负载。

## 调用链与 Cache 所有权

Editor 的 View ribbon 按钮打开 `EditorGIViewer`。Viewer 每次绘制时从宿主回调借用当前 `SceneInterface` 和 `SceneView`。预览相机在打开、场景更换或手动复位时从宿主 View 矩阵和相机位置初始化，中心视线命中网格时使用该网格包围盒中心在视线上的投影深度作为环绕支点。编辑器在发起预览图前处理鼠标拖动和滚轮。随后 `GIViewerPreview::Render` 为当前交互状态与视口比例生成局部 SceneView，创建新的 `RenderGraphBuilder`，调用 `GIViewerRenderer::AddPasses` 并执行该图。预览持有独立颜色目标，深度、深度金字塔和 GBuffer 由当帧构图创建。借用的 Scene/View 不转移所有权。 [预览相机与构图](../../../src/Editor/GIViewer/Private/GIViewerPreview.cpp)

`GIViewerRendererState` 持有材质、直接光照、间接光照、世界探针缓存、屏幕历史和当前 `Scene*`。首次在非空场景选择 Cache 模式时，入口收集静态网格实例快照并捕获材质。需要光照时建立或更新直接图集。之后预览图用 `Register` 绑定持久 Cache，并按 Viewer 所选模式添加对应 Pass。图内 Probe、Query、Radiance 等结构化缓冲和预览用 GBuffer/depth 均由当前 Builder 创建，缓存 Atlas 由 GIViewer 持有的 Renderer 缓存对象管理，预览颜色目标由 GIViewerPreview 持有。

切换场景、关闭 Viewer 或工程时，Renderer Reset 沿用预览颜色目标最后访问的 Fence 后释放缓存。调整预览尺寸时，Preview 等待后只替换颜色目标。输出完成点代表与之存在图依赖的访问，新增异步路径时需重新核对完成点。

## 主场景的 Flux 编排

`DefferedSceneRenderer::Build` 在渲染线程读取 `SceneSetting`。选择 Flux 时，当前 Renderer Scene 持有 `SurfaceCacheSceneGI`，延迟路径在 GBuffer 完成后先通过 `AddMaterialPasses` 确认捕获可用，再决定是否交由探针计算环境漫反射和延后镜面 IBL。已有的局部 Mesh SDF、World Radiance Cache 与 Screen Probe 产生漫反射间接光。主场景使用每张 Card 32×32 texel、每个 16×16 像素 Tile 一个屏幕探针、每探针 8 条射线、每帧最多更新 16 个世界探针，Radiosity 最多迭代 8 轮。合成读取基础光照和滤波后的间接光。Flux 有可用捕获时，屏幕和世界探针按可见方向采样天空，跳过原延迟漫反射 IBL。GIViewer 的探针合成沿用此分工。 [场景编排](../../../src/Framework/Renderer/Private/GI/SurfaceCacheSceneGI.cpp) · [使用约定](../../specification/renderer_spec.md#主场景的-gi-设置)

缓存以排序后的实例 ID、变换、RenderData 和材质代理快照识别几何与材质变化。快照变化重建材质捕获及其依赖缓存，灯光变化或天空立方体对象切换更新缓存阴影、直接辐射并重置反弹、世界槽和屏幕历史。原位改写同一贴图需显式失效。视口尺寸变化退休上一帧的资源访问，再由滤波器重建对应尺寸的历史。在稳定帧中，RDG 通过已有 SRV/UAV 依赖编排工作，无 CPU 读回。RenderModule 在提交后记录场景颜色的最后访问 Fence，缓存重建、更新缓存阴影、切换方案或销毁时只等待该场景的完成点。

## Radiosity 迭代与缓存失效

[GIViewerRenderer](../../../src/Editor/GIViewer/Private/GIViewerRenderer.cpp) 在需要 Surface Cache 的模式下，以 InstanceID 对当前可见静态网格排序，对比标识、变换、RenderData 与不可变材质代理。任何一项变化都会退休旧图集并全量重捕获。需要光照时对比场景灯光快照，重新计算直接图集并将间接迭代数归零。重置按钮可单独清除间接历史，重建按钮可显式重捕获。相机移动与预览尺寸变化不改变世界空间 Card 的采样。

每个 Viewer 独占 [SurfaceCacheRadiosity](../../../src/Framework/Renderer/Private/GI/SurfaceCacheRadiosity.h) 的两张间接图集。首次迭代分配图集。每帧最多安排一次迭代，读上一轮的外部 SRV 并写另一张外部 UAV，根据当前迭代数公布写入的图集。第零轮返回直接光照。失效只清零迭代数，第一次重新写入完整图集，旧内容不会被采样。预览图在控制线程串行构建和提交，图集替换前沿用上一输出纹理的最后访问 Fence。材质采样、SDF 查询、积分和 Viewer 输出通过 RDG 传递依赖，覆盖该阶段图集的使用。旧灯光只触发重新构图，现有 RDG 跟踪持久图集写入的前序访问。

启用天空且需更新直接光时，[AddSurfaceCacheHemispherePasses](../../../src/Framework/Renderer/Private/GI/SurfaceCacheRadiosity.cpp) 在直接光之前生成 Query 和 Hit。直接光读取未遮挡方向，首轮反弹复用同一对 SRV，读取命中方向。仅在当前图内传递描述，跨帧只保存光照图集。没有可复用的射线时，每迭代依次安排 `SurfaceCacheRadiosityRays`、`SurfaceCacheSDFQuery` 和 `SurfaceCacheRadiosityIntegrate`。Query 和 Hit 缓冲由当前 RenderGraph 负责。已有 GPU Query 结果缓存以输入缓冲名构造图内名称，使 Radiosity 与 Screen Probe 可各自追踪。Mesh Card 视图随后由 `LumenViewer.MeshCards` 在所有可见 Card 上显示迭代结果，屏幕探针视图则继续 Lookup/Gather/Integration。隐藏 Mesh Card 数据时，该视图跳过直接光照和 Radiosity 更新。连续两轮各自占据一张纹理，Delta 直接比较两者。黑色有效单元保留 alpha=1，空白处 alpha=0。

以 Card 数 C 计，持久图集共有 `2 × ceil(sqrt(C))² × 64 × 16` 字节。每轮查询与结果的逻辑空间为 `512 × C × (48 + 80)` 字节，实际分配还包含 RDG/RHI 对齐。默认最多自动执行 32 轮，可暂停或手动追加单轮。算法和近似边界见 [多次漫反射](../algorithm/18-surface-cache-radiosity.md)。

## 世界探针缓存

`WorldRadianceCache` 持有两级环绕索引的 432 个 CPU 槽键和最后更新帧，以及一张 36×432 的 RGBA32F 持久图集。每次进入使用缓存的预览帧，先依据世界坐标校验槽身份。新槽在方向样本写入前保持不可见，已有槽优先按最后刷新时间排序，未更新槽按距相机的距离排序。默认预算为每帧 24 个节点，节点至少相隔 32 个缓存更新帧才会周期刷新。预算设成 0 时只复用有效的重叠格点。 [缓存实现](../../../src/Framework/Renderer/Private/GI/WorldRadianceCache.cpp)

控制线程生成本次节点状态与任务列表，上传到当前图的结构化缓冲。依次运行 `WorldRadianceCacheRays`、`SurfaceCacheSDFQuery`、`SurfaceCacheLightingLookup`、`WorldRadianceCacheStore`，光照查询结果用各自的输入名区分。状态里的有效位表示方向行已安排写入，当前图的 Atlas UAV→SRV 依赖保证消费者排在写入之后。未初始化槽的旧行不会被查询。上一图的资源状态和完成点沿用持久纹理的访问 Tracker。图集 Store 完成后，世界图集可视化和屏幕探针查表才读取数据。

当前图的 Radiosity 先于依赖该图集的 Surface Cache 出射光查询。世界探针不作为 Radiosity 的输入。场景变更重建时退休旧资源，灯光、环境贴图、Radiosity 开关或重启变化时清除有效槽并重新分帧填充。常规反弹迭代通过周期刷新渐进传播。GIViewer 关闭时按预览输出的完成点退休资源。

持久 GPU 图集逻辑占用约 243 KiB。状态上传每帧约 13.5 KiB，预算为 `B` 时刷新 `36 × B` 条世界射线。启用缓存的屏幕路径额外存放逐射线的范围修改副本（48 字节）与候选（16 字节）。 [算法说明](../algorithm/19-world-radiance-cache.md)

## 体素光照缓存

`GIViewerRenderer` 按需持有 `VoxelLighting`，后者分配一张持久 `RGBA32F` 3D 纹理。逻辑空间为 `6 × 6 × 6 × 12 × 16 = 41,472` 字节（40.5 KiB），包含六组 Radiance 和六组深度/净空数据。`RegisterExternalTexture` 继承上一图对纹理的访问状态和 Fence，沿用 GIViewer 的预览输出 Fence 释放或退休资源。该路径无独立队列、阻塞等待或每帧 CPU 读回。 [资源实现](../../../src/Framework/Renderer/Private/GI/VoxelLighting.cpp) · [预览接入](../../../src/Editor/GIViewer/Private/GIViewerRenderer.cpp)

`VoxelLightingInject` 在 World Atlas Store 后读取其 SRV 和节点状态并写 Volume UAV。它遍历粗层槽位，仅重算本帧刷新的有效节点，已更新的重叠槽保持原内容。无效节点同帧清空，可防止移动或失效以后查询旧世界坐标的数据。初次使用和暂停消费后重新启用时，从全部有效世界槽重注入。几何、灯光、环境或 Radiosity 来源变化沿用上游的失效和预算。常规 Radiosity 反弹变化随世界节点周期刷新逐步传递。

注入后 `WorldRadianceCacheRayLookup` 或 `VoxelLightingDebug` 从同一纹理的 SRV 读取结果。Screen Probe 的原始查询到 Trace/Gather 的顺序依赖不变，缓存候选沿用原有缓冲。只有启用体素时才绑定对应的 Shader 排列。时域滤波在来源开关变化后重置历史。每刷新一个粗层格点读 36 个方向、写 12 个 texel。首次刷新最多读取 7,776 个方向样本，平常由粗层预算决定。 [方向及遮挡算法](../algorithm/22-voxel-lighting.md)

## 单图 RDG Pass 与同步

`GIViewerRenderer::AddPasses` 每次为当前输出尺寸创建场景深度、深度金字塔及 GBuffer，再通过独立 `DefferedSceneRenderer` 构建预览场景颜色和几何。随后按 Viewer 模式安排 Surface Cache 捕获/注册、Lighting 更新/注册以及调试 Pass 或 `AddScreenProbeGatherPasses`。Screen Probe 阶段的 Pass 顺序为：

1. Placement/Ray Generation 写 Probe 与 SurfaceCacheQuery。
2. 启用时 `WorldRadianceCacheRayLookup` 按体素、细层世界探针、粗层世界探针的顺序尝试远场查询，为有效候选缩短追踪范围。体素查表需要勾选对应选项。
3. Surface Cache Query Compute 按当前 Query 范围写命中结果。
4. Lighting Lookup 读取材质命中与直接光照 Atlas，加上启用时最新的间接图集，再写出射光查询结果。
5. Gather 读取 Query、Material Result、Lighting Result 和可选世界探针候选，写 Probe Radiance。
6. Integration 读取 Probe/Radiance/GBuffer，仅写原始间接光。探针法线与来源视图另外调用 [GIViewer.ProbeDebug](../../../src/Editor/GIViewer/Private/GIViewerDebugPasses.cpp)，读取已有 Probe 和 Radiance 缓冲并写入 Viewer 颜色。
7. 探针方向、命中比例、Radiance 或场景叠加视图追加 `LumenViewer.ProbeOverlay`。该 Pass 读取探针、射线与辐射缓冲和底图 SRV，写预览颜色 UAV，模式切换和法线显隐由 Viewer 管理。
8. 时域滤波和历史诊断共用 `ScreenProbeFilter::PrepareTemporalPass`。该调用注册历史 SRV/UAV，并推进读写槽与采样相位。每轮只准备一次，随后必须提交一次时域计算。常规路径由 `ScreenProbeTemporal` 更新历史，诊断路径改用 `GIViewer.Filter`，在同一次计算中更新历史并可视化当轮结果。
9. Spatial Filtered 模式追加 `ScreenProbeSpatial`，从本轮历史 SRV 和 GBufferA 空间滤波，写 Viewer 颜色。

`GIViewerPreview::Render` 在所有 Pass 添加后执行该图。StructuredBuffer 与纹理通过 RDG 参数元数据声明 SRV/UAV/RenderTarget 访问，由 RenderGraph 安排依赖与状态转换。屏幕间接光的消费者是 Viewer 自己的预览颜色。

在 `Mesh Cards in Scene` 模式下，场景颜色完成后追加 `LumenViewer.MeshCards`。该 Pass 声明读取 Card 数据与当前通道所需的材质或光照图集，并以 Load/Store 写回预览颜色。Card 深度单独在当帧图内创建，专供这一 Pass 使用。当前轮及上一轮间接图集由 Radiosity 持有，通过 RDG 注册和 GPU 采样接续各自的访问依赖。该路径复用预览输出的完成点和关闭流程。 [Card 绘制和图集采样](../algorithm/16-surface-cache-material.md#三维-card-预览)

## 屏幕历史与失效

[ScreenProbeFilter](../../../src/Framework/Renderer/Private/GI/ScreenProbeFilter.cpp) 由预览 Renderer 按需持有，每个 Viewer 独立。两组 Ping-Pong 槽各有 `Lighting`、`Geometry` 和 `Moments` 三张 RGBA32F `RenderTexture`，共占每信号像素 96 字节。`Lighting` 保存线性漫反射间接光 RGB 和历史长度，`Geometry` 保存世界法线 RGB 和设备深度，负深度表示无效。`Moments` 的前三个分量存亮度的一阶矩、二阶矩和方差。CPU 保留前一帧的 VP、逆 VP、相机位置及读写槽状态。图在预览控制线程串行构建并提交，历史通过 `RegisterExternalTexture` 让 RDG 接续上次访问 Fence 和资源状态。同一帧读上一槽，写当前槽，空间 Pass 等待当前槽 UAV 并以 SRV 读取。预览输出的完成点覆盖这一依赖链。

多轮空间滤波的中间颜色是 RDG 瞬时纹理，每轮分别声明当前输入 SRV 和下一输出 UAV。切换方差路径或变化信号、GBuffer 尺寸会使旧历史失效。信号尺寸变化时重建历史槽，GIViewer 在覆盖预览纹理前等待旧颜色关联的提交 Fence。关闭 Viewer 复用既有的预览资源退休流程。

分辨率变化时，Preview 沿用上一输出的完成点替换颜色目标，下一次滤波按新尺寸重新分配历史。关闭 Viewer、工程或替换缓存实例时，`GIViewerRenderer::Reset` 沿用预览输出 Fence 退休历史。失效只标记旧历史不可读，首帧绑定已有白纹理作为未访问占位，并完整覆盖当前槽。若准备时域参数后放弃提交，复用前需调用 `Invalidate()`。

场景实例或材质代理快照变化、灯光快照变化、环境贴图对象变化、重建 Surface Cache、Radiosity 重启及来源开关变化会重置历史。跳过滤波模式、预览尺寸变化以及帧间相机位置变化超过 8 个世界单位也会使上一结果失效。普通 Radiosity 更新和当帧有预算的世界探针刷新降低权重上限，几何与亮度条件继续逐像素生效。未单独为屏幕历史增加 GPU 等待或回收接口。 [重投影算法](../algorithm/20-gi-temporal-spatial-filter.md)

## 反射图与资源

主场景在 [BuildPasses](../../../src/Framework/Renderer/Private/DefferedSceneRenderer.cpp) 检查 Card、透视投影、RGBA32F、视口尺寸及每次查询不超过 `65535 × 64` 像素。可用时 `SceneGI.Composite` 写入临时 `SceneGI.BeforeReflections`，屏幕命中读取该底色，SDF 命中复用当帧 Card 与反弹图集。`ReflectionResolve` 写最终场景颜色，随后绘制天空与透明物体。未接管时合成直接写场景颜色。主场景 OpenGL 以 Y 取反和裁剪 Z 映射到设备深度的矩阵对同时驱动探针、时域重投影与反射。[回归记录](../../dev/bugfix/故障与修复记录-2026-12-28.md)

GIViewer 反射模式调用 [DefferedSceneRenderer::BuildWithDeferredSpecular](../../../src/Framework/Renderer/Private/DefferedSceneRenderer.cpp)。此单视图入口在已有 GBuffer 和直接光计算后，只保留漫反射 IBL 到 `DeferredColor`。后续 Pass 为 `ReflectionScreenTrace`、`SurfaceCacheSDFQuery`、`SurfaceCacheLightingLookup`、`ReflectionResolve`，合成视图最后绘制天空。GIViewer 的通用预览使用 `BuildScreenSpacePreview`，独立于主场景的 GI 设置。

`ReflectionScreenTrace` 从 GBuffer 写屏幕交点和 `SurfaceCacheQuery`。剩余射线交给 `AddGITracePasses`，按当前配置走 Mesh SDF 或 Vulkan 硬件命中，再由 Lighting Lookup 读取持久 Card 图集。`AddReflectionTracePasses` 准备解算输入。合成选择 `ReflectionResolve`，分项视图选择 `GIViewer.Reflection`，两者择一写预览颜色。硬件排列重新计算光源直接 PBR，复用 Surface Cache 阴影图和 Radiosity 间接漫反射。可选世界探针和环境片段沿用原来的回退。追踪、解析与 Resolve 通过 SRV/UAV 跟踪，无 CPU 读回依赖。Viewer 关闭和快照替换沿用预览颜色的最后访问 Fence。 [硬件追踪资源与 Pass](07-ray-tracing-as-and-sbt.md#giviewer-场景快照与-rdg)

每像素的反射中间资源包括 16 字节屏幕交点、48 字节查询、80 字节通用命中和 48 字节光照记录，共 192 字节。硬件分支的原始命中额外占 32 字节。1080p 的逻辑总量分别约 379.7 MiB 和 443.0 MiB，另有已有延迟底色、GBuffer 和持久资源。实际峰值由 RDG 生命周期及对齐决定。GIViewer 对反射分辨率按比例设 1920×1080 上限。 [反射算法](../algorithm/21-hybrid-reflections.md)

## 分辨率对应的理论负载

以 1920×1080、8×8 Tile、8 Rays 估算：Probe 数为 32,400，Ray Query 数为 259,200。按 C++ Shader Parameter 布局估算：

| 资源 | 单元素大小 | 总量约值 |
|---|---:|---:|
| Probe Record | 64 B | 1.98 MiB |
| SurfaceCacheQuery | 48 B | 11.87 MiB |
| SurfaceCacheQueryResult | 80 B | 19.78 MiB |
| Lighting Query Result | 48 B | 11.87 MiB |
| Radiance Record | 32 B | 7.91 MiB |
| 一张 1920×1080 RGBA32F 输出 | 16 B/像素 | 31.64 MiB |
| 合计 | — | 约 85.05 MiB |

表内计入一张 RawGI，预览颜色目标由 Viewer 提供。主场景不再为 Integration 分配调试纹理。屏幕历史的六张 RGBA32F 纹理按 `6 × 16 × W × H` 字节常驻，1080p 约 189.84 MiB。表内未计入这些历史、预览颜色、GBuffer、深度、持久图集、对齐和驱动额外分配。实际 GPU 峰值与 Pass 耗时待测。

## 限制与验证范围

Probe 每帧重建，方向性 Radiance 没有独立的跨帧滤波。当前使用固定探针间隔和固定样本数，滤波模式逐帧旋转射线方位。GIViewer 的 GBuffer 没有物体级 Motion Vector。法线和距离判断对薄物体、共面不同物体以及急剧深度变化存在局限，原有 SDF 精度和 Card 覆盖限制继续适用。快照尚未跟踪 RenderData 对象内部原地修改的几何或 SDF，遇到这类变化需显式重建。

多后端的滤波像素读回和 `out/pro2` 调试视图检查见 [时空滤波验证](../../dev/bugfix/故障与修复记录-2026-11-21.md#gi-时空滤波验证)。四色墙 GPU 图集与查询读回见 [Radiosity 验证](../../dev/bugfix/故障与修复记录-2026-11-20.md#surface-cache-radiosity-开发与验证)。

2026-12-12 的历史记录可辨认出 Debug、Vulkan、`Langcher -app=Editor`、`out/pro2` 及 GI 测试名称，但原文损坏，无法确认各项结论。调试绘制拆分后的测试入口、图隔离断言和结果见[2026-12-23 回归记录](../../dev/bugfix/故障与修复记录-2026-12-23.md)。
