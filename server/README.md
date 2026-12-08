# xsime-server

犀术IME 的服务端。官方服务和自建服务用的是这同一个程序。设计见[官方服务提案](../docs/plans/official-service-accounts-sync-ai.md)。

**当前进度：S1 的服务端部分。** 已有能力发现和账号模块（邮箱验证码登录、会话、设备绑定与移除、注销）。AI 网关、中继、存储、推送还没有；客户端也还没有接入。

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

每个请求记录方法、路径、状态码和耗时。不记录请求体、查询串、请求头、来源地址、邮箱和令牌。`XSIME_MAIL=log` 是例外，它会把收件邮箱和验证码写进日志。
