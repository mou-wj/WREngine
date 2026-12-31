# Renderer 模块架构说明

## 1. 模块定位

`Renderer` 模块位于 `RenderCore` 之上，是具体渲染功能的实现层。它不再关心 RHI 的底层细节，也不关心渲染图框架的最底层组织方式，而是基于 `RenderCore` 提供的资源、pass、shader 和线程能力，构建实际的渲染逻辑。

从源码结构看，`src/Framework/Renderer` 中的设计主要围绕以下类别展开：

- `MaterialShader.h`：材质相关的 shader 抽象
- `MeshMaterialShader.h`：网格材质 shader 抽象
- `RenderPass` / `SceneRenderer` 相关实现：负责真正的场景渲染过程
- `ViewFamily` / `RendererModule` / `SceneRenderer` 风格的更高层封装
- `Material`、`Mesh`、`Scene` 相关支持类

在整体架构上，`Renderer` 是“具体渲染能力实现层”，它是前端 `Engine` / `Application` 逻辑与底层 `RenderCore` / `RHI` 的桥接层。

---

## 2. 设计目标

`Renderer` 的目标是把渲染过程落到以下几个具体能力：

- 场景视图生成：根据相机、视口和场景构造渲染视图
- 材质渲染：让 `MaterialShader` / `MeshMaterialShader` 参与实际绘制
- 渲染 pass 执行：使用 `RenderCore` 的渲染图结构来执行 pass
- 资源绑定：关联 mesh、material、shader、buffer 与 texture
- 统一输出：将最终结果提交到交换链 / framebuffer / backbuffer

因此，`Renderer` 是“面向功能”的层，而 `RenderCore` 是“面向基础设施”的层。

---

## 3. MaterialShader 与 MeshMaterialShader

在这套代码中，`Renderer` 模块提供了两个重要的 shader 抽象类型：

```cpp
class RENDERER_API MaterialShader : public RenderCore::Shader
class RENDERER_API MeshMaterialShader : public RenderCore::Shader
```

### 3.1 `MaterialShader`

`MaterialShader` 代表“依赖 material 的 shader”，它的特点是：

- 可以根据 material 的属性编译 permutations
- 允许在 `ModifyShaderCompilerEnvironment` 中生成材质相关宏
- 可以通过 `GetShaderParameterMetadata()` 提供参数布局
- 适合处理材质相关的光照、颜色、贴图、透明度等功能

```cpp
static bool ShouldCompilePermutation(
    const RenderCore::ShaderPermutationParameters& parameters)
{
    return true;
}
```

这说明它提供的是一个非常轻量的扩展点，具体 shader 子类可以在其静态方法中控制是否编译某种 permutation。

### 3.2 `MeshMaterialShader`

`MeshMaterialShader` 是对 mesh / geometry 结合 material 的进一步封装。它的设计寓意在于：

- 材质 shader 负责“表面表现”
- mesh shader 负责“几何特性”
- 二者结合形成最终绘制 shader

因此，`Renderer` 模块可以在 shader 层面明确区分：

- 全局通用 shader：`GlobalShader`
- 材质相关 shader：`MaterialShader`
- 网格相关 material shader：`MeshMaterialShader`

这套层次与现代渲染架构比较接近：global pass、material pipeline、mesh pipeline。

---

## 4. `Renderer` 与 `RenderCore` 的关系

`Renderer` 模块依赖 `RenderCore` 的设计约定：

- `RenderCore::Shader` 提供 shader 基础类型
- `RenderCore::ShaderPermutationParameters` 提供编译条件
- `RenderCore::ShaderCompilerEnvironment` 提供编译环境定制
- `RenderCore::RenderGraphBuilder` 提供 pass 和资源组织能力
- `RenderCore::RenderThread` 提供线程基础设施

`Renderer` 的职责不是重新发明这些系统，而是：

1. 基于 shader 基础类定义特定渲染语言
2. 用 `RenderCore` 描述 pass 资源依赖
3. 在场景中收集 mesh/material/camera/view 信息
4. 调度渲染图执行

Launcher 的 `RenderModule::BeginRender` 同步交付视图族，由渲染线程构图并提交。组件编辑、取景和视图族创建在调用线程完成，视图族及输出目标借用到该调用返回。Shader Map、渲染目标池与瞬态资源分配器在渲染线程初始化或释放。 [线程职责和执行时序](../../key_implemetion/performance/01-task-and-render-threads.md)

