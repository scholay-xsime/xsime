# 截图 / Capsule 交互审计与密码文本兼容（2026-12-08）

对标对象：截图对 CleanShot X，Capsule 对 Paste。范围只限 macOS（`Sources/RimeBuffer/`），密码部分顺带看了其余四端。

说明：

- 全部结论来自读代码，没有构建、没有实机操作。标"需实测"的条目是从代码推断的。
- CleanShot / Paste 一侧的行为凭记忆写，没有在本机打开核对；标"(unsure)"的没有把握。
- 级别：P0 = 坏的、让人困惑的、或静默失败；P1 = 明显的摩擦；P2 = 打磨。量：S / M / L。
- 路径缩写：`Cap/` = `Sources/RimeBuffer/Capture/`；`CHWC` = `ClipboardHistoryWindowController.swift`；`CRV` = `ClipboardRailView.swift`；`Model` = `ClipboardHistoryModel.swift`；`CWC` = `CapsuleWindowController.swift`。

## 0. 三条贯穿全局的问题

1. **静默失败太多。** 截图、Capsule、贴图、取字在安全输入、租约拿不到、写剪贴板失败时都只写日志就 return。用户看到的是"按了没反应"。需要一个统一的非模态提示通道（现有 `ClipboardCopyToast` 宽度固定 208pt、停留 1.05s、不可点击，不够用）。
2. **截图和 Capsule 的热键都会把输入法切成 RIMES 且不切回**（`CaptureHotKey.swift:26`、`GlobalHotKeyController.swift:480-487`）。这两个功能不应该改变用户的输入源。
3. **安全输入保护是有意的，但没有告诉用户。** 密码管理要上线，这层保护应保留；要补的是"为什么现在不可用"的提示，以及保护结束后的自动恢复（录屏暂停、剪贴板收录）。

## 1. 截图（对标 CleanShot X）

### 1.1 结果卡片堆栈

| 级别 | 问题 | 证据 | 修法 | 量 |
|---|---|---|---|---|
| P0 | 卡片拖出成功后还留在屏幕上 | `Cap/CaptureUI.swift:417-423` 没有实现拖拽结束回调 | 拖拽开始淡出；结束且操作成功则 `close()`，失败恢复 | S |
| P0 | 自动关闭不看鼠标是否悬停或正在拖拽；关闭会释放文件租约，清理可能在放下前删掉文件 | `Cap/CaptureCoordinator.swift:651-652` | 悬停和拖拽期间暂停计时 | S |
| P1 | 双击卡片没有反应 | 预览未设 `clicked`，`Cap/CaptureCoordinator.swift:571-575` | 双击进入标注并收起卡片 | S |
| P1 | 只有"复制"会收起卡片；保存成功、贴图、进入标注后卡片都还在 | `Cap/CaptureCoordinator.swift:603-610` | 这三种成功后也收起 | S |
| P1 | 不能把卡片甩到屏幕边缘关闭；没有"全部关闭" | 无相关代码 | 拖向屏幕边缘关闭；右键菜单加全部关闭 | M |
| P2 | 没有右键菜单，悬停时没有 ⌘C / ⌘S / Esc | 无相关代码 | 补齐 | S |

### 1.2 标注编辑器

| 级别 | 问题 | 证据 | 修法 | 量 |
|---|---|---|---|---|
| P0 | 文字靠弹 `NSAlert` 输入和修改 | `Cap/CaptureEditor.swift:451-457,563-565` | 画布上原地编辑 | M |
| P1 | "完成"只保存工程，不进剪贴板 | `Cap/CaptureEditor.swift:292` | 完成 = 保存并复制（可配置） | S |
| P1 | ⌘C 没有绑定；没有单字母工具快捷键；只认退格删除 | `Cap/CaptureEditor.swift:362-381` | 补键位 | S |
| P1 | 选中标注后没有拉伸手柄，画错只能删掉重画 | `Cap/CaptureEditor.swift:99-102` 只画蓝框 | 8 个手柄，箭头两端可拖 | M |
| P1 | 缩放只能从菜单选；未缩放时滚轮无效；不能按空格平移 | `Cap/CaptureEditor.swift:42-48,295-301` | 捏合、⌘+滚轮、空格拖动 | M |
| P2 | 底部"拖出图片"图标是 `hand.draw`，看不出用途；拖出后没有反馈 | `Cap/CaptureUI.swift:428-448` | 换图标加文字；拖出成功给提示 | S |
| P2 | 从卡片打开编辑器后卡片还留着 | `Cap/CaptureCoordinator.swift:799-826` | 同 1.1 第 4 行 | S |

