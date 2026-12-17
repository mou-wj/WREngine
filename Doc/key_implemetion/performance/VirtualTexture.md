# 软件虚拟纹理

## 入口和虚拟地址

[VirtualTexture](../../../src/Framework/RenderCore/PublicHeader/VirtualTexture/VirtualTexture.h) 由上层显式创建，每个实例管理自己的逻辑纹理，不区分材质用途。依赖方向见 [RenderCore 架构](../../architecture/render/rendercore.md#63-软件虚拟纹理)。[描述与句柄](../../../src/Framework/RenderCore/PublicHeader/VirtualTexture/VirtualTextureTypes.h) 中的 Owner 区分本进程的实例和初始化周期，Index 选择槽，Generation 区分同一槽的历次分配。无效句柄用空值表示，页面 ID 再加上层级和二维页坐标。

[VirtualTextureAllocator](../../../src/Framework/RenderCore/Private/VirtualTexture/VirtualTextureAllocator.cpp) 可脱离图形设备使用。MipCount 为零表示直到 1×1 的完整链。第 i 级的宽高分别右移 i 位并至少为 1，每轴页数为 `1 + (尺寸 - 1) / TileSize` 向下取整。用 64 位校验页数乘积，累加之前先检查余量。每级 Offset 等于所有更精细层的页数之和。线性页地址为 `BaseOffset + Offset + PageY × PagesX + PageX`。地址越界返回 UINT32_MAX。

分配按地址从小到大取首个足够的连续区间，剩余部分重新入表。空闲总量足够时仍可能因碎片失败。回收按起点定位左右邻居并合并。若有 F 个空闲区间、M 级纹理，分配为 O(F + M)，回收查找为 O(log F)，页寻址为 O(1)。Validate 合并空闲段与已分配段，检查它们恰好覆盖地址空间。

[VirtualTextureTest](../../../src/Tests/VirtualTextureTest.cpp) 用 257×129、128 像素页验证首级 3×2 页、其余 8 级各 1 页，另覆盖不同实例、代次、整段回收和 5000 次随机操作。运行 `Tests.exe -test=VirtualTextureTest`，此项不初始化 RHI。

## 物理池与映射

[VirtualTexture.cpp](../../../src/Framework/RenderCore/Private/VirtualTexture/VirtualTexture.cpp) 在初始化时创建单级图集与两个持久结构缓冲。物理页边长 S = TileSize + 2 × BorderSize。列数为 floor(宽 / S)，行数同理，余边不用。槽 k 左上角像素为 (k % 列数, k / 列数) × S，空闲栈取还为 O(1)。预留常驻页和固定尾级所需容量，若不足则退还整个虚拟地址段。预留不等于已上传。

[内部表](../../../src/Framework/RenderCore/Private/VirtualTexture/VirtualTextureInternal.h) 按 32 位无符号字访问。每个逻辑槽 8 字，依次为宽、高、级数、段起点、寻址模式、代次、有效标志、页数。每个页表项 2 字，存物理槽和实际级别，槽 0xffffffff 表示缺页。物理槽反向记录完整页标识，Validate 核对正反向与空闲、回收中三类槽互斥。ResolvePage 每升一级按该级实际尺寸重新算页坐标，未找到返回无效项。

首次 Submit 写入已初始化的整表，之后按地址有序去重并合并相邻脏项。每张表通过独立图形队列 Pass 声明 TransferDest，调用 UpdateBuffer 局部更新。上传列表由图中回调持有。采样方须在同一张图中声明返回的三项资源为 SRV。执行后调用 EndFrame，才能释放或再分配。释放时查图集最近访问 Fence，未完成的槽暂存，后续提交检查完成值再复用。资源访问和图外状态沿用[渲染图协议](03-rdg-execution-and-state.md)。

[VirtualTextureGPUTest](../../../src/Tests/VirtualTextureGPUTest.cpp) 在 41×20 图集上用 10×10 的物理页验证 8 个槽、两个独立实例、页表与描述缓冲读回、父级回退和释放后失效。

## 纹理切分与上传

[VirtualTextureUpload](../../../src/Framework/RenderCore/Private/VirtualTexture/VirtualTextureUpload.cpp) 校验输入宽高、行跨度、格式和末行有效字节数。每份数据拥有自己的字节数组，仅有一个二维切片。UploadTexture 接受完整或部分连续 Mip 链，缺失尾级对普通 8 位归一化分量做面积平均。目标像素覆盖源区间 [xW/w, (x+1)W/w)，按与各源像素交叠面积加权，奇数尺寸末列也参与。sRGB 颜色先解码再滤波再编码，Alpha 按线性值处理。浮点等其他格式须提供所需级别，不推断法线或材质语义。

每页独立取样。第 p 页物理像素 i 来自逻辑坐标 p × TileSize + i − BorderSize。Clamp 限定到首末像素，Repeat 对尺寸取正模，Mirror 在两倍尺寸的周期内折返。二维分别寻址自然覆盖四角和不足一页的尾部。UploadRegion 输入仍为完整的当前级图像，只重新切分内容或边框涉及变化区域的页。UploadPage 要求含边框且紧密排列。按页去重，提交时受页数与字节双预算限制，CPU 数据移交给图形队列的 VT.Upload 回调统一写入，映射与纹理均在采样前提交，采样须声明两者。

已有 RHI 纹理由持有跟踪状态的 RenderTexture 注册为图外资源，也可直接传入同图的 RDG 纹理。Submit 的 copies 参数指定带完整边框的同格式区域，要求二维、单采样且可作为拷贝源。VT.CopyPage 登记源与目标传输访问。图内引用不会留到下一帧，无效源或预算不足在 FrameRejectedCopies 中计数，调用方核对槽的 LastUpdateFrame 后按需重试。

当前 RHI 没有 BC 格式，不能创建或采样 BC 图集。ValidateBlocks 只检查外部预制块布局，块为 4×4，BC1/BC4 每块 8 字节，BC3/BC5/BC7 每块 16 字节。要求页与边框按块对齐、行跨度为块字节数的倍数且至少容纳整行、数据容纳全部块行。不做压缩编码或按普通像素切分压缩数据。

## 请求、生产者和驻留

[生产接口](../../../src/Framework/RenderCore/PublicHeader/VirtualTexture/VirtualTextureProducer.h) 使用共享所有权。调用者在渲染线程注册、注销和轮询。Ready 可携带一块 CPU 页或返回图内源纹理的函数，后者只在构图时执行。Pending 由唯一请求号轮询。Failed 和超时按 MaxRetries 重试，超时先通知取消。Cancelled 丢弃。注销时取消未完成请求，已提交的物理内容仍有效。调用方不可从生产回调重入修改容器。

[内存生产者](../../../src/Framework/RenderCore/Private/VirtualTexture/VirtualTextureProducer.cpp) 优先读取预切页，否则从已给定的各级图像提取。可借用调用方的 Core::TaskPool，池须活到最后一次派发完成。任务只持有不可变图像和自己的结果，Future 完成后才读结果。取消仅删除轮询记录，已经运行的计算可完成，无法写回虚拟纹理。Streaming 无外部来源时，UploadTexture 生成 Mip 后保留在内存生产者内，优先请求粗级，最多预取一个物理池的页数。之后显式 CPU 改页以覆盖页保存。外部生产者自行维护源的一致性。

[调度](../../../src/Framework/RenderCore/Private/VirtualTexture/VirtualTextureRequests.cpp) 用完整页面 ID 合并请求。命中刷新访问帧，缺页从 Requested 经 Loading 或同步生产到 Ready。分数含固定级加分、层级、上限各 1024 的纹理和请求优先级以及每等待帧加 16 的老化项。同分按虚拟地址排序，N 项排序约 O(N log N)。每帧限制新请求数和同时等待数。满队列时区域请求可部分入队并返回 false，重复提交可补齐。指定 Mip 或区域的主动请求也用于预取。无可用槽时保留 Ready 内容。提交时状态为 Uploading，图执行后为 Resident，GPU 完成另看 Fence。

空闲栈用尽时逐槽选择最久未访问的可淘汰页，跳过固定页、显式锁、上传中及保护期内的页。一个新槽至多扫描 P 个物理页。解除映射后若仍在使用则进入 Evicting，完成才回到 Unmapped。InvalidatePage 可强制撤销并重新请求，EvictPage 拒绝锁页和固定页。无生产者的失效页等待调用方补传。失败达到上限后保留 Failed，显式重新请求可重试。逻辑释放取消未完成任务、删除待传页、解除映射并清除来源，再交还地址。

## 着色器绑定与过滤

[采样参数](../../../src/Framework/RenderCore/PublicHeader/VirtualTexture/VirtualTextureShader.h) 通过 SHADER_PARAMETER_STRUCT_REFERENCE 嵌入调用方的参数结构体。使用 GetBinding 创建两个按字寻址的 SRV、只读物理纹理、线性采样器和尺寸常量。调用方须在同一实例对应的绑定下传 `uint2(Index, Generation)`，跨实例校验由 CPU 完成。着色器仅校验槽、代次和范围。无需为每张逻辑图分配一套描述符。

[公共寻址](../../../shaders/virtualtexture/VirtualTextureAddress.sf) 用原始 UV 导数乘逻辑宽高，取两条导数长度的较大值，取以 2 为底的对数并限制到逻辑级范围，再处理寻址模式。每个候选级使用真实宽高计算像素位置。缺页最多检查 32 级，找不到或句柄失效时[采样函数](../../../shaders/virtualtexture/VirtualTextureSampling.sf)返回零。点采样按整数坐标 Load，双线性用图集第 0 级 SampleLevel，三线性对相邻两个逻辑级分别寻址再插值。Compute 使用显式级别或 SampleGrad，隐式导数入口只用于像素阶段。零边框时夹紧至本页像素中心，可防串页但不能跨页连续过滤。双线性建议至少 1 像素边框，不提供高阶各向异性保证。

例如 4096×4096、TileSize=128、BorderSize=4 时，S=136，前两级各 1024、256 页。UV=(0.3125, 0.15625) 在第 1 级对应 (640,320)，页 (5,2)，线性地址为 BaseOffset + 1024 + 2×16 + 5，局部坐标 (0,64)。假设 2048² 图集的槽号为 17，每行 15 槽，物理坐标为 (2×136+4, 136+4+64)=(276,204)，除以 2048 得图集 UV。若回退第 2 级，逻辑像素变为 (320,160)，页 (2,1)，局部坐标 (64,32)。

### GPU 纹理直接导入驻留页

[ImportResidentTexture](../../../src/Framework/RenderCore/Private/VirtualTexture/VirtualTextureImport.cpp) 服务于[按用途共享的材质图集](05-assets-materials-and-instance-data.md#按用途共享材质纹理)。初始化时开启 bAllowResidentImport，为 RGBA8 UNorm 物理图集增加 UAV 用途，至少保留一像素边框。调用方保证输入是可通过 float4 读取的单采样 2D SRV，源和目标存活至执行结束。在构图线程申请 Resident 逻辑区间，收集已到期的物理页，再按槽号查找足够长的连续段。空间不足时归还句柄。MapPage 同步更新 CPU 页表、反向映射和固定标记。扫描为 O(物理页数)，各级写入为 O(导入页数 × 含边框页边长²)。

每个已有 Mip 加一次 VT.ImportResident。源与目标按实际资源身份注册，目标还使用 VT 的 Owner，避免同名资源命中 RDG 名称缓存。[导入 Shader](../../../shaders/virtualtexture/VirtualTextureImportCS.sf) 每线程写一个物理像素。对页内坐标减去边框，加上页的逻辑起点，再按当前 Mip 宽高取正余数，处理首尾环绕、非整页和 1×1 尾级。纹理读取沿用源视图的颜色解码，写入线性 UNorm。sRGB 暗部可能受二次量化影响。

该入口在当前图直接安排整个驻留区间，不消耗流送队列预算。CPU 状态在命令录制时从 Uploading 变成 Resident，完成点仍看 Fence。未录制就丢弃的图由材质表在下次构图前撤销分配。跨图访问沿用 Order 的队列依赖，图内读写由 SRV/UAV 声明排序。图集的首槽和各级偏移可直接算出采样地址，BindResidentTexture 路径无需 Submit 发布 GPU 页表，也不参与反馈。只在区间保持固定时使用该地址，释放后不能缓存复用。常规非连续流送仍须按下文 Submit、EndFrame 的顺序提交。

## 反馈与异步读回

[反馈函数](../../../shaders/virtualtexture/VirtualTextureFeedback.sf) 独立包含读写参数，按帧轮转采样格相位，降采样因子为 D 时每 D×D 像素最多选一个位置。用虚拟地址位图和原子或压制同页重复写，避免热点页耗尽列表。头两个字为唯一数和溢出数，后接 ceil(MaxVirtualPages/32) 个位图字。每条记录为 6 个字，依次记录槽索引、代次、级别、页 X、页 Y、物理槽号。缺页时末字为 0xffffffff，另记录实际采到的父级槽。超容量只计数，不越界。三线性调用 VirtualTextureWriteFeedbackLevel 记录两级。

[反馈管理](../../../src/Framework/RenderCore/Private/VirtualTexture/VirtualTextureFeedback.cpp) 使用三个持久缓冲轮转，每轮只清头部和位图。BeginFeedback 在采样前登记清理，写入端声明 UAV，EndFeedback 在采样之后登记 TransferSrc 和 RHI 暂存读回。EndFrame 取回提交 Fence。后续 Submit 自动处理已完成的记录，也可显式调用 ProcessCompletedFeedback。全部忙时 BeginFeedback 返回 false，调用方应选择无反馈采样。命中刷新 LRU 前核对当前物理槽和更新时间，缺页通过原请求接口合并。回收未读映射时只等待相关 Fence。

## 调用时序与资源所有权

```mermaid
flowchart LR
  A[上层调用方] --> V[VirtualTexture]
  V --> H[VirtualTextureAllocator 地址与代次]
  V --> P[共享生产者]
  P --> U[切页或图内生产]
  V --> S[物理槽和回收队列]
  U --> T[物理图集]
  S --> B[页表与描述缓冲]
  T --> R[调用方采样]
  B --> R
  R --> F[可选反馈环]
  F --> Q[后续帧请求]
  Q --> P
```

在渲染线程初始化、变更分配、构图和释放。其他线程沿用 [RenderThread](01-task-and-render-threads.md) 派发，不能并发修改实例。下面示例省略错误日志，image 是调用者持有的二维图像。纹理对象须跨帧保留。

```cpp
using namespace RenderCore;
VirtualTexture texture;
VirtualTextureDesc desc;
desc.PixelFormat = image.PixelFormat;
if (!texture.Initialize(desc))
{
    return;
}
VirtualTextureAllocationDesc logical{image.Width, image.Height};
logical.ResidencyMode = VirtualTextureResidencyMode::Resident;
logical.AddressMode = VirtualTextureAddressMode::Repeat;
auto id = texture.Allocate(logical);
if (!id.IsValid() || !texture.UploadTexture(id, {image}))
{
    texture.Release();
    return;
}
RenderGraphBuilder graph;
auto resources = texture.Submit(graph);
auto sampling = texture.GetBinding(graph, resources);
// 在这里登记采样 Pass，将 sampling 和 {id.Index, id.Generation} 传给着色器。
graph.Execute();
texture.EndFrame();
```

需要反馈时初始化前启用 bEnableFeedback，在 Submit 后调用 BeginFeedback，采样 Pass 之后调用 EndFeedback。提交的图必须执行，不能在构图与 Execute 之间释放纹理或丢弃图。EndFrame 释放本图绑定，允许后续变更。常驻上传可跨帧，按 ResidentPageCount 判断完整性。销毁前终止新请求，取消生产者任务并释放未消费读回，RHI 资源随实例退引用并沿用后端延迟删除。先销毁虚拟纹理再关闭 RHI。Release 可重复调用。

图内上传与拷贝在图形队列更新物理图集，通过显式依赖令页表更新跟在内容之后，采样方的 SRV 声明连接两者。RDG 的跨队列时间线在每张图内维护。跨图出现尚未完成的计算读取与图形写入，或上张图的传输写入可能由计算队列读取时，OrderPreviousAccess 用 RHIWaitInfo 在目标队列建立执行顺序。无全设备等待。物理槽回收按整张图集的最近访问值保守判断，可能推迟重载。

## 统计和成本

以物理宽 W、高 H、每像素 B 字节、最大虚拟页数 V、逻辑槽数 L、反馈容量 C 计，图集为 W×H×B 字节，页表 8V，描述表 32L，启用反馈时三个缓冲共 12×(2+ceil(V/32)+6C) 字节。上述均为载荷大小，不含后端对齐、读回暂存和描述符。UploadMemory 为尚在 CPU 上传队列的页数据，不含生产者持有的原图。Frame 字段为本轮 Submit，反馈按 CPU 消费时刻统计。命中率为本轮已命中访问数除以有效请求和访问总数，重复缺页也计入分母。Total 字段、FeedbackCount、FeedbackOverflowCount、FailedRequestCount 自初始化起累计。DeferredUploads 累计每轮未提交的 CPU 页数，同一页可重复计数。

## 验证与边界

2026-12-16 至 17，Windows x64 Debug 编译 Tests。先运行上述 CPU 测试，再运行 `Tests.exe -test=VirtualTextureGPUTest -rhi=Vulkan`，另将后端替换为 OpenGL、DirectX12。三个后端均通过并正常退出。调试阶段发现生成头重复声明结构体，独立测试的输出元素改用单独类型后重新编译通过。GPU 验证通过读回判断，不依赖窗口。

- 17×9 输入的相邻边框、变化区域、两个逻辑级、图内拷贝与生产者提供的图外源均核对像素。双线性、点采样、显式梯度和半级插值的红通道分别为 90、96、32、61，失效代次为零。
- 两槽池测试固定尾级、锁、淘汰、恢复修改、请求优先级、超时重试、取消与异步返回。反馈测试包含重复写、容量溢出、旧代次和缺页驱动加载。最后 64 帧固定种子随机分配、释放、淘汰与重复上传，在每帧最多 2 页、800 字节预算下验证一致性和累计量。
- 测试中的同步等待用于核对读回。尚未测量生产场景吞吐、连续相机移动或全部格式组合。没有离线分块、硬件稀疏纹理和查看器。压缩格式扩展条件见[优化记录](../../dev/optimize/优化点-2026-12-16.md)。
