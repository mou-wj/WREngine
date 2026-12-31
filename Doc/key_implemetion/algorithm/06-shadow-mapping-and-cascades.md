# 阴影映射、级联划分与 Atlas

源码：[SceneRenderer.cpp](../../../src/Framework/Renderer/Private/SceneRenderer.cpp)、[SceneView.cpp](../../../src/Framework/Engine/Private/SceneView.cpp)、[ShadowMapAllocator.cpp](../../../src/Framework/Renderer/Private/ShadowMapAllocator.cpp)、[ShadowParametersHelper.sf](../../../shaders/core/ShadowParametersHelper.sf)、[DepthShadowPassPS.sf](../../../shaders/tools/DepthShadowPassPS.sf)。

## 从光源观察场景

Shadow mapping 先从光源视角存最近表面深度；正常着色时将世界点投影到同一光源空间，比较 receiverDepth 与 shadowDepth，较远者被遮挡。光源 VP、写入深度、采样坐标和 bias 的单位必须一致，不能把 clip 深度与世界距离比较。

项目为 spot/directional 存 clip.z/clip.w，为 point 的 raw 模式存到光源位置的世界距离。不透明物体使用 90°、宽高比为 1 的 Cube 面投影，裁剪坐标 (x,y,w) 等于光源视图坐标 (x,y,-z)，因此它的长度就是径向深度。更换投影时需要重新检查这个等式。输出 RG=(depth,depth²)，但当前 Shader 主要采样 .r 做比较，不是已完整实现方差阴影或 Chebyshev 上界。

## 三种光源的资源

| 光源 | 分配与投影 |
| --- | --- |
| Spot | 一个 Atlas 子矩形，光源方向的透视投影 |
| Directional | 专用 Texture2DArray，按级联覆盖相机不同深度段，正交投影 |
| Point | 专用 cube 六面，从光源位置看 ±X/±Y/±Z，采样比较世界距离 |

ShadowMapAllocator 的专用纹理持 shared_ptr，lookup arrays 保存裸指针索引。释放后 compact lookup array 会改变后续索引，其他访问记录必须同步重建，不能把 TextureIndex 当永久 ID。

### 阴影访问数据必须随光源更新

Scene::NotifyComponentChanged 在禁用光源时从活动 m_LightIndexs 移除该代理；原阴影分配仍归场景缓存持有，启用后可以复用。SceneRenderer::UploadShadowMapInfo 遍历缓存时用 find 查询当前活动索引，跳过非活动、不投影或无有效分配的项，不能用 operator[] 为禁用光源插入默认索引。UpdateCascadeShadowInfo 沿用相同的活动/投影筛选，保持级联矩阵顺序与访问表一致。

LightShadowInfoBuffer 和 AtlasAccessInfoBuffer 只在容量不足时重新分配，但每次构图都通过原 AddUploadBuffer 上传当前非空数据。分配复用不等于数据仍然有效：聚光灯位置、方向、半角变化后 CPU 阴影矩阵和新阴影图已经更新，如果只有首次分配时上传，着色仍使用旧 VP 采样新图，就可能把所有受光像素判断成阴影。容量足够时跳过上传是旧实现的错误条件，不是 RDG 的资源排序问题。

