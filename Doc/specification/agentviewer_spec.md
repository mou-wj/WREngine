# AgentViewer

## 本地对话

在 Editor 的 View 工具栏点击 Agent Viewer。右侧 Inspector 显示 AgentViewer 标签，选中场景节点时可在同一区域切换到 Node Properties。关闭 AgentViewer 标签保留本次 Editor 运行中的会话；退出 Editor 后会话释放。

Ollama 由用户在引擎外运行。默认地址为 `http://127.0.0.1:11434`。点击 Connect 查看模型列表，选择模型后发送消息。Enter 发送，Shift+Enter 换行。Stop 停止本次请求，New chat 清空会话和输入框，Clear chat 保留输入中的草稿。模型设置在发送时快照，Thinking 选项依赖服务报告的模型能力，模型独立返回的 thinking 字段折叠显示。

模型在实际推理时由服务加载。Model status 查询当前状态，Keep alive 控制后续推理的驻留时间，Unload model 请求释放所选模型，并依据服务返回的进程列表更新结果。[通信实现](../key_implemetion/performance/22-agent-viewer.md)
