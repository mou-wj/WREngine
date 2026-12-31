# Engine 模块架构说明

## 1. 模块定位

`Engine` 模块是整个项目中的核心运行时层，负责承载场景管理、视口管理、资源管理、摄像机和渲染相关的基础能力。它并不是单一类，而是由多个相互协作的抽象层和具体实现共同组成的模块体系。

从源码结构看，`src/Framework/Engine` 主要分为两部分：

- `PublicHeader/`：定义对外接口和核心类型
- `Private/`：实现模块注册、引擎实例和具体逻辑

对应的关键文件包括：

- `Engine.h`：定义抽象 `Engine` 基类
- `EngineModule.h`：定义模块入口，继承自 `Core::Module`
- `IEngine.h / IEngine.cpp`：具体引擎实例实现
- `SceneComponent.h` / `PrimitiveComponent.h` / `StaticMeshComponent.h`：场景和渲染对象层
- `Viewport.h` / `ViewportClient.h` / `SceneViewport.h`：视口与渲染窗口层
- `SceneInterface.h`：场景接口，连接游戏线程和渲染线程
- `Camera.h`：摄像机逻辑
- `AssetManager.h`：资产管理

---

## 2. 模块入口：`EngineModule`

`EngineModule` 是 `Engine` 模块的入口类，继承自 `Core::Module`：

```cpp
class ENGINE_API EngineModule : public Core::Module
```

它主要负责：

1. 模块注册：通过 `IMPLEMENT_SIMPLE_MODULE(EngineModule, "Engine")` 注册到 `Core::ModuleManager`
2. 启动时创建 `IEngine` 实例，并调用 `Init()`
3. 关闭时调用 `Shutdown()` 并释放相关资源

启动逻辑在 `EngineModule.cpp` 中：

```cpp
void EngineModule::StartupModule()
{
    EngineObj = std::make_unique<IEngine>();
    EngineObj->Init();
    RenderCore::StartRenderThread();
    RenderCore::ExecuteSync("Initialize engine render resources", [] { GDistanceFieldMgr.Initialize(); });
    m_bLoaded = true;
}
```

模块管理器在 RHI 后端之后启动 Engine。Engine 持有渲染线程的运行期，使 Renderer 和应用能在此期间初始化并释放资源。关闭时 Engine 停止后台加载，在渲染线程释放运行时资产、环境纹理与距离场图集，再排空并停止该线程。 [线程时序](../key_implemetion/performance/01-task-and-render-threads.md)

---

## 3. 抽象引擎接口：`Engine` 与 `IEngine`

### 3.1 基类 `Engine`

`Engine.h` 中定义了抽象接口：

```cpp
class ENGINE_API Engine
{
public:
    virtual void Init() = 0;
    virtual void Tick(float deltaTime) = 0;
    virtual void Shutdown() = 0;
};
```

它定义了引擎的统一生命周期接口：

- `Init()`：模块初始化
- `Tick(float deltaTime)`：每帧更新
- `Shutdown()`：退出清理

这是整个引擎模块的顶层抽象，可以视为“引擎运行时协议”。

### 3.2 派生实现 `IEngine`

`IEngine` 继承自 `Engine`：

```cpp
class ENGINE_API IEngine : public Engine
```

`IEngine::Tick()` 是当前项目中引擎帧更新的实际入口，`Loop::Run()` 中直接调用：

```cpp
Engine::GetEngineInstance()->Tick(deltaTime);
```

因此，`IEngine` 是当前实现版本的具体引擎对象，承担了运行时的帧调度和逻辑更新入口。

---

## 4. 引擎内部的核心派生关系

### 4.1 场景对象体系

整个场景系统的核心继承链如下：

```text
SceneComponent
    └── Camera

SceneComponent
    └── PrimitiveComponent
            └── StaticMeshComponent
```

#### `SceneComponent`

`SceneComponent` 是场景节点的基础类型，提供：

