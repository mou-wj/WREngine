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
