# 官方服务：接入 xsime.com（账号与犀术AI）

状态：客户端已实现（macOS、iOS、手表）。入口在所有构建里都显示，App Store 构建也一样；把 `ServiceAccountsEnabled` 设为 false
可以在本机隐藏。macOS 的入口是设置里的"账号"（侧栏第二项），`RimeBuffer service-account` 打开的是同一页。2026-12-15 写成，2026-12-23 加入会员、
多个周期的次数、模型公示和对话保存的说明。站点一侧 2026-12-16 已经就绪（见下），客户端还没有发布过带账号入口的版本。

背景见[官方服务提案](official-service-accounts-sync-ai.md)文首的更新：官方账号和内置 AI 不再由 `xsime-server` 提供，
改由 xsime.com 站点提供。站点把 `/api/account/*` 和 `/api/ai/*` 转给它背后的 RSSD Center；客户端只和 xsime.com 说话，
手里只有自己用户的令牌。接口约定以 rssd-center 仓库的 `rssd/SITE-SERVICES.md`（"Clients"一节）为准。

## 登录

1. 客户端生成 PKCE 的 `codeVerifier` 和 `state`，用系统的登录窗口（`ASWebAuthenticationSession`）打开
   `https://xsime.com/account/authorize/`，带 `client_id=xsime`、`redirect_uri=xsime://sign-in`、`code_challenge`、
   `code_challenge_method=S256`、`state`。
2. 用户在这个网页上登录或注册（邮箱加密码），确认"犀术输入法请求登录"。密码只在网页里输入，客户端看不到。
3. 网页跳回 `xsime://sign-in?code=…&state=…`。客户端核对 `state`，再到 `POST /api/account/token` 用授权码和
   `codeVerifier` 换令牌。用户在网页上点取消时带回 `error=access_denied`，客户端按"已取消"处理，不报错。
4. 令牌存在钥匙串（iOS 是 App 与键盘共用的钥匙串组），不同步、不导出。

和原提案的差别：没有邮箱验证码，登录也不用设备密钥签名。设备密钥只用于自己的设备之间，见[设备互认](../protocols/pairing.md)、
[信封](../protocols/envelope.md)和[设置同步](../protocols/settings-sync.md)。站点目前不发邮件，忘记密码要找站长拿重置码；
改密码在网页上做（设置页里有"在浏览器里管理账号"）。

## 令牌

- 访问令牌 1 小时，刷新令牌从最后一次使用起 90 天。刷新会同时换掉两个令牌，旧的访问令牌立刻作废。
- 旧的刷新令牌在新的一对第一次用到之前仍然有效：应答丢了，就拿手里的旧令牌再要一次，前一份没用过的应答随之作废。
  新的一对用过以后旧的再出现，服务端就当作被盗用，结束这次登录。
- 所以 App 和键盘扩展不能同时刷新。两边用共享的锁文件轮流，后到的一方直接采用已经换好的令牌（`ServiceAccount.refreshed`）。
  等 10 秒还没轮到就抛出 `refresh_busy`，和服务端暂时故障一样处理：登录不动，下次再试。只有锁文件打不开时才不加锁直接刷新。
- "换令牌并存好"整段放在向系统要来的后台时间里（`BackgroundTime`：App 用 `beginBackgroundTask`，键盘用
  `performExpiringActivity`），时间用完就取消请求、放开锁。iOS 会直接结束挂起时还拿着共享文件锁的进程（`0xdead10cc`）。
- 服务端明确表示登录已结束（`account_grant_invalid`、`account_client_unknown`、401）时，本机清掉会话，界面回到未登录。
  网络不通、限流（429）和服务端故障（5xx）不清会话。
- 设备被从账号里移除时，刷新的应答多带 `error.reason: "device_removed"`（`ServiceError.reason`），账号页显示
  "这台设备已从账号里移除，请重新登录"。先知道的常常是键盘，所以登录结束的原因也记在钥匙串里，下次登录或用户自己退出时清掉。

## 注销账号

App 内可以注销（App Store 要求）。已登录时设置页最下面有"注销账号…"：

1. 先用两句话说明后果：账号、会员、对话和同步的数据永久删除，不能恢复，法律要求留存的记录除外；本机的词库和设置不受影响。
   账号属于站点的账号池：注销后，所有共用它的网站和应用都不能再用它登录，所有设备上的登录立即结束。
   同一个邮箱以后可以重新注册，但那是一个新账号，会员不会跟过去。
