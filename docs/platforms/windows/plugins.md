# Windows 的 Buffer 插件与学习工具

1.2.2 之后加入。规则部分来自 `OfficialPlugins/native/shared/` 的可移植 C++，由
`scripts/prepare-official-plugins.py` 复制到 `native/src/plugin_core/`；这里只写 Windows 的
界面、网络、存储和声音。新加的插件都不自动启用，由用户在“插件”页打开。

| 插件 | Windows 上的样子 | 主要源码（`native/src/workbench/`） |
| --- | --- | --- |
| Claude | 经本机的 Claude Code；AI 页选择卡片，模型和思考深度分开保存 | `claude_cli.cpp` |
| 润色、LaTeX | Buffer 里各自记住连接器；只交出完整的一段结果 | `runtime.cpp` |
| 意识流输入 | 连续全拼，候选整句按块送出；停顿快慢和候选数可选 | `runtime_stream.cpp` |
| Reference | 观点 → 检索词 → Minicod 论文 → 带夹注正文与文献；六种格式 | `reference_writer.cpp` |
| 词库学习 | 按天回顾、删除可撤销、需要时评分 | `lexicon_review.cpp`、`lexicon_review_ui.cpp` |
| 摩斯电码 | 自己的窗口；空格拍发，Enter 放入 Buffer 暂存 | `morse_window.cpp` |
| 电音演奏 | 自己的窗口；40 键、架子鼓、加花、两轨 Loop | `music_window.cpp`、`music_engine.cpp` |

## 共同规则

- 平常打字不等待这些插件：没有选中它们时不启动线程、不联网，也不打开声音设备。
- `Runtime` 是唯一发布 AI 结果的地方。切换插件、停用插件或连接器、改设置、锁屏都会撤回
  正在进行的请求；回答不完整或格式不对时保留原文。
- AI 写出的文字带“AI 生成”标记，进入收件、胶囊和暂存后仍保留。

## Reference

检索密钥保存在 Windows 凭据管理器（`RIMES.Windows.Reference`），只发给 Minicod：不跟随重定向、
不写入设置文件、日志或给 AI 的问题。AI 只收到观点和检索到的论文；回答里引用了没有检索到的
论文时整段拒绝。

## 词库学习

Rime 用户词典在导出时会关闭，所以每天的记录等键盘和鼠标停下 60 秒后才做，正在组字时不做。
删除前备份，最多保留 10 份，每一轮都可以撤销。评分默认关闭，打开后只把词本身发给用户自己的
ChatGPT 连接器，编码和次数不发送。

## 摩斯电码与电音演奏

两者不出现在 Buffer 的上下切换里，因为它们占用键盘；从 Buffer 的插件菜单或“插件”页打开。
按键只在自己的窗口在前时有效，离开窗口立即松开按键，音乐同时停止。窗口不使用输入法上下文，
所以空格和字母不会变成候选。

电音按键盘上的位置识别（扫描码），与键盘布局上印的字母无关。计时线程约每 3 ms 走一次；
Windows 10 1803 之前没有高精度计时器，节奏会粗一些。声音走 WASAPI 共享模式，缓冲约 20 ms；
没有声音设备时窗口会说明。架子鼓采样 `Black_Pearl_4_LV2.sf2` 与 Mac 用的是同一个文件
（19.4 MB，CC BY-SA 3.0，说明见 `AVL-README.txt`），随安装包放在 `x64/music/`。

## 与 macOS 的差别

- LaTeX 只从文字描述生成。
- 意识流输入不能把并击写入原始拼音行。
- 词库学习的评分进度显示在它自己的窗口，不进 Mailbox。
- 摩斯电码和电音演奏是独立窗口，不在 Buffer 内；速度（BPM）用按钮和菜单选，不能直接键入。
- 混响与 Mac 不是同一个算法，长度和能量相同。

## 测试

`RimesRuntime`（润色、LaTeX、Reference、意识流输入）、`RimesClaudeConnector`、`RimesLexiconReview`、
`RimesInstruments`、`RimesOfficialPlugins`。测试使用假的连接器、检索和词典，不联网；声音测试
读取合成器的输出，不打开设备。真实账号、真实检索、真实声卡和手感需要真机。
