# Renderer 功能与使用约定

## 材质着色模型

MaterialEditor 的 **Shading model** 修改母材质的模型。网格实例继承该模型，可独立修改对应分组的参数。**Default Lit** 在现有材质和工程文件中仍保存为 `Lit`。**Subsurface** 分组可调整散射色、散射强度与半径。把强度设为零可对照散射带来的变化。 [编码与算法](../key_implemetion/algorithm/05-pbr-ibl-and-sampling.md#运行时取值与-gbuffer)

**Clear Coat** 分组提供清漆强度和粗糙度。将强度设为零可检查基础层。粗糙度增加时，清漆高光展宽，基础层保留独立粗糙度。

Vulkan Debug 的清漆对照覆盖三类直接光源及非均匀 IBL，并分别读回调整粗糙度、关闭清漆、清除实例覆盖后的画面。四种光照均出现参数响应，清除覆盖复现初始画面。三个后端的材质 Shader 编译检查及 Vulkan 编辑器启动、正常退出通过。

**Anisotropic** 分组的强度范围为 −1 到 1。正值沿切线展宽高光，负值沿副切线展宽。设为零时使用原各向同性 BRDF。高光方向取决于网格顶点切线，使用法线贴图时将切线重新投影到着色法线的平面。

Vulkan Debug 用 +0.85、−0.85 和 0.0 对比相同材质实例。三类直接光照下，两种方向的最大 RGB 差值为 0.419、0.965 和 1.395，在低频 IBL 下约为 0.00117。三个后端的原生 Shader 编译及 Vulkan 编辑器启动、正常退出通过。

**Cloth** 分组提供绒面颜色与强度。布料按介电材质计算，基础色与粗糙度控制底层和织物反射。增加绒面强度可加强掠射方向的柔和反射。

`MaterialShadingModelTest` 使用同一球体和相机分别渲染四种光照，读回中心区域检查材质与实例覆盖，并输出 `MaterialShadingModels.ppm`。Vulkan Debug 下，散射对方向光、点光、聚光及非均匀环境光的最大线性 RGB 差值分别为 0.0874、0.2030、0.2922、0.0675。Vulkan、OpenGL 与 DirectX12 上用 `MaterialShaderCompilationTest` 检查前向、GBuffer 及两个延迟光照变体的原生 Shader 编译。

六模型对照按 Unlit、Default Lit、Subsurface、Clear Coat、Anisotropic、Cloth 排列。Cloth 在三类直射光与 IBL 下均随绒面颜色和强度变化。五种受光模型均通过 Vulkan 中同场遮挡体的方向光阴影测试及法线贴图对照。材质契约、Virtual Geometry 材质解析、Surface Cache 直接光照及体积合成回归成功退出。OpenGL 与 DirectX12 的验证范围为相关 Shader 编译。

## 半透明绘制

MaterialEditor 可在母材质上选择 **Opaque**、**Masked**、**Translucent** 或 **Additive**。节点的材质实例继承 Blend Mode，可独立覆盖 Opacity、Transmission、IndexOfRefraction、Thickness、Absorption 和 RefractionStrength。制作玻璃时使用 Translucent、较高 Transmission、较低 Roughness 与约 1.5 的 IOR；Opacity 控制像素表面覆盖率，Transmission 控制已覆盖区域内有多少能量进入材质透射。Thickness 为场景单位，Absorption 的 RGB 是每单位长度的线性吸收系数。Additive 使用 Opacity 缩放额外发光或表面光照。

在编辑器顶部菜单选择 **Settings → Viewport Rendering...**，可以调整主视口的半透明、超分辨率和帧插值预览。**Transparency** 分组的 **Blend method** 提供 Sorted、Weighted OIT 和 Layered refraction。Sorted 为默认。Weighted OIT 用于相交的非折射 Alpha 表面，视图中出现 Additive 或透射表面时使用 Sorted。Layered refraction 按对象排序，采集已绘制透明层参与玻璃透射。

**Transparency** 分组的 **Debug view** 提供 Composite、Classification、Sort order 和 Refraction。调试视图继续使用有序路径。分类视图以蓝色表示 Alpha、橙色表示 Additive。顺序视图以蓝到红表示从早到晚提交的顺序。折射视图用红、绿通道显示两个屏幕轴的偏移量，蓝通道显示 Transmission。

默认顺序为不透明延迟光照和天空 → 可选折射快照 → 有序透明绘制 → 编辑器叠加。VolumeViewer 在水面与大气之后调用透明 Pass，提供水面有效深度，再沿用现有体积合成。体积积分终点继续使用不透明或水面深度；透明表面没有单独积分。实时透明表面使用三类场景光、已有阴影和 IBL。GIViewer 的 Surface Cache 跳过透明区段，透明表面从前向光照获得环境间接项。

Masked 比较 `OpacityMask` 与 Opacity 纹理采样的乘积和 `AlphaCutoff`，低于阈值时丢弃片元。传统 GBuffer、前向不透明绘制、预深度实现及投影阴影使用相同的覆盖规则。默认延迟图由 GBuffer 写入深度。GIViewer 捕获材质时也应用该阈值。 [排序与折射](../key_implemetion/algorithm/25-transparency-rendering.md)

`MaterialTransparencyTest` 读回线性场景颜色，分别检查排序、相交 Alpha 区段的累积、分层透射、遮罩孔洞与深度、Alpha 保留、吸收与水面遮挡，以及三类直接光源和 IBL。 [验证入口](../../src/Tests/MaterialShadingModelTest.cpp)

## 选中网格高亮

在 **Settings → Viewport Rendering → Selection → Highlight** 切换显示方式。场景树选中或鼠标拾取静态网格后立即生效。默认 Outline 用亮黄色实线描出可见轮廓，被不透明几何遮挡的轮廓用细暗黄虚线显示。Fill 对可见区域混入 55% 亮黄，对被遮挡区域混入 18% 柔和暗黄。切换模式不修改材质或工程数据。

程序调用方可将 `SceneSetting::HighlightedObject` 设为当前场景中网格的 `GetSceneObjectId()`，设为 0 清除。通过 `SelectionHighlight` 指定模式。隐藏、已删除或未加载的对象不绘制。光源仍显示原有的范围提示。Masked 表面保留材质孔洞，透明表面按整个几何形状标记。透明前景不写场景深度，不会把后方轮廓变成虚线。详见[算法与验证](../key_implemetion/algorithm/07-screen-space-and-antialiasing.md#选中网格的轮廓和填充)。

## 场景视口超分辨率

**Viewport Rendering** 窗口的 **Super Resolution** 分组控制主视口超分。默认关闭，启用后可在 Native 100%、Quality 67%、Balanced 59%、Performance 50% 和 Custom 25%–100% 间切换。比例作用于宽和高，50% 对应四分之一场景像素。可单独关闭时域历史来查看单帧重建，或检查低分辨率源、重建颜色、重投影颜色、历史权重、反遮挡和反应因子。

超分当前支持全尺寸单视图 RGBA8 输出。各独立 Viewer 沿用自己的目标。三后端的 `SuperResolutionTest` 验证了深度边缘、历史积累、反遮挡和透明反应因子。Vulkan Launcher 在球体工程中检查了关闭、Native 和 Performance 输出，视口控件与界面仍按原尺寸绘制。 [重建与资源](../key_implemetion/algorithm/07-screen-space-and-antialiasing.md#时域超分辨率)

## 帧插值预览

**Viewport Rendering** 窗口的 **Frame Interpolation Preview** 分组默认关闭。勾选 **Preview** 后可查看生成帧、前帧、当前帧、相机运动、双向光流、置信度、遮挡或 Warp 对照。预览在场景颜色生成后、UI 合成前执行，可与时域超分最终视图同时使用。它在原有窗口帧率下显示预览结果。 [算法与验证](../key_implemetion/algorithm/26-frame-interpolation.md)

## Virtual Geometry 场景绘制入口

### 入口与职责

[VirtualGeomtryRender.h](../../src/Framework/Renderer/Private/VirtualGeometry/VirtualGeomtryRender.h) 声明 `Renderer::AddVirtualGeometryRender`，实现在同目录 cpp。该文件同时承担实例整理和 Pass 编排，没有额外的 Process 类、全局批次缓存或资源管理器。

```cpp
auto visibility = Renderer::AddVirtualGeometryRender(
    builder, scene, view, sceneDepth, gbufferA, gbufferB, gbufferC, 1.0f);
```

`scene` 是 Renderer 的 Scene，提供对象查询和现有实例 ID 映射。`view` 提供视口、视锥及相机矩阵，Scene 本身不保存这些信息。附件参数均为调用方当前 RenderGraph 中的引用。最后的 targetPixelError 可省略，默认 1 像素；0 请求完整最细 Cut，负数和非有限值报错。独立 Raster 调用可在每个 VirtualGeometryInstance 上配置 TargetPixelError。

targetPixelError 后可追加 `VirtualGeometryRasterSettings`，默认 Mode=Hardware 保持旧调用行为；Hybrid 按 SoftwareClusterPixels（默认 32，最大 128 像素）分流，SoftwarePreferred 将安全且不超过 128 像素的 Cluster 送入 Compute。软件模式要求 GPU selection，保留原 Metadata/Resolve，最终 Visibility 和传入 SceneDepth 的引用不变；内部额外建立硬件附件和两个软件 Buffer，Merge 后再执行 Resolve。低层输出的 RasterRouting/SoftwareTargets 仅供本次图内诊断，不能跨帧持有 transient 引用。回退、ID 限制、精度和成本见 [软件光栅化](../key_implemetion/algorithm/14-virtual-geometry-software-rasterization.md)。

此入口仅编排 Visibility Raster 和 Material Resolve，写入 SceneDepth 与 GBuffer A/B/C。它不提交图、不创建交换链、不执行光照，也不在调用时构建或上传虚拟几何。返回值复用 `VirtualGeometryRasterOutput`，供调试显示、Metadata 检查或其他后续消费者使用。

### 调用前提与附件语义

- 先完成场景 Flush 和视图更新，并与场景、组件和材质修改串行执行。入口不会自行刷新场景、申请另一套实例 ID 或等待 GPU。
- 需要参与绘制的网格应已对 `StaticMeshRenderData::VirtualGeometryData` 显式 Build 并 InitializeResources。当前视图中未构建虚拟几何的网格跳过，不自动切换传统网格绘制；构建有效但未上传的资源由 Raster 报错。
- SceneDepth 必须为单样本、单层的 Texture2D，格式为 D32_Float，包含 DepthStencil 与 ShaderResource 用途。Raster 直接写入传入的 RDG 纹理，返回的 VirtualGeometryDepthTexture 与其相同，不创建替代深度或复制深度。
- GBuffer A/B/C 必须为相同尺寸的单样本、单层 Texture2D，格式与既有 CreateGBufferInfo 的默认布局一致，并具有 UAV 用途。后续读取、读回等用途由调用方补充。
- 第一版仅支持从原点覆盖完整附件的一个视图。现有 Raster Clear 会清空整个深度，Resolve 会清空对应 GBuffer，不能将此入口作为保留既有场景内容的叠加绘制，也不能连续用于同一目标的多个子视口。
- 发生构图异常后，调用方应放弃该图，不能执行已添加的部分 Pass。入口不捕获异常或声称失败后仍有完整输出。

### 实例整理与执行顺序

`AddVirtualGeometryRender` 内部使用 `BuildVirtualGeometryInstances`。该函数调用 `Scene::GatherVisiblePrimitives(view)`，沿用场景现有的可见性和视锥查询，再筛选 StaticMeshProxy。网格数据有效时，从既有 StaticMeshProxyToInstanceId 映射取得 InstanceID，并保存 RenderData、LocalToWorld 和按槽排列的 MaterialRenderProxy 快照。缺失实例映射会报错，提示先完成场景更新。

收集结束后依次调用 `AddVirtualGeometryRasterPass(builder, view, instances, sceneDepth)` 和 `AddVirtualGeometryMaterialResolvePass`。场景入口为实例开启 GPU LOD 选择及视锥剔除：按 Group 依赖深度编排 Compute，先形成完整 DAG Cut，再生成可见 Cluster 和索引间接参数。Raster 清空 Visibility 和调用方深度，随后用稳定候选 DrawID 执行间接绘制；Resolve 读取同一深度及 Visibility，重建实际可见层的属性并写入 GBuffer。顶点/索引及 IndirectArgs 通过既有 RDG_BUFFER_ACCESS 声明，其余附件、SRV、UAV 沿用参数声明，由 RDG 生成依赖、屏障和提交访问记录。

返回值和原有 Pass 捕获保存录制期所需的资源及材质快照。GPU 完成前的释放和重建仍遵守资源最后访问 Fence，不增加 WaitIdle、全局保活或另一套生命周期控制。

后续若接入延迟光照，调用方应继续使用原有 DeferredShadingCS，并按既有流程准备灯光和阴影数据。此入口没有 SceneColor 参数，因而不调用独立的 AddVirtualGeometryDeferredShadingPass。RenderModule 当前保持传统渲染流程，尚未调用此入口。

属性恢复与材质数据布局见 [Material Resolve 实现](../key_implemetion/algorithm/12-virtual-geometry-material-resolve.md)，Cluster 绘制和 ID 定位见 [Visibility 实现](../key_implemetion/algorithm/11-virtual-geometry-visibility.md)。

CPU 参考和 GPU 选择的入口、屏幕误差公式、多对多依赖与裂缝条件见 [LOD Selection](../key_implemetion/algorithm/13-virtual-geometry-lod-selection.md)。独立 Raster 的 VirtualGeometryInstance::bGPUSelection 默认为 false，设置 true 开启 GPU 路径，bFrustumCulling 控制其剔除。GPU 输出的 Draws 是全部候选 Metadata，GPUSelections 才提供 Cut/可见标志、紧凑列表和统计。不启用流送或显式诊断时没有 CPU 读回；仍为每候选录制间接命令，Resolve 仍逐候选调度。选择只使用既有 Build 的累计采样误差与历史包围范围，不代表严格最大像素误差保证；没有滞回或遮挡剔除。可选流送及其反馈读回通过下一节的显式 Cache 接入。

### 显式 Page Streaming 调用

独立 Raster 的 VirtualGeometryInstance 可提供共享的 VirtualGeometryStreaming Cache，必须匹配同一个 RenderData，并开启 bGPUSelection，不能用于 Generated level 检查。调用方先 Build CPU 几何，再创建/打开 Engine 的 VirtualGeometryPageStorage，由 Cache 构造有限 GPU 池，无需全量 InitializeResources；每次 Execute 后、图销毁前调用 Cache::EndFrame，缺页反馈和上传由后续帧推进。同一资源的多个实例共用 Cache，其他资源可拥有独立预算；不在 Scene 封装中隐式创建全局缓存。完整调用及预算、释放前提见 [流送工程实现](../key_implemetion/performance/11-virtual-geometry-streaming.md)。

GPU 会保留理想误差选择，再计算因缺页必须粗化的 Group 依赖闭包，保证整个 Cut 完整且驻留，不要求所有中间层同时常驻；目标像素误差在缺页/受限预算期间可能超出。HW/SW Raster、Metadata、Material Resolve 均继续使用同一物理 ClusterBuffer 和原 Visibility/GBuffer 格式。

### 当前限制与验证入口

MaterialParametersHelper 现支持显式 UV 梯度，Compute 使用 SampleGrad，原像素 Shader 仍使用 Sample。此前回退后的错误属于历史状态，见 [故障记录](../dev/bugfix/故障与修复记录-2026-11-13.md)；2026-11-14 的三后端 Material Resolve 复测通过。独立场景入口仍未接入主渲染流程，完整传统路径与虚拟几何路径的全画面对照尚未完成。

[VirtualGeometryRenderTest](../../src/Tests/VirtualGeometryRenderTest.cpp) 通过 `Tests.exe -test=VirtualGeometryRenderTest -rhi=Vulkan` 运行，也可选择 DirectX12 或 OpenGL。它只验证空 Scene 经完整入口的组合行为，包括调用方深度复用、提交 Fence、无效 Visibility，以及非 8 倍数尺寸的深度与 GBuffer 清空读回，不覆盖非空场景实例收集和材质求值正确性。原 VirtualGeometryRasterTest 继续覆盖独立 Raster 的非空网格、多实例和 ID 映射。

2026-11-14 的空场景测试在 Vulkan、DirectX12 退出 0；当时 OpenGL D32 读回落到 GL_RGBA 并发生 GL_INVALID_OPERATION，未记为通过。2026-11-15 软件光栅深度对比需要实际读取 D32，因此仅在 OpenGLUtils 补齐 D32_Float→GL_DEPTH_COMPONENT 映射，保留原读取流程和断言；此次复测结果见 [当日记录](../dev/bugfix/故障与修复记录-2026-11-15.md#virtual-geometry-gpu-software-rasterization)。独立 Raster 的历史验证及早期测试自身问题见 [2026-11-14 记录](../dev/bugfix/故障与修复记录-2026-11-14.md)。

## VirtualGeometryViewer 消费方式

[VirtualGeometryViewer](virtualgeometryviewer_spec.md) 直接提供独立实例，调用选择、Raster、Resolve 和 AddVirtualGeometryDeferredShadingPass，不注册到主 Scene。默认 GPU Dynamic LOD，提供 CPU 参考切换、视锥开关和按需 GPU Capture 对比；关闭 Dynamic LOD 才按 MipLevel 检查生成层，界面明确标记其不是完整 Cut。线框同样由 GPU 选择参数驱动。光照封装复用 SceneRenderer 的阴影访问表和级联参数准备，再运行既有 DeferredShadingCS；无 IBL 时不绑定环境参数。主 RenderModule 与 DefferedSceneRenderer 的流程没有改变。

## 主场景的 GI 设置

Editor 的 **Settings → GI** 提供 **Enable GI** 以及 **ScreenSpace**、**Flux** 两项选择。默认启用 ScreenSpace，沿用深度金字塔、屏幕空间漫反射和屏幕空间反射。Flux 在单个完整场景视口使用 Surface Cache、Radiosity、世界探针和 Screen Probe Gather，为不透明材质合成漫反射间接光。Flux 由探针计算天空漫反射，天空照亮的表面还可继续向其他表面反弹光照。单个完整透视视口使用屏幕追踪与 Mesh SDF 计算 Lit 和 Subsurface 的动态镜面反射，未命中时回退至环境贴图。其他材质保留原镜面 IBL。硬件光追仍由 GIViewer 单独提供。

关闭 GI 后显示直接光、既有 IBL 和天空盒。Flux 缺少可捕获实例或视口不满足当前布局限制时，同样输出基础光照。反射要求内部渲染目标与 GBuffer 同尺寸、RGBA32F，像素数不超过 4,194,240。超限或正交视图保留原镜面 IBL，满足条件的漫反射 GI 仍可执行。设置保存在当前编辑器会话中，打开其他工程时沿用。 [Renderer 编排与缓存](../key_implemetion/performance/13-screen-probe-gather.md#主场景的-flux-编排)

## Surface Cache Material 调用约定

[SurfaceCacheMaterial](../../src/Framework/Renderer/Private/GI/SurfaceCacheMaterial.h) 是 Private/GI 下可由 Renderer 消费者显式调用的材质缓存基础。Initialize 接收实例快照，或用 GatherSceneInstances 在 Scene Flush 后收集，不按主视图剔除；LOD0、材质和局部 SDF 仍由原有 Engine 路径创建。它不自动加入主场景、修改灯光或创建编辑器 UI。

首次调用 AddCapturePasses(builder) 捕获六向 Card，返回当前图的 SurfaceCacheMaterialParameters；之后可继续 AddSurfaceCacheQueryPass 和两个 Debug Pass。后续图调用 Register(builder) 读取持久 Atlas，不必重新捕获。图内参数/引用不能跨图保存；捕获失败须放弃图及其部分内容，调用方在退休实际 GPU 使用后重建/释放缓存。

SurfaceCacheQuery.Control.x 为 InstanceID 或 UINT32_MAX，Control.y 为模式：0 表示 OriginDistance.xyz 是已有命中点、Direction.xyz 是世界几何法线；1 表示世界射线，OriginDistance.w 是最大距离。模式 1 通过原局部 SDF Atlas 识别最近实例，未带有效 SDF 的对象不参与；模式 0 可以直接消费其他追踪器的已知命中。结果的 hit 与 material-valid 状态分开，不能把无覆盖结果当作黑色材质。

[Surface Cache 测试辅助接口](../../src/Tests/SurfaceCacheDebug.h) 只在 Tests 中注册。`Test::AddSurfaceCacheDebugPass` 支持 BaseColor、世界法线、Card 覆盖、Roughness 和 Metallic。`Test::AddSurfaceCacheQueryDebugPass` 显示查询材质、法线或 Card ID，黑色为 miss，紫色为命中无缓存，未命中且迭代耗尽显示橙色。输出目标须为 RGBA32F、带 UAV 用途的 RDG 纹理，由消费者显示或读回；这些 Pass 本身不创建 GUI，独立可视化入口由下文的 Flux GI Viewer 提供。

材质/几何/变换变化、实例 ID 更新和来源 SDF 释放后，调用方须显式失效并重捕获。支持现有不透明材质，不提供复杂凹面完整覆盖、自适应 Card、动态 Atlas 淘汰；直接光照由下文独立缓存负责。资源所有权、调用示例和完成点见 [工程专题](../key_implemetion/performance/12-surface-cache-material.md)，投影、坐标、状态和验证见 [算法专题](../key_implemetion/algorithm/16-surface-cache-material.md)。

## Surface Cache Direct Lighting 调用约定

[SurfaceCacheDirectLighting](../../src/Framework/Renderer/Private/GI/SurfaceCacheDirectLighting.h) 接收已捕获的 SurfaceCacheMaterial 与灯快照，AddUpdatePasses 在同一个 Builder 内添加缓存阴影与直接光照 Compute，返回独立 Lighting 参数。支持 Directional、Point、Spot 和可选天空光。前三类由 GatherSceneLights 收集，天空另传当前环境立方体。调用前须先完成场景更新。不会替主相机更换 CSM、改变主延迟绘制或自动开启 GI。

缓存为 Lambertian 漫反射出射 Radiance，包含考虑遮挡的天空漫反射，未包含 view-dependent 镜面、Emission、AO 或多次反弹；Lookup 后不能重复乘源表面的 BaseColor。AddSurfaceCacheLightingLookupPass 接收第一阶段的查询结果，因此世界命中和 SDF 射线共用同一 Instance/Card/实际像素。未覆盖和未命中返回无效，已计算的全黑阴影仍是有效数据。

灯变化后调用全量 AddUpdatePasses；材质/物体变化先按原约定重建实例快照和捕获，再重算 Lighting。Register 检查匹配的材质 Revision；Invalidate 标记不可查询。只有调用方确认所有 GPU 用户退休后才可重建或 Release，不引入内部等待。完整调用顺序、内存、容量、失败和 Fence 条件见 [工程专题](../key_implemetion/performance/12-surface-cache-material.md#独立直接光照缓存与全量更新)，光照语义、离屏阴影、Lookup 和验证见 [算法专题](../key_implemetion/algorithm/16-surface-cache-material.md#漫反射直接光照的语义与计算)。

测试中的 `Test::AddSurfaceCacheLightingDebugPass` 不传 queryResults 时输出 Atlas，传入 Lighting 查询结果时输出 32×32 色块。输出须为有 UAV 用途的 RGBA32F RDG Texture，可传 exposure 控制调试映射。调用示例和专项入口为 Tests.exe -test=SurfaceCacheDirectLightingTest -rhi=Vulkan（也可 DirectX12、OpenGL）。

## Flux GI Viewer

Flux 的 Surface Cache Material、Direct Lighting、Radiosity 与 Screen Probe Gather 由 GIViewer 模块中的 [GIViewerRenderer](../../src/Editor/GIViewer/Private/GIViewerRenderer.cpp) 编排。通过 Editor 的 [GIViewer](../../src/Editor/GIViewer/PublicHeader/EditorGIViewer.h) 模块从 View 页打开。Viewer 使用当前场景和独立预览相机创建 RenderGraph，按所选阶段调用 Renderer 的缓存与探针 Pass。Viewer 绘制三维 Card、探针覆盖层及各类读回检查。独立可视化 Shader 统一位于 [editor/GIViewer](../../shaders/editor/GIViewer)，世界探针与体素视图由 [GIViewerDebugPasses](../../src/Editor/GIViewer/Private/GIViewerDebugPasses.cpp) 注册，Tests 复用该实现。三维 Mesh Card 直接采样缓存图集，不依赖上述测试辅助接口。左键或右键拖动环绕，中键拖动平移，滚轮缩放。`Reset camera` 重新取主视口的相机姿态，之后继续独立操作。

在 Render Graph Viewer 中，探针分布与来源对应 `GIViewer.ProbeDebug`，历史诊断对应 `GIViewer.Filter`，反射分项对应 `GIViewer.Reflection`。空间滤波和反射合成沿用 `ScreenProbeSpatial` 和 `ReflectionResolve`。

从 **View → Flux GI Viewer** 打开窗口，顶部可切换 `Preview` 与 [GI Flow](../../src/Editor/GIViewer/Private/GIViewerDebugPanel.cpp)。流程图展示各阶段的数据来源和可查看的结果，具体到一帧的 Pass 执行情况由 Render Graph Viewer 检查。打开流程图期间暂停提交独立预览，不改变主场景设置。

- 左列从 Mesh Card 捕获、直接光照和可选的 Radiosity 迭代得到表面出射光。世界探针缓存方向性入射光，体素可进一步重采样。三种来源汇入中列的 `Gather radiance`。
- 中列从深度与法线布置屏幕探针，生成射线并追踪，聚合入射光后应用接收表面的漫反射响应，再做时域和空间滤波，最后与基础光照合成。
- 右列是独立反射预览。先做屏幕追踪，必要时使用几何追踪，结合命中着色、世界缓存或环境，再由接收表面的镜面 BRDF 得到反射贡献。该列不串接在主场景 Flux 漫反射合成之后。

悬停节点可查看对应预览的 Pass 和数据含义，点击可直接跳转。左列前四项分别打开 Coverage、Direct Lighting、Indirect / Radiosity、Direct + Indirect。直接选择 `Preview` 可返回之前的视图。图中列出可选路径，点击节点不会自动更改探针缓存、反弹或硬件追踪开关。

Viewer 默认显示 `Scene`。选择 `Mesh Cards in Scene` 按需初始化缓存，并在三维场景中显示 Card。勾选 `Show Mesh Card data`（默认）时，当前通道同时显示在所有可见 Card 上。取消勾选时只显示轴向颜色轮廓。 [Card 预览](../key_implemetion/algorithm/16-surface-cache-material.md#三维-card-预览)

`Surface Cache channel` 提供 Base Color、World Normal、Coverage、Roughness、Metallic、Direct Lighting (Diffuse)、Indirect / Radiosity、Direct + Indirect 和 Radiosity Delta。切换或隐藏数据会保留相机视角和预览区域尺寸，重新开启时继续显示原通道。Coverage 用绿色区分有效区域，其他通道让无覆盖的内部 texel 透出背景。`Rebuild Surface Cache` 可重建缓存。`Debug views` 提供探针、体素光照和反射等独立视图。

光照通道显示缓存中的漫反射，主视口中的镜面反射及其天空回退由独立路径计算。`Indirect / Radiosity` 单独记住 `Lighting display exposure`，默认 +8 EV，其余光照通道共用默认 +3 EV。不同通道的亮度需在相同 EV 下比较。曝光只影响 Card 的显示，0 EV 对应原始显示亮度。真正没有漫反射贡献的像素保持黑色。

`Indirect / Radiosity` 显示累计间接出射光，`Radiosity Delta` 显示相邻两轮的变化。侧栏中的 `Pause` 停止自动迭代，`Step` 暂停并推进一轮，`Restart` 重置间接历史。暂停后配合 Restart 和 Step 可从第零轮开始逐轮对照。启用 `Use radiosity in probes` 时，探针命中会读取直接与间接出射光之和。实例快照和灯光变化触发相应缓存重建或重算。 [缓存时序](../key_implemetion/performance/13-screen-probe-gather.md#radiosity-迭代与缓存失效) · [Radiosity 算法](../key_implemetion/algorithm/18-surface-cache-radiosity.md)

`World Probes / Radiance Atlas` 左右显示细层和粗层，每层按 3×2 摆放六个 XZ 切片。每个格点包含八面体方向图，黄色边框表示当帧刷新，暗边框表示等待更新，粉色 texel 表示该方向无效。用 `Use world cache` 切换参考路径。`World probes per frame` 同时控制世界探针与体素的更新来源，设为 0 可冻结刷新并检查移动后的重叠槽复用。 [世界探针算法](../key_implemetion/algorithm/19-world-radiance-cache.md)

`Voxel Lighting / Axis Slice` 通过 `Y slice` 选择 XZ 切片。三列依次为 X、Y、Z，上下分别为正向与负向。黄色格边表示本帧更新，粉色格表示该方向不可用，暗灰格表示未填充。Screen Probe 视图中同时勾选 `Use world cache` 和 `Use voxel lighting` 可使用体素查询。`Screen Probes / Cache Source` 显示各探针的射线路径比例，金色为体素，青色与紫色为世界探针细层与粗层，灰色为几何追踪或环境。 [体素光照算法](../key_implemetion/algorithm/22-voxel-lighting.md)

`GI / Raw`、`GI / Temporal` 与 `GI / Spatial Filtered` 分别显示当前探针重建、时域累积和边缘感知空间滤波后的漫反射间接光。`GI / History Validity` 用绿色表示通过重投影检查，红色表示历史被拒绝或重置。`GI / History Weight` 用灰度表示最终历史权重。`GI / Reprojection Error` 的红绿通道显示归一化的几何残差，蓝色显示屏幕运动幅度。六种 GI 视图间切换保留历史，离开这些视图后重新进入会开始新一轮累积。转动预览相机可观察历史重建。 [滤波与调试含义](../key_implemetion/algorithm/20-gi-temporal-spatial-filter.md)

`Variance-guided filter` 控制亮度方差与多尺度滤波，可设置 1–4 轮。默认沿用原单轮空间滤波。`GI / History Length` 用灰度显示历史长度除以 12，`GI / Luminance Deviation` 显示线性亮度标准差，`GI / Composite` 在预览的延迟光照颜色上合成间接光。只选择亮度标准差视图时，该视图会计算自己的方差。打开开关可在各 GI 视图之间使用同一方差历史。 [滤波实现](../key_implemetion/algorithm/20-gi-temporal-spatial-filter.md#方差引导的多尺度滤波)

### 反射预览

在 `Reflections / Composite` 查看延迟底色与混合反射的合成。`Ray Direction` 用 RGB 表示世界方向，`Screen Hit` 用 RG 表示屏幕 UV、B 表示置信度。`Geometry Hit` 显示硬件或 SDF 几何命中与距离，`Hit Instance` 按场景实例 ID 着色。`Source` 的青色、品红表示有着色数据和缺少着色数据的硬件命中，绿色为屏幕，黄和橙为 SDF，紫色为世界探针，蓝色为环境。另有 `Roughness`、`Radiance` 和 `Contribution` 查看接收面粗糙度、入射辐射与镜面项。

`Use radiosity in reflections` 控制离屏 Card 光照是否加入反弹项，`Use world cache` 控制粗糙反射的世界缓存回退。主场景在 ScreenSpace 下沿用 ScreenSpaceGI/SSR，在 Flux 下使用既有环境镜面反射。Viewer 的反射合成复用同一延迟 GBuffer 与直接光，在延迟漫反射 IBL 之后写入镜面项。 [算法与回退](../key_implemetion/algorithm/21-hybrid-reflections.md)

### 硬件追踪预览

在 Screen Probes、GI 或 Reflections 视图勾选 `Vulkan hardware tracing`。默认使用 SDF，未开启 Vulkan 原生光追管线时使用同一 SDF 路径。状态行给出实际路径、BLAS 数、TLAS 实例数与版本。切换追踪后端会使现有 GI 累积历史失效。 `Screen Probes / Trace Source` 按 Tile 显示几何命中比例，黄色为 SDF，青色为有 Card 的硬件命中，品红为硬件命中但缺少 Card。未命中的方向按既有世界查询或环境策略取光。 [实现与验证](../key_implemetion/performance/07-ray-tracing-as-and-sbt.md#giviewer-场景快照与-rdg)