2. 用户在 App 里再输一次这个账号的密码确认。密码只放在这次请求的请求体里，不保存、不进日志。
3. 客户端带访问令牌调 `POST /api/account/delete` `{password}`，应答 `{deleted: true}` 后清掉本机会话，
   界面回到未登录并显示"账号已注销"。
4. 密码错返回 `account_wrong_password`（403），提示"密码不正确"，会话不动；断网、限流、服务端故障同样不动会话。
   访问令牌快过期时先刷新再调，和其他带令牌的调用一样。

接口约定见 rssd 仓库 `docs/app-sites.md` 的"注销账号"一节（scholay-rssd/rssd#277、scholay-rssd/rssd-center#106）。

## 犀术AI

- 登录后，客户端带令牌读 `GET /api/ai/session`，得到剩余次数和模型公示。应答正常就有犀术AI；
  站点没开 AI 时返回 403，就没有这个 Provider；`limit` 是 0 时也没有，账号页说明原因。
- **用户不选具体模型，客户端也不按模型名做任何判断。** 请求里的模型名固定为 `xsime-ai`，不在站点模型列表里，
  站点就用自己设置的默认模型回答。换型号只改站点设置，客户端不用发版。
- Provider 的基地址是 `https://xsime.com/api/ai/v1`，鉴权用访问令牌，没有 API key。
- **犀术AI 用 messages 格式交互**：请求发到 `…/messages`，`system` 单独一项，流式应答是 `message_start` …
  `message_stop` 事件。Center 负责和上游格式互转（scholay-rssd/rssd-center#108），也接受 OpenAI 兼容格式；
  用户自己配的 Provider 仍走 `…/chat/completions`。思考档位用这个格式的 `thinking` 开关和 `budget_tokens`。
  - 共享层：`AIWireFormat`、`AIMessagesFormat`（把 chat 请求体转成 messages 格式）、`MessagesTextDecoder`。
    iOS 键盘经 `AIRequest.make` / `AIClient` 自动走这条路。
  - macOS：`BuiltInAIMessagesOperation`，提示词仍由原来的请求构建器生成再转换，结果解析与其他 Provider 相同。
    逐字猜测用到的 `response_format: json_object` 在这个格式里没有对应项，只靠提示词要求 JSON。
  - 上线顺序：先部署 Center 并在 xsime.com 的 nginx 放行 `location = /api/ai/v1/messages`，再发客户端；
    反过来的话，新客户端在线上会拿到 404。
- 内置 AI 不是端到端加密的：用户主动提交的文本经站点和 RSSD Center 转给阿里云百炼。

### 次数

- 站点可以同时按几个周期计数，应答的 `windows` 逐个列出：`period`（`day`、`fiveHours`、`week`、`month`）、`limit`、
  `remaining`、`resetsAt`。除了 `day` 按站点的日期算，其他周期从其中第一次使用开始计时，还没开始时 `resetsAt` 是 `null`。
  账号页每个周期一行，不认识的周期忽略；旧版站点不给 `windows`，就按"每天"显示外层的 `limit` 和 `remaining`。
- 用完时返回 429，`ai_daily_limit`、`ai_five_hour_limit`、`ai_weekly_limit`、`ai_monthly_limit` 各有一句准确的提示，
  并从 `windows` 里取恢复时间；应答本身不带时间。`ai_rate_limited`（问得太快）和 `ai_site_budget`（全站当天用完）另有各自的提示。

### 同意

- **同意只在登录时问一次**（所有者 2026-12-23 定）。xsime.com 的注册和登录页有一个勾，不预先勾上："我已阅读并同意《隐私说明》，
  发给犀术 AI 的内容会交给阿里云处理"。登录成功就能用犀术AI，Mac、iPhone 的 App 和键盘、手表都不再弹同意页。
  依据是苹果审核指南 5.1.2(i)：交给第三方 AI 之前要说清楚并取得明确许可。所以这个勾和《隐私说明》要先上线，客户端才能送审。
- 不想用的人在账号页关掉"用作键盘的 AI 服务"，或者退出登录。用户原来选了自己的服务时，登录不改他的选择。
- Mac 上登录后，犀术AI 就是文本 AI。用户选过别的，或者默认的 Codex 已经登录时，不改他的选择，账号页留一个"用作文本 AI"的按钮，
  按下也不再问。《隐私说明》的链接就在旁边。
