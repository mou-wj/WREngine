# Delegate 事件通知

## 按业务对象订阅

引擎没有全局活动场景。订阅者从实际操作的对象取得事件，切换实例时解除原有订阅。业务对象不依赖编辑器。公共声明位于 [Engine/PublicHeader/Delegates](../../../src/Framework/Engine/PublicHeader/Delegates)。

| 来源 | 入口与通知时机 |
| --- | --- |
| [SceneInterface](../../../src/Framework/Engine/Private/SceneInterface.cpp) | OnObjectsAdded 在组件登记后发出，OnObjectsRemoved 在索引移除后发出。两者传本次成功变更的 ID 列表。 |
| [SceneComponent](../../../src/Framework/Engine/Private/SceneComponent.cpp) | 所属场景的 OnObjectsChanged 传 ID 列表和 Name、Hierarchy、Transform、Visibility 或 Properties。重挂父节点只发布最终关系。灯光参数及网格资源变更属于 Properties。 |
| [MaterialInterface](../../../src/Framework/Engine/Private/Material.cpp) | 每个基础材质或实例在修订号改变和旧代理失效后触发 OnMaterialChanged，区分渲染状态和参数。修改基础材质不对所有实例重复发事件。 |
| [AssetManager](../../../src/Framework/Engine/Private/AssetManager.cpp) | OnAssetsChanged 按驻留变化传 Added、Removed、Moved 和路径。重复命中驻留缓存不通知。移动提供原路径和新路径。磁盘扫描及运行时资源回收与资产驻留分开。 |

## 回调与重入

[DelegateHandle](../../../src/Framework/Engine/PublicHeader/Delegates/DelegateHandle.h) 用弱引用识别一次注册。Reset 只丢弃凭证。要停止回调应调用 Remove。注销在执行中的回调后，最后一份临时强引用会保留到返回，重复注销仍返回 false。旧句柄不会匹配新注册的回调。

[MulticastDelegate](../../../src/Framework/Engine/PublicHeader/Delegates/MulticastDelegate.h) 依注册顺序保存回调，禁止复制。每轮记录开始时的数组长度，逐项按下标取得当前回调的强引用。注销或 Clear 留下空槽，外层广播退出后再压缩。嵌套广播独立确定范围，能看见外层新注册项。外层尚未调用的已注销项会被跳过。值参数每次从同一个左值复制。广播不复制整张表，空表直接返回。添加均摊 O(1)，移除和广播 O(槽数)。Event 限制只有 Owner 能广播，订阅方不持有 Clear 权限。

```cpp
auto& event = scene.GetDelegates().OnObjectsAdded;
auto handle = event.AddLambda([&dirty](Engine::SceneObjectIds ids) {
    dirty = true;
});
scene.AddObjects(components);
event.Remove(handle);
handle.Reset();
```

普通函数用 Add，成员函数用 AddRaw。捕获 this 或借用对象的监听者必须在销毁前注销，不能把凭证当成自动解绑对象。广播时保持事件源存活，回调不抛异常。回调中再次修改场景会同步进入新一轮通知，监听者需避免自身触发无限递归。ID 列表、材质引用与路径视图只在同步调用期间借用。延迟处理需复制 ID 或值，并在同一个场景用 FindObject 重新查询。之前的监听者可能已移除该 ID。

## 调用粒度和所有权

单个 AddObject、RemoveObject 和原有网格、灯光入口复用相同的登记逻辑，每次成功发送长度为 1 的列表。AddObjects、RemoveObjects 和 SetTransforms 各自收集本次成功项，空输入、全部失败和未变更的变换不通知。连续调用单个入口不会自动合批。重复注册和跨场景移除会被拒绝。单独添加第二个天空光保留原有异常行为，批量添加会跳过冲突项。普通业务失败不回滚之前的成功项。UnloadMany、Clear 及目录迁移按一次操作发送资产变化。

场景登记 ID 在同一场景单调分配，重新添加会获得新 ID，不能当作工程快照 ID。场景按 ID 保存非拥有组件指针，每个组件只需登记 ID 和名称，无需各自分配多组事件。移除通知不能用来推断渲染线程已释放组件。宿主仍须在销毁组件前调用 FlushPendingUpdates，让 [Scene](../../../src/Framework/Renderer/Private/Scene.cpp) 消费借用指针。通知不替换 NotifyComponentChanged、渲染线程和资源 Fence。

## 场景树与选择

