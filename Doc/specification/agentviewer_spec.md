# AgentViewer

## 本地对话

在 Editor 的 View 工具栏点击 Agent Viewer。右侧 Inspector 显示 AgentViewer 标签，选中场景节点时可在同一区域切换到 Node Properties。关闭 AgentViewer 标签保留本次 Editor 运行中的会话；退出 Editor 后会话释放。

Ollama 由用户在引擎外运行。默认地址为 `http://127.0.0.1:11434`。点击 Connect 查看模型列表，选择模型后发送消息。Enter 发送，Shift+Enter 换行。Stop 停止本次请求，New chat 清空会话和输入框，Clear chat 保留输入中的草稿。模型设置在发送时快照，Thinking 选项依赖服务报告的模型能力，模型独立返回的 thinking 字段折叠显示。

模型在实际推理时由服务加载。Model status 查询当前状态，Keep alive 控制后续推理的驻留时间，Unload model 请求释放所选模型，并依据服务返回的进程列表更新结果。[通信实现](../key_implemetion/performance/22-agent-viewer.md)

## 查阅 Script 绑定

展开 **Script bindings** 即可离线查阅各组的用途、约束、示例和成员签名。Scene 和 Light 下带 Tool 的条目展示宿主操作及其 JSON 参数。Python 示例供开发者使用，模型只能通过注册工具发送结构化参数，不能提交脚本源码。[Script 描述接口](script_spec.md#查询绑定及合法调用方式)

## 工具调用

选择声明 `tools` 能力的模型后可勾选 Enable tools。此选项默认关闭。模型返回工具调用后，可在对应的 Assistant 消息中展开记录，查看实际参数、状态及结果。Stop 阻止后续执行，已经完成的场景操作保留其结果。

场景工具需要先打开或创建工程。可发送“在原点添加一个球体，并在球体上方 2 米处添加白色点光源”。成功后对象出现在场景树中，可通过 Node Properties 查看并用 Project → Save 保存。打开、关闭或另存为另一工程会取消旧请求，清空发送给模型的上下文，保留 Inspector 中已有的对话供查看。

| 工具 | 行为 |
| --- | --- |
| DescribeBinding | 用 Binding 查询分组、规则、成员名及可用操作示例。可附加 Member 查询完整签名，例如 Object 组的 Object.set_position。 |
| GetSceneInfo | 查询工程目录名、节点、网格及光源数量。基础形状计数只包含仍具有 `builtin://shape/` 来源的活跃资产，快照还原的网格计入网格数。 |
| GetSupportedShapeTypes | 列出 Cube、Sphere、Plane、Cylinder。 |
| GetSupportedLightTypes | 列出 DirectionalLight、PointLight、SpotLight、SkyLight 及各类型可用参数。 |
| AddShape | 创建一个基础网格，返回节点 ID、名称和实际位置、旋转、缩放。 |
| AddLight | 创建一个光源，返回节点 ID、名称和实际可用属性。 |
| AddSceneObjects | 在同一批中创建指定数量的基础形状和光源，支持随机类型、随机位置和固定属性。返回成功数、失败数、取消数及已创建节点的 ID。 |

例如可以发送「在 X、Z 各 -10 到 10 米、Y 为 0 的区域随机添加 20 个基础形状，再在 Y 为 3 米的平面随机添加 6 盏点光源，关闭点光源阴影」。批量工具通过 `Items` 指定多组类型和数量，每项可带名称、变换或灯光属性。`Type` 可指定具体类型，也可使用 `ShapeType` 或 `LightType` 指定具体形状或光源。选择 `RandomShape`、`RandomLight` 或 `Random` 时，可用 `Choices` 限定候选类型。需要重现随机结果时可指定 `Seed`。

每个工具请求最多 128 个对象，每次 Tick 最多处理 16 个。每组成功的节点一起出现在场景树，Stop 在两组之间生效。可用多批处理更多对象。随机位置可指定 `PositionMin` 和 `PositionMax`，同一轴的两个值相同表示固定该轴。随机类型或同一组的多个对象在省略位置时默认散布。也可用 `RandomPosition=true` 为单个对象启用默认散布范围，`RandomPosition=false` 则关闭默认散布。需要全部对象放在同一点时显式设置 `Position`。默认 X、Z 在原点前后各 5 米内取样，形状 Y 为 0，灯光 Y 为 1 到 5 米。默认随机池包含四种基础形状及点光、聚光和方向光，天空光可显式指定。运行过程中个别对象失败时继续处理其余对象。Stop 会保留已创建的节点，并取消该批尚未执行的节点。

位置以米计，世界 +X 向右、+Y 向上、+Z 为前视观察侧。Euler 旋转使用度，矩阵顺序为 Rz·Ry·Rx。Spot 和 Directional 的变换后局部 +X 是照射方向。灯光颜色参数使用线性 RGB，强度沿用 Engine 的光照倍率。点光不接收旋转，Spot 的内外半角以度传入，Directional 的位置只改变示意图标，Sky 无变换或光照参数且每个场景最多一个。

工具收到省略的属性时沿用场景右键菜单的默认值和默认材质。模型有时会补写用户未提供的参数，以展开的工具结果及节点属性为准。Windows Vulkan Editor 使用 Ollama 0.6.5 和 `qwen2.5:3b`、`qwen2.5:7b` 验证。 [验证与数据流](../key_implemetion/performance/22-agent-viewer.md)