- 用户自己配的服务照旧：第一次发送之前键盘面板先问，因为那是发给别家（`ProviderConfiguration.needsConsent`）。
  同意记在 `AppConfiguration.consents`，值是接口地址。
- 界面和网页的文字都写明了阿里云。换成别的公司，要改文字、发新版客户端，并在网页上重新请用户同意。

### 意识流输入和次数

意识流输入（macOS）默认用"AI API"这个连接器，也就是用户选中的 AI 服务；选中犀术AI 时，它就用犀术AI。

- 现在的按键先进 Rime 组词，每上一次词就**立即**把整段重新发一次，不等停顿；插件设置里的三档节奏（停顿 0.14 / 0.22 / 0.35 秒）
  只对退格一类的改动起作用。英文模式下每个字母都会触发一次。同时最多两个请求在途，后来的合并。
- 2026-12-23 用插件的真实代码和计时器、假的 AI 实测（平衡节奏，首字 0.6 秒、全文 1.5 秒）：

  | 打字方式 | 一分钟的请求数 | 第 11 次请求出现在 |
  | --- | --- | --- |
  | 每次上两个字，每分钟 40 / 60 / 90 字 | 19 / 26 / 39 | 32 / 25 / 15 秒 |
  | 整句（八个字）一次上，每分钟 40 / 60 / 90 字 | 4 / 7 / 9 | 没有到 |
  | 英文模式，每分钟 200 个字母 | 85 | 6 秒 |

- 站点默认每个账号每分钟 10 次（`perMinute`），第 11 次起回 429 `ai_rate_limited`，提示"请求太频繁，请等一分钟再试"。
  原文不会丢，被拒绝的请求也不计次数，但猜测停在那里，到这一分钟结束才恢复。
- 每次请求都算一次，中途被新请求顶掉的也算（模型已经开始回答时）。普通账号每天 30 次，逐词输入一两分钟就用完；会员每天 200 次，
  按每分钟 10 次算，连续用 20 分钟。
- 意识流输入是唯一会自己发送文字的功能，所有者 2026-12-23 定：它的正文不保存。发给犀术AI 的每次请求都在请求体里带
  `"request_source": "typing"`，站点看到就不留这次的提问和回答，没通过安全审核的除外。其他功能不带；用户自己接的连接器也不带，
  免得把多余的字段发给别家。账号信息里没有 `improve` 时也不带：那是旧版站点，会把不认识的字段转给模型。
  从插件到实际发出的请求体，由 `built-in-ai-smoke` 检查；站点真的没留，由 `account-e2e` 检查。
- 选中的 AI 服务是犀术AI 时，"通用 Open API（OpenAI 兼容）"这个连接器在界面上就叫"犀术AI"（`AITextProviderKind.displayName`），
  包括插件设置里的"猜测模型"和等回答时的"犀术AI 正在处理"。"猜测模型"选的是它时，下面有一行："打的字会自动发给犀术AI，正常内容不保存。"
  （`MacBuiltInAI.typingNote`）

### 模型公示

- 网信办要求写明所用模型的名称和备案号。`GET /api/ai/session` 的 `disclosure: {model, filing}` 是所有者在 Center 填的原话，
  客户端照着显示；没填时用内置的 `BuiltInAI.bundledModelNotice`（通义千问大模型，ZheJiang-TongYiQianWen-20230901；
  来源是网信办 2024-04-02 公告的已备案名单和阿里云的公示页）。它只用来显示，请求里不用。
- 显示的位置：账号页（两个平台）、iPhone 设置里的 AI 服务、键盘的插件面板、手表。

### 对话的保存、标识和举报

- 站点保存登录用户的对话。存什么、存多久只写在《隐私说明》（https://xsime.com/privacy/ ）里，界面上只有一两句话和它的链接。
  给安全审核的副本，每个人的都保留 30 天。
- **"帮助改进犀术AI"默认开着，在账号页可以关掉。** 开着时对话最长保存 6 个月，用来改进回答；关掉时站点马上删掉为此保存的对话，
  以后只留安全审核的副本。站点在应答的 `account` 里带 `improve`：`true` 或 `false`；没有这个字段说明站点是旧版，就不显示开关。
  选择跟着账号走，在一台设备上改了，其他设备下次问 `me` 时看到，平时的 AI 请求不带任何标记。
  改的时候调 `POST /api/account/improve` `{agree, notice}`（`notice` 是 `BuiltInAI.improveNotice`，也就是开关下面那句话的版本），
  应答 `{improve}`。应答丢了时客户端再问一次 `me`，显示站点实际记下的选择。
