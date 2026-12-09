# AgentViewer 通信与线程归属

EditorApplication 拥有 AgentViewer，Inspector 借用该实例绘制标签。AgentViewer 负责 ImGui 控件及 UTF-8 字符串显示，Agent 持有本地会话和请求状态，OllamaClient 持有每次网络操作的地址和 WinHTTP 协议实现。Editor 的模块清单加载 AgentViewer，平台依赖是 WinHTTP，JSON 复用工程已有的 nlohmann/json。[使用说明](../../specification/agentviewer_spec.md)

## 请求、流式数据与取消

一次连接、模型查询或对话最多占用一个 `std::jthread`。UI 把设置和请求内容复制给 worker。WinHTTP 回调只更新本次句柄的操作状态、错误和字节计数，等待发生在 worker。关闭请求句柄后等到 `HANDLE_CLOSING` 再销毁回调上下文，因此取消时读缓冲仍然有效。应用退出时先请求停止，然后由 `jthread` 析构等待 worker 完成。 [OllamaClient](../../../src/Editor/AgentViewer/Private/OllamaClient.cpp)

流式读取把字节追加到缓冲区，以换行分隔 NDJSON，保留读包末尾的半条消息。收到 `done` 后才把本轮消息纳入下一次上下文。未完成、失败或被停止的消息可以显示，但不会出现在下一次请求的对话历史中。Worker 通过互斥队列发出消息增量和终止事件，Editor 每帧在绘制前消费事件。Stop 设定取消状态并唤醒等待，主线程丢弃取消请求的后续增量，收到终止事件后恢复发送控件。模型状态按连接、切换、推理完成与用户要求查询。卸载接口返回后短时复查 `/api/ps`，以实际驻留状态为准。 [Agent](../../../src/Editor/AgentViewer/Private/Agent.cpp)

## 本地验证

Windows x64 Debug 构建 `Langcher` 后，以 `-app=Editor` 启动 Vulkan 编辑器。从 View 打开 AgentViewer、连接 Ollama 0.6.5 并用 `deepseek-coder:6.7b` 得到中文回复，生成期间视口继续绘制，关闭窗口后进程正常退出。用同一份 Agent 和 OllamaClient 源码连接真实服务，检查了端口连接失败、`deepseek-r1:7b` 中文两轮上下文、推理取消以及卸载后 `/api/ps` 不再列出该模型。