### 1.3 入口、热键、工具条

| 级别 | 问题 | 证据 | 修法 | 量 |
|---|---|---|---|---|
| P0 | 安全输入期间按截图热键毫无反应；贴图和编辑器被隐藏；正在进行的长截图被取消且已拼的段丢失 | `Cap/CaptureCoordinator.swift:129-148,232` | 保留保护，但弹提示说明原因；长截图先保存为未完成 | M |
| P0 | 默认 ⌘⇧4 / ⌘⇧5 与系统截图相同；记录下来的"被系统占用"状态没有任何地方读取 | `Cap/CaptureHotKey.swift:11,63-70` | 探测系统快捷键是否启用，设置里告警并给跳转（需实测注册返回值） | S–M |
| P0 | 错误一律用 `NSAlert.runModal()`；输入法进程里可能藏在别的窗口后面并卡住输入（需实测） | `Cap/CaptureUI.swift:256-260` | 统一改非模态提示，带重试 | M |
| P1 | 捕获插件停用后热键仍被占用，按下还会切输入法 | `Cap/CaptureHotKey.swift:26,41-72` | 停用时注销热键 | S |
| P1 | 截图热键会切输入法并最多等 350ms | `Cap/CaptureHotKey.swift:26`，`InputSourceAuthority.swift:62` | 截图路径不经过输入源切换 | S |
| P1 | 按键到出现十字光标之间有空窗（先抓完所有屏幕） | `Cap/CaptureCoordinator.swift:276,476-494` | 先出遮罩，快照到达再补画 | M |
| P1 | 只有两个全局热键；`"previous"`（重复上次区域）已实现但没有调用方 | `ShortcutPreferences.swift:144-145`，`Cap/CaptureCoordinator.swift:287` | 各模式可单独绑定，接上 previous | M |
| P1 | 工具条会激活 RIMES，截到的前台窗口是失焦外观（需实测） | `Cap/CaptureCoordinator.swift:206-226`，`Cap/CaptureUI.swift:329-333` | 工具条改 nonactivating | S–M |
| P1 | 工具条的比例锁会静默作用到区域、取字、滚动；热键路径却是自由比例 | `Cap/CaptureChrome.swift:148,204` | 只作用于画幅模式，或在遮罩上显示锁定状态 | S |
| P1 | 工具条全是无文字图标，两个按钮同为 `crop`；延时选了也看不到秒数；设置入口只在右键里 | `Cap/CaptureChrome.swift:113-121,156,172,184,191-200` | 画出秒数，加字母键位和齿轮按钮 | S–M |
| P1 | 延时倒计时面板在屏幕正中并抢焦点 | `Cap/CaptureCoordinator.swift:326,335` | nonactivating，放角落 | S |
| P2 | 延时不记忆，热键路径用不了延时 | `Cap/CaptureChrome.swift:147` | 持久化 | S |

### 1.4 选区

| 级别 | 问题 | 证据 | 修法 | 量 |
|---|---|---|---|---|
| P1 | 区域选区松手即截，不能调整；拖动中不支持空格平移、Shift、Option | `Cap/CaptureSelectionView.swift:91-94,183-185` | 拖动中支持修饰键；可选"先调整再确认" | M |
| P1 | 画幅模式只能整体拖动，点到框外就重画，方向键无效，只记尺寸不记位置 | `Cap/CaptureSelectionView.swift:63-68,151-155` | 存位置，加手柄和方向键微调 | M |
| P1 | 窗口截图没有阴影，漏掉 sheet、popover、菜单 | `Cap/CaptureEngine.swift:25,39`，`Cap/CaptureCoordinator.swift:435` | 阴影开关，包含子窗口 | M |
| P1 | 区域和窗口模式不能在遮罩内切换；区域模式下单击无反应 | `Cap/CaptureSelectionView.swift:49,183` | 空格切换，或单击截取悬停窗口 | M |
| P2 | 拖动前没有十字辅助线和坐标；放大镜简陋、靠边不翻转 | `Cap/CaptureSelectionView.swift:127,215,220-226` | 补绘制 | S–M |
| P2 | 每次拖动整屏重画全分辨率快照，大屏可能掉帧（需实测） | `Cap/CaptureSelectionView.swift:193-199` | 快照放 layer，选区用 mask | M |
| P2 | 冻结屏幕不可关；截图永不含鼠标指针；固定尺寸截图已贯通但没有入口 | `Cap/CaptureCoordinator.swift:229`，`Cap/CaptureEngine.swift:35`，`Cap/CaptureChrome.swift:204` | 加到设置 | S |

