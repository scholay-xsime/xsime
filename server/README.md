# xsime-server

犀术IME 的自建服务端。设计见[官方服务提案](../docs/plans/official-service-accounts-sync-ai.md)。按该提案 2026-12-15 的更新，官方账号和犀术AI 由 xsime.com 站点提供，不运行这个程序；这里的账号、AI 网关和额度设计只对自建有效，自建目前暂缓。

**当前进度：S1 和 S2 的服务端部分。** 已有能力发现、账号模块（邮箱验证码登录、会话、设备绑定与移除、注销）和 AI 网关（转发、计量、额度、限速）。中继、存储、推送还没有。仓库里的客户端只接 xsime.com，没有接这个程序。

## 快速开始（Docker）

需要一个域名（DNS 已指向这台机器）和一个能发信的 SMTP 账号。

```bash
cp .env.example .env
```

编辑 `.env` 填好域名和 SMTP，然后：

```bash
docker compose up -d
```

Caddy 会自动申请证书并把 HTTPS 转给服务。检查是否正常：

```bash
curl https://你的域名/.well-known/xsime-server
```

在中国大陆构建镜像时，Go 模块代理可能连不上，用：

```bash
docker compose build --build-arg GOPROXY=https://goproxy.cn,direct
```

## 配置

全部通过环境变量。

| 变量 | 默认 | 说明 |
|---|---|---|
| `XSIME_ORIGIN` | 必填 | 服务的公开地址，例如 `https://xsime.example.com`。设备登录时会对它签名，**上线后不要改**，否则已有客户端要重新登录。compose 里由 `XSIME_DOMAIN` 生成。 |
| `XSIME_LISTEN` | `:8080` | 监听地址。 |
| `XSIME_DATA_DIR` | `./data` | 数据目录，存数据库和密钥文件。 |
| `XSIME_TRUST_PROXY` | `off` | 前面有反向代理时设为 `on`，用代理追加的 `X-Forwarded-For` 作为来源地址（只用于限速）。直接对外时必须保持 `off`。 |
| `XSIME_ACCOUNT` | `on` | 账号模块开关。 |
| `XSIME_MAX_DEVICES` | `10` | 每个账号最多绑定的设备数。 |
| `XSIME_MAIL` | `smtp` | `log` 表示不发邮件、把验证码写进日志，**只用于开发**。 |
| `XSIME_SMTP_HOST` / `_PORT` / `_USERNAME` / `_PASSWORD` | 端口默认 `465` | 发信服务器。 |
| `XSIME_SMTP_FROM` | 必填 | 发件人，例如 `XSIME <no-reply@example.com>`。 |
| `XSIME_SMTP_TLS` | 随端口 | `implicit`（465）或 `starttls`（587）。不支持明文发信。 |
| `XSIME_SECRET` | 自动生成 | 至少 32 个字符。不设时首次启动在数据目录生成 `secret.key`。 |
| `XSIME_AI` | `off` | 内置 AI 网关开关。需要账号模块。 |
| `XSIME_AI_UPSTREAM_URL` | 开启时必填 | 上游模型服务的 OpenAI 兼容地址，例如 `https://api.example.com/v1`。 |
| `XSIME_AI_UPSTREAM_KEY` | 空 | 上游的 API key。只发给上游，不写日志，不出现在任何返回里。 |
| `XSIME_AI_MODELS` | 开启时必填 | 对外提供的模型，逗号分隔，`对外名=上游名`；只写一个名字表示两边同名。 |
| `XSIME_AI_MONTHLY_TOKENS` | `1000000` | 每个账号每个自然月（UTC）的额度，输入加输出。`0` 表示不限。默认值只是占位，正式数字未定。 |
| `XSIME_AI_MAX_OUTPUT_TOKENS` | `4096` | 单次回复的上限。客户端要得更多会被压到这个数。 |
| `XSIME_AI_MAX_REQUEST_KB` | `256` | 单个请求体的上限。 |
| `XSIME_AI_RPM` | `20` | 每个账号每分钟的请求数。 |
| `XSIME_AI_CONCURRENCY` | `2` | 每个账号同时进行的请求数。 |
| `XSIME_AI_TIMEOUT_SECONDS` | `300` | 单个请求的最长时间。 |
| `XSIME_AI_EXTRA_BODY` | 空 | 一个 JSON 对象，里面的字段加进每个上游请求，并覆盖客户端送来的同名字段。用来放上游特有的成本控制，例如 `{"thinking_budget":1024}`。 |

## 接口

所有接口返回 JSON。出错时为 `{"error":{"code":"…","message":"…"}}`。二进制字段用不带填充的 base64url。

| 接口 | 认证 | 作用 |
|---|---|---|
| `GET /.well-known/xsime-server` | 无 | 能力发现：协议版本、`origin`、各模块是否启用 |
| `GET /healthz` | 无 | 健康检查 |
| `POST /v1/auth/email/start` | 无 | `{email}` → 发验证码，返回 `challenge_id`、`challenge` 和规范化后的 `email`（客户端签名用的就是这个字符串） |
| `POST /v1/auth/email/verify` | 无 | `{challenge_id, code, device_record, signature}` → 令牌 |
| `POST /v1/auth/refresh` | 无 | `{refresh_token}` → 新的一对令牌 |
| `POST /v1/auth/logout` | 需要 | 退出当前设备 |
| `POST /v1/auth/logout-all` | 需要 | 退出所有设备 |
| `GET /v1/account` | 需要 | 账号信息 |
| `GET /v1/devices` | 需要 | 设备列表 |
| `DELETE /v1/devices/{id}` | 需要 | 移除设备，立即失效 |
| `POST /v1/account/delete/start` | 需要 | 发注销确认码 |
| `POST /v1/account/delete/confirm` | 需要 | `{challenge_id, code}` → 7 天后删除，所有设备退出 |
| `POST /v1/account/delete/cancel` | 需要 | 撤销注销 |

