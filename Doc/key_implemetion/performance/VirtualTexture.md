# 软件虚拟纹理

## 入口和虚拟地址

[VirtualTexture](../../../src/Framework/RenderCore/PublicHeader/VirtualTexture/VirtualTexture.h) 由上层显式创建，每个实例管理自己的逻辑纹理，不区分材质用途。依赖方向见 [RenderCore 架构](../../architecture/render/rendercore.md#63-软件虚拟纹理)。[描述与句柄](../../../src/Framework/RenderCore/PublicHeader/VirtualTexture/VirtualTextureTypes.h) 中的 Owner 区分本进程的实例和初始化周期，Index 选择槽，Generation 区分同一槽的历次分配。无效句柄用空值表示，页面 ID 再加上层级和二维页坐标。

[VirtualTextureAllocator](../../../src/Framework/RenderCore/Private/VirtualTexture/VirtualTextureAllocator.cpp) 可脱离图形设备使用。MipCount 为零表示直到 1×1 的完整链。第 i 级的宽高分别右移 i 位并至少为 1，每轴页数为 `1 + (尺寸 - 1) / TileSize` 向下取整。用 64 位校验页数乘积，累加之前先检查余量。每级 Offset 等于所有更精细层的页数之和。线性页地址为 `BaseOffset + Offset + PageY × PagesX + PageX`。地址越界返回 UINT32_MAX。

分配按地址从小到大取首个足够的连续区间，剩余部分重新入表。空闲总量足够时仍可能因碎片失败。回收按起点定位左右邻居并合并。若有 F 个空闲区间、M 级纹理，分配为 O(F + M)，回收查找为 O(log F)，页寻址为 O(1)。Validate 合并空闲段与已分配段，检查它们恰好覆盖地址空间。

[VirtualTextureTest](../../../src/Tests/VirtualTextureTest.cpp) 用 257×129、128 像素页验证首级 3×2 页、其余 8 级各 1 页，另覆盖不同实例、代次、整段回收和 5000 次随机操作。运行 `Tests.exe -test=VirtualTextureTest`，此项不初始化 RHI。