### 1.5 取字、贴图

| 级别 | 问题 | 证据 | 修法 | 量 |
|---|---|---|---|---|
| P0 | 贴图"锁定穿透"后不可点击、没有标识，解锁入口藏在工具条右键的设置里 | `Cap/CaptureCoordinator.swift:891,918`，`Cap/CaptureUI.swift:477` | 锁定角标；显式解锁入口 | S–M |
| P1 | 取字不自动复制，还多出一张卡片、一条历史和一个抢焦点的窗口 | `Cap/CaptureCoordinator.swift:536,546,861-876` | 识别后直接进剪贴板并提示，不建卡片 | S–M |
| P1 | 拖贴图本体是拖出文件，而不是移动贴图（需实测） | `Cap/CaptureCoordinator.swift:884-885` | 默认移动，⌥ 拖出文件 | S |
| P1 | 任意新截图都会把所有贴图关掉再重建，闪烁并丢透明度 | `Cap/CaptureCoordinator.swift:61-63,113-121` | 只在该记录输出变化时换图 | S |
| P1 | 贴图固定 430×310、控制行常驻、不在原位置、缩放不锁比例 | `Cap/CaptureCoordinator.swift:881-892` | 原尺寸原位置，控件悬停显示 | M |
| P2 | 没识别到内容时点"复制文字"会清空剪贴板 | `Cap/CaptureCoordinator.swift:869` | 空串禁用按钮 | S |
| P2 | 未指定中文识别语言，行顺序不按版面排，二维码链接没有"打开" | `Cap/CaptureEngine.swift:52-59` | 指定语言并排序 | S |
| P2 | 贴图没有右键菜单、⌘C、滚轮缩放；Esc 直接关且不可撤销 | `Cap/CaptureUI.swift:475-491` | 补齐 | S |

### 1.6 滚动截图、录屏

| 级别 | 问题 | 证据 | 修法 | 量 |
|---|---|---|---|---|
| P0 | 滚得稍快就"已暂停"，之后点"开始"没有反应，无法继续 | `Cap/CaptureScroll.swift:136,166-168,205` | 连续取帧，失配回退到上一个好帧并可续接 | M–L |
| P0 | GIF 超过 2 分钟录完才报错，MP4 留在库根目录，重启后才进历史 | `Cap/CaptureRecorder.swift:554,618`，`Cap/CaptureStore.swift:295-301` | 到时提示或自动停止；转换失败按 MP4 正常导入 | S |
| P1 | 选完区域后屏幕上没有选区轮廓；控制面板居中抢焦点，可能盖住内容 | `Cap/CaptureCoordinator.swift:525-529`，`Cap/CaptureScroll.swift:99,134` | 画边框窗口，面板贴在选区外 | M |
| P1 | Esc 或保护状态直接丢弃整段长图，没有确认；Esc 路径泄漏临时目录 | `Cap/CaptureScroll.swift:132`，`Cap/CaptureCoordinator.swift:146` | 先确认或存为未完成；清理目录 | S |
| P1 | 录制中途的失败原因立刻被"正在封装…"覆盖 | `Cap/CaptureRecorder.swift:495,547` | 原因用提示显示并带到卡片上 | S |
| P1 | 安全输入触发的录屏暂停不会自动恢复 | `Cap/CaptureCoordinator.swift:147`，`Cap/CaptureRecorder.swift:514,521` | 结束后自动恢复，暂停状态要醒目 | S |
| P1 | 停止录制入口弱：菜单栏计时点了没反应，没有停止热键，控制条在屏幕正中 | `Cap/CaptureRecorder.swift:510-519` | 点菜单栏即停，再按热键停 | S–M |
| P1 | 每次录屏先过一个约 25 个控件的表单 | `Cap/CaptureRecorder.swift:410-455` | 记住上次选项直接进选区，常用开关放选区旁 | M–L |
| P1 | 录制区域不可调整，录制期间没有区域边框 | `Cap/CaptureRecorder.swift:476-481` | 边框窗口加手柄 | M |
| P2 | "隐藏桌面图标"把壁纸也换成了深灰 | `Cap/CaptureRecorder.swift:96-100,141-144` | 只排除图标和小组件窗口 | S |
| P2 | 自动滚动每次把鼠标拉回中心，到底后还要手点完成 | `Cap/CaptureScroll.swift:165,224-231` | 到底自动完成 | S–M |
| P2 | 封装无进度；重复点"录屏"叠出多个设置窗口；摄像头录制时无预览气泡 | `Cap/CaptureRecorder.swift:300-316,366-367`，`Cap/CaptureCoordinator.swift:900-906` | 逐项补 | S |