[EvaluateSceneLighting](../../../shaders/core/SceneParametersHelper.sf) 使用既有 ComputeShadowVisibility 按访问记录的 ShadowType 分派；无投影的记录保持 NONE，返回 visibility=1，照明继续计算。关闭 Cast shadow 不能继续采样旧分配或未初始化的 Atlas 项。关闭 Enabled 则从光源数组退出，Shader 不再遍历该光源；两种开关作用不同，范围 Visible 不参与此判断。工程时序与资源所有权见 [状态链路](../performance/08-ui-rendering-and-window-lifetime.md#visibleenabled-与-renderer)。

[Scene::ApplyPendingUpdates](../../../src/Framework/Renderer/Private/Scene.cpp) 合并本批次投影物变化前、后的可见世界 AABB，用外接球和启用投影的局部灯衰减球相交判断是否置 bUpdateCastShadow。中心距平方不超过半径和平方时保守刷新。旧位置用于清除移走、隐藏和删除留下的阴影。仅更换材质也可能改变镂空覆盖，需要同样通知。批次跨度大或聚光锥较窄时可能多刷新。没有收到组件通知的材质内部直接写入不在此机制内。[验证](../../dev/bugfix/故障与修复记录-2026-12-21.md)

## CSM 分段为什么混合线性和对数

近处分配更多阴影精度，对数划分 `n·(f/n)^p`；线性划分 `n+(f-n)p` 提供更均匀的远处覆盖。混合 `split=(1-λ)linear+λlog`，当前 λ=0.7。

SceneView::BuildSplitDepths 当前写 SplitDepths[0]=near、[4]=far，p=i/4，仍有固定 4 的假设，不能声称 CascadeCount 任意可配。根据各分段反投影视锥角点，转 light-view 空间后取边界得到正交范围；实际 minZ/maxZ 与 RH 深度约定见 [变换专题](03-transforms-frustum-and-depth.md)。

[SceneParametersHelper](../../../shaders/core/SceneParametersHelper.sf) 传入相机到表面的欧氏距离。视锥按轴向分段，广角边缘的距离可能超过最后一段，未命中任何分段时按无阴影返回，避免越界读取矩阵。每盏方向光绑定一张 Texture2DArray。ShadowTextureIndex 选灯，cascade 选数组层，ShadowInfoIndex + cascade 选矩阵。不能用层号偏移光源纹理槽。

实体地面不参与场景 BVH 包围计算。只有地面时场景包围球半径可为零。启用地面后，每级将光源到该级中心的距离下限设为中心到最远角点的距离，使近裁剪面覆盖该级可见地面。光线接近竖直时改用 Z 轴作为相机上方向，避免与视线共线。地面和普通静态网格共用 ShadowMapPass 及材质剔除设置，网格提示线不参与投影。

## Atlas 的行式分配

Spot Atlas 当前是 shelf 策略：CursorX 向右放，当前行不足就 X=0、Y+=RowHeight；超高度则失败。UVScale=(w/atlasW,h/atlasH)，UVOffset=(x/atlasW,y/atlasH)，采样先 light clip→[0,1]，再缩放偏移到子矩形。

ReleaseShadow 的 Spot 分支只有“后续实现 Atlas FreeList”的注释，未回收矩形；清空 allocation 不会让 shelf 游标后退或重用空洞。它不是带空闲矩形复用/合并的通用二维装箱。PCF taps 必须留在分配矩形内，只有 Atlas 整体 UV∈[0,1] 检查不足以避免相邻阴影串色；当前边界扩展/guard band 没有完整保证。

## 延迟着色的投影坐标

[位置重建](../../../shaders/core/GBufferParametersHelper.sf) 从纹理坐标和设备深度还原 NDC，取 `(2u-1, 1-2v, d)`，逆 VP 后做齐次除法。[阴影查找](../../../shaders/core/ShadowParametersHelper.sf) 以相反映射计算二维 UV，Cube 采用统一的逐面轴向约定。阴影颜色附件存储的裁剪深度或世界距离无需再次映射。

## PCF 实际计算

spot/directional 在 [-radius,radius]² 采样，默认 radius=1，9 次最近深度比较后取平均。比较项是 `(compareDepth-bias<=storedDepth) && storedDepth<1`，因此 clear 深度=1 被额外排除，不等价于所有常见的“未写入区域完全可见”定义。

cube 函数名含 PCF，但当前只取一次 cube 深度比较，不是多 tap soft shadow。CubeClipToUVW 根据主轴选面并施加 FaceFlips，需与渲染六面 view/up 组合校对，不能独立改某一个翻转。

bias 防止自遮挡 acne，但过大产生 peter-panning；clip bias 与世界距离 bias 必须分开。原生光栅 slope-scale/depth bias 还是另外一层设置，不能把 Shader 的常量 bias 当作它已经启用。

## 当前能力与成本

每个方向光成本乘 cascade 数，每个点光约六次投影绘制，spot 需要 Atlas 空间和对应 draw；PCF 每 shaded pixel 又增加 taps。视锥筛选、双面/CullMode 和各 Pass 的剔除覆盖也会影响阴影，而不只是主颜色 Pass。

本源码中有 PCF、固定级联和二次矩写入；不能仅凭旧结果图片名 PCSS 就称当前路径已实现 blocker search、penumbra estimation 或可变滤波核，也没有在此确认完整 VSM/EVSM。

应继续验证单光源平面、自阴影、级联边界、point 六面接缝、Atlas 邻接和越界；未完成全面专项或 draw/tap 性能测量。2026-11-02 已对单聚光灯启停、大锥角、位置/朝向更新及关闭阴影进行实际像素回归，具体范围与结果见 [修复记录](../../dev/bugfix/故障与修复记录-2026-11-02.md#聚光灯启停无画面变化)。