- 账号页可以删除对话：请求体里 `conversation_consent` 为 `"withdrawn"`，站点删掉为改进回答保存的对话，
  不问模型、不扣次数，应答 `{"conversations":"deleted"}`。安全审核的副本到期才删，"帮助改进"的选择不变。平时的请求不带这个字段。
- 内容没有通过站点的安全审核时返回 `ai_content_refused`，流式回答的中途也会来（事件里的 `error.code`）。
  哪种情形都只说一句话，已经显示的部分先移除。键盘不会为了换一种参数写法把同样的内容再发一次，手表也不给"再问一次"。
  Mac 由 `BuiltInAIMessagesOperation` 把已经显示的块换成"…"，再报告失败。多数界面失败时本来就会清空；意识流输入会留着，
  所以缓冲区这时只显示原因（`shownSnapshot`），接着打字就重新猜。
- AI 写的内容旁边一直显示"AI 生成"（GB 45438-2025）：键盘在结果行末尾，手表在回答下面。用户自己的 AI 服务同样标识；
  Apple 本地翻译不标。
- Mac 上显示"内容由 AI 生成"（`AIGeneratedLabel`）：缓冲区在工具栏右侧，有 AI 写的内容时一直在，生成途中的思考摘要也算；
  Mailbox 在每条回答的时间旁边。外部插件只准备提示词、由本机连接器写出来的结果同样标识。从 Mailbox 的对话加入缓冲区的回答仍有标识；
  发到手机、或者因为网页已经变化而进了收件的结果，标题以"AI 生成"开头。实时翻译（Apple 本地）和 Morse 不标，以后新增的缓冲插件默认标。
- 账号页有"举报犀术AI 的回答"，打开一封空白邮件，不自动附上内容。

### iPhone 和手表

- iPhone 的六个官方插件都随 App 自带并默认启用，登录后不用再到插件页下载；用户停用过的保持停用。
- 没登录时，AI 助手、AI 作诗和 AI 服务三页有登录入口。键盘里只说明去哪里登录，不放按钮：审核指南 4.4.1 不允许键盘打开别的 App。
- 手表没有自己的登录，向 iPhone 要服务地址和当前的访问令牌（`WatchAIHandoff`），令牌到期就结束；刷新令牌不离开 iPhone。
  次数用完和没登录各有一句提示。登录信息只在 iPhone 解锁时读得到，所以手机锁着时手表拿不到新令牌，只提示先解锁。

## 会员

会员由站点所有者在 Center 里发给账号，可以带截止时间，也可以不带。**客户端里没有购买、开通、升级或续费的入口，
也没有这类字样**；普通账号在界面上看不到"会员"这一行。字段以 rssd-center 的 `rssd/SITE-SERVICES.md` 为准。

- 站点在应答的 `account` 里带 `membership`：普通账号是 `null`，或者没有这个字段；会员是 `{plan, until, entitlements}`。
  `until` 是 ISO 8601 的时间（带不带毫秒都读），`null` 表示没有截止时间。`entitlements` 认三项：`ai` 是可用的犀术AI
  次数更多（具体多少由站点决定，客户端只显示 `GET /api/ai/session` 返回的次数），`relay` 是在自己的设备之间传文字，`sync` 是设置同步。
- `membership` 读不全（没有 `plan`，或 `until` 不是读得懂的时间）时按普通账号处理。读不懂的截止时间不会显示成"长期有效"。
- 会员状态和令牌一起存在钥匙串里的会话中，换令牌和刷新令牌的应答都会更新它。
- 打开账号页时，客户端同时问 `GET /api/account/me` 和 `GET /api/ai/session`，两个都答了再显示；App 回到前台、
  距上次超过 10 分钟时也问一次。所有者刚发放或收回的会员，这时就能看到，不用等令牌刷新。账号在网页上补了邮箱和密码，也是这时看到。
- 站点不提供 `me`（404 等）、应答读不懂、或者服务端故障时不报错，沿用上一次换令牌得到的内容；连不上网照常报错。
  把 `me` 的结果写回会话时拿着刷新用的那把锁，并在锁内重新读一遍，不会把键盘扩展刚换好的令牌盖回旧的；没拿到锁就不写。
- 过了 `until`，界面不等服务端回答就按普通账号显示。显示的日期是会员覆盖的最后一天。