### 1.7 历史、保存、反馈

| 级别 | 问题 | 证据 | 修法 | 量 |
|---|---|---|---|---|
| P1 | 截图后没有"自动复制 / 自动保存到文件夹"，保存每次弹对话框 | `Cap/CaptureCoordinator.swift:539-551,783-798` | 增加截图后动作偏好，默认自动复制 | S–M |
| P1 | 截图成功没有快门声或闪烁；卡片被挂起时零反馈 | `Cap/CaptureCoordinator.swift:253,554` | 快门声或选区闪一下 | S |
| P1 | 拖出或粘贴为文件时文件名是 `original.png` / `render-<uuid>.png` | `Cap/CaptureStore.swift:134,158`，`Cap/CaptureUI.swift:419` | 用可读的时间戳文件名 | S–M |
| P1 | 刚截的图在历史里删不掉，提示语把原因说成"编辑器或贴图" | `Cap/CaptureCoordinator.swift:625`，`Cap/CaptureStore.swift:223` | 删除时先关卡片 | S |
| P1 | 历史删除无确认、无撤销，直接删盘 | `Cap/CaptureHistoryView.swift:96-101,119-122` | 进废纸篓或可撤销提示 | S–M |
| P1 | 历史卡片菜单只有 编辑 / 收藏 / 删除；`showActions` 里已有更多动作但没有调用方 | `Cap/CaptureHistoryView.swift:86-103`，`Cap/CaptureCoordinator.swift:718-728` | 补全菜单，空格预览 | S |
| P2 | 全新用户看到的空状态是"没有匹配的捕获内容" | `Cap/CaptureHistoryView.swift:73` | 改文案 | S |
| P2 | 另存默认文件名含"/"且只到分钟，同一分钟会重名 | `Cap/CaptureCoordinator.swift:784`，`Cap/CaptureStore.swift:164` | 改格式 | S |
| P2 | 保留策略写死 30 天 / 10GB；设置面板只能右键进入，没有格式、1x、指针、声音、保存目录 | `Cap/CaptureStore.swift:62-63`，`Cap/CaptureCoordinator.swift:908-920` | 扩充设置 | M |

顺带发现的 bug：

- 热键截图的来源应用是旧值或空（`sourceName` 只在 `showLauncher` 里更新，`Cap/CaptureCoordinator.swift:204`）。
- 保护状态下保存成功的截图不出卡片，事后也不补（`:554`）。
- 窗口模式下回调被 guard 掉时遮罩留在屏上且无法取消（`Cap/CaptureSelectionView.swift:174`，`Cap/CaptureCoordinator.swift:451`）。
- 启动失败的空 `recording-*.mp4` 永远留在库目录（`Cap/CaptureRecorder.swift:117-131`）。
- 0.25s 的 `protectionTimer` 在插件停用时也不停（`Cap/CaptureCoordinator.swift:92`）。

## 2. Capsule（对标 Paste）

### 2.1 呼出、关闭、焦点

| 级别 | 问题 | 证据 | 修法 | 量 |
|---|---|---|---|---|
| P0 | 前台没有文本焦点时（Finder、桌面），底栏出来但方向键、Esc、回车、搜索全无效（需实测） | `CHWC:354-397,619-637` | 没有外部目标时退到可接收按键的面板 | M |
| P0 | 安全输入开启时热键静默无效 | `CHWC:334-339` | 提示"安全输入期间不可用" | S |
| P1 | 呼出把输入法切到 RIMES 且不切回 | `GlobalHotKeyController.swift:480-487`，`InputSourceAuthority.swift:56-60` | 记录并恢复原输入源 | M |
| P1 | 没有"点击外部关闭" | `CHWC:541-547,785` | 全局鼠标监视 | S |
| P1 | 重新打开停在上次的卡片和标签页 | `CHWC:348-351` | 打开时回到最新一条 | S |
| P1 | 无焦点且输入法非 RIMES 时多等 0.35s | `InputSourceAuthority.swift:62` | 无焦点目标时不等 | S |
| P2 | 出现和消失没有动画；切换 Space 后留在旧 Space | `CHWC:408,451,1678-1693` | 短动画；切 Space 即关 | S |

