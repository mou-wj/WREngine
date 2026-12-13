# HZB、SSR、SSGI 与抗锯齿

入口：[DepthPyramidGenerate.cpp](../../../src/Framework/Renderer/Private/DepthPyramidGenerate.cpp)、[InstanceCullingManager.cpp](../../../src/Framework/Renderer/Private/InstanceCullingManager.cpp)、[ScreenSpaceReflection.cpp](../../../src/Framework/Renderer/Private/ScreenSpaceReflection.cpp)、[ScreenSpaceGI.cpp](../../../src/Framework/Renderer/Private/GI/ScreenSpaceGI.cpp)、[AntiAliasingPostProcess.cpp](../../../src/Framework/Renderer/Private/PostProcess/AntiAliasingPostProcess.cpp)。架构：[Renderer](../../architecture/render/renderer.md)。

## 先区分是否接入

延迟渲染在写入 GBuffer 前按视图执行实例剔除，在光照后继续使用场景深度金字塔和 SSGI。独立 SSR 的深度分支仍引用缺失的 `/tools/ScreenSpaceReflectionDepthPyramidCS.sf`。taaTAA 在打开时域超分时由主链调度，FxaaCS 保留独立 Shader。

## HZB 深度金字塔与保守剔除

主视图采用标准深度，近处为小值，深度清为 1。遮挡判断使用预深度的 max 金字塔，现有 SSGI 使用场景深度的 min 金字塔，两者有各自的 RenderGraph 资源。视图不覆盖完整目标时仅使用视锥剔除。 [实例剔除的场景归属](../../architecture/render/renderer.md#52-静态网格实例剔除)

[DepthPyramidGenerateCS.sf](../../../shaders/tools/DepthPyramidGenerateCS.sf) 在同尺寸 mip0 复制原深度。复制、min 和 max 各用一个着色器变体，源与目标尺寸由 RenderGraph 的纹理描述以 `UInt4` 提供。max 路径在后一层每个维度的像素 i 上归约前一层的半开整数区间 `[floor(i·s/d), ceil((i+1)·s/d))`，其中 s 和 d 是输入和输出尺寸。奇数尺寸会产生相邻单元重叠，目的是让每个输出像素完整覆盖归一化纹理区间。全链总 texel 数约为 4/3 WH，时间和显存都是 O(WH)。默认 min 路径保留原来的 2×2 归约。

[HZBOcclusionTestCS.sf](../../../shaders/tools/HZBOcclusionTestCS.sf) 先读取视锥结果。用 VP 投影世界 AABB 八个角，只要有角点触及近面或 w≤ε，就保留该实例。其余实例用投影角点扩大一像素构成 UV 矩形，按长边占据的像素数选取层级，并遍历矩形覆盖的所有 mip texel。通常为少数几个 texel。只有盒的最近深度比覆盖范围内的最大深度还大，并且超过 0.00001 深度容差，才剔除。深度为 1 的背景样本使遮挡测试失败。Vulkan 和 D3D12 使用纹理上方为原点的映射，OpenGL 使用底部原点并将 NDC 深度按 0.5 缩放和偏移得到实际写入的设备深度。

本轮复用当帧预深度，成本包含深度通道和金字塔构建，收益取决于挡住的 GBuffer/前向着色工作。全屏合适性和各后端坐标分支通过专门的可见性读回核查，测试输入包含近面相交、奇数尺寸和部分覆盖。 [InstanceCullingTest.cpp](../../../src/Tests/InstanceCullingTest.cpp)

## SSR 的现有步进

[ScreenSpaceReflectionCS.sf](../../../shaders/tools/ScreenSpaceReflectionCS.sf) 从 GBuffer 法线、粗糙度和深度恢复世界位置，V 指向相机，反射方向 `reflect(-V,N)`；偏移 rayOrigin=P+0.03N 防自交。Unlit 或超过粗糙度阈值直接保留原 scene color。

TraceScreenSpaceRay 从固定 mip=6 向下搜索，步长 `MaxTraceDistance/MaxTraceSteps × 2^mip`，投影 samplePos 得 UV/depth，比较 `abs(rayDepth-sceneDepth)<TraceThickness`，最后 mip0 再精化。命中采 scene color，按 roughness/Fresnel 加到原色。

这不是严格 cell-boundary Hi-Z DDA：层级、步长和 thickness 是启发式；屏幕外、背面和未显示表面不可能靠这张 scene color 恢复。固定最高 mip 还要求资源确有足够层级。使用 abs(w) 或钳制 w 的投影处理不等价于正确裁剪 w<=0。

## SSGI 的现有估计

[ScreenSpaceGICS.sf](../../../shaders/tools/ScreenSpaceGICS.sf) 使用 hash 与余弦半球变换生成每像素 20 个方向，再过滤朝向观察者的部分方向；每方向用屏幕深度层级追踪，命中后取 scene color，以 NdotL 加权归一化，再乘 albedo×0.75。

源码的层级追踪最高 mip=6，每层最多 256 次，mip0 用 0<=rayDepth-sceneDepth<0.0005 判命中；UV 位移到 ray t 的换算仍为近似，不能称为严格透视正确射线遍历。

specular 分支计算了 roughness/Fresnel 权重，但当前返回的是原始 hitColor，未使用该 weight；因此不能把文档写成此路径已经按该公式做能量权重。最终输出 sceneColor+diffuseGI+specularGI，没有已完成的时域降噪、多帧累积或完整多次反弹。

大致成本为 WH×方向数×实际追踪步数，缓存和 early-exit 会影响运行时间；只是数量级分析，没有 GPU 计时数据。

## FXAA：当前是简化空间滤波

[FxaaCS.sf](../../../shaders/tools/FxaaCS.sf) 以 dot(rgb,(0.299,0.587,0.114)) 取亮度，读取十字四邻域；若最大最小差超过 max(0.0312,0.125×maxLuma)，按左右/上下梯度较强的一侧选邻居平均，再以 0.75 混合。

它没有标准完整 FXAA 的长边搜索/端点判定等步骤，应描述为当前以 FXAA 命名的简化边缘滤波。邻居在图边 clamp，输出透明度固定 1，是否允许丢弃 alpha 由使用者决定。

## 时域超分辨率

对输出像素中心计算归一化坐标 `uv=(p+0.5)/outputSize`。渲染投影的 NDC 偏移来自八相位 Halton(2,3) 序列，在采集源颜色时把相同偏移加回 UV。内部像素坐标为 `(uv+jitter)*renderSize-0.5`。以该坐标周围深度一致的纹素做双线性重建，并统计同表面 3×3 邻域的颜色上下界与均值。

选择内部像素邻域中贴近重建位置的最近深度，将其通过当帧抖动的逆 VP 恢复到世界空间，再经上帧无抖动 VP 投影。当前去抖动 UV 减去旧 UV 得到 UV 速度。历史以 `uv-velocity` 在输出尺度定位，四个颜色候选分别拒绝越界和设备深度差大于 0.0015 的样本。通过的权重乘以场景亮度响应、运动速度衰减和透明反应项。通过这一权重将历史颜色限制到当帧邻域范围后执行累积。

反应因子用透明绘制前后的颜色差除以当前颜色幅度，在没有透明绘制时取零。最终输出按设置对当前信号与邻域均值之差适量放大，再限制到邻域范围。历史保存锐化前的 HDR RGB，alpha 保存当前深度。以上步骤均在 [taaTAACS.sf](../../../shaders/tools/taaTAACS.sf) 完成，每个输出像素至多读 9 个本帧邻居和 4 个上帧候选。

[TemporalUpsampling](../../../src/Framework/Renderer/Private/PostProcess/AntiAliasingPostProcess.cpp) 由 Renderer Scene 持有。输出尺度两张 RGBA32F 历史共占每像素 32 字节，每图注册历史读槽和写槽，由 RDG 根据访问声明和上一提交 Fence 建立顺序。换场景、窗口尺寸变化、显示目标替换、内部尺寸变化、关停功能、相机突变或场景对象修改会使历史失效。逐帧构图没有额外 CPU 等待。释放或重新分配历史时等待相应纹理的最后队列 Fence。

主视口以内部尺寸绘制 GBuffer、SSGI、场景深度、HDR 颜色和透明表面。超分输出到原有 RGBA8 视口，彩色交互叠加与 ImGui 保持原尺寸。GI 和 Virtual Geometry Viewer 使用各自的独立图。设备深度阈值在远处的世界距离意义会变宽，透明面没有单独运动向量。 [开关与验证](../../specification/renderer_spec.md#场景视口超分辨率)

## 如何复查

先固定投影/深度与 normal 编码，再用已知平面和运动矢量检查每个中间结果；分别观察 depth mip、命中 UV、步数、diffuse/specular 项和 history。窗口有图不能证明算法正确，Shader 注册也不能证明缺失依赖已补齐。本轮没有执行这些新验证。