[EditorScene::BindScene](../../../src/Editor/SceneEditor/Private/EditorScene.cpp) 为当前 SceneInterface 保存三个订阅凭证。新增、移除、改名和重挂父节点提高树版本，工程改名还同步 ProjectNode.Name 供保存。变换、可见性、灯光等属性不重建树。[属性面板](../../../src/Editor/NodeEditor/Private/EditorNodePanel.cpp) 在绘制时读取当前组件。[场景树](../../../src/Editor/SceneEditor/Private/EditorScenePanel.cpp) 仅在版本变化后遍历登记表，从根按子节点顺序展开。多次变更可合并为一次重建，普通帧仍由 ImGui 绘制已有行。

行缓存存储名称和登记 ID。选中对象按 ID 从当前场景解析，工程下标仅用于工程操作。移除当前选择时同步清除选择、编辑轴和光源提示。替换工程时先在新场景完成登记，清理旧工程节点，解除旧订阅，再绑定新场景并强制刷新。即使两边登记 ID 恰好相同，也不会沿用原选择。面板重开不重复订阅。

| 修改来源 | 数据写入与通知 |
| --- | --- |
| 编辑器 | 菜单提交创建请求，宿主在绘制前通过 EditorScene 创建并持有工程节点。场景树不手工追加行。 |
| [AgentViewer](../../../src/Editor/AgentViewer/Private/EngineTools.cpp) | 通过 Script 白名单调用宿主创建回调。一次 Tick 处理最多 16 个对象，成功项通过一次 AddObjects 登记，空组不通知。Stop 保留已登记项。 |
| [普通 Python](../../../src/Framework/Script/Private/Bindings/SceneBinding.cpp) | 工程打开时绑定当前场景。脚本节点由 Script 持有，批量创建、变换、移除分别走 AddObjects、SetTransforms、RemoveObjects。场景树可选择它们，删除由脚本执行。工程切换和关闭会解绑并使旧句柄失效。 |

[AgentViewer::SetSceneProject](../../../src/Editor/AgentViewer/Private/AgentViewer.cpp) 仅在当前场景实例改变时重新绑定，同一场景另存不会清空临时节点。普通 Python 接口仅供受信宿主使用，模型没有执行任意脚本的入口。脚本节点不加入工程快照。材质属性由面板读取，资产目录代表磁盘和工程数据，不随运行时资产驻留事件增删文件。

## 控制线程

委托本身不加锁。Engine DLL 随控制线程加载，IsInEngineThread 用该线程标识判定。组件编辑、材质编辑、订阅与注销都在该线程执行。后台资产任务保持原来的完成回调线程，登记时在已有互斥量下按操作移交路径副本，由 [IEngine::Tick](../../../src/Framework/Engine/Private/IEngine.cpp)、控制线程 WaitForLoads 或后续同步变更在锁外派发。后台操作不会直接调用界面回调，也不会按帧合并多次操作。收到历史完成通知时应重新查询当前驻留状态。

## 扩展与验证

先确定数据归属，在对应业务组声明 Event 并指定唯一发布者。让单项和批量入口复用实际写入函数，成功修改且释放业务锁后发布。验证无效输入、无变化、部分成功、重入和注销。新增属性尽量复用已有分类。

Windows x64 Debug 下构建 DelegateTests、ScriptTests、Langcher。运行 [DelegateTests](../../../src/Framework/Engine/Tests/DelegateTests.cpp) 验证回调顺序、执行中增删与清空、重入、失效凭证、场景隔离、层级属性、批量变换、材质和后台资产通知。测试场景使用真实 Engine 登记入口和无 GPU 的代理钩子，10000 盏灯批量增删各一次广播，逐个添加 10000 次广播。该测试不衡量万盏灯的渲染性能。

2026-12-19 上述检查和 Vulkan ScriptTests --scene 均报告 0 项失败。Langcher -app=Editor 提交首帧后正常关闭。真实场景日志仍有[已记录的反射深度金字塔着色器问题](../../dev/bugfix/故障与修复记录-2026-12-15.md)。未改动着色器。

[ScriptTests --scene](../../../src/Framework/Script/Tests/ScriptTests.cpp) 还核对了三网格和两盏灯分批增删、同一批变换、重复删除句柄、改名以及已移除但仍挂在父节点下的句柄失效。场景面板联测使用本地验证程序，在实际 EditorScene 上绘制 ImGui 面板并读取文本。依次检查同一工程节点只出现一行，脚本改名及挂接后顺序改变，删除选中节点后选择和编辑轴清空，Agent 创建两行后删除子树，场景切换后修改旧场景不再影响新树，面板重复创建四次监听数仍为一。均通过。工具分步取消及本机模型验证见 [AgentViewer 记录](22-agent-viewer.md#本地验证)。没有执行全界面人工点选或万节点绘制性能测试。