### 2.2 浏览、卡片

| 级别 | 问题 | 证据 | 修法 | 量 |
|---|---|---|---|---|
| P1 | 卡片不显示时间（写死隐藏），格式还是英文 "NOW/5M/3H" | `CRV:2579,2596-2602` | 显示并本地化 | S |
| P1 | 临时卡片无法看完整内容：没有空格预览，没有详情 | `CRV:1153-1154` | 空格打开预览浮层 | M |
| P1 | 文本预览把换行和制表符压成空格，代码和列表变成一坨 | `CRV:2604-2609` | 保留前几行 | S |
| P1 | 带图片表示的文本（Excel、Word、Keynote）被归为"图片"，不能存为笔记（需实测） | `Model:1548-1552` | 有纯文本时优先归为文本 | M |
| P1 | 触控板横向滑动方向疑似与系统相反（需实测） | `CRV:70,2130` | 横纵分别定符号 | S |
| P1 | 每次方向键全量重载，且在输入法主线程；一次打开触发 4–6 次重载 | `CRV:284-293,724-763,1300-1305`，`CHWC:348-352,410-411` | 选择变化只刷新两张卡；合并重载 | M |
| P1 | 只渲染前 200 张，之后只能靠搜索，没有"还有更多"提示 | `CRV:22,725` | 滚到尾部增量加载 | M |
| P2 | 链接、颜色、文件卡片只有文字；没有字数或尺寸等元信息 | `Model:1519,1564-1568`，`CRV:1907,2406-2412` | 色块、缩略图、元信息行 | S–M |
| P2 | 浏览中途有新复制，选择被抢到新卡，多选被清掉 | `Model:1495-1496` | 窗口可见时不改选择 | S |
| P2 | 保存的视频缩略图加载了却不显示 | `CRV:1085,2460,2482` | `showsMedia` 加入视频 | S |

### 2.3 搜索、过滤

| 级别 | 问题 | 证据 | 修法 | 量 |
|---|---|---|---|---|
| P1 | 搜索框有拼音组合时按回车，直接把选中卡片粘进目标应用 | `CHWC:659-670,1795-1811` | 组合活跃时回车先提交到搜索 | S |
| P1 | ⌘F 被吞掉但什么都不做 | `CRV:536` | 聚焦搜索 | S |
| P1 | 过滤只有 全部 / 文本 / 图片 / 其他，不能按应用或日期；搜索支持应用名但界面没提示 | `CapsuleModules.swift:63,117-137`，`CRV:34-37` | 加链接和文件过滤项，占位符说明 | S–M |
| P2 | Home / End / PageUp / PageDown 漏给宿主应用 | `CRV:574-577` | 统一接管导航键 | S |
| P2 | "收录已关闭"空状态没有开启按钮；搜索没有清除按钮 | `CRV:1352-1355,1746` | 补按钮 | S |

### 2.4 粘贴动作