| `GET /v1/ai/models` | 需要 | 模型列表（OpenAI 格式） |
| `POST /v1/ai/chat/completions` | 需要 | 对话补全（OpenAI 格式），支持流式 |
| `GET /v1/ai/usage` | 需要 | 本月用量、额度和重置时间 |

认证用 `Authorization: Bearer <access_token>`。

登录流程：

1. 客户端 `start`，用户收到 6 位验证码（10 分钟有效，错 5 次作废）。
2. 客户端用设备签名密钥对 `challenge` 签名，连同签名设备记录和验证码一起 `verify`。设备记录和签名的格式见[设备身份协议](../docs/protocols/identity.md)。
3. 服务端返回访问令牌（1 小时）和刷新令牌（90 天）。刷新时两个令牌都会更换；旧的刷新令牌再次出现时，整个会话作废。

行为要点：

- 注册和登录是同一个流程，接口不透露邮箱是否已注册。
- 一台设备只能绑定一个账号。
- 令牌是不透明的随机串，服务端只存哈希；移除设备、退出登录立即生效。
- 限速：同一邮箱每分钟 1 封、每小时 5 封验证码；同一来源地址每小时 30 次发码、60 次验证。限速状态在内存里，重启后清零。

## 内置 AI 网关

开启后，`<origin>/v1/ai` 是一个 OpenAI 兼容的地址，认证用账号的访问令牌。能力发现里的 `modules.ai` 给出 `base_path` 和模型列表。

- **只转发，不保存**。请求和回复的正文不落盘、不进日志。日志里每个请求一行：模型、输入和输出的 token 数、状态码、耗时，没有账号。
- **不是端到端加密**。网关转发时能看到明文，上游模型服务也能看到。部署者要向用户说明用的是哪家上游。
- **只转发列出的字段**：`messages`、`stream`、`temperature`、`top_p`、`stop`、`presence_penalty`、`frequency_penalty`、`response_format`、`seed`、`tools`、`tool_choice`、`max_tokens`、`max_completion_tokens`，以及控制思考的 `thinking`、`enable_thinking`、`reasoning_effort`（各家写法不同，原样转给上游）。其余字段（包括 `user`、`n`）丢弃，不向上游透露是哪个账号。
- **模型名**：客户端只能用 `XSIME_AI_MODELS` 里的对外名，网关换成上游名再转发。
- **计量**：按上游返回的 `usage` 记账；流式请求由网关加上 `stream_options.include_usage`，客户端没要的话这条用量事件不会转给客户端。上游不报用量时按正文字节数除以 3 估算。客户端中途断开也会记账。
- **额度**：按账号、按自然月（UTC）。用完后返回 429，`code` 为 `quota_exceeded`，带 `resets_at`。检查在请求开始时做，所以最后一次请求可以略微超出。
- **限速**：超过每分钟请求数返回 429 `rate_limited`；同时进行的请求超限返回 429 `too_many_concurrent_requests`。
- **上游出错**：上游的错误正文不转给客户端（里面可能有部署者的账号信息），只有 400 类“请求被拒”的说明会原样转回。上游 429 对客户端是 503 `upstream_busy`，其余是 502 `upstream_error`。
- **思考的开销要单独限制**。在硅基流动上实测（2026-12-08，Qwen3.6-27B，思考开启），`max_tokens` 设为 1024 时一次“你好”仍然产生 2066 个输出 token、耗时 51 秒：思考部分不受 `max_tokens` 约束，但照样计费。用 `XSIME_AI_EXTRA_BODY={"thinking_budget":256}` 之后同一请求是 285 个 token、7 秒。各家的字段名不同，上线前按所选上游的文档设置并实测。
- **对外模型名最好带上系列名**（如 `deepseek-…`、`qwen-…`）。客户端按模型名判断该用哪家的思考开关写法。
- **回复长度**：客户端用了 `max_tokens` 或 `max_completion_tokens` 的哪一个，网关就保留哪一个并压到上限；都没给时补 `max_tokens`。上游只认 `max_completion_tokens` 的话，需要客户端显式带上。

出错格式与 OpenAI 一致：`{"error":{"code":"…","type":"…","message":"…"}}`。

用量表 `ai_usage` 只有账号、月份、请求数和 token 数，保留一年，账号删除时一并删除。

## 数据、备份与升级

数据目录里有：

- `xsime.db`（及 `-wal`、`-shm`）：SQLite 数据库。
- `secret.key`：验证码哈希用的密钥。丢失只会让未使用的验证码失效。

**备份**：停掉服务后复制整个数据卷；或者在线执行 `sqlite3 xsime.db ".backup backup.db"`。数据库里有邮箱、设备记录和令牌哈希，没有验证码明文和令牌明文。

**升级**：换新镜像后直接启动，数据库结构自动迁移。迁移前会在数据库旁写一份 `xsime.db.bak-v<旧版本号>`。不支持降级：旧程序遇到更新的数据库会拒绝启动。

## 开发

需要 Go 1.26 以上。

```bash
go test ./...
```

本地运行，不发邮件：

```bash
XSIME_ORIGIN=http://localhost:8080 XSIME_MAIL=log go run ./cmd/xsime-server
```

修改设备记录格式是协议变更：要提升版本号，并用 `UPDATE_VECTORS=1 go test ./internal/identity/ -run TestVector` 重新生成测试向量。

## 日志

每个请求记录方法、路径、状态码和耗时。AI 请求另有一行模型和 token 数。不记录请求体、查询串、请求头、来源地址、邮箱和令牌。`XSIME_MAIL=log` 是例外，它会把收件邮箱和验证码写进日志。
