# 官方服务：接入 xsime.com（账号与犀术AI）

状态：客户端已实现（macOS、iOS）。入口在所有构建里都显示，App Store 构建也一样；把 `ServiceAccountsEnabled` 设为 false
可以在本机隐藏。macOS 目前只有 `RimeBuffer service-account` 命令这一个入口，设置里还没有。2026-12-15 写成，2026-12-23 加入会员。
服务端这一侧（给 xsime.com 开通账号和 AI、登记本客户端）尚未上线，上线前登录会被拒绝。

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

和原提案的差别：没有邮箱验证码，没有设备密钥签名登录，没有设备列表。站点目前不发邮件，忘记密码要找站长拿重置码；
改密码在网页上做（设置页里有"在浏览器里管理账号"）。

## 令牌

- 访问令牌 1 小时，刷新令牌从最后一次使用起 90 天。刷新会同时换掉两个令牌，旧的一对立刻作废。
- 用过的刷新令牌再出现，服务端就结束这次登录。所以 App 和键盘扩展通过共享的锁文件串行刷新，后到的一方直接采用
  已经换好的令牌（`ServiceAccount.refreshed`）。
- 服务端明确表示登录已结束（`account_grant_invalid`、`account_client_unknown`、401）时，本机清掉会话，界面回到未登录。
  网络不通、限流（429）和服务端故障（5xx）不清会话。

## 注销账号

App 内可以注销（App Store 要求）。已登录时设置页最下面有"注销账号…"：

1. 先说明后果：立即永久删除，不能恢复；账号属于站点的账号池，所有共用它的网站和应用都不能再用它登录，
   所有设备上的登录立即结束，犀术AI 随之移除；同一个邮箱以后可以重新注册，但是新账号；本机的输入法数据不受影响。
2. 用户在 App 里再输一次这个账号的密码确认。密码只放在这次请求的请求体里，不保存、不进日志。
3. 客户端带访问令牌调 `POST /api/account/delete` `{password}`，应答 `{deleted: true}` 后清掉本机会话，
   界面回到未登录并显示"账号已注销"。
4. 密码错返回 `account_wrong_password`（403），提示"密码不正确"，会话不动；断网、限流、服务端故障同样不动会话。
   访问令牌快过期时先刷新再调，和其他带令牌的调用一样。

接口约定见 rssd 仓库 `docs/app-sites.md` 的"注销账号"一节（scholay-rssd/rssd#277、scholay-rssd/rssd-center#106）。

## 犀术AI

- 登录后，客户端带令牌读 `GET /api/ai/session`，得到今天的次数（`limit`、`remaining`）。应答正常就有犀术AI，
  站点没开 AI 时返回 403。应答里即使带着模型名也不读。
- **客户端不显示、不保存、不让用户选具体模型。** 界面上只有"犀术AI"。请求里的模型名固定为 `xsime-ai`，
  不在站点模型列表里，站点就用自己设置的默认模型回答。换模型只改站点设置，客户端不用发版。
  站点没开 AI（403）就没有这个 Provider。
- Provider 的基地址是 `https://xsime.com/api/ai/v1`，鉴权用访问令牌，没有 API key。
- **犀术AI 用 messages 格式交互**：请求发到 `…/messages`，`system` 单独一项，流式应答是 `message_start` …
  `message_stop` 事件。Center 负责和上游格式互转（scholay-rssd/rssd-center#108），也接受 OpenAI 兼容格式；
  用户自己配的 Provider 仍走 `…/chat/completions`。思考档位用这个格式的 `thinking` 开关和 `budget_tokens`。
  发送许可仍按服务地址记，换格式不用重新确认。
  - 共享层：`AIWireFormat`、`AIMessagesFormat`（把 chat 请求体转成 messages 格式）、`MessagesTextDecoder`。
    iOS 键盘经 `AIRequest.make` / `AIClient` 自动走这条路。
  - macOS：`BuiltInAIMessagesOperation`，提示词仍由原来的请求构建器生成再转换，结果解析与其他 Provider 相同。
    逐字猜测用到的 `response_format: json_object` 在这个格式里没有对应项，只靠提示词要求 JSON。
  - 上线顺序：先部署 Center 并在 xsime.com 的 nginx 放行 `location = /api/ai/v1/messages`，再发客户端；
    反过来的话，新客户端在线上会拿到 404。
- 额度是"每天多少次"，不是原提案的"每月多少 token"。用完时返回 429，客户端提示改天再试或改用自己的 Provider。
- 隐私边界不变：内置 AI 不是端到端加密的，用户主动提交的文本会经站点和 RSSD Center 转给模型提供方；不记录正文。

## 会员

会员由站点所有者在 Center 里发给账号，可以带截止时间，也可以不带。**客户端里没有购买、开通、升级或续费的入口，
也没有这类字样**；普通账号在界面上看不到"会员"这一行。字段以 rssd-center 的 `rssd/SITE-SERVICES.md` 为准。