| 级别 | 问题 | 证据 | 修法 | 量 |
|---|---|---|---|---|
| P0 | 底栏打开时未处理的 ⌘ / ⌥ 组合键全部漏给宿主应用：⌘↩ 会发送消息，⌘A、⌘Z、⌘⌫ 作用到宿主文本（已核对） | `CRV:552-554`，`CHWC:693-701` | 可见时默认吞掉带修饰键的按键，白名单放行热键 | S |
| P0 | 激活失败全部静默：读取失败、剪贴板被改写、保护态拒绝、上次未完成 | `CHWC:1005-1010,1030-1041,1130-1136,1166-1171` | 统一提示原因 | S |
| P1 | ⌘C 和悬停"复制"成功后没有提示，卡片还会跳到第一位 | `CHWC:1141-1148,1303` | 提示"已复制"；不滚动 | S |
| P1 | 没有"以纯文本粘贴"；⇧↩ 与 ↩ 相同 | `CHWC:39-54`，`CRV:584` | ⇧↩ 只写纯文本 | S |
| P1 | 多选粘贴结果不一致：纯文本无分隔拼成 "AB"，含富文本时多数应用只贴第一条（需实测） | `CHWC:1072-1082`，`ClipboardPasteboardArchive.swift:192-200` | 文本类用换行拼成单条 | S |
| P1 | 缺辅助功能权限时提示文字溢出、1 秒消失、没有授权入口 | `ClipboardCopyToast.swift:11-14,65-70,92-95`，`ClipboardAutoPaste.swift:209` | 宽度随文案，错误停留更久，可点击引导 | S |
| P1 | 多行文本直接插入，绕过终端的 bracketed paste，命令可能逐行执行（需实测） | `CHWC:1059-1082` | 含换行或超长时改走剪贴板加 ⌘V | S |
| P1 | 不能把卡片拖到其他应用 | 无 `beginDraggingSession` | 实现拖拽源 | M |
| P2 | 没有粘贴队列 | 无相关代码 | 后续轮次 | L |
| P2 | 超时后仍回报"已粘贴"；每次成功都弹提示；独立窗口模式的提示行写"PREPARE CLIPBOARD"但实际会自动粘贴 | `ClipboardAutoPaste.swift:154-165`，`CRV:941,960` | 成功不弹；按实际行为生成提示 | S |

### 2.5 整理、收藏

| 级别 | 问题 | 证据 | 修法 | 量 |
|---|---|---|---|---|
| P1 | 删除没有撤销，⌫ 立即永久删除 | `CRV:605-607`，`Model:819-849` | 软删除加可撤销提示和 ⌘Z | M |
| P1 | 没有自定义集合：不能新建、改名、排序、着色、拖入 | `CapsuleRailLibrary.swift:12-27,203` | 先做笔记内分组的最小版 | L |
| P1 | 同一个保存动作四种叫法：收入 Capsule、SAVE TO CAPSULE、迁移到笔记、收藏 | `CRV:1260`，`CHWC:1408-1414`，`CWC:3213` | 统一成"收入"（复制）和"移入"（移动） | S |
| P1 | 右键菜单动作少，有一项永远禁用，右键不会先选中该卡 | `CRV:1231,1258-1266,2534` | 补全并标快捷键 | S |
| P1 | 保存标签页里 ⌫ 和 ⌘S 静默无效，不能多选 | `CRV:594-603,668,848-866` | 走已有的删除确认；支持多选 | M |
| P1 | 紧凑编辑窗保存成功没有可见反馈 | `CWC:4139,4251` | 提示或自动回到底栏 | S |
| P2 | 编辑要离开底栏、开管理窗、手动保存 | `CHWC:823-828,1428-1487` | 文本类就地编辑并自动保存 | M |
| P2 | "清空"紧挨搜索框，4 秒内点两次即清空全部历史，不可撤销 | `CRV:2032-2051` | 移进菜单，用对话框确认 | S |

### 2.6 采集、可发现性

| 级别 | 问题 | 证据 | 修法 | 量 |
|---|---|---|---|---|
| P1 | 没有保留期限和容量设置（写死 10 万条、单条 256MB、总量 64GB） | `Model:138-140` | 加设置并显示占用 | M |
| P1 | 没有忽略应用名单 | `ClipboardPasteboardArchive.swift:450-454` | 按 bundle id 排除（密码兼容也需要，见 3.2） | M |
| P1 | 安全输入期间复制的内容永久丢失且无提示，常开终端安全输入的用户会觉得历史"时有时无" | `Model:1088-1098,1934-1946` | 标出"收录因安全输入暂停" | S |
| P1 | 提示行是 9pt 等宽全大写英文，窄屏下尾部被截断 | `CRV:940-973,1486` | 中文化，精简到 4–5 项 | S |
| P2 | 底栏里不能暂停收录；同一段文字从不同应用复制出现重复卡片；超限内容静默丢弃 | `Model:1218-1228,1700-1714` | 逐项补 | S |
| P2 | 无障碍标签混用英文；头部 10 个控件挤一行 | `CRV:1435-1438,2427` | 本地化，收进"更多" | S |

顺带发现的 bug：

