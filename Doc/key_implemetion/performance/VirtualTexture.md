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