## iPhone 上的设备、信箱和设置同步

协议和密钥见 `docs/protocols/`，几端共用的代码是 `Shared/Sources/RimesCore/` 里的 `Device*.swift` 和 `SettingsSync.swift`。
iPhone 一侧的约定：

- 入口在"我的 → 我的设备"（扫电脑上的二维码配对、改名、移除）、"插件 → 信箱"（收到的文字）和"设置 → 设置同步"（默认关）。
  键盘里有新收件时工具栏上出现信箱键；信箱也在齿轮菜单和缓冲区面板里。配对电脑后，缓冲区的纸飞机键就是"发送到电脑"，按住选电脑；上屏照旧用回车键。
  电脑是 Mac 时，按住还可以选"连续打"：写完一句自动发一句，规则见[设备间传字](device-transfer-lan-relay.md#手机上的连续打)。
- 登录成功后马上登记为账号里的设备，电脑的列表里就有这部手机，不用先打开"我的设备"。
- App 只在前台保持连接（`DeviceLinkLife`）。键盘弹出、打开信箱和发送时各问一次（`KeyboardDevices`），打字从不等它；
  没连上时键盘不会自己再试，提示写"请稍后再试"。只有"连续打"会在 20 秒内再试，发出后过几秒取一次回执。
- 没开"完全访问"时，键盘只能看 App 已经收下的文字，不联网，也不能删除和发送，界面会说明原因。
- 收到的文字存在 App 和键盘共用的目录里（`DeviceInboxStore`），一条一个文件，手机锁定时读不了，不进系统备份，
  最多 1000 条或 32 MB，满了以后留在服务器上等。它不自动上屏，不自动进缓冲区或剪贴板；退出登录后仍在，由用户删除。
  App 和键盘谁改了信箱，就用系统通知让另一边重看一遍，通知里不带内容（`DeviceInboxSignal`）。
- 同步哪些项由 `SyncedSettings` 定，iPhone 怎样读写它们在 `MobileSyncedSettings`。
- 没有会员时只显示"这是会员功能。"。收文字和看设备列表不需要会员。
- 设备的时间不对时，"我的设备"、信箱、设置同步和键盘都说明原因，没发出的文字留在缓冲区。密钥这时交不过来，
  所以设置同步页不说"正在等密钥"，也不给"重置同步"。服务器还没有设备接口时写"这个服务暂未开放。"；
  开放以后，开着同步或配对过设备的会自己恢复，其他的重新打开"我的设备"或往下拉就好，不用重新登录。
- 调试构建用另一套设备密钥和目录，不会用掉正式版的。

## 代码

| 文件 | 内容 |
| --- | --- |
| `Shared/Sources/RimesCore/ServiceClient.swift` | 站点接口的无状态客户端：登录地址和 PKCE、回跳地址的核对、换令牌、刷新、吊销、注销账号、账号现状（`me`）、是否帮助改进、AI 会话 |
| `Shared/Sources/RimesCore/ServiceAccount.swift` | 本机会话：钥匙串存取、跨进程串行刷新、带令牌的调用、按 `me` 更新账号信息和会员 |
| `Shared/Sources/RimesCore/ServiceAccountModel.swift` | 设置页的状态，三个平台共用 |
| `Shared/Sources/RimesCore/ServiceSignInBrowser.swift` | 系统登录窗口的封装 |
| `Shared/Sources/RimesCore/ServiceAI.swift` | 内置 AI 在 Provider 列表里的条目、次数的周期、模型公示、错误提示、删除保存的对话 |
| `Shared/Sources/RimesCore/WatchAIHandoff.swift` | 手表向 iPhone 要访问令牌的约定 |
| `Sources/RimeBuffer/Account/`、`platforms/ios/App/ServiceAccountView.swift` | 两个平台的账号页。Mac 的这个目录还有我的设备、收发和设置同步 |
| `platforms/ios/App/ServiceAccountLink.swift` | iPhone 上账号和 Provider 列表的联动、没登录时的入口 |
| `platforms/ios/Keyboard/BuiltInAIPlugin.swift` | 键盘里用犀术AI 执行插件，以及各种拒绝的提示 |

## 测试

- `swift test --package-path Shared`：用一个按约定应答的替身站点测登录、换码、刷新、重放、跨进程刷新、注销和界面状态。
- 对着 rssd 的本地假服务跑全流程（需要 rssd 仓库）：

  ```bash
  node scripts/rssd-site-services-mock.mjs --port 8794 --client xsime=xsime://sign-in --account-pages
  XSIME_SITE_MOCK=http://127.0.0.1:8794 swift test --package-path Shared --filter testWholeSignInAgainstASiteStandIn
  XSIME_E2E_URL=http://127.0.0.1:8794 "$(swift build --show-bin-path)/RimeBuffer" built-in-ai-e2e
  ```

- 也可以对着 Center 自己的代码跑（需要 rssd-center 仓库），设备、传文字、同步、"帮助改进"和内容审核只有它有。
  第一次先 `npm ci --prefix rssd/local-site`：

  ```bash
  node rssd/local-site/serve.cjs --port 8794 --client xsime=xsime://sign-in
  ```

- `DeviceCenterTests` 用几台模拟设备对着它跑：登记、配对、收发、回执丢了再发、时间不对、设置同步和冲突、移除设备后换密钥、
  会员到期、换账号，并逐条核对客户端依赖的服务约定。没给地址时，只核对内存里的替身是否守同样的约定。
  不要并行跑，它们共用服务的次数限制：

  ```bash
  XSIME_E2E_URL=http://127.0.0.1:8794 swift test --package-path Shared --filter DeviceCenterTests
  ```

- `account-e2e` 用一台 Mac 和一部手机对着它走完登录、配对、收发、同步、犀术AI、会员到期和退出，截图放进给它的文件夹。
  三个目录要用空的临时目录：这样它用单独的钥匙串项目，碰不到本机真正的登录。

  ```bash
  T=$(mktemp -d); mkdir -p "$T/user" "$T/local" "$T/plugins"; touch "$T/user/.rimes-migrated-from-rimebuffer"
  XSIME_E2E_URL=http://127.0.0.1:8794 RIMEBUFFER_USER_DIR="$T/user" RIMEBUFFER_LOCAL_DATA_ROOT="$T/local" RIMEBUFFER_PLUGIN_ROOT="$T/plugins" \
    "$(swift build --show-bin-path)/RimeBuffer" account-e2e "$T/pictures" -ServiceAccountAddress http://127.0.0.1:8794
  ```

- 手工试界面时，把服务地址指到假服务：macOS 用 `RimeBuffer service-account -ServiceAccountAddress http://127.0.0.1:8794`；
  iOS 在模拟器里给 App 写同名的默认值。正常使用不设这个值，地址固定是 `https://xsime.com`。

## 站点一侧（已就绪）

- 2026-12-16：xsime.com 开通账号和 AI（与 xsiching.com 共用账号池），登记了客户端 `xsime`（回调 `xsime://sign-in`），
  站点放行账号页并转发接口，包括 `/api/ai/v1/chat/completions`。
- 2026-12-16：Center 换上带注销的版本，站点放行 `POST /api/account/delete`（`Authorization` 原样带上）；
  xsime.com 的网页账号页也能注销。

## 上线前还差

- 用真实账号在两个平台上走一遍：登录、犀术AI、注销。目前只在本机对着 Center 的代码和假服务验证过。
- xsime.com 登录页的勾、《隐私说明》第 2 版，以及 Center 的 `improve` 和 `ai_content_refused` 要先上线。
  Center 也要设好保存期限、到期真的删除，界面上写的 30 天才属实。Mac 和 iPhone 都对着 Center 的代码（rssd-center 的 `0234939e`，
  iPhone 还有更新的 `4b0672ff`）走通过，iPhone 的登录窗口也打开过站点的新登录页，线上没试过。
- 隐私政策、商店隐私标签和审核说明按新的数据流更新，由上架材料一线起草，所有者点头后发布。审核要附一个测试账号。
  App 内隐私页和 `PrivacyInfo.xcprivacy` 已经按同一套事实改好，文字同样等所有者点头。
- Center 的多周期次数和 `disclosure` 要设置好数值和文字；没设时客户端按"每天"显示，并用内置的模型公示。
- 向阿里云确认线上型号在公示的备案范围内。
- 意识流输入用犀术AI 时的次数（见上）：站点的 `perMinute` 和每天的次数要不要调，插件要不要改成停顿后再发，等所有者定。
- 手表 App 要在真机上走一遍；界面只编译过，没有运行过。提问的逻辑有测试（`WatchAskTests`），也对着 Center 的代码走通过。
- Android、Windows、Linux 三端未接。