- 组件挂接关系：`AttachTo()` / `Detach()`
- 管理局部和世界位置、旋转与缩放。保持世界变换的挂接先验证候选局部变换，无法用 TRS 表示时保留原层级。见[变换约定](../key_implemetion/algorithm/03-transforms-frustum-and-depth.md#trs父子层级和角度单位)。
- 场景归属：`SetSceneOwner()` / `GetSceneOwner()`
- 变换更新：`OnTransformChanged()`、`MarkTransformDirty()`
- 本地 `Visible` 状态；网格用它控制绘制，光源用它控制范围/方向示意
- `DescribeProperties()`：提供 UI 无关的类型化属性描述，派生组件扩展描述而不定义界面

它是最底层的场景对象基类，用于表达节点树结构。

[ComponentProperty.h](../../src/Framework/Engine/PublicHeader/ComponentProperty.h) 定义属性 ID、标签、分组、类型、范围、只读标记、读写回调和变换语义。布尔、数值、三维向量、颜色和文本共用值类型；SceneComponent 提供状态及局部变换，StaticMeshComponent 添加只读网格信息，LightComponent 继承公共描述并筛选有意义的变换、添加光源参数。NodeEditor 按描述生成控件，Engine 不引用 ImGui 或 Editor。扩展示例、借用和校验边界见 [组件属性实现](../key_implemetion/performance/08-ui-rendering-and-window-lifetime.md#组件属性参数与通用编辑界面)。

网格只有 Visible，没有 Enabled。Enabled 仅由 LightComponent 定义，控制光照、阴影及天空 IBL；光源的 Visible 独立控制范围/箭头示意及其几何拾取，不影响照明，禁用照明也不隐藏范围。天空光没有范围，属性面板只提供 Enabled。对象仍在场景中，树选择、光源图标和变换编辑不受这两个开关限制；状态不自动传播到子节点。静态全局距离场的旧块动态失效另有既有限制，见实现专题。

#### `Camera`

`Camera` 继承自 `SceneComponent`，属于视角与投影控制类。它负责：

- 视点位置、目标、上向量
- 透视/正交投影设置
- view/projection/view-projection matrix 计算
- WVP 矩阵和坐标变换

这意味着 `Camera` 本质上是一种“带有投影和观察逻辑的场景组件”。

#### `PrimitiveComponent`

`PrimitiveComponent` 也继承自 `SceneComponent`，用于表示可渲染对象的通用描述：

- 自身有 `_localTransform` / `_worldTransform`
- 具备 `Bounds` 与可见性标志
- 承担场景注册和 SceneProxy 创建流程
- 提供 `CreateSceneProxy()`、`UpdateTransform()` 等接口

它是渲染对象的游戏线程描述层，不直接持有 GPU 资源；真正的渲染数据由 `PrimitiveSceneProxy` 承担。

#### `StaticMeshComponent`

`StaticMeshComponent` 继承自 `PrimitiveComponent`，是可渲染静态网格的具体实现：

- 持有 `StaticMesh* m_Mesh`
- 支持材质覆盖：`SetMaterial()`
- 支持 LOD 控制：`SetForcedLOD()`
- 实现 `CreateSceneProxy()` 与 `GetBounds()`

这体现了引擎中“通用渲染组件 -> 特定渲染组件”的继承扩展方式。

---

### 4.2 SceneProxy 渲染快照体系

与 `PrimitiveComponent` 对应，项目中还存在一条 `SceneProxy` 的派生体系：

```text
PrimitiveSceneProxy
    └── StaticMeshProxy
```

#### `PrimitiveSceneProxy`

`PrimitiveSceneProxy` 是渲染线程侧的快照对象，负责存储渲染所需的结构化数据：

- `_primitiveId`
- `_proxyBounds`
- `_localToWorld` / `_worldToLocal`
- `_bVisible` / `_bCastShadow` / `_bOpaque`
- 需要渲染时的统一参数等

它提供了 `IsVisible()`、`CastsShadow()`、`IsOpaque()` 等接口，说明它是渲染线程的抽象视图。

#### `StaticMeshProxy`

`StaticMeshProxy` 继承自 `PrimitiveSceneProxy`，用于表示静态网格的渲染快照：

```cpp
class ENGINE_API StaticMeshProxy : public PrimitiveSceneProxy
```

它重写了：

- `HasStaticGeometry()`
- `IsDynamic()`

并且持有 `StaticMeshComponent*` 作为对应资源关联。

这套设计体现了典型的 GameThread / RenderThread 分层：

- `PrimitiveComponent`：游戏线程中的组件描述
- `PrimitiveSceneProxy`：渲染线程中的一份快照数据

两个层次之间通过显式的代理对象来解耦。

---

### 4.3 视口系统

视口层的继承关系如下：

```text
RenderTarget
    └── Viewport
            └── SceneViewport

ViewportClient : public SlateCore::EventHandler
```

#### `RenderTarget`

`RenderTarget` 定义了渲染目标接口：

```cpp
virtual RenderCore::RenderTexture* GetRenderTarget() = 0;
```

它是所有视口/渲染目标的基础契约。

#### `Viewport`

`Viewport` 继承自 `RenderTarget`，定义统一视口接口：

- `Draw()`
- `GetWidth()`
- `GetHeight()`

它的职责是封装窗口中的渲染视口逻辑。

#### `SceneViewport`

`SceneViewport` 继承自：

```cpp
class SceneViewport final : public Viewport, public SlateCore::SlateViewport
```

这说明它同时具备：

- 引擎视口能力（`Viewport`）
- Slate UI 窗口能力（`SlateCore::SlateViewport`）

它可以直接处理窗口尺寸、输入事件和渲染目标绑定，是整个引擎渲染输出的核心窗口对象。

#### `ViewportClient`

`ViewportClient` 继承自 `SlateCore::EventHandler`，表示它是一个事件处理器：

```cpp
class ENGINE_API ViewportClient : public SlateCore::EventHandler
```

它负责：

- `Draw(Viewport* InViewport)`
- `OnViewportResized()`
- `Tick(float DeltaTime)`

它与 `SceneViewport` 之间是典型的“客户端/视口控制器”关系。

---

### 4.4 SceneView 的扩展绘制

[SceneView.h](../../src/Framework/Engine/PublicHeader/SceneView.h) 在同一文件定义 `SceneViewDrawExtension`，只保存 `Callback`。回调参数为 `RenderCore::RenderGraphBuilder&`、`const SceneView&`、场景颜色和深度的 `RenderGraphTextureRef`。`SceneView::DrawExtensions` 按值保存扩展列表；上层在提交视图前填入，复制/移动视图时列表和函数对象一起复制/移动，默认列表为空。

Renderer 在所有主体场景 Pass 构建完成后，按视图顺序和各自列表顺序调用非空回调，然后执行同一个渲染图。回调负责添加 Pass，实际绘制发生在图执行阶段；相机矩阵和 Viewport 来自传入的当前视图。该入口用于在现有场景附件上追加绘制，不负责 Gizmo 交互或替换主颜色资源，也不让 Renderer 依赖 Editor/ImGui。

Builder 和附件是本次图的借用对象，不允许跨图保存。捕获到函数对象的业务指针仍由上层保证有效，Pass 应使用本帧稳定数据并声明资源访问；具体调用链、录制线程与 CPU/GPU 生命周期见 [RDG 核心实现](../key_implemetion/performance/03-rdg-execution-and-state.md)。

## 5. 场景交互接口：`SceneInterface`

`SceneInterface` 不是具体类，而是一个抽象接口，用于连接游戏线程与渲染线程之间的场景数据流：

```cpp
class ENGINE_API SceneInterface {
public:
    void AddPrimitive(PrimitiveComponent* component);
    void RemovePrimitive(PrimitiveComponent* component);
    void AddLight(LightComponent* component);
    void RemoveLight(LightComponent* component);
    size_t AddObjects(std::span<SceneComponent* const> components);
    size_t RemoveObjects(std::span<SceneComponent* const> components);
    SceneDelegates& GetDelegates();
    virtual void FlushPendingUpdates() = 0;
    virtual void NotifyComponentChanged(SceneComponent* Component) = 0;
};
```

它的价值在于：

- 游戏线程负责组件更新
- 渲染线程负责读取相应的 `SceneProxy`
- 通过 `SceneInterface` 统一触发场景变更、更新和同步

从设计上看，它起到了“场景管理协议”的作用，属于引擎模块的中间枢纽。

### 场景登记与数据变化通知

[SceneInterface](../../src/Framework/Engine/Private/SceneInterface.cpp) 维护每个场景自己的组件登记 ID 和非拥有引用。组件由调用者持有。单个与批量入口在登记成功后通知订阅者，渲染代理创建和移除仍由 [Renderer 的 Scene](../../src/Framework/Renderer/Private/Scene.cpp) 提交原有命令。登记完成不表示 GPU 已完成工作。对象属性事件集中在场景上，材质与资产驻留变化分别由 MaterialInterface 和 AssetManager 发出。线程、批量和生命周期见 [Delegate](../key_implemetion/performance/Delegate.md)。

### SceneSetting 场景提示设置

[SceneInterface.h](../../src/Framework/Engine/PublicHeader/SceneInterface.h) 同时定义 SceneSetting，并由每个 SceneInterface 实例按值保存，通过 GetSceneSetting 的可变/const 引用访问。bDrawLand、bDrawGrid 和 bDrawLightHints 默认均为 false，普通应用不会自动出现编辑提示。LightHintTarget 是可空、非拥有的 LightComponent 引用；开启光源提示且目标非空才绘制该目标，没有“空目标表示全部光源”的隐式语义。

上层通过 LandHeight 设置地面与网格的公共高度，通过 LandBaseColor、LandRoughness 和 LandMetallic 设置实体地面的材质。Renderer 在同步渲染命令中先更新[实体地面](render/renderer.md#地面与-hintrender-场景提示)，再按需添加 HintRender Pass。光源提示位于场景主体之后、视图扩展之前，网格在所有视图扩展之后加入，作为最后的场景颜色叠加。SceneEditor 不再直接调用 Renderer，也不需要链接其 DLL。设置与 BeginRender 必须在原场景控制线程串行，不能把可变引用视为跨线程同步接口。Renderer::Scene::RemoveLight 在移除时清空匹配的目标，调用方仍须按现有约定先 Remove/Flush 再销毁组件。GPU 录制只访问已复制的绘制参数，不持有该设置或光源指针。调用时序和实际验证见 [UI 与场景生命周期](../key_implemetion/performance/08-ui-rendering-and-window-lifetime.md)。

### 场景射线查询与屏幕拾取

SceneInterface::Raycast(ray,maxDistance,outResult,filter) 不改变选择或材质，filter 为 EScenePickFilter::Meshes/Lights/All；默认 Meshes 保持原几何及材质查询。输入方向归一化，maxDistance 与结果 Distance 均为从射线近面起点计算的世界长度；失败清空结果。网格查询最后 Flush 的空间树及代理变换，光源查询注册表中可见 LightSceneProxy：现有 NotifyComponentChanged 会直接刷新光源代理参数，注册/移除仍由 Flush 消费，接口不额外强制 Flush 或等待。ScenePickResult 返回借用组件与射线命中位置；网格返回 LOD0 Section/材质槽/三角形，光源三项索引为 -1。点光按衰减球面、聚光按外角和轴向距离形成的有限圆锥、平行光按其箭头线段 0.05 米距离阈值命中；天空光无空间拾取体。网格的透明裁剪、背面剔除和 GPU 变形仍未模拟。具体公式见 [光源提示与拾取](../key_implemetion/algorithm/03-transforms-frustum-and-depth.md)。

[SceneView::MakeRay](../../src/Framework/Engine/Private/SceneView.cpp) 接收视口内部、左上原点的像素位置，使用该视图的逆 VP 和 NO/ZO 约定反投影近远点，返回单位方向和有限长度；无效坐标/矩阵返回失败。它不包含窗口坐标转换或 UI 选择规则。Editor 使用最后一次绘制保存的 SceneView，在选择导致属性栏展开和视口 resize 之前完成查询。

Renderer::Scene 在既有场景空间树上筛选射线候选，再使用代理的 LocalToWorld 求最近三角形。查询必须与场景/资产修改和 Flush 串行，返回的组件引用不跨销毁边界保存；接口不自动刷新、等待 GPU 或提供异步结果。光源图标属于 Editor 的屏幕几何命中，天空光仍通过列表选择。细节见 [射线算法](../key_implemetion/algorithm/01-ray-triangle-and-distance.md)、[空间树](../key_implemetion/algorithm/02-bvh-octree-and-scene-query.md) 与 [输入和生命周期](../key_implemetion/performance/08-ui-rendering-and-window-lifetime.md)。

---

## 6. `SceneObject`：场景对象封装层

`SceneObject` 不是派生自 `SceneComponent`，而是对 `SceneComponent` 的外部包装：

```cpp
class ENGINE_API SceneObject
```

其内部持有：

```cpp
SceneComponent* m_RootComponent = nullptr;
```

它的职责是：

- 作为一个逻辑对象，将一个根组件挂接到对象上
- 通过 `GetRootComponent<T>()` 提供类型安全访问
- 使得场景对象具有“组件树”组织方式

它是一个更高层的对象封装层，通常用于对组件树的统一管理。

---

## 7. 文件资产与运行时资源管理

`AssetManager` 负责文件定位、加载请求与元数据驻留。图片、网格和材质资产保存来源信息及 `AssetResourceKey`，由 `AssetResourceMgr` 统一提供运行时资源访问，按类型管理内部资源表。网格组件持有实际网格，并按需创建独占的材质实例。环境光的 IBL 计算产物继续由 `EnvironmentLightResourceManager` 管理。

### 7.1 文件与职责

| 文件 | 职责 |
| --- | --- |
| `Asset.h` | `IAsset`、资产共享引用、`AssetInfo` 元数据 |
| `AssetRegistry.h/.cpp` | 路径/名称元数据查询，返回快照；不持有实际资源 |
| `AssetManager.h/.cpp` | 规范化路径、类型检查、请求合并、驻留和关闭；模板只包装通用实现 |
| `AssetResourceMgr.h/.cpp` | 三类运行时资源的按 Key 登记、查找和回收 |
| `TextureAsset.h/.cpp` | 纹理文件元数据，提供 Key 和已有纹理访问入口 |
| `StaticMeshAsset.h/.cpp`、`Shape.cpp` | 网格元数据，提供 glTF 加载、基础几何创建和材质依赖构建入口 |
| `MaterialAsset.h/.cpp` | 材质元数据，提供 JSON 读取、保存及已有材质访问入口 |
| `EnvironmentLightResourceManager.h/.cpp` | 接收 TextureAsset，构建/复用非资产的环境光结果，应用到天空光并显式释放 |

为兼容原调用方，`AssetManager.h` 仍包含三种文件资产头。图形资源相关依赖位于具体实现中。环境光管理器由使用方直接包含。材质实例仍属于组件。

文件组织操作由 AssetEditor 执行。控制线程先调用 `WaitForLoads`，文件操作成功后再用 `UpdateSourcePaths` 更新路径索引及元数据。移动沿用原 Key，删除路径后已有 Key 仍可查询运行时对象。重新导入同一路径会获得新 Key。资源回收由运行时管理器在已有 GPU 完成点处理。 [文件操作](../key_implemetion/performance/05-assets-materials-and-instance-data.md#资源文件移动重命名与删除)

### 7.2 资源所有权

```text
AssetManager --驻留--> TextureAsset / StaticMeshAsset / MaterialAsset
文件资产 --运行时 Key--> AssetResourceMgr
AssetResourceMgr --按类型持有--> RenderTexture / StaticMesh / Material
StaticMeshComponent --使用引用--> StaticMesh
StaticMesh / 组件材质覆盖 --依赖元数据--> MaterialAsset
Material / MaterialInstance --纹理参数引用--> TextureAsset
StaticMeshComponent --独占拥有--> MaterialInstance（按槽位、按需创建）
MaterialInstance --使用引用--> 父 Material
EnvironmentLightResourceManager --拥有--> EnvironmentLightResource --输入引用--> TextureAsset
EnvironmentLightResource --拥有--> diffuse/specular IBL RenderTexture
SkyLightComponent --使用引用--> EnvironmentLightResource
```

环境光入口为 [EnvironmentLightResourceManager](../../src/Framework/Engine/PublicHeader/EnvironmentLightResourceManager.h)：Build(input) 按输入 TextureAsset 对象身份复用结果，GetDefaultEnvironment 生成无文件依赖的中性灰环境，ApplyEnvironment(sky,result) 绑定或用空引用解除绑定。EnvironmentLightResource 只保存输入和生成纹理，没有 IAsset、Path、Load 或文件注册语义。新建天空光使用默认环境；通用 TextureAsset 属性允许选用资源面板的输入并生成、关联，Reset 恢复默认。控制线程在场景 Remove/Flush 和原 GPU 完成点之后调用 ReleaseUnused；Engine 关闭时 Clear。初始化、引用关系、失败清理及限制见 [环境光工程实现](../key_implemetion/performance/05-assets-materials-and-instance-data.md#环境光计算产物管理)。

`StaticMesh` 和 `Material` 到来源元数据的反向引用为弱引用。组件兼容接口仍接受已登记对象的裸指针。网格组件通过 Key 取得实际网格的共享引用，同时保留供编辑及快照使用的资产元数据。独立使用者通过 `AssetResourceMgr` 的 `FindTexture`、`FindStaticMesh` 或 `FindMaterial` 取得运行时共享引用。 [生命周期与清理点](../key_implemetion/performance/05-assets-materials-and-instance-data.md#文件资产与运行时资源)

glTF 内嵌材质使用 `MaterialAsset::Create` 创建子资产，由网格保存依赖引用，不创建材质实例。子资产路径形如 `模型路径#material/索引`，当前不单独写盘或注册到全局管理器。缺失材质的 primitive 显式加载并引用默认 `MaterialAsset`，调用方不必预加载默认材质。

`StaticMeshAsset::CreateShape(EBasicMeshShape)` 复用 Shape.cpp 的几何生成器，创建独立网格、默认材质依赖及距离场，并登记运行时 Key。builtin 标识用于描述来源。工程保存实际顶点和索引，加载由 `StaticMeshAsset::Create` 登记恢复的网格。 [分配和释放条件](../key_implemetion/performance/05-assets-materials-and-instance-data.md#基础几何资产的创建入口)

虚拟几何的 CPU Build 和原 RHI 缓冲仍由 StaticMeshRenderData::VirtualGeometryData 持有。新增的 VirtualGeometryPageStorage 在 Engine 内提供派生 Page 文件的构建、压缩和独立读取，不创建 GPU 或后台线程；InitializeStreamingResources 为同一资源创建有限物理槽，原 InitializeResources 保留全量上传行为。GPU 驻留与请求调度属于 Renderer 的显式 Cache，未加入 AssetManager 或工程保存格式，职责与调用约定见 [虚拟几何流送](../key_implemetion/performance/11-virtual-geometry-streaming.md)。

### 工程对象持久化

[ProjectArchive](../../src/Framework/Engine/PublicHeader/ProjectArchive.h) 位于现有 Engine 模块，提供 Save/Load；ProjectNode 保存组件所有者、名称及节点 ID，ProjectSnapshot 保存节点集合与工程资产内容。SceneComponent 的父关系和局部属性按值保存，资产引用转换为工程内部编号。几何写入 .geoms，纹理基础层像素写入 .texs，加载重建普通 Mip；材质参数写入场景 JSON，恢复不依赖导入源文件。天空光只持久化环境输入 TextureAsset 的基础层，加载后由 EnvironmentLightResourceManager 构建并应用运行时结果；IBL 不进入工程资产表。Editor 负责交互及工程路径，SceneEditor 负责组件注册与旧场景替换，Engine 不依赖这些界面模块。文件格式、逐代发布、GPU 读回状态和异常路径见 [工程快照实现](../key_implemetion/performance/10-project-snapshots.md)。

### 7.3 网格材质编辑

有效材质按以下优先级选择：组件该槽位的材质实例、组件材质资产覆盖、网格默认材质资产。

```cpp
// 默认共享网格的材质，不创建实例。
component.SetStaticMesh(meshAsset->GetMesh());

// 首次编辑创建组件独占实例；后续编辑复用它。
component.SetMaterialParameterValue<
    Engine::EMaterialParameterSemantic::Roughness, Engine::FScalarType>(
        0, "Roughness", 0.8f);

// 丢弃该槽位的实例，恢复共享材质。
component.ResetMaterialInstance(0);
```

实例保存参数覆盖和父材质的共享引用，并保留父资产元数据供编辑和保存。父材质版本变化后重建有效参数，保留实例自己的覆盖。参数内部键区分名称、语义和类型，允许同名颜色值与纹理参数共存。材质 JSON 接受旧 `parameters` 和现有分组格式 `scalarParameters/vectorParameters/textureParameters`，常用名称统一映射到渲染侧的 `BaseColor/Roughness/Metallic/Normal`。

`StaticMeshDrawBuild` 从组件 `GetMaterial` 取有效材质，使运行时实例参与实际绘制。编辑器以后应调用组件编辑接口；直接修改 `MaterialAsset::GetMaterial()` 会修改共享母材质，不代表只编辑选中的网格。

DefaultWhite 显式使用金属度 0.8、粗糙度 0.2，保留重构前实际使用的渲染外观。接通新的文件参数解析时，需要迁移原先回退参数的实际效果，不能默认认为修正解析就保持了视觉行为。

当前没有新增选中或属性面板 UI。材质数据已提供统一参数定义、运行时类型编辑、覆盖恢复及保存接口；纹理参数持有 TextureAsset 引用，批次持有不可变材质快照，Renderer 不再回读业务材质状态。材质编辑和快照发布仍须与帧构建串行，StaticMeshProxy 的其他组件访问尚未改为任意跨线程安全。详见 [材质系统与编辑器数据接口](material.md)。

### 7.4 加载、驻留与关闭

- 路径转换为绝对路径并做词法规范化，相同路径的别名共享加载记录。当前不提供 GUID、移动重定向或完整的 Windows 路径大小写归一。
- 同一路径只允许一种资产类型，缓存命中和加载中请求均检查类型，避免错误的静态指针转换。
- 同步与异步请求复用一个加载中记录；相同线程的递归加载环明确报错。普通 `Load()` 返回 false 时保持空结果语义，抛出的异常向同步等待者传播。
- `LoadAsync` 复用 Core::TaskPool，工作线程上限为 4。未完成的同路径同类型请求合并回调，在管理器锁外逐个交付，缓存命中也走工作线程。失败回调收到空值，单个回调异常不截断其他订阅者。
- `Unload` 和 `Clear` 释放驻留引用，不强制销毁仍由组件或其他资产使用的资源。弱索引允许重新加载仍存活的资产而不创建重复对象；清理前已开始的加载不能重新填充已清理的驻留。
- `WaitForLoads` 和 `Shutdown` 由控制线程调用，不能在加载回调中调用。Engine 关闭时停止接收新请求、收束任务并清理驻留；之后仍须遵循现有场景与 RHI 的释放顺序。

文件纹理在加载方解码，网格在加载方展开几何，GPU 初始化仍经渲染线程同步提交。请求合并、依赖与关闭见[资产加载](../key_implemetion/performance/05-assets-materials-and-instance-data.md#异步清理和关闭)。启动场景继续使用同步加载。twoSided 以外的静态开关、新的材质程序、跨线程依赖环检测、重导入及派生数据缓存尚不支持。

### 7.5 验证入口

`Tests.exe -test=AssetOwnershipTest` 使用独立生成的测试材质，验证材质格式、索引、路径别名、按需实例、组件间隔离、父材质更新、清理后的保活、重复请求回调和类型错误；该测试不初始化 RHI，也不依赖场景默认材质的美术数值。

渲染回归使用 `Langcher.exe`。2026-10-22 修复默认材质的外观变化后，分别运行保留的重构前程序和当前程序，等待场景完成绘制后抓取窗口；本次场景区域像素差为 0，两次均通过 WM_CLOSE 退出 0。日志仍含既有 Shader 与退出销毁校验错误，不能记为 Vulkan Validation 全通过。根因、验证修正及证据见 [故障与修复记录](../dev/bugfix/故障与修复记录-2026-10-22.md)。

---

## 8. 引擎模块的架构分层

综合源码分析，当前 `Engine` 模块可以抽象成以下分层：

```text
[Engine 模块入口]
    EngineModule
        ↓
    Engine / IEngine
        ↓
    场景与对象层
        SceneObject
        SceneComponent
        Camera
        PrimitiveComponent
        StaticMeshComponent
        ↓
    渲染快照层
        PrimitiveSceneProxy
        StaticMeshProxy
        ↓
    视口与窗口层
        RenderTarget
        Viewport
        SceneViewport
        ViewportClient
        ↓
    资源管理层
        AssetRegistry
        AssetManager
        ↓
    场景接口层
        SceneInterface
```

可以看到，当前引擎模块的核心思路并不是“一个大类塞满所有功能”，而是采用了典型的分层设计：

- 组件层：负责逻辑对象和场景节点
- 代理层：负责渲染线程访问
- 视口层：负责窗口和渲染输出
- 资源层：负责内容加载与登记
- 模块入口层：负责生命周期管理

---

## 9. 总结

`Engine` 模块的架构特点可以概括为：

1. 以 `Core::Module` 为入口，由 `EngineModule` 注册并管理生命周期。
2. 由 `Engine` 抽象接口统一定义 `Init / Tick / Shutdown`。 
3. `IEngine` 作为具体实现，负责引擎主循环的实际运行。
4. 场景系统采用从 `SceneComponent` 到 `PrimitiveComponent` 再到 `StaticMeshComponent` 的递进继承设计。
5. 渲染侧采用 `PrimitiveSceneProxy` 到 `StaticMeshProxy` 的快照代理模式来解耦游戏线程和渲染线程。
6. 视口系统采用 `Viewport` / `ViewportClient` / `SceneViewport` 的桥接结构，实现渲染输出和输入事件控制。
7. 资源管理和场景接口为引擎的各类功能提供统一扩展入口。

因此，当前 `Engine` 模块不是简单的“单一逻辑类”，而是一个以分层对象体系和模块化生命周期为核心的中间层架构。

## 光源方向与组件旋转

[LightComponent](../../src/Framework/Engine/PublicHeader/LightComponent.h) 中的 DirectionalLightComponent 和 SpotLightComponent 使用 SceneComponent 的 +X 前向表示照射方向。SetDirection 接受非零有限世界方向，转换为局部 Euler；OnTransformChanged 则刷新方向缓存，继续由原 MarkRenderStateDirty → SceneInterface::NotifyComponentChanged 更新代理。既有 GetDirection/SetDirection 接口保留，不再维护与组件旋转互不相关的两套朝向。父变换、Euler 推导和滚转约定见 [光源与网格算法](../key_implemetion/algorithm/03-transforms-frustum-and-depth.md)。

SkyLightComponent 继续继承 SceneComponent 以复用场景归属和注册接口，变换对环境光没有作用，编辑器不提供其变换编辑。默认 Enabled 为真，关闭时清空场景 IBL 引用、开启时复用原资产。同场景天空光唯一性由 Renderer::Scene 的注册入口约束，禁用不注销，不增加 Engine 全局天空光管理器；队列、移除和替换语义见 [场景生命周期](../key_implemetion/performance/08-ui-rendering-and-window-lifetime.md)。

## 相关核心实现细节

本篇保留架构职责说明；执行时序、数学原理及源码限制见以下专题。本轮为源码整理，专题不等于运行验证通过。

- [资产并发、材质与实例数据](../key_implemetion/performance/05-assets-materials-and-instance-data.md)
- [局部/全局距离场](../key_implemetion/algorithm/04-distance-fields-and-jump-flood.md)
- [网格导入与切线空间](../key_implemetion/algorithm/08-mesh-import-and-geometry.md)
- [层级变换与视锥](../key_implemetion/algorithm/03-transforms-frustum-and-depth.md)
