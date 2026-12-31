# ImGui RHI 合成、纹理访问和窗口释放

架构：[SlateCore](../../architecture/slate/slatecore.md)、[ImGUISlate](../../architecture/slate/imguislate.md)。源码：[imgui_impl_rhi.cpp](../../../src/Framework/ImGUISlate/Private/imgui_impl_rhi.cpp)、[ImSlateRenderer.cpp](../../../src/Framework/ImGUISlate/Private/ImSlateRenderer.cpp)、[SlateRHIRenderer.cpp](../../../src/Framework/SlateRHIRenderer/Private/SlateRHIRenderer.cpp)。

## 一扇原生窗口里的合成

Widget 表示区域与事件目标，SceneViewport 渲染场景到 RenderTexture，ImGui 使用该纹理作为图像参与 GUI 绘制，WindowRenderer 统一提交到该 Window 的 swapchain。场景渲染目标不是另一个原生窗口或 OpenGL context。

ImGui 生成布局与 ImDrawData，项目后端消费绘制数据；没有拦截同名 GL 函数，也不依赖 imgui_impl_opengl3 发出 GL 命令。实际原生调用仍由当前 RHI 后端完成，OpenGL 仍须进入 context worker。

窗口线程先取得后备缓冲。渲染线程执行 `SlateRHIRenderer::SubmitDraw`，同步借用当帧 ImDrawData，更新字体资源，录制并提交合成命令，在实际提交处更新采样 Tracker。返回后窗口线程执行 Present 和窗口完成标记。CPU 等待保证本次录制及提交完成，GPU 完成仍由原 Fence 判断。 [渲染命令协议](01-task-and-render-threads.md#renderthread-的队列协议)

## 当前鼠标位置与既有按下所有权

平台消息在下一次 NewFrame 前入队，ImGuiIO::WantCaptureMouse 表示上一帧的捕获结论，不能直接用它拦截当前窗口坐标的事件。真实 ImMainWindow 诊断已复现：先悬停 GUI 使该标记为 true，再在同一批消息中移入空场景并按下右键，SceneViewport 收不到按下；新打开 popup 后也可能出现相反的漏发。

ImSlateRenderer 的三个鼠标入口继续各投递原有 IO 事件，然后做当前坐标的只读捕获查询：尊重显式捕获设置，popup/modal 阻挡场景；已有按下/本帧释放时复用最早鼠标键的 MouseDownOwned；其余情况用本地 ImGui 的 FindHoveredWindowEx 查询实际位置，NoMouse 不产生普通 GUI 命中。没有添加第二套按下状态、提前 NewFrame、轮询线程或额外资源等待，状态仍由 ImGui 原流程持有。

不能在每条事件里直接调用 UpdateHoveredWindowAndCaptureFlags：io.MouseClicked 在一帧内保持 true，该函数会按移动后的窗口重新写入按下所有权。已复现 GUI 内按下后同帧移出会丢失 MouseDownOwned，所以最终查询不修改 ImGuiIO 或上下文的捕获状态；ImMainWindow 原有的场景 capture 继续保证移出区域后的移动/释放。工程是否打开不参与判断，菜单/模态与普通视口输入按各自所有权处理。修复证据与检查见 [2026-10-28 记录](../../dev/bugfix/故障与修复记录-2026-10-28.md)。

## 顶点、索引和剪裁

后端拼接所有 CmdList 的顶点与索引，使用 uint32 索引并烘焙 vertexBase + draw.VtxOffset；绘制时 FirstIndex=indexBase+IdxOffset，避免大 draw list 溢出 16 位索引。

UI 的 DisplayPos/DisplaySize 变换为裁剪坐标；屏幕剪裁先减 DisplayPos，再乘实际 framebuffer 与 DisplaySize 的比例，floor 左上、ceil 右下，限制在 target 尺寸内。所有后端的 Scissor 传入 `(left, top, right-left, bottom-top)`。窗口 DPI、swapchain 尺寸钳制和 UI 尺寸不能假定始终相等。

UserCallback 之后恢复 pipeline、顶点绑定和投影状态；ResetRenderState callback 单独处理。回调不是允许任意库在错误线程直接调用图形 API 的通用互操作契约。

## 两类完成点

后端 frame slot 保存上传用的顶点/索引 CPU 数组和 RenderBuffer，重用该 slot 前检查其 Fence，防止覆盖上一提交仍读取的内容。

Window state 另外维护 LastSubmission：绘制提交后 Present，再提交空 completion marker，使其同时覆盖 OpenGL 这类把 Present 作为 worker 条目的后端。resize/ReleaseWindow 等待这个窗口记录的具体完成点，而非每帧 WaitIdle。

这两类记录服务于实际窗口与上传缓冲复用，不是材质 MaterialFrame，也不应扩展成无依据的全局对象保活层。

## 采样纹理在哪里更新 Fence

TexID 当前编码借用的 RenderTexture 指针，不是资产 ID。调用方必须维持 RenderTexture 有效，不能把 ID 放进 UI 后立即销毁所有者。

后端在 RenderPass 之前收集本次实际采样纹理，去重、读取 Tracker、建立读取状态和队列等待。若资源来自其他队列，先在源队列录制转换并更新该次源提交的 Tracker，再加入 graphics 等待。

WindowRenderer 提交实际 GUI draw 后，对 DrawResources.SampledTextures 写 SRV 状态和该 draw submission 的 Fence；顶点/索引缓冲也在这里更新。这些记录不能搬到未提交 GUI 访问的场景渲染器中，场景完成 Fence 也不能替代 GUI 后续采样的 Fence。

GIViewer 的预览颜色由 `GIViewerPreview` 持有。在同一 UI 线程上，标题栏关闭按钮可以在 `ImGui::Begin` 内将 `m_bOpen` 置为 `false`，同时 `Begin` 仍返回 `true`。`EditorGIViewer::Draw` 因此同时检查这两个状态，关闭帧只结束 ImGui 窗口并调用 `GIViewerPreview::Reset`，不把即将释放的颜色纹理写入本帧 `ImDrawData`。`GIViewerRenderer::Reset` 清理缓存，然后 `GIViewerPreview` 释放颜色纹理。仅在途像素回读和硬件追踪快照的释放需要 Viewer 单独核对完成点，见 [预览资源时序](13-screen-probe-gather.md)。源码与复测见 [GIViewer 关闭故障记录](../../dev/bugfix/故障与修复记录-2026-11-20.md)。

## 关闭与边界

2026-10-26 增加 [ImCommonWidgets](../../../src/Framework/ImGUISlate/PublicHeader/Widgets/ImCommonWidgets.h)：ImPanelWidget 管理逻辑区域的 Begin/End；ImListWidget 保存列表展示状态并通知选择；ImPropertyControls 提供即时文本、数值、向量、颜色、布尔和枚举输入。控件没有 Engine 依赖，数据仍由调用方拥有；Text 利用 ImGui resize callback 更新调用方 std::string 的 UTF-8 缓冲。

文本由 Win32 Unicode 窗口的 WM_CHAR 以 UTF-16 code unit 进入 EventHandler::OnTextInput → ImMainWindow → ImSlateRenderer → ImGuiIO::AddInputCharacterUTF16；输入法组合窗口定位和中文字体未完成。编辑键、Ctrl+A/C/V/X/Y/Z 与修饰键另走 KeyEvent，不能把 WM_CHAR 当成键状态。平台层不依赖 ImGui。

Editor 正常帧不调用场景 Flush；实际编辑才同步更新代理/场景 GPU 缓冲。更新前使用视口纹理最终采样的 Tracker 等待具体 queue/value，保证被替换的场景缓冲此前已完成；该纹理必须由当前窗口合成访问。此成本只发生于编辑/增删，仍可能让高频拖动等待 GPU，未实现多版本动态场景更新。没有新 WaitIdle、按帧保活容器或 RDG 改造。

编辑功能现由 SceneEditor、AssetEditor、MaterialEditor、NodeEditor 四个独立 DLL 提供，EditorApplication 仅拥有/组装它们的对象。场景的上述同步与回收代码位于 SceneEditor。AssetEditor 通过宿主回调请求打开网格/赋材质/打开材质窗口；MaterialEditor 的 MaterialEditorCallbacks 查询当前选择并同步通知变更，不引用具体场景类或资产面板。NodeEditor 同步查询当前组件，修改局部 TRS 后通知场景重建代理，不持有组件。回调捕获 EditorApplication，但没有异步投递；关闭时先释放窗口提交，再销毁对话框/菜单、节点及其他面板和回调、视口及场景。此顺序保证回调的被借用目标仍有效，不引入额外资源所有权。

Editor 由应用内 EditorLayout 组织三列和底部资产区，保存可交互调整的区域比例，底部初始占可用高度的 35%。ImMainWindow::SetLayout 仅允许在初始化后、登记控件前选择布局；不需要迁移已有控件。原生窗口尺寸变化仍由既有 OnResize 等待窗口提交再更新 Widget 几何。资产面板内部为可调整宽度的文件树与资源网格，并单独预留底部操作条；这些 ImGui 子区域没有原生句柄，也不创建额外呈现环境。目录元数据与资产加载边界见 [资产实现](05-assets-materials-and-instance-data.md)。

Editor 顶部菜单预留 24 像素，下面 ribbon 不超过剩余客户区的 112 像素。EditorLayout 扣除可见的竖向分隔条和一条横向 6 像素分隔条，按偏好比例及最小尺寸计算实际几何；右侧 Node Properties 无选择时折叠，Material Editor 浮窗跳过区域布局。它在 AddWidget/原生 Resize/UpdateLayout 的布局阶段执行。Layout 借用 menu、toolbar、splitter、节点及材质面板，Window 销毁其布局后 Application 才销毁这些对象；回调只同步借用布局器，不提交后台任务。三个 splitter 最先登记，菜单/ribbon 随后，均在 SceneViewport 之前处理；材质面板仍最后登记，保留其浮动窗口和展开模态库的文件投递优先级。

EditorViewToolbar 由 SceneEditor 实现，与 EditorScene 直接同步协作；没有新增模块、上下文或原生窗口。SetViewDirection 只改变 CPU 相机状态，保持目标点/距离，不重建场景资源、不触发场景 dirty，也不新增 GPU 等待。投影矩阵仍在 EditorScene::Draw 依据真实视口尺寸创建；工程时序与 [方向数学细节](../algorithm/03-transforms-frustum-and-depth.md) 分别记录。

Win32 事件、UI NewFrame、场景构建和图形提交有不同调用顺序。ApplicationBase/Window 负责平台消息；RHI 图形测试里的长循环并不一定处理同样的消息循环，因此“窗口无响应”需要先区分未泵消息和 GPU 卡死。

SceneViewport 的区域 resize 可能触发离屏纹理重建；Window resize 可能触发 swapchain resize，二者不同。释放字体纹理、自定义 UI 纹理、frame slots 和 swapchain 时，都要核查最后真实使用者；不根据裸 TexID 推断资源所有权。

当前三后端对 BeginRenderPass 是否覆盖先前 viewport/scissor 存在差异，OpenGL 部分显示路径方向也有已记录差异。上述坐标公式是本后端的实现，不表示全引擎坐标约定已经完全一致。

验证入口：默认 Editor 或 `-app=Application` 的场景纹理与 ImGui 面板；应额外核查非零 DisplayPos、高 DPI、快速 resize、自定义纹理释放和回调恢复。2026-10-26 的运行范围见 [故障记录](../../dev/bugfix/故障与修复记录-2026-10-26.md)，不能将接口/读回检查当成全部交互通过。

## 分隔条拖动与视口纹理重建

源码：[ImSplitterWidget](../../../src/Framework/ImGUISlate/Private/Widgets/ImCommonWidgets.cpp)、[EditorLayout 与回调](../../../src/Editor/Editor/Private/EditorApplication.cpp)、[ImMainWindow::UpdateLayout](../../../src/Framework/ImGUISlate/Private/ImMainWindow.cpp)、[ImSlateRenderer::WaitForLastDraw](../../../src/Framework/ImGUISlate/Private/ImSlateRenderer.cpp)。

每条 splitter 使用独立的逻辑 ImGui 窗口，WindowMinSize 降到 1×1、Padding/Border 为零，防止 ImGui 默认最小窗口宽度把 6 像素命中区扩大到相邻面板。InvisibleButton 的稳定 Id 保持拖动 active 状态，首次激活记录当前轴坐标，之后报告相对上次坐标的增量。窗口落点和控件位置变化不会把起始鼠标移动误算成拖动。松开/失焦按 ImGui 的输入状态取消，不在业务层再建一套捕获机制；Win32 原有鼠标捕获负责跨客户区接收释放。

EditorLayout 保存偏好比例及当前实际尺寸。设可用宽度 W=窗口宽度-可见竖向 gap，L/R 为两侧实际宽度，则中间宽度 C=W-L-R；左边拖动 δ 得 L'=L+δ，右边拖动 δ 得 R'=R-δ。无选中节点时右侧 R、rightGap、右栏最小宽度都为零，视口占满右侧；最小总宽度从 660 调整为 400 像素再按客户区缩放。右栏比例仍保存，重新展开时按原比例与尺寸下限恢复。横向分隔条上移 δ<0 时底部高度 B'=B-δ。每次用相邻区的最小尺寸钳制，然后仅在值改变时更新对应比例并调用 UpdateLayout。客户区不足时按可用尺寸/下限总和统一缩小各下限；缩放窗口不会覆盖偏好比例。每次重排遍历已登记区域，为 O(n)，常规 Editor 的 n 固定且很小，不新增对象树或重复缓存。

UpdateLayout 只在本帧视口绘制前执行：

1. ImSlateRenderer 保存前一帧 SlateRenderer::Render 返回的窗口完成 marker（与 EndFrame 使用的值相同，不创建新 Fence/提交）。它覆盖前一帧 GUI 对视口纹理的采样和 Present。
2. WaitForLastDraw 只等待该 Graphics 完成值，然后调用既有 Layout / Widget::SetGeometry / SlateWidget::OnResize / SceneViewport::Resize。旧视口纹理此时不再被前一窗口提交使用。
3. 本帧随后生成场景和 UI 绘制数据，引用新纹理并按既有路径提交；Access/Fence 仍在实际提交处更新。

不能将此等待放到生成了本帧旧纹理 TexID 之后，否则即使上一帧完成，当前 CPU 绘制列表仍可能保留将失效的指针。这里也不能直接用 ReleaseWindow 替代：该接口会移除 swapchain 状态，造成内部面板拖动时反复销毁/重建主交换链。现实现保留交换链，只有实际变化时等待；普通帧、纯悬停、碰到尺寸下限均不调用该等待。没有 WaitIdle、全局资源保活列表或 RDG 修改。连续拖动仍可能受 GPU 完成速度及纹理分配成本影响，并非无阻塞多版本 resize。

光标在 ImGui 完成当前帧后，经 SlateCore 的平台接口更新。Win32 维护共享 HCURSOR，不分配自有光标纹理；HTCLIENT 的 WM_SETCURSOR 使用该形态，非客户区仍走 DefWindowProc。主动 SetCursor 先检查实际鼠标所在客户区/捕获，避免后台窗口覆盖其他应用光标。ImGui 配置要求自行绘制光标时允许使用空 HCURSOR。

定向入口为临时 out/diagnostics/editor-smoke/splitter-main.cpp：实际 Loop 和 Editor 中投递 ImGui 输入事件，检查三条边界、光标请求、连续拖动/最小尺寸/失焦、RenderTexture 尺寸及渲染像素。它不是 OS 桌面输入自动化，系统鼠标形态和真实用户操作仍需按记录单独验收。

## 工程切换、材质弹窗和网格投放

### 文件对话框的目录创建与盘符导航

[ImFileDialogWidget](../../../src/Framework/ImGUISlate/Private/Widgets/ImFileDialogWidget.cpp) 的目录/文件/多文件模式共用导航、右键菜单和 New folder 模态框。Windows 的 RefreshRootDirectories 在打开或显式刷新时依次检查 A:/ 至 Z:/，只保存可访问的根路径；非 Windows 提供 `/`，未增加原生窗口/磁盘句柄或平台 API 依赖。检查是 UI 线程上的同步 filesystem 操作，不是后台磁盘扫描；断开的网络盘等文件系统响应仍可能阻塞打开/刷新，不把此列表宣称为包含未就绪介质的完整卷枚举。正常绘制不重复检查所有盘。

右键命中包含滚动表格的子窗口，打开目录操作菜单；菜单或工具栏仅提出打开创建弹窗的请求，输入与创建状态属于同一个 Widget。名称拒绝空值、`.`/`..`、路径分隔符/保留字符和结尾点/空格，filesystem::create_directory 只创建当前目录下的一个新目录，不递归建路径、不覆盖已有文件/目录。失败保留输入并显示错误；成功 NavigateTo 新目录，下一帧按原脏标志刷新，原 Select Folder/文件确认和宿主回调不变。取消创建不产生文件系统更改。界面使用 UTF-8 路径文本并以 u8path 还原输入；原生 filesystem::path 继续保存实际路径，不涉及资产资源拥有关系或 GPU 生命周期。

本控件的定向验证使用实际 ImGui 上下文与 ImGuiSlate.dll，覆盖右键创建、取消、冲突/非法名、中文目录确认、两个实际盘符切换及文件模式；这是应用内部输入检查，桌面操作与运行范围见 [2026-10-27 记录](../../dev/bugfix/故障与修复记录-2026-10-27.md)。

### 工程与场景操作

源码：[EditorApplication::TickFrame / CloseProject](../../../src/Editor/Editor/Private/EditorApplication.cpp)、[EditorScene::ClearObjects](../../../src/Editor/SceneEditor/Private/EditorScene.cpp)、[视口投放接收](../../../src/Editor/SceneEditor/Private/EditorScenePanel.cpp)、[EditorNodePanel](../../../src/Editor/NodeEditor/Private/EditorNodePanel.cpp)。

Project 的 New/Open/Save As 复用 Directory 模式的 ImFileDialogWidget。菜单与确认回调只保存 ProjectAction 和目录值；Cancel 不提交动作。实际调用链为 PollEvents → 消费工程动作 → 消费创建/删除及待投放资源 → 更新属性栏布局 → ImMainWindow::Draw / NewFrame。Save/Ctrl+S 同样在 Draw 前执行。Open 先准备完整对象和注册，再替换旧场景，非法工程不先清空工作区。运行时对象及几何/纹理的多文件保存见 [工程快照](10-project-snapshots.md)，没有新增全局 ProjectManager。

CloseProject 调用 ImMainWindow::WaitForLastDraw，覆盖旧 GUI 采样及 Present；本帧尚未生成 ImDrawData，才清空面板、待处理操作和工程对象列表，再 ClearObjects：等待视口 Tracker 的实际访问值、Remove/Flush 消费借用指针、销毁组件及重置选择/相机；最后 AssetManager::Clear 移除驻留引用。默认环境由 EnvironmentLightResourceManager 生成，用户纹理和恢复的输入同样交由该管理器构建并应用；组件移除后显式 ReleaseUnused。工程快照读回提交显式屏障并记录实际 Fence，细节见 [快照实现](10-project-snapshots.md)。没有全设备等待或 RDG 生命周期改造；读写及工程切换目前同步执行，会阻塞 UI。

场景树的 Objects 子区域填满面板剩余高度，BeginPopupContextWindow 使用 NoOpenOverItems，因此右键列表行不打开空白区创建菜单。面板仅提交 EEditorSceneObject 枚举；宿主保存一个 optional 待执行值，在下一帧 Draw 前调用 AddObject。关闭/切换工程清空请求并禁用创建，成功打开后启用。AddObject 沿已有 WaitForLastDraw、组件注册、dirty/Flush、Select 流程执行；基本几何创建同步占用控制线程，所有权见 [资产实现](05-assets-materials-and-instance-data.md)。天空光在 UI 和 AddObject 两处检查唯一性，底层 Scene 仍保留原检查。Viewport controls 说明与 Focus selected 只出现在 View ribbon，移除旧场景面板按钮没有更改底层复制/删除协议，也没有引入通用操作队列或第二套选择状态。

不能在菜单的 Draw 回调内直接清理工程：即使等待上一提交，本帧 CPU DrawList 也可能已经记录了旧纹理指针。路径/动作延后消费解决的是 UI 生命周期问题，不是一套资源自动退休机制。应用公开 CreateProject/OpenProject/CloseProject 供控制层使用，也须在绘制阶段之外调用。

材质用户单击经 AssetPanel::SelectPath → OpenSelected → MaterialOpened 回调 → ShowMaterial，只打开同一个 ImGuiContext 的浮动 Material Editor，默认 Properties 页。关闭按钮仅隐藏窗口，保留当前编辑选择；工程切换则清空选择和导入队列。HitTest 使用当前浮窗和展开库的可见几何，未显示时不接受桌面文件。没有 HWND/原生渲染环境，界面不再占右侧节点区域。

网格拖动载荷只含 UTF-8 路径。视口在载荷活动时增加透明逻辑窗口和标准 ImGui DragDropTarget，正常相机操作时不生成这层目标。投递接受只通知宿主记录路径；下一 TickFrame 在当前 Content 内重新检查并创建组件，因此不在当前 Draw 过程中加载后立即替换场景缓冲。最终 Access/Fence 仍由原场景与 GUI 实际提交维护。投放位置当前为世界原点，尚未根据落点求表面位置或吸附。导入只保存文件、不会自动生成模型，详见 [资源实现](05-assets-materials-and-instance-data.md)。

材质投递沿用同一个逻辑接收区域，载荷类型为 EDITOR_MATERIAL_PATH，回调只复制路径与视口左上原点的归一化 UV，不传组件或资产裸指针。Assets 材质卡片的普通点击在未发生拖动的释放时才打开浮窗，避免按下即打开导致拖动来源被遮挡。EditorApplication 消费顺序为工程动作、网格、材质、节点栏布局，然后开始当前 UI/场景帧；关闭工程会清掉待执行材质路径。未添加后台任务、全局管理器或资源保活容器。

ApplyMaterialAt 在这次选择引起视口尺寸变化之前，用最后绘制的 SceneView::MakeRay 反投影落点，再调用 SceneInterface::Raycast，最近三角形决定实际目标和槽位；背景不回退为当前选择。CPU 命中成功后，先等待现有视口 Tracker 的实际访问完成点，再调用组件 SetMaterial，之后通知代理更新并置场景 dirty，下一次场景 Draw 按原流程 Flush。这样旧材质/实例资源在已有访问完成后才替换，资源 Access/Fence 仍在实际 RHI 提交位置维护。只有投递命中需要该编辑等待，不在悬停时每帧求交或等待。计算及当前几何限制见 [射线算法](../algorithm/01-ray-triangle-and-distance.md)。

EditorApplication 在 TickFrame 消费工程/网格操作后、Draw/NewFrame 前，根据现有场景选择将 NodePanel 设为 Visible 或 Collapsed，仅状态改变时调用原 UpdateLayout。初始状态为 Collapsed，布局器将右栏和右分隔条宽度归零，视口使用腾出的空间。视口纹理重建沿用上述窗口完成 marker 等待；普通帧不重排、不增加等待，没有为折叠改 RHI 或资源保活策略。选择若在 Scene 面板 Draw 中改变，布局在下一 TickFrame 生效，避免重建本帧已记录引用的纹理。

节点面板本身仍在 Draw 时查询当前选择；无选中组件时在 ImPanelWidget::Draw/ImGui::Begin 前返回，HitTest 同样拒绝命中，避免当帧删除后继续生成旧属性窗口。局部变换通过现有组件接口修改，场景通知负责具体 Fence 与代理更新；该面板没有跨帧持有裸组件指针或另存选择状态。当前没有节点时也没有隐藏预览灯光，视口仍绘制背景、网格与方向轴。早期创建/导入/投放及读回检查范围见 [2026-10-26 记录](../../dev/bugfix/故障与修复记录-2026-10-26.md)，整栏折叠见 [2026-10-27 记录](../../dev/bugfix/故障与修复记录-2026-10-27.md)，当前光源节点行为见下文及 [2026-10-31 记录](../../dev/bugfix/故障与修复记录-2026-10-31.md)。

## 方向示意的 RDG 叠加与视口输入

[EditorScene::Draw](../../../src/Editor/SceneEditor/Private/EditorScene.cpp) 为本帧 SceneView 填入 DrawExtension，复制进入 SceneViewFamily 后，由 Renderer 在主体构图后调用 [ViewAxes::AddPass](../../../src/Editor/SceneEditor/Private/EditorViewAxes.cpp)。回调借用 EditorScene，仅在本次同步构图时读取鼠标/按下端点；GPU 命令闭包只捕获 arena 参数。具体轴图形、黄色 hover/pressed 状态与中心标签留在 SceneEditor；Renderer 不包含端点颜色、输入或相机控制。参数化球面、标签及坐标/偏航公式见 [相机算法](../algorithm/03-transforms-frustum-and-depth.md)。

EditorViewAxesVS/PS 沿 GlobalShader 注册和现有 GShaderMap 编译/拥有，两个图形管线按 LineList/TriangleList 进入既有 RHIPipelineStateCache。每帧颜色附件声明 Load_Store；不绑定场景深度、不采样场景纹理，叠加图形不受模型遮挡。12 组顶点参数由 Builder::AllocateParameter 分配，执行闭包按值捕获参数指针数组、排序与区域，不引用 UI 的可变状态。SV_VertexID 生成线和缩放单位球，无额外顶点/索引缓冲、资源池、Frame 或跨帧保活容器。

Pass 录制先绑定管线，再设置局部 viewport/scissor，随后绘制；相关资源依赖、提交及 UpdateLastAccessFence 仍由 RDG 原有路径维护，不额外提交、Present 或等待。参数区只需在本次图录制期间有效，Shader/管线继续遵循原缓存和模块关闭顺序。Shader 不可用时明确抛出错误；不静默隐藏方向轴来掩盖编译失败。

输入沿 Window 的几何命中、局部坐标转换和 _capturedWidget/_capturedButtons 传给现有 SlateWidget/SceneViewport，再到 EditorScene。只有球面命中才消费左键按下，轴线和背景不捕获。捕获后允许移出视口继续拖动；松开和失焦清除捕获/业务按下状态。球体点击和偏航不创建独立原生窗口或 ImGui 输入层，浮动菜单/材质窗口仍按既有 UI 捕获遮挡场景。极小视口同步省略绘制和命中，布局改变后按实际视口尺寸重新计算位置。

## 位移工具的目标、参数快照与组件更新

[EditorTranslationGizmo](../../../src/Editor/SceneEditor/PublicHeader/EditorTranslationGizmo.h) 与 [实现](../../../src/Editor/SceneEditor/Private/EditorTranslationGizmo.cpp) 属于 SceneEditor；EditorScene 按值拥有工具，工具只借用 SceneComponent。NodeEditor 的 Position/Move 不拥有组件，通过 EditorApplication 注入的同步查询/设置回调启停。切换选择或删除、清空、Shutdown 前清除目标，避免组件释放后仍被绘制/命中读取；这些操作都沿原 UI/窗口线程执行，没有后台编辑任务。

AddPass 只在启用目标并可投影时调用，读取当前世界位置、当前视图矩阵、悬停/按下状态，投影为屏幕三角形，写入 Builder arena 的参数对象。执行闭包只捕获稳定参数指针、三角形数量、管线和视口，不读取工具、组件或可变 UI。最多 15 个三角形通过 SV_VertexID 生成顶点，无新增顶点/索引缓冲。Pass 声明场景颜色 Load_Store，不使用深度；RDG 继续维护依赖、状态转换、提交与访问 Fence。录制先绑定管线，再设 viewport/scissor；没有额外 Execute、Present 或 WaitIdle。

Shader VS 使用生成的 EditorTranslationVertexParameters 虚拟头，PS 保留自己的附件元数据；PS 编译环境显式注册 VS 头，因为现有 include 展开器先展开文本而不评估阶段宏，不能依赖 GlobalShader unordered_map 恰好先编译 VS。注册沿既有 ShaderCompiler 接口完成，不改公共编译/反射流程。

输入仍走 Window → SlateWidget → SceneViewport → EditorScene。右上方向球先做命中；变换工具激活时拦截相机滚轮和右/中键。Drag 只算候选，EditorScene 对实际变化先调用原 WaitForLastDraw 等待视口纹理 Tracker 的具体队列完成值，再分别调用 SetWorldLocation / SetLocalRotation / SetLocalScale，随后显式 NotifyComponentChanged，并置 m_bSceneDirty，使下一次 Draw 沿既有 FlushPendingUpdates 更新代理和 GPU 数据。这里必须显式通知：PrimitiveComponent 覆写的 MarkRenderStateDirty 仍是占位代码，不能把 SceneComponent 基类 setter 看作已经刷新代理；2026-10-30 的模型读回检查暴露并修正了之前的错误判断。无变化时不重建代理，不额外重复调用带等待的 NotifySelectedChanged。

拖动按下保存射线平面、原点、锚点、逆 VP 和视口；移动对象不会改变这份参考。松开、失焦、resize、相机视图切换/聚焦和目标替换清除拖动。数学和父变换退化检查见 [位移约束](../algorithm/03-transforms-frustum-and-depth.md)。资源、Shader 和管线仍使用原有设备缓存与窗口关闭顺序；组件借用解除不代表 GPU 已完成，完成条件继续由原资源 Tracker 和窗口释放路径保证。

鼠标移出视口后，Window 不再向 SceneViewport 投递移动事件。EditorApplication 在当前帧 GUI 绘制结束后，用 ImGui 当前捕获结果及视口区域命中清除普通 hover，下一帧移除黄色；场景正在捕获拖动时保留 active 反馈，不伪造额外鼠标事件或修改通用窗口路由。

缩放和旋转的类声明复用既有 [EditorTranslationGizmo.h](../../../src/Editor/SceneEditor/PublicHeader/EditorTranslationGizmo.h)，各自算法位于新增的 EditorScaleGizmo.cpp 和 EditorRotationGizmo.cpp。GizmoDrawing 提供当前三个工具及光源图标复用的投影、无缩放旋转基底、屏幕线段和颜色叠加，不拥有组件、窗口或 GPU 资源。工具生成的屏幕三角形 span 在 AddPass 调用内复制为 Builder arena 参数；参数指针 vector 同样由 arena 构造并登记析构，执行闭包仅捕获其指针及其他稳定值，不借用临时 span 或将堆 vector 复制到 Pass 闭包。Execute 等待本帧录制完成后，arena 可按原约定析构这些 CPU 数据；RHI 参数命令自行复制提交数据。此处避免放大既有 Pass 裸指针泄漏的额外 vector 持有，未修改 RenderGraphBuilder 的释放结构。

工具目标由 EditorScene 的具体三个 setter 互斥设置，空指针只关闭对应工具；UI 通过三个查询/设置回调组装。Scale 输入和同名 Scale 按钮使用不同 ID 栈，保留 260px 窄栏内同排行为。缩放最多 48 个屏幕三角形，旋转最多 452 个，每个仍使用一次既有参数上传/Draw；规模有界但有实际 CPU/驱动开销，当前没有新增批处理缓冲或资源管理器。算法及局部坐标/整圈反馈边界见 [变换算法](../algorithm/03-transforms-frustum-and-depth.md)。

## 光源节点、提示 Pass 与空场景

[EditorScene](../../../src/Editor/SceneEditor/Private/EditorScene.cpp) 的 m_Objects 独占网格/光源的 SceneComponent；Renderer::Scene 只借用组件并拥有对应代理。GetSelected 返回基类供位置、聚焦和属性使用，GetSelectedMesh 在材质/复制入口检查实际网格类型。新建和打开工程不调用 CreateDefaultLights，节点由用户手动添加；关闭或切换工程时先清工具目标，等待既有视口完成值，先 Flush 尚未注册的 Add，再按实际类型 RemovePrimitive/RemoveLight，Flush 完成后销毁组件 owner，避免 Add 后立即删除留下悬空指针。未增加 WaitIdle 或跨帧保活容器。

属性控件在 UI 线程同步调用原 LightComponent setter，EditorScene::NotifySelectedChanged 沿原完成点同步，并在下一 Draw 前 Flush 更新。Renderer::Scene::NotifyComponentChanged 使用 C++ 实际类型区分 LightComponent/PrimitiveComponent，避免它们未独立声明类型 ID 时继承基类 StaticTypeID 的错误匹配。光源代理在通知时 UpdateFromComponent、标记对应 GPU 数据和阴影更新；仅置 GPU dirty 而不刷新代理会继续上传旧参数。RemoveLight 使用实际旧代理确定脏标志、释放既有阴影分配并移除代理键/索引，然后删除代理。空数组跳过光源数据上传，天空光移除时清空两种 IBL 引用；没有改动 RHI 后端的绑定语义。

[HintRender](../../../src/Framework/Renderer/Private/HintRender.cpp) 在构图时读取组件/相机，复制每条光源线的矩阵、端点和颜色到 Builder arena。参数指针 vector 也由 arena 构造和析构，闭包只捕获参数指针、固定视口和管线，不借用光源组件或临时几何 vector。沿用全局 Shader、PipelineStateCache 和每线一次参数上传/Draw：点光最多 192 Draw、聚光 81 Draw、平行光 9 Draw。网格用 HintGridParameters 保存相对 VP、区域/相机/档位快照；CPU 在 99×99 个区域中做保守视锥剔除和最近距离分级，七档索引先存在局部 vector，AddUploadBuffer 在返回前复制到 arena，因此异步录制不借用它。静态 100×100 顶点按两项 16 位整数打包，40000 字节；每视图索引最多 39204 字节。两个 GPU 缓冲是图内 transient SRV，名称使用该视图 arena 对象的身份保持 Builder 内唯一，避免多视图参数共用错误索引；该名称不是跨帧缓存键。每视图仍重复上传固定数据，约 40KB 加可见索引及常量，不代表已优化上传带宽。

同一图 Pass 的七档参数引用相同的两项 SRV 和颜色/深度附件，首档参数作为 RDG 依赖声明；网格使用 RGB 写掩码和源 Alpha 混合，Load_Store 叠加在全部场景扩展之后，保持颜色附件已有的 Alpha；闭包捕获 arena 中的绘制记录，每档调用 SetShaderParameters/Draw。上传 Pass 登记 TransferDest，再与绘制的 RDGBuffer_SRV 建立依赖和转换；AddUploadPass 在登记前保留描述符、登记后清空原列表，Buffer SRV 元数据分类也已更正，具体根因见下方 RDG 专题。绘制的最后使用 Fence 仍由 Builder 在提交处维护，TransientAllocator 依完成值回收 GPU 包装；不另加 WaitIdle、Fence 等待或保活容器。VS 工作量随每块 c/s 增长，PS 将投影密度与距离衰减相乘；没有全屏逆投影、SV_Depth、通用批处理器、常驻缓冲池或 HS/DS。资源/上传限制另见 [RDG](03-rdg-execution-and-state.md) 与 [内存](04-memory-and-transient-resources.md)，公式及分界退化见 [网格算法](../algorithm/03-transforms-frustum-and-depth.md)。未作性能基准。现有 RDG Pass 裸指针回收缺口仍不在本次重构范围。

Hint 开关与目标统一保存在每个 [SceneInterface 的 SceneSetting](../../../src/Framework/Engine/PublicHeader/SceneInterface.h) 值对象中。SceneEditor::Initialize 开启网格和光源提示，Select 只回写借用的 LightHintTarget。RenderModule::BeginRender 同步派发到渲染线程，在构图前读取设置，对各视图按开关加入目标光源 Hint，再执行上层 DrawExtensions，全部扩展完成后再为各视图加入网格，最后仍只调用原有 builder.Execute。光源参数在 AddLightPass 构图时复制，异步命令闭包不读取设置或组件指针；Scene::RemoveLight 在删除入口清空匹配目标，随后沿用 Remove/Flush 再销毁组件的顺序。关闭、删除和清除选择后不保留目标。设置变更与构图必须串行，此接口未承诺跨线程修改安全。SceneEditor 的 CMake 和 apps.json 直接 Renderer 依赖均已移除，应用仍加载其运行时实现，由 Editor→SlateRHIRenderer→Renderer 的现有启动顺序保证生命周期。

[LandManager](../../../src/Framework/Renderer/Private/LandManager.cpp) 首次启用实体时共享内置平面的 StaticMeshRenderData，组件持有本场景网格及其独立材质。修改颜色或粗糙度只更新材质参数。开关、移动或扩展实体会改变代理，[Scene::UpdateLand](../../../src/Framework/Renderer/Private/Scene.cpp) 在提交前同步重建实例索引和变换块，标记投影光源需要更新，并失效超分历史。普通组件后续增删时也在实例表末尾追加当前地面。关闭实体即移除代理，保留组件供下次开启，场景销毁时释放。网格无需创建实体，也不会写入阴影图。

Scene::AddLight 对天空光在同一 pending-command mutex 范围内扫描现有灯光及待处理 Add/Remove，推导队列执行后的有效天空光；同一对象重复注册不再排队，第二个对象在改变 owner 或入队前抛出 invalid_argument。先 Remove 当前对象再 Add 新对象可在同一 Flush 中替换。复杂度 O(灯光数+待处理命令数)，只发生在天空光注册；没有新增单例、活动光源缓存或全局锁。mutex 保护队列检查及入队，不把它表述为 Flush 注册表和任意场景操作已支持并发调用，继续沿用原场景线程约定。

光源变换走 SceneComponent::MarkTransformDirty → 派生 OnTransformChanged 更新 +X 前向 → 原 MarkRenderStateDirty 通知场景。UI 数值编辑及既有旋转圈共用这条链路，Direction 直接输入通过 SetLocalRotation 回到同一状态，不另建编辑器朝向副本。天空光面板不显示任何变换，平行光提供位置/位移与旋转，位置只移动显示和拾取用的箭头/图标，不改变照明方向，点光不显示旋转/缩放，聚光显示位移和旋转；Engine 的继承关系和资源归属未为界面显隐改变。

网格/光源 Pass 将颜色与深度附件都声明 Load_Store。管线深度测试开启、深度值写入关闭；当前 RHI 原生 RenderPass 将深度按 attachment layout 绑定，未表达只读深度附件，因此 RDG 保守声明附件访问，避免状态与实际 RenderPass layout 不符。天空 Pass 结束需 Store 深度，否则后续扩展深度测试会读取未保证保留的内容。阴影上传在没有方向光矩阵时跳过对应零字节复制，并移除无用途的第 0 项调试访问，使真正无光源的场景可以完成绘制。

没有 Primitive 时，DefferedSceneRenderer 只清空颜色/深度、按已有天空贴图绘制背景，再由原扩展入口加入网格/光源提示；没有表面参与着色，不录制材质光照计算。未打开工程或尚未手动添加光源时没有光源节点，场景背景为清空色；用户添加 Sky light 时由 EnvironmentLightResourceManager 生成、应用默认环境，后续可在属性中选用 TextureAsset，EditorScene 不额外持有天空资产。关闭工程会移除全部光源，替代此前隐藏预览灯光继续留在场景中的行为。

完整 UI 验证还暴露了深度状态缓存的确定性碰撞：方向轴先创建关闭测试/写入的状态，后续模型复用了它，未写深度而被天空覆盖。修复属于 RHI 的 HashDepthStencilState，具体旧输入、键值与返回状态见 [状态缓存细节](06-shader-compilation-and-binding.md) 和 [当日记录](../../dev/bugfix/故障与修复记录-2026-10-31.md)，没有通过修改 RDG 调度或提示附件依赖绕过此问题。

## 场景点击、光源图标与轴悬停

SceneView::MakeRay 与 SceneInterface::Raycast 提供同步 CPU 查询。EditorScene::SelectAt 在按键释放确认点击时查询，ApplyMaterialAt 在既有延迟投递流程中查询；两者复用最后一次绘制保存的视图。Raycast 读取最后 Flush 的空间树/代理变换，不自行重建 GPU 缓冲或等待；Scene 的容器及资产 CPU 几何仍要求与修改/Flush 串行。结果中的组件引用只在当前操作使用，选择归属仍是 EditorScene 原节点列表，不增加稳定 ID 注册表、异步拾取队列或第二套选择管理。

普通左键按下在方向球和变换工具未消费时记录位置并返回 true，沿原 Window::OnMouseButton 取得捕获。鼠标全程移动达到 4px 后记为拖动，即使回到原点也不选择；释放越界同样不选择。有效释放先查询，再 Select，因此节点属性栏引发的 resize 不会反过来改变本次射线。背景 Select(-1) 通过既有宿主布局收起整个右栏；材质未命中仍保持选择。失焦、resize、切换/聚焦相机、清空/切换工具及其他鼠标操作取消待点击，不添加新的原生鼠标捕获机制。

BuildLightIcons 每帧从会话拥有的非天空光生成小型屏幕菱形，按相机深度排序。绘制与命中调用同一函数，图标绘制不测试场景深度，但选择优先级低于方向球/变换工具和网格实体。SelectAt 先执行 Meshes 查询，只有实体未命中时才生成和测试图标；图标也未命中时以 Lights 查询最近范围/箭头。天空光无图标；光源叠加的可见性不改变实体优先规则。GizmoDrawing::AddPass 在本次构图内复制三角形到 arena，异步命令不借用图标 vector 或组件；每灯为常数个三角形/Draw，排序 O(L log L)、临时几何 O(L)，没有批处理性能保证或持久缓存。

Window 没有鼠标离开控件通知，只向当前命中/捕获的控件分发移动，单靠 Scene 的最后一次移动会留下 hover。EditorSceneViewportWidget 借用同一会话，在 Draw 前按 ImGui MousePos 和自身 geometry 刷新 UpdateViewportHover；其他 GUI 窗口遮挡时传无效位置。该刷新只更改显示状态，不向 Window、ImGui 或工具重发输入事件。ViewAxes 的构图回调优先读按下端点，否则按当前视图/鼠标命中，复制颜色和 LabelInfo 后录制；标签由 Shader 生成，无字体纹理所有权。默认构造的视口控件继续可用，Editor 宿主采用接收会话的构造函数以启用帧级 hover 刷新。

上述入口和公开 Window 路由、完整 Editor UI、材质投递、三个后端轴 Shader 及真实 Launcher 的验证范围见 [2026-10-31 记录](../../dev/bugfix/故障与修复记录-2026-10-31.md)。没有新增 WaitIdle、GPU 读回拾取 Pass 或 RHI 后端改动。

## 文件拖入材质库的执行顺序

调用链：[Win32Surface::WndProc](../../../src/Framework/SlateCore/Private/Win32Surface.cpp) 的 WM_DROPFILES → [Window::OnFilesDropped](../../../src/Framework/SlateCore/Private/Window.cpp) → [EditorMaterialPanel::OnFilesDropped / ProcessImport](../../../src/Editor/MaterialEditor/Private/EditorMaterialPanel.cpp)。

1. Surface 用 DragQueryPoint 获取客户区落点，用 DragQueryFileW 复制每个完整路径。HDROP 是系统消息资源，只在该次回调内借用，局部 RAII guard 调用 DragFinish；后续数据使用拥有内容的 filesystem::path。
2. Window 逆序命中注册的可见 Widget，只投递一个目标。事件副本落点减去 Widget 原点，接收者拿到局部坐标，不依赖当前鼠标位置。未命中则返回 false。
3. 材质面板保存每个路径和投递时的分类字符串，不加载资产、不复制文件。类别在入队时固定，因此后续 UI 切换分类不改变已排队文件的目标。队列属于面板，由 UI 线程访问，没有 worker、锁、原生句柄或额外资源保活列表。
4. 下一次 DrawContent 开始时 ProcessImport 最多消费一个条目，经 MaterialLibrary 导入，再经 Engine::AssetManager::LoadSync 选择新资产。失败逐项显示，后续文件继续；取消只丢弃未执行的路径，已导入文件保留。面板关闭时尚未执行的路径随对象释放，不发生后台回调。

原生消息处理先于 NewFrame，不能在 WndProc 中直接修改当前帧的 ImGui 数据或创建依赖图形上下文的对象。现实现将工作延到主线程既有 UI 绘制流程；这不是异步导入，单个大文件仍可能产生卡顿。它没有新增 GPU WaitIdle/Fence 逻辑；实际 TextureAsset 加载/上传和使用仍走原有 Engine/RHI 路径。

较大 Material Library 是同一 ImGuiContext 中的模态窗口，不创建 HWND/交换链。面板记录该模态可见矩形作为自身补充命中区域，依赖 Editor 现有最后登记材质面板的顺序。普通 Properties 或模态关闭后清除此扩展区域；没有实现任意第三方模态之间的全局遮挡排序。模态之外的桌面文件不会被广播给材质面板。

ImGridWidget 的颜色球由 UI 图元绘制，不采样材质纹理，所以扫描、分类、过滤不会给所有材质创建 GPU 资源。当前选择的 MaterialAsset / TextureAsset 是面板强引用，其余运行时驻留/弱引用仍由 AssetManager 管理。目录与文件事务细节见 [资产实现](05-assets-materials-and-instance-data.md)。

## 光源范围查询和不透明场景 Alpha

EScenePickFilter 在 Engine 的 SceneInterface 中定义，默认 Meshes，EditorScene::SelectAt 依次请求 Meshes、判断光源图标、请求 Lights，前一阶段命中即返回，保持实体优先；ApplyMaterialAt 继续使用默认几何查询，因此光源范围不会截获材质投递。光源注册/删除由原 pending-command/Flush 处理，参数 NotifyComponentChanged 则直接调用 LightSceneProxy::UpdateFromComponent，这是现有实现，与网格变换/空间树等到 Flush 的行为不同。查询、UI 修改、构图均须在原控制线程串行；它不是任意跨线程安全或严格 GPU 已显示帧的快照协议。返回的组件仍由 EditorScene::Object 拥有，须在 Remove/Flush 后才销毁。



光源范围查询复用 Renderer 现有注册表，不添加缓存、索引或新管理器。HintRender::RaycastLight 使用代理数据，方向光绘制和拾取共用九条箭头线段；上层只经 Engine 接口选择，Editor 无 Renderer 直接链接。方向光 Position/Move 仍走现有组件位置 setter、Notify 和工具回调，GetDirection 由旋转确定，位置只改提示和拾取基点；未为了编辑效果修改方向光照明计算。

场景纹理由 GUI 再采样合成，线条的混合权重不能成为该纹理的新 Alpha。DefferedSceneRenderer 将空背景清为 (0,0,0,1)，HintRender 和共用 GizmoDrawing 的混合附件写掩码为 RGB（0x7）。固定功能计算 `C=Cs*As+Cd*(1-As)`，附件 A 保持不透明值；现有 Opaque 材质/天空输出继续提供不透明场景。网格位于全部视图扩展之后，其颜色/深度参数声明建立依赖，不新加颜色副本、同步等待或后处理。

Vulkan/DX12 原有 RGB 源 Alpha 混合已符合公式；OpenGLGraphicContext::ApplyColorBlendState 补齐每个颜色附件的 bBlendEnable、RGB/Alpha 分离因子和 ColorWriteMask，实际调用仍在 OpenGL context worker。三个后端的实际像素读回覆盖混合开关及 RGB/RGBA 写入，不能把单独 Shader 编译当作这项状态验证。完整编辑器/场景画面范围仍以 Vulkan 为主，已有其他全局 Shader/Validation 问题未扩大修复。

## 组件属性参数与通用编辑界面

源码入口：[ComponentProperty.h](../../../src/Framework/Engine/PublicHeader/ComponentProperty.h)、[SceneComponent.cpp](../../../src/Framework/Engine/Private/SceneComponent.cpp)、[LightComponent.cpp](../../../src/Framework/Engine/Private/LightComponent.cpp)、[EditorNodePanel.cpp](../../../src/Editor/NodeEditor/Private/EditorNodePanel.cpp)。

### 描述、继承和控件映射

ComponentProperty 是本次操作内的属性视图，包含稳定 Id、可变显示标签、Category、Tooltip、Type、Semantic、数值速度/范围、只读标记及 Read/Write 回调。ComponentPropertyValue 使用 bool、float、Core::Float3、string 的 variant；Color3 复用三维值，语义决定颜色控件。MakeComponentProperty<T> 将类型化 Getter/Setter 包装为统一回调；Write 拒绝不匹配的 variant，未提供 Setter 时只读。描述类型必须与 Getter 的值类型匹配，声明错误属于组件实现错误。

SceneComponent::DescribeProperties 追加 Visible 和三种局部变换，没有通用 Enabled。StaticMeshComponent 调用基类后追加只读资源名/材质槽数。LightComponent 调用基类，保留调用者已存在的前缀，只过滤本次追加的无意义属性，再添加独有的 Enabled 和光源参数：天空光无变换也无范围 Visible，点光只有 Position，平行/聚光有 Position/Rotation，光源均无 Scale。天空光颜色/强度为只读且没有 Write 回调。

EditorNodePanel 每次 Draw 重新收集描述，只按 Type 选择现有 Checkbox、Scalar、Vector3、ColorEdit3 或只读文本；按 Category 顺序生成分组。它不依赖 StaticMeshComponent/LightComponent，也不按具体节点类型选择面板。Position/Rotation/Scale 语义复用原三种工具回调和同排按钮；界面生成器只识别变换语义。

新增节点例如只需追加声明：

```cpp
void MyComponent::DescribeProperties(std::vector<Engine::ComponentProperty>& out)
{
    SceneComponent::DescribeProperties(out);
    out.push_back(Engine::MakeComponentProperty<bool>(
        "DebugDraw", "Debug draw", "Display",
        Engine::EComponentPropertyType::Boolean,
        [this] { return m_bDebugDraw; },
        [this](bool value) { m_bDebugDraw = value; return true; }));
}
```

该节点使用既有 NodeEditor 就能获得可工作的复选框。新增**值类型**才需要同步扩展 variant 和通用控件映射；当前没有数组、资源选择器、嵌套对象、撤销栈、序列化反射或表达式依赖系统。

### 校验与时序

描述每帧临时生成，回调借用组件，Read 返回值副本；不跨帧缓存、不跨线程传递，不获取组件或资产所有权。对象和模块必须在本次读取/写入期间有效，Setter 仅修改属性，不在回调中销毁节点。Category/Id 不承担持久对象身份。

数值及向量 Setter 拒绝非有限值；Scale 保持绝对值至少 0.01，Direction 拒绝近零向量并归一化，Range/Intensity/锥角按声明范围限制，减小外锥角会同步限制内锥角。只读控件保持显示并禁用编辑。上述是属性入口的校验，既有底层业务 Setter 的其他调用约定保持不变。

UI 控制线程执行 Read → 编辑本地副本 → Write，成功后沿原 m_OnChanged 通知宿主。SceneEditor 读取原视口访问完成值、设置场景 dirty，在后续 Draw/Flush 重建活动列表；元数据本身不提交 GPU 命令、不增加锁或 Fence。每次收集和绘制的成本为 O(P)，临时描述及 std::function 可能有 CPU 分配；没有引入缓存来改变组件生命周期，也没有作性能基准。

### Visible、Enabled 与 Renderer

Visible 位于 SceneComponent，Enabled 仅位于 LightComponent，默认均为真。网格只有 Visible，决定实体绘制及几何拾取；光源 Visible 决定范围/箭头示意及其拾取，Enabled 决定照明、阴影和天空 IBL，没有两者相与的公共有效状态。关闭照明仍能显示范围，隐藏范围仍能照亮模型；天空光没有范围，属性面板不声明 Visible。状态只作用于当前组件，不自动传播到子节点，也不代表通用 Tick/脚本启停协议。

PrimitiveComponent 原有 _bVisible 移至基类，未实现的可见性查询由基类提供。原 PrimitiveComponent::MarkRenderStateDirty 是不转发的占位实现，必须改为调用 SceneComponent 的实际通知，否则公共状态 Setter 会被派生覆盖截断，直到编辑器额外通知才生效。StaticMeshProxy 只快照 Visible，PrimitiveSceneInfo 继承该快照，空间树、GPU 实例列表、绘制与阴影遍历复用原 bVisible 筛选。光源在注册/通知时更新 LightSceneInfo::bEnabled，GPU 数组、ForEachLight 阴影遍历和天空 IBL 构建跳过未启用对象，天空关闭时先清空两项 IBL 引用。HintRender 及光源几何拾取只读 Visible；编辑器光源图标保留用于定位和选择，不按这两个开关过滤。变换工具也不依赖开关，删除/取消选择时才沿原流程解除工具借用。

光源增删或 Enabled 变化会改变连续阴影表索引，沿原 dirty flags 重建各类型数组；只改某类参数时，未重建的前序类型数量也必须累加。基址为 Directional=0、Point=DirectionalCount、Spot=DirectionalCount+PointCount，避免先前只更新 Point/Spot 时从 0 重编号。没有新增索引管理器或资源保活容器。隐藏/禁用保留场景注册、资产和天空光唯一注册规则，直到真正删除才注销并释放 owner。

禁用光源同时从活动 m_LightIndexs 删除代理；阴影缓存分配不释放，UploadShadowMapInfo 和级联表构建用 find 跳过非活动/不投影项，避免缓存重新插入禁用索引。控制线程构图时生成的当前访问表和聚光 VP 经原 AddUploadBuffer 复制到 RDG 上传数据；容量足够只复用缓冲，不跳过本次内容上传。现有资源访问完成点和 Remove/Flush 所有权保持不变，没有额外线程、等待或自动保活。代价为按现有构图入口重新整理 O(L) 表并上传非空数据，未引入新 dirty 缓存优化。参数单位、阴影采样与无投影分派见 [聚光算法](../algorithm/05-pbr-ibl-and-sampling.md#聚光锥角的单位与衰减) 和 [阴影实现](../algorithm/06-shadow-mapping-and-cascades.md#阴影访问数据必须随光源更新)。

既有静态全局距离场使用静态 firstInit 和块缓存，动态移除/变换后的旧块失效尚不完整；本次只让实际重建时的源集合过滤失效组件，不能保证隐藏后旧 GDF 贡献立即消失。相关实验性间接光照限制继续见 [距离场专题](../algorithm/04-distance-fields-and-jump-flood.md)，没有为基础属性功能重构全局距离场或 RDG。

### 对象右键删除

ImListWidget::SetOnItemActions 在每项 Selectable 后、项 ID 作用域内构造菜单；右键同步选择所指对象。SceneEditor 通过回调提交该行索引，EditorApplication 保存一个待删除索引，在下一 TickFrame 的工程动作之后、创建和 Draw 之前消费。索引只用于这一次控制线程交接；工程关闭/切换会清空它，属于当前串行操作协议，不是持久对象 ID。不会因为稍后选择变化而误删当时选中的其他节点。

RemoveSelected 先清除工具目标，等待原提交完成，Flush 尚未消费的 Add，再 RemovePrimitive/RemoveLight、Flush 后销毁组件；属性描述没有跨帧保留，ImGui 数据也已转成顶点，删除不会留下回调借用。删除最后一项后沿原布局器隐藏整个属性区与分隔条。没有修改测试主流程、增加 WaitIdle 或改变显式资源访问控制。

2026-11-02 的独立描述/场景检查与真实 Editor 输入、GPU 读回、自定义组件扩展验证见 [当日记录](../../dev/bugfix/故障与修复记录-2026-11-02.md)。

## MeshViewer 预览与检查

源码：[EditorMeshViewer](../../../src/Editor/MeshViewer/Private/EditorMeshViewer.cpp)、[MeshViewerPreview](../../../src/Editor/MeshViewer/Private/MeshViewerPreview.cpp)、[EditorApplication](../../../src/Editor/Editor/Private/EditorApplication.cpp)。模块与入口见 [编辑器架构](../../architecture/app/editor.md#meshviewer-单网格检查)。

Editor 在控制/UI 线程提供当前场景网格的名字和 StaticMeshAsset 引用。Tick 读取列表并验证选择，名字沿用当前场景唯一显示名，不定义持久 ID；没有保存场景组件裸指针。选中资产和预览生成的 SRV 由面板持有，原始 CPU/GPU 网格及材质继续归资产。预览缓冲是显示用途的派生数据，不能反向修改源资源，也没有全局预览缓存或资源管理器。

Tick 位于工程/节点操作及布局更新之后、Window::Draw/NewFrame 之前。切换资产/LOD 时准备 GPU 缓冲；正常帧只重绘，关闭或折叠时停止预览提交。Draw 收集模式、相机及显示尺寸供下次 Tick 使用，只把本次稳定 RenderTexture 指针写入 ImGui Image。这样不会在 CPU DrawList 已保存旧纹理后因 resize/切换释放旧对象。图像最多 1024 像素宽；显示与渲染保持相同比例。

MeshViewerPreview 以 RenderGraphBuilder 注册自身颜色纹理及顶点/索引 SRV，深度为图内 transient 纹理。主体 pass Clear/Store 颜色和深度，法线 pass Load/Store 复用附件；两个 pass 的完整元数据声明颜色、深度、SRV 依赖，执行 lambda 只读参数快照。当前 RHI RenderPass 没有只读深度附件布局接口，因此法线 pass 的 RDG 声明保持深度附件访问，实际 pipeline 关闭深度写入，避免将纹理转为只读布局后用可写布局启动 render pass。

Builder 在实际提交位置更新原有 Tracker。窗口 GUI 采样前，imgui_impl_rhi 继续通过既有状态转换和访问 Fence 连接预览图与窗口提交；模块不增加 Present、原生图形环境、ImageLayoutManager 或 WaitIdle。MeshViewer 的 SetMesh、resize、Reset/destructor 只等待将被替换资源记录的具体 QueueType/Value，包括颜色和两项缓冲：颜色的最后 GUI 采样覆盖旧显示帧；缓冲的 Fence 还覆盖尚未产生首个颜色帧的上传。没有增加每帧 CPU/GPU 全局等待，但切换/resize 仍可能阻塞控制线程。

关闭工程先沿既有窗口完成点等待，再 Reset MeshViewer、清空场景和 AssetManager。应用关闭先 ReleaseWindow，随后销毁面板及预览资源，模块依赖保证 RHI/RenderCore 尚可使用。顶点表每帧只构建裁剪后的可见行及开启的属性列，读取 CPU 原数据，不每行查询 GPU；网格列表刷新 O(场景网格数)，首次打包 O(V+I)，正常渲染最多两次 Draw，成本及退化条件见 [预览算法](../algorithm/05-pbr-ibl-and-sampling.md#meshviewer-的-phong-预览)。

## VirtualGeometryViewer 的独立预览生命周期

[EditorVirtualGeometryViewer](../../../src/Editor/VirtualGeometryViewer/PublicHeader/EditorVirtualGeometryViewer.h) 由 EditorApplication 持有，经 SceneEditor 的 View 回调打开，Tick 在主窗口 Draw 前执行，Draw 只记录纹理引用和下一次模式、层级、尺寸、相机输入。模块显式链接 Renderer，但主场景的 RenderModule、DefferedSceneRenderer 编排保持原样，具体功能入口见 [使用说明](../../specification/virtualgeometryviewer_spec.md)。

[VirtualGeometryPreview](../../../src/Editor/VirtualGeometryViewer/Private/VirtualGeometryPreview.cpp) 持有输入资产引用、自有 StaticMeshRenderData、颜色纹理、默认材质和只包含预览灯的 Scene。派生虚拟几何在选择或重建时同步 Build/InitializeResources，不写回共享源网格。每帧用同一 RDG 组织 Raster、Debug 或 Resolve/既有延迟光照。Scene 复用既有构造资源；第一版没有后台 CPU 构建、跨资源共享预览缓存或自有 GPU 队列。

默认动态模式在构图线程同步运行 [CPU LOD Selection](../algorithm/13-virtual-geometry-lod-selection.md)，只读既有 DAG；每实例使用当前调用局部的 selected/applied 数组。Raster 把选中列表按值保留到 Metadata 生成和命令录制，Preview 仅复制本次实际 Draw 的 ClusterID 用于列表和统计，不承担资源保活或再运行一次选择。阈值、视口和相机变化在下一次 Tick 生效，不重建几何、不重新上传常驻 Buffer，也不增加同步点；成本为每实例扫描全部 DAG。显式生成层检查仍是诊断模式，不代表完整 Cut。

Wireframe 开启时，Preview 按实际选中三角形生成临时 LineList 索引，上传向量放在 Builder arena，索引 Buffer 为 RDG transient；位置 Buffer 复用派生几何。叠加 Pass 明确登记 VertexOrIndexBuffer、颜色和深度附件访问，最后访问记录继续覆盖线框提交。没有新增常驻边缓存、资源所有者或等待；关闭时不生成这项数据。绘制参数及成本见 [Viewer 说明](../../specification/virtualgeometryviewer_spec.md)。

关闭、重建、换网格与改变预览尺寸时，检查颜色目标及全部派生几何 Buffer 的最后访问 Fence，包含未首帧绘制前的上传。颜色 Tracker 同时接受预览输出和 ImGui 实际采样的 Fence；等待完成后才能释放或替换目标。关闭项目沿 ResetProjectPanels 清空，应用关闭仍先释放 ImMainWindow，再销毁 Viewer，最后由模块依赖关闭 Renderer/RHI。没有 WaitIdle、新的全局保活列表或资源所有权转移。

## TextureViewer 来源与资源生命周期

源码：[EditorTextureViewer](../../../src/Editor/TextureViewer/Private/EditorTextureViewer.cpp)、[TextureViewerPreview](../../../src/Editor/TextureViewer/Private/TextureViewerPreview.cpp)、[EditorApplication::CollectTextureViewerSources](../../../src/Editor/Editor/Private/EditorApplication.cpp)。模块入口见 [Editor 架构](../../architecture/app/editor.md#textureviewer-多纹理检查)，数学见 [二维画布](../algorithm/09-texture-viewer-canvas.md)。

### 来源与所有者

宿主回调返回 TextureViewerSource 值快照。资产和环境光来源通过 TextureAsset 或 shared_ptr<const EnvironmentLightResource> 保有资源，GetTexture 只借用其真实 RenderTexture。材质图集只保存名称、来源标识和描述，GetTexture 对这类来源返回空。文件候选可只有 Path，在用户确认后通过既有 AssetManager::LoadSync 加载；来源页只扫描元数据，不为整个工程预加载 GPU 资源。单个来源仍可重复添加为不同显示项。Id 只用于当前会话 UI，不是持久资源标识。

CollectTextureViewerSources 枚举当前工程 Content 中的图片资产、环境光管理器已经生成的 diffuse/specular 输出和材质参数管理器的驻留图集。它不调用 CollectProjectAssets，不遍历当前选择或环境光输入，不把同一数据在场景、快照和管理器中的运行时副本追加为候选。无路径工程快照仍由工程/组件持有并正常保存，只是不在这个查看入口中列出；仅有快照、没有 Content 源文件的纹理不会回退成 Runtime 行。

文件枚举使用单个局部路径集合去重：键为 weakly_canonical(absolute(path))，Windows 下按字符做大小写归一化，覆盖常见 ASCII 大小写别名，不承诺完整 Unicode 折叠、硬链接或内容去重。file:规范路径是候选和加载后同一文件的 UI Id，显示名为 Content 相对路径，区分不同子目录下的同名文件。每个路径仅查询已有 AssetManager 缓存，未加载时保留 Path；不为补足尺寸信息而解码整库，也没有额外 Asset/RenderTexture 指针索引或全局缓存。

环境光输出按环境结果与 diffuse/specular 类别形成独立 Id，显示输入资产名加 Diffuse IBL / Specular IBL；管理器默认结果显示 Default environment。输入名只是输出标签，不会因此添加输入行。多个真实不同但同名的输出用不与已有名称冲突的 [序号] 区分；序号不作为资源身份，也不保证跨次枚举顺序。即使输入源文件已不存在，生成输出仍由原 EnvironmentLightResource 所有者保证可查看。当前来源规则及验证见 [修正记录](../../dev/bugfix/故障与修复记录-2026-11-05.md#来源列表仅保留资产与环境光输出)。

EnvironmentLightResourceManager::GetResources 仅复制已构建结果的强引用，包括已存在的默认结果，不触发构建、预计算或 GPU 等待。枚举、Build、ReleaseUnused 与场景修改均在现有控制线程串行，未增加锁或异步访问承诺。来源页打开/Refresh 时才刷新快照；页关闭后下一 Tick 清空候选引用，未添加的环境结果可在后续显式清理时回收。

每个 Image 独有自己的 RGBA8 预览输出、中心位置、Mip/Slice 和源引用；源实际纹理不复制到新的资产。资产和环境光的预览包装另持同一源的类型化引用，以保证异步图提交期间有效，没有全局保活列表、Frame 管理或独立窗口渲染环境。

### 材质虚拟纹理图集

在 Texture Viewer 的列表空白处右键打开 Add textures，选择 Material virtual textures。打开来源页或点击 Refresh sources 时，TextureViewerSource::AppendMaterialAtlases 通过 ExecuteSync 在渲染线程调用 [MaterialShaderParameterManager::GetVirtualTextureAtlases](../../../src/Framework/Engine/Private/MaterialShaderParameter.cpp)。只读取已有图集，不触发材质绑定或纹理导入。每个用途最多一项，Id 为 `material-vt:` 加图集名。BaseColor、Opacity、Normal、ORM、Emissive 共用同一套枚举规则。数量按已驻留的逻辑纹理条目计算，同一纹理被多个材质共用只计一次。没有驻留条目时该用途不显示。

确认添加或点击 Refresh image 时，RenderPreview 在渲染线程按名称重新查询，避免来源页打开后资源释放或重建造成悬空引用。VirtualTexture::BindResidentTexture 将物理纹理交给预览图并沿用队列同步和访问记录。查看器只持有独立的预览输出，源页何时回收由材质表和访问 Fence 决定。图集已消失时提示刷新来源，已有快照仍保留。材质更新不会触发每帧重绘，Refresh sources 只更新候选，更新画布上的内容用 Refresh image。物理页排列和显示范围见[图集预览](../algorithm/09-texture-viewer-canvas.md#材质图集预览)。

#### 图集验证（2026-12-19）

- Windows x64 Debug 重新配置并编译 Tests 和 Langcher。Vulkan、OpenGL、DirectX12 分别运行 `Tests.exe -test=MaterialTableTest -rhi=<后端>`，均输出 MATERIAL_TABLE_TEST_OK 并正常退出。[测试代码](../../../src/Tests/MaterialShadingModelTest.cpp)覆盖未执行导入不出现在来源中、两种用途分组、共享纹理和页回收。
- 独立验证程序使用真实 TextureViewer 控件和预览代码。两个材质实例的五种用途分别绑定同名、红通道为 64 和 192 的 1×1 RGBA8 纹理，执行材质绑定图后，通过 ImGui 输入打开添加窗口、筛选图集并添加 BaseColor。五个用途各有一项，每项两张纹理。逐张读回预览，三后端像素 (30,30)、(170,30)、(30,160) 红通道均为 64、192、0。首个实例改用第二张基础色纹理后，下次 Collect 回收旧页，再刷新得到 0、192、0 和一张纹理。切回普通来源也能生成 1×1 预览，程序均正常退出。
- 首次验证误以为替换绑定时即回收旧页。实际 Collect 在登记新绑定前执行，首次验证程序断言失败后退出卡住，主动终止，隔离构建目录的旧 DLL 占用曾导致 LNK1168。移开占用副本、重新链接并按两次绑定分别核对后得到上述结果。初版预览清屏颜色与 D3D12 创建时指定的优化清屏值不一致，改用不透明黑色后复测未见 820 警告。
- `Langcher.exe -app=Editor` 确认编辑器窗口、场景及 GUI 首帧提交、正常关闭。主窗口未手工操作工程，图集交互和像素来自独立验证。全局 Shader 初始化仍有[已记录的 ScreenSpaceReflectionDepthPyramidCS 错误](../../dev/bugfix/故障与修复记录-2026-12-15.md)，未修改 SSR。多张预览的显存成本见[优化记录](../../dev/optimize/优化点-2026-12-19.md)。

### 输入、构图与实际完成点

Draw 收集增加/删除请求及子资源修改，下一 Tick 在 Window::Draw/NewFrame 之前消费。这样上帧 ImGui DrawList 指向的旧预览不会在其 CPU 录制过程中被替换。增加后、Mip/Face/Layer 改变或 Refresh image 才标记 dirty 并重新构图；画布平移、缩放和选择只影响 ImGui 顶点。中键在任意图片/空白上平移，不修改选择；InvisibleButton 接受 Middle，沿原窗口输入和捕获处理，没有新增原生捕获或场景输入转发。红 X/蓝 Y 主轴及标签同样只生成 ImGui 图元，位于图片背后。折叠时暂不提交预览，保留请求到可见后处理。删除预览和同步文件解码可能阻塞本帧，未加入后台加载或任意大小图片的显存预算。

TextureViewerPreview::Render 先等待原预览/源纹理各自 Tracker 的具体 QueueType/Value，再替换输出或源引用。RenderGraphBuilder 注册两者为 external texture，以普通 RDG 纹理参数声明完整源的 SRV 读取，以颜色附件声明输出写入，实际提交处继续由 Builder 更新访问 Fence。GUI 采样预览时，imgui_impl_rhi 在原提交位置转换状态并记录预览的最新 Fence，因此下次替换能覆盖最后 GUI 采样。输出来源的访问控制没有迁移到宿主，也没有 WaitIdle、ImageLayoutManager 或 RHI/RenderCore 接口修改。

Reset/析构等待预览和持有的资产或环境光源各自最后访问 Fence 后才释放，再解除类型化所有者。源若还被场景使用，等待值也覆盖其已记录访问；此协议仍要求修改/构图/销毁在既有控制线程串行，不意味着任意并发销毁安全。源引用移除后显式 ReleaseUnused 清理管理器无使用引用的结果，该方法本身不等待 GPU。

浮窗关闭后下一 Tick 清空列表；工程切换/关闭在原窗口完成点之后 Reset，随后才清空场景和 AssetManager。应用 Shutdown 先销毁窗口完成 GUI，再销毁 Viewer，Engine/RHI 仍由模块依赖保证存活。来源刷新/文件加载/Shader 缺失的标准异常显示在窗口状态中；失败不伪装成成功图像，已有源引用和合法预览保持正常所有权。主目录完整 Loop 的正常关闭及实际 Launcher 首帧范围见 [2026-11-04 验证](../../dev/bugfix/故障与修复记录-2026-11-04.md#textureviewer-多纹理画布与来源选择)。