Virtual Geometry 的可选流送由 Renderer::VirtualGeometryStreaming 管理每资源的 GPU Page Cache、驻留反馈和后台读取任务，Engine 的 PageStorage 负责压缩文件。Raster 沿原 Shader 参数、RDG 和队列 Fence 编排上传与选择，主场景 Renderer 不自动创建 Cache，也没有替换 RenderCore 的资源所有权或提交机制；接口与生命周期见 [流送实现](../../key_implemetion/performance/11-virtual-geometry-streaming.md)。

Private/GI 的 SurfaceCacheMaterial 与 SurfaceCacheDirectLighting 分别提供表面材质捕获/查询和独立的漫反射直接出射 Radiance 缓存。两者使用 Engine 静态网格、材质代理和局部 SDF，分别持有材质与光照 Atlas，复用现有灯光、阴影绘制、MeshMaterialShader 和 RDG。主场景 Flux 和 GIViewer 分别持有自己的缓存，由各自的消费者编排捕获和更新。接口及生命周期见 [Surface Cache 工程实现](../../key_implemetion/performance/12-surface-cache-material.md)，投影与查询见 [算法专题](../../key_implemetion/algorithm/16-surface-cache-material.md)。

Editor 的 GIViewer 在自己的模块内通过 [GIViewerRenderer](../../../src/Editor/GIViewer/Private/GIViewerRenderer.cpp) 编排独立预览图。材质与直接光照缓存作为 Radiosity 输入，间接出射光单独保存，并与直接出射光一起供世界和屏幕探针查询。世界探针缓存向 Screen Probe 提供可选的远场入射 Radiance，Viewer 直接调用 Renderer 的私有场景与 GI 接口，负责预览编排、Card 与探针预览以及像素检查，输出到自己的颜色目标。调试视图的 Shader 类型注册和绘制由 [GIViewer](../../../src/Editor/GIViewer/Private/GIViewerDebugPasses.cpp) 管理，Renderer 提供探针采样结果、时域历史和反射解算逻辑。阶段选择和模块关系见 [Renderer 使用约定](../../specification/renderer_spec.md#flux-gi-viewer) 与 [Editor 架构](../app/editor.md)，缓存与 Pass 时序见 [工程专题](../../key_implemetion/performance/13-screen-probe-gather.md)。

换句话说：

- `RenderCore` 提供“图形系统框架”
- `Renderer` 提供“场景渲染实现”

---

## 5. 场景渲染的抽象方向

从结构命名上看，`Renderer` 方向明显偏向“SceneRenderer”这一类分层：

```text
SceneRenderer
    ├── ForwardSceneRenderer
    ├── DeferredSceneRenderer
    ├── ViewFamily
    └── RendererModule
```

这类命名通常意味着：

- 每个 view/camera 由一个 `SceneRenderer` 处理
- 视图依赖于 scene、camera、viewport 和 output target
- 渲染过程中通过渲染图来组织 pass
- pass 最终调用 RHI 命令列表执行实际绘制

`Renderer` 模块在工程中很可能扮演以下职责：

- 每帧遍历场景中的可渲染对象
- 筛选参与当前相机的对象
- 生成渲染命令
- 把命令交给 RenderCore 的渲染图系统
- 提交到 RHI 后端渲染

---

### 5.1 按视图追加绘制 Pass

[RenderModule::BeginRender](../../../src/Framework/Renderer/Private/RenderModule.cpp) 开始时复制场景的 SceneSetting，在 `sceneRenderer->Build(builder)` 之后遍历 `views->GetViews()`，先按设置加入目标光源 Hint，再遍历每个视图的 `DrawExtensions`；全部视图扩展构图后，最后为各视图加入网格。非空 `Callback` 接收当前 Builder、当前 SceneView、`SceneTextures.SceneColor` 和 `SceneTextures.SceneDepth`。调用顺序为视图顺序、列表顺序；GPU 执行顺序仍由 Pass 声明的资源依赖决定。光源提示在变换工具等上层叠加之前，网格在这些扩展之后；颜色/深度附件声明建立实际依赖，不能仅凭 lambda 调用顺序假定 GPU 顺序。

这是当前场景主体结束后的固定扩展点。Forward Transparency 默认位于不透明光照和天空之后、视图叠加之前。VolumeViewer 按视图标记跳过默认调用，再用现有场景扩展选择水面与大气之后的透明顺序。扩展与场景使用同一个 Builder，并在统一的 `builder.Execute()` 前完成构图。扩展可通过公开的 RenderCore 接口声明参数、申请图内资源和添加 Pass。叠加颜色通常使用 Load_Store，深度是否测试、写入须与具体绘制及访问声明一致；回调本身不会自动声明附件访问。不增加额外队列提交、Present 或等待。 [半透明数据流](../../specification/renderer_spec.md#半透明绘制)

接口与列表定义在 Engine 的 [SceneView.h](../../../src/Framework/Engine/PublicHeader/SceneView.h)，具体工具的回调由上层填入。主视口启用超分时，通常的场景扩展在内部尺寸构图，标记为 `bColorOnlyAtOutputResolution` 的扩展在超分后以原视图和输出颜色构图，深度实参为空。Editor 的变换轴和视角轴使用此标记。扩展仍属于同一张图，生命周期与注册示例见 [RDG 核心实现](../../key_implemetion/performance/03-rdg-execution-and-state.md)。 [超分流程](../../key_implemetion/algorithm/07-screen-space-and-antialiasing.md#时域超分辨率)

### 5.2 静态网格实例剔除

`Scene` 维护静态网格代理、实例 ID 和 Local Vertex Factory 变换块。`InstanceCullingManager` 按 `Scene` 和 `SceneView` 提供两个查询。CPU 查询返回可见实例，可用同视图的已完成 HZB 执行 GPU 遮挡测试和回读。GPU 查询把视锥和 HZB 结果保留在 RenderGraph 缓冲中。前向和延迟渲染在完整单采样视口用 CPU 视锥结果构建预深度，静态网格绘制阶段消费 GPU 标志生成间接绘制参数。阴影通过 CPU 视锥查询构建直接批次。 [数据与资源寿命](../../key_implemetion/performance/05-assets-materials-and-instance-data.md#场景实例剔除与间接绘制) · [遮挡算法](../../key_implemetion/algorithm/07-screen-space-and-antialiasing.md#hzb-深度金字塔与保守剔除)

### 5.3 主场景的 GI 路径

`RenderModule` 通过 `SceneRenderer::Build` 进入场景构图。延迟 Renderer 读取 `SceneSetting` 的 GI 开关与方案，并在不透明光照之后选择现有屏幕空间通道，或调用场景持有的 `SurfaceCacheSceneGI` 合成 Flux 漫反射间接光及动态镜面反射。Flux 的环境漫反射由 Card 直接光与探针按几何可见性计算。天空、透明及视图叠加依序消费场景颜色。GIViewer 继续使用独立的预览构图入口。 [设置与支持范围](../../specification/renderer_spec.md#主场景的-gi-设置) · [缓存与提交时序](../../key_implemetion/performance/13-screen-probe-gather.md#主场景的-flux-编排)

## 6. 渲染管线中的角色分工

可以把整个渲染系统分成 4 层：

### 6.1 底层图形 API 层：`RHI / RHIVulkan`

负责最底层的 device、swapchain、pipeline、buffer、texture、command list。

### 6.2 渲染基础设施层：`RenderCore`

负责：

- resource lifecycle
- render graph
- pass scheduling
- render thread
- shader cache

### 6.3 具体渲染实现层：`Renderer`

负责：

- material shader
- mesh shader
- scene rendering
- view rendering
- render pass orchestration

### 6.4 游戏 / 引擎运行时层：`Engine` / `Application`

负责：

- 资源管理
- actor / component
- camera / viewport
- frame update loop
- 业务逻辑与渲染交互

这个分层是工程设计上最重要的一点：每一层都只解决自己层级下的问题，避免 `Engine` 层直接依赖底层 `RHI` 细节。

---

## 7. Shader 与 Material 的协同关系

`Renderer` 模块中 material shader 的存在，说明最终绘制流程并不是简单的“mesh -> drawcall”，而是：

```text
Scene Objects
    -> Material
    -> ShaderPermutation
    -> PipelineState
    -> draw call
```

其中：

- `Material` 决定 surface 属性
- `MaterialShader` 决定 shader 的变量和编译组合
- `MeshMaterialShader` 把 mesh 和 material 结合起来
- 最终在 `Renderer` 中组装 pipeline state 并提交到 RHI

这意味着渲染器中的真正绘制逻辑不会只在一个 `Draw()` 函数里打完，而是会跨多个层次拆分：

- shader selection
- material parameter binding
- mesh data binding
- pass execution

---

## 8. 架构总结

`Renderer` 模块的本质可以概括为：

1. 依赖 `RenderCore` 提供的资源、图、线程和 shader 基础设施
2. 抽象 `MaterialShader` 与 `MeshMaterialShader`，把材质和几何体绑定到渲染逻辑中
3. 在较高层面组织 scene、camera、viewport 和 draw call
4. 把实际渲染逻辑组织成一个渲染器 pipeline，而不是直接写死在 `RHI` 层

因此，`Renderer` 不只是“一个绘制包”，而是整个渲染系统中真正实现可见效果的核心层。其最关键的价值在于：

- 把底层图形 API 封装成更高层次的渲染表达
- 把 material、mesh、shader、pass 统一组合起来
- 为 `Engine` 提供稳定的渲染能力抽象接口

在整个工程中，它是从 `RenderCore` 走向真实输出画面的关键桥接层。

## 相关核心实现细节

### 场景射线查询

场景 CPU 拾取由 [Scene::Raycast](../../../src/Framework/Renderer/Private/Scene.cpp) 实现 Engine 的 SceneInterface 协议。既有 SceneAccelerationStructure 同时提供视锥和有限射线候选查询；静态网格窄相位使用代理变换和 LOD0 CPU 顶点/索引，返回最近几何命中及 Section/材质槽。查询默认只含网格，All/Lights 还会线性遍历注册光源，调用 HintRender::RaycastLight 对其代理范围求交；光源结果不带网格索引。上层不访问 Renderer 私有场景或空间树。该路径不添加渲染 Pass，不读回 GPU，不操作编辑器选择；算法、时序与限制见 [射线拾取](../../key_implemetion/algorithm/01-ray-triangle-and-distance.md)。

状态通过既有变更通知进入场景：StaticMeshProxy 只快照组件 Visible，PrimitiveSceneInfo 据此生成空间树、绘制/GPU 列表。LightSceneInfo::bEnabled 只快照 LightComponent::IsEnabled，光源 GPU 数组、阴影遍历及 IBL 引用按它筛选；HintRender 和光源范围/箭头拾取只看 Visible，与照明启停无关。增删光源或改变 Enabled 时重建各类型光源数组，保持阴影表的连续 LightId；只更新参数时累加未重建类型的数量作为后续类型的基址。对象不因隐藏/禁用而注销，资源仍由资产持有，生命周期和实验性全局距离场限制见 [属性与状态实现](../../key_implemetion/performance/08-ui-rendering-and-window-lifetime.md#组件属性参数与通用编辑界面)。

聚光组件/代理的半角保持弧度，上传 SpotLightData 时转换为余弦供点积比较；投影和范围示意继续使用弧度。阴影缓冲容量复用时仍上传本次访问表与 VP，缓存遍历仅使用活动且投影的光源。Shader 通过已有 ComputeShadowVisibility 处理 NONE，关闭投影时照明不被旧阴影吞掉。公式和实际修复范围见 [聚光衰减](../../key_implemetion/algorithm/05-pbr-ibl-and-sampling.md#聚光锥角的单位与衰减)、[阴影访问数据](../../key_implemetion/algorithm/06-shadow-mapping-and-cascades.md#阴影访问数据必须随光源更新)。

### 地面与 HintRender 场景提示

每个 Scene 持有一个 [LandManager](../../../src/Framework/Renderer/Private/LandManager.cpp)。RenderModule::RenderScene 在上传实例变换和构建阴影前同步地面。bDrawLand 开启时，实体平面进入静态网格实例表、深度、GBuffer 和阴影视图。它不进入业务组件表、拾取 BVH 或距离场。bDrawGrid 独立控制叠加层。两者都使用世界高度 LandHeight。详见[地面范围](../../key_implemetion/algorithm/03-transforms-frustum-and-depth.md#可见地面交面与-xz-aabb)、[阴影采样](../../key_implemetion/algorithm/06-shadow-mapping-and-cascades.md)和[资源生命周期](../../key_implemetion/performance/08-ui-rendering-and-window-lifetime.md#光源节点提示-pass-与空场景)。

[HintRender.h](../../../src/Framework/Renderer/PublicHeader/HintRender.h) / [HintRender.cpp](../../../src/Framework/Renderer/Private/HintRender.cpp) 提供 AddGridPass、AddLightPass 和 GetGridSpacing。RenderModule 与 LandManager 根据 Engine [SceneSetting](../../../src/Framework/Engine/PublicHeader/SceneInterface.h) 的 bDrawGrid/bDrawLightHints 和 LightHintTarget 决定调用，在模块内部传入本帧 Builder、SceneView、颜色及深度附件。上层无需包含 HintRender 或链接 Renderer。默认两类提示都关闭；光源目标为空时不绘制范围。实现使用 [HintRenderVSPS.sf](../../../shaders/HintRenderVSPS.sf) 的全局 Shader，光源和网格均使用 RHI LineList；参数在构图时复制到 Builder arena，不借用组件的异步存活，也不直接调用原生后端或 GUI。

网格在相机相对坐标中位于 Y=0，在世界空间中位于 Y=LandHeight。CPU 用逆 VP 反投影视锥八角，检查十二条边与地面交点并求 XZ AABB；按 10 米周期消除相机 X/Z 的大坐标并保持世界锚定。固定 100×100 控制顶点映射到外扩 AABB，形成 99×99 个方形区域，各区按相机高度与最近距离选择 0.1、0.2、0.5、1、2、5、10 米间距，并保守剔除视锥外区域。同档区域用区域索引 SRV 合并为实例绘制，最多七个 Draw；VS 只展开该档所需线段，共享块边界只绘制一次。PS 在投影过密处及远距离连续衰减透明度，避免远处密线堆叠。网格最后以 RGB 源 Alpha 混合叠加，写掩码为 0x7，保持场景 Alpha；空背景清为 Alpha=1，避免 GUI 再次乘入衰减权重。每视图沿用 RDG transient 顶点/区域索引 SRV 与上传，没有常驻缓存、额外等待或 HS/DS 硬件细分；有限远裁剪、离散密度边界及上传成本仍存在。详见 [几何算法与退化条件](../../key_implemetion/algorithm/03-transforms-frustum-and-depth.md) 和 [资源生命周期](../../key_implemetion/performance/08-ui-rendering-and-window-lifetime.md)。

地面主轴在原网格 Draw 中特殊着色：世界 X 轴为红色，Z 轴为绿色，Alpha 高于普通灰线。CPU 传入原点在重定位坐标中的位置，避免每次相机跨 10 米周期后错误出现一组局部彩色轴；两根轴保留深度和距离淡出，只跳过重复格线的密度淡出。未增加 Pass、资源依赖或后端线宽设置。

光源提示读取既有组件的世界位置、方向、半径/锥角：点光 3 个正交大圆共 192 线段；聚光底圆 64 段、16 条母线和 1 条中心射线；平行光为箭杆及八条头部线，共 9 段。这些图形不替代实际光源数据更新。详细公式和限制见 [变换与提示几何](../../key_implemetion/algorithm/03-transforms-frustum-and-depth.md)。

两种提示 Pass 均 Load/Store 颜色和深度，开启深度测试但关闭深度值写入；当前 RHI RenderPass 没有只读深度附件标记，RDG 因而按深度附件访问保守排序。天空绘制也保存深度供扩展使用。工程时序、参数快照和光源代理更新见 [UI 与场景提交](../../key_implemetion/performance/08-ui-rendering-and-window-lifetime.md)。

本篇保留架构职责说明；执行时序、数学原理及源码限制见以下专题。本轮为源码整理，专题不等于运行验证通过。

- [场景空间索引](../../key_implemetion/algorithm/02-bvh-octree-and-scene-query.md)
- [距离场和体素 GI](../../key_implemetion/algorithm/04-distance-fields-and-jump-flood.md)
- [PBR 与环境预计算](../../key_implemetion/algorithm/05-pbr-ibl-and-sampling.md)
- [阴影与级联](../../key_implemetion/algorithm/06-shadow-mapping-and-cascades.md)
- [屏幕空间效果与抗锯齿](../../key_implemetion/algorithm/07-screen-space-and-antialiasing.md)
- [实例批次与几何数据](../../key_implemetion/algorithm/08-mesh-import-and-geometry.md)