- 看过密码详情后处于独立窗口状态，自动粘贴的目标被取成 RIMES 自己（`CHWC:991-999`），要么 ⌘V 发给自己，要么等满 0.9s。
- 面板的诊断日志在每次鼠标、键盘、滚轮事件都写盘（`CHWC:93-106,625-636`），滚动时是热路径。
- `secureInputTimer` 以 4Hz 常驻，底栏隐藏也不停（`CHWC:1648-1659`）。

## 3. 密码类型文本兼容（Buffer 与 Capsule）

### 3.1 现状

现有保护几乎全部依赖两样东西：系统安全输入开关（`IsSecureEventInputEnabled`），和剪贴板隐私标记。代码里没有任何随文本流转的"敏感"类型。

做得对的部分：

- 带 Concealed / Transient / 1Password 标记的剪贴板条目整条跳过（`Model:194-202,1082-1107`）。
- 密码卡正文用 ChaCha20-Poly1305 加密，不进云同步（`CapsulePasswordStore.swift:404-410`，`CapsuleCloudSync.swift:614`）。
- 密码复制带 Concealed + Transient 标记，60 秒后清空，自家历史不会回采（`CapsuleCardPasswordView.swift:6-28`）。
- 揭示有 15 秒 / 60 秒自动重锁，失焦、锁屏、睡眠立即隐藏。
- 日志规定不记用户文本并有 CI lint（`Log.swift:9-13`，`scripts/lint-log-privacy.py`）；遥测只有计数。
- Buffer 文本只在内存，不落盘；不读宿主字段的内容。

### 3.2 缺口

| # | 级别 | 缺口 | 证据 | 修法 | 量 |
|---|---|---|---|---|---|
| 1 | P0 | 无标记的密码（网页"复制密码"、终端）明文进入未加密的剪贴板历史库 | `ClipboardHistoryStore.swift:1064-1082` | 采集前加启发式和来源应用排除表 | M |
| 2 | P0 | 收件箱推送的正文明文持久化；远程密码若走这个入口必然落盘 | `Inbound/InboundBus.swift:24-26,392` | 敏感条目走纯内存路径，加过期和锁屏清除 | M |
| 3 | P0 | Buffer 里的密码可被 AI 动作和流式输入发给外部服务，没有敏感门 | `OfficialAIWorkspace.swift:382-391`，`StreamInputInferenceEngine.swift:58-75` | 有敏感 block 时禁用所有外发出口 | S–M |
| 4 | P1 | 主密钥是裸文件，与密文同目录，不在 Keychain；揭示口令不参与解密，默认口令编译在代码里 | `CapsulePasswordStore.swift:185-188,215,656-675`，`CapsuleRevealPasscode.swift:37-42` | 主密钥进 Keychain 或用口令派生包裹；强制改默认口令；失败退避 | L |
| 5 | P1 | macOS 今天无法向密码框投递（安全输入下 `insertText` 直接返回 false）。这是远程输入密码的硬阻塞 | `Delivery.swift:31-34`，`BufferDeliveryCoordinator.swift:509-513` | 先做技术验证：受控剪贴板加用户手动 ⌘V，或 AutoFill 凭据提供方扩展 | L |
| 6 | P1 | iOS 安全字段由系统换成系统键盘，第三方键盘不能做密码接收端 | `platforms/ios/App/RimesApp.swift:98` | iOS 接收端改走 Credential Provider 扩展，或只做发送端 | L |
| 7 | P1 | Buffer 的 `Block`、收件箱条目、`buffer_push` 都没有敏感字段 | `BufferModel.swift:209-237`，`LocalGateway.swift:1274-1277` | 见 3.3 | M |
| 8 | P1 | 设备配对、设备密钥、加密信封、重放保护都只有计划文档，代码未实现 | `docs/plans/device-transfer-lan-relay.md:80-150` | 按该计划实现，信封头加敏感类型和短过期 | L |
| 9 | P1 | Buffer、Capsule 窗口都可被录屏和共享，包括揭示中的密码 | 全目录无 `sharingType` | 揭示期间和有敏感 block 时设为不可共享 | S |
| 10 | P1 | Buffer 显示明文，没有遮蔽渲染 | `BufferInlineView.swift` | 敏感 block 画圆点，按住才显示 | M |
| 11 | P1 | 含密码的笔记明文落盘并明文进云盘，只有一句提示 | `CapsuleStructure.swift:165-175` | 命中启发式的笔记默认不同步，或强提示迁移 | S–M |
| 12 | P2 | 在 Buffer 或普通字段里用 Rime 打密码会进用户词库；macOS 没有无痕模式（Android 有） | `platforms/android/.../RimesInputMethodService.java:229,254` | 敏感态切到不学习的会话 | M |
| 13 | P2 | 密码复制没设仅限本机，可能经通用剪贴板到其他设备（未实测）；60 秒清除依赖进程存活 | `CapsuleCardPasswordView.swift:19-26` | 加仅限本机选项，退出时清除 | S |
| 14 | P2 | 不识别 `AutoGeneratedType` | `Model:194-198` | 补标记 | S |
| 15 | P2 | 密码的标题和摘要是明文 | `CapsulePasswordStore.swift:851-866` | 可选加密元数据 | S |
| 16 | P2 | 明文以 `String` 持有，不清零 | `CapsuleCardPasswordView.swift:137-145` | 用可清零的字节缓冲 | M |