- 站点在应答的 `account` 里带 `membership`：普通账号是 `null`，或者没有这个字段；会员是 `{plan, until, entitlements}`。
  `until` 是 ISO 8601 的时间（带不带毫秒都读），`null` 表示没有截止时间。`entitlements` 目前只认 `ai`：
  每天可用的犀术AI 次数更多。具体多少由站点决定，客户端只显示 `GET /api/ai/session` 返回的次数。
- `membership` 读不全（没有 `plan`，或 `until` 不是读得懂的时间）时按普通账号处理。读不懂的截止时间不会显示成"长期有效"。
- 会员状态和令牌一起存在钥匙串里的会话中，换令牌和刷新令牌的应答都会更新它。
- 打开账号页时，客户端同时问 `GET /api/account/me` 和 `GET /api/ai/session`，两个都答了再显示。所有者刚发放或收回的会员，
  下一次打开账号页就能看到，不用等令牌刷新。账号在网页上补了邮箱和密码，也是这时看到。
- 站点不提供 `me`（404 等）、应答读不懂、或者服务端故障时不报错，沿用上一次换令牌得到的内容；连不上网照常报错。
  把 `me` 的结果写回会话时拿着刷新用的那把锁，并在锁内重新读一遍，不会把键盘扩展刚换好的令牌盖回旧的。
- 过了 `until`，界面不等服务端回答就按普通账号显示。显示的日期是会员覆盖的最后一天。

## 代码

| 文件 | 内容 |
| --- | --- |
| `Shared/Sources/RimesCore/ServiceClient.swift` | 站点接口的无状态客户端：登录地址和 PKCE、回跳地址的核对、换令牌、刷新、吊销、注销账号、账号现状（`me`）、AI 会话 |
| `Shared/Sources/RimesCore/ServiceAccount.swift` | 本机会话：钥匙串存取、跨进程串行刷新、带令牌的调用、按 `me` 更新账号信息和会员 |
| `Shared/Sources/RimesCore/ServiceAccountModel.swift` | 设置页的状态，三个平台共用 |
| `Shared/Sources/RimesCore/ServiceSignInBrowser.swift` | 系统登录窗口的封装 |
| `Shared/Sources/RimesCore/ServiceAI.swift` | 内置 AI 在 Provider 列表里的条目 |
| `Sources/RimeBuffer/ServiceAccountWindow.swift`、`platforms/ios/App/ServiceAccountView.swift` | 两个平台的设置页 |

## 测试

- `swift test --package-path Shared`：用一个按约定应答的替身站点测登录、换码、刷新、重放、跨进程刷新、注销和界面状态。
- 对着 rssd 的本地假服务跑全流程（需要 rssd 仓库）：

  ```bash
  node scripts/rssd-site-services-mock.mjs --port 8794 --client xsime=xsime://sign-in --account-pages
  XSIME_SITE_MOCK=http://127.0.0.1:8794 swift test --package-path Shared --filter testWholeSignInAgainstASiteStandIn
  XSIME_E2E_URL=http://127.0.0.1:8794 "$(swift build --show-bin-path)/RimeBuffer" built-in-ai-e2e
  ```

- 手工试界面时，把服务地址指到假服务：macOS 用 `RimeBuffer service-account -ServiceAccountAddress http://127.0.0.1:8794`；
  iOS 在模拟器里给 App 写同名的默认值。正常使用不设这个值，地址固定是 `https://xsime.com`。

## 站点一侧（已就绪）

- 2026-12-16：xsime.com 开通账号和 AI（与 xsiching.com 共用账号池），登记了客户端 `xsime`（回调 `xsime://sign-in`），
  站点放行账号页并转发接口，包括 `/api/ai/v1/chat/completions`。
- 2026-12-16：Center 换上带注销的版本，站点放行 `POST /api/account/delete`（`Authorization` 原样带上）；
  xsime.com 的网页账号页也能注销。

## 上线前还差

- 用真实账号在两个平台上走一遍：登录、犀术AI、注销。目前只对着假服务验证过。
- 隐私政策和商店隐私标签按新的数据流更新：邮箱、设备名称、主动提交给 AI 的文本发往 xsime.com。
  隐私政策（`docs/ios/privacy/`、`platforms/ios/AppStore/web/ios/privacy/`、`docs/platforms/ios/privacy.md`）现在还写着
  "App Store 版本暂不显示账号入口"，带账号入口的版本提交审核前要改掉，并写上会员。
- 审核说明 `platforms/ios/AppStore/review-notes.txt` 还写着没有账号。要改成：账号可选；会员只由运营者发放，
  App 内外都不出售；并附一个审核用的账号。
- Center 这一侧的会员（发放界面、`membership` 字段、会员的每日次数）要先上线；没到位时，客户端按普通账号显示，不报错。
  xsime.com 已经在转发 `GET /api/account/me`（2026-12-23 查过：不带令牌时返回的是 Center 的 401）。
- Center 的 `token` 和 `me` 应答在 2026-12-23 的 main 上只带 `email`，没有 `identities`。只用第三方平台注册、
  没有邮箱的账号，要等这两个应答带上 `identities`，客户端才认得出它。已向 Center 提出。
- Android、Windows、Linux 三端未接。