没有确认的：密码编辑器的撤销栈和无障碍暴露；`master-key` 是否会被备份流程带走；Marine / Chrome 桥发送的上下文内容；截图是否会拍到揭示中的密码。

### 3.3 建议：一个跨层的 `TextSensitivity`

```
定义位置：Shared/Sensitivity/（规则 + 测试向量，五端共用，各端各自实现）

enum TextSensitivity { normal, oneTimeCode, secret }
struct SensitiveEnvelope { sensitivity; expiresAt; originDeviceID?; payload: 可清零字节 }

来源即定级，只升不降：
  Capsule 密码卡、远程密码信封、带 Concealed 标记的剪贴板 → secret
  验证码来源 → oneTimeCode
  派生内容（翻译、AI、切片）继承源 block 的最高级别

secret 时各层必须遵守：
  1 模型    Block / 收件箱条目 / 设备信封头都带 sensitivity + expiresAt
  2 入口    不持久化；buffer_push 不接受 secret
  3 存储    不进剪贴板历史、收件箱库、笔记、云同步、移动端本地历史
  4 日志    只记标签和长度，加 lint 断言
  5 学习    切到不学习会话；遥测只留计数
  6 出口    AI、流式输入、翻译、朗读、Marine、远程镜像一律拒绝
  7 显示    遮蔽渲染；窗口不可共享；无无障碍文本、无拖拽
  8 剪贴板  只用 Concealed + Transient + 仅限本机 写入，定时清除
  9 投递    单独的密码投递通道，逐次用户确认；投递或过期后立即清零
 10 生命    到期、锁屏、切换应用、睡眠时销毁
```

每个出口配一条 smoke 断言。`oneTimeCode` 只需要其中 2 / 3 / 5 / 6 / 10，可以先随验证码功能落地，再扩到 `secret`。

## 4. 建议的优化顺序

**第一轮：小改动、收益最大（大多是 S）**

1. Capsule：带修饰键的按键不再漏给宿主（2.4 第 1 行）。
2. 统一的非模态提示通道，接上截图、Capsule 的静默失败和安全输入提示（0 节第 1、3 条）。
3. 截图卡片：拖出即收起、悬停暂停计时、双击标注、保存和贴图后收起（1.1）。
4. 截图和 Capsule 热键不再切输入法（0 节第 2 条）。
5. Capsule：组合态回车不误粘贴、点击外部关闭、打开回到最新、⇧↩ 纯文本粘贴、显示时间。
6. 截图后自动复制加快门反馈；取字直接进剪贴板。
7. 密码：有敏感内容时禁用 AI 外发出口；窗口不可共享（3.2 第 3、9 行）。

**第二轮：中等改动**

8. Capsule 无文本焦点时键盘可用；删除可撤销；重载性能。
9. 选区修饰键、手柄、记住位置、重复上次区域。
10. 贴图：锁定陷阱、拖动即移动、不再整体重建。
11. 编辑器：文字原地编辑、拉伸手柄、快捷键。
12. `TextSensitivity` 类型落到 Buffer 和收件箱；剪贴板采集的启发式和应用排除表。

**第三轮：大改动，需要先做技术验证**

13. 向密码框投递的可行方案（macOS、iOS 各一个验证）。
14. 主密钥进 Keychain。
15. 设备配对和加密信封。
16. 滚动截图连续取帧；录屏流程重排；Capsule 自定义集合。
