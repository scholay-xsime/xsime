# xsime-server

犀术IME 的自建服务器：一个人或一家人自己用的。装好以后，在犀术IME 里把“服务器地址”改成它，账号、设备之间传文字、设置同步就都走这台服务器，不经过官方服务，也不需要会员。

**怎么装、怎么用，看[自建服务器指南](../docs/self-hosting.md)。** 这一页是给改代码的人看的。

## 它是什么

- 一个 Go 程序加一个 SQLite 文件，没有别的依赖。数据都在 `XSIME_DATA_DIR`（镜像里是 `/data`）的 `server.db` 里。
- 它回答的接口和官方服务给 App 用的那些一样：路径相同，回答相同。所以 App 里没有“自建模式”的另一套代码，只是换了地址。
- 这里没有犀术AI，也没有会员：每个账号都能传文字、能同步。要用 AI，在 App 里填自己的模型服务。
- 传的文字和同步的设置按[协议](../docs/protocols/)在设备上加密，服务器只保存和转交，读不到内容。

## 接口

| 谁用 | 路径 |
|---|---|
| 页面 | `/`、`/account/`、`/account/authorize/`（App 登录时打开的页面）、`/privacy/` |
| 页面调用 | `/api/account/session`、`register`、`sign-in`、`sign-out`、`password`、`authorize/check`、`authorize` |
| App：登录 | `POST /api/account/token`、`token/revoke`，`GET /api/account/me`，`POST /api/account/delete` |
| App：设备 | `POST /api/account/device`，`GET /api/account/devices`，`POST /api/account/devices/remove`，`GET /api/account/events`（通知流） |
| App：传文字 | `POST /api/relay/send`，`GET /api/relay/inbox`，`POST /api/relay/ack` |
| App：同步 | `GET /api/storage/status`、`changes`，`POST /api/storage/write`、`reset` |
| 检查 | `GET /healthz` |

出错时回答 `{"error":{"code":"…","message":"…"}}`。二进制用不带填充的 base64url。各接口的规则（令牌怎么换、设备记录怎么比新旧、信封和对象的上限）写在各个文件开头和函数的注释里，数值和官方服务的默认值相同。

和官方服务不一样的地方：

- 没有 `/api/ai/*`，没有第三方平台登录，不发邮件。忘了密码由搭服务器的人在命令行重设。
- 注册默认要注册码（`XSIME_REGISTRATION=code`），免得放在公网上被陌生人注册。
- 只认犀术IME 这一个应用（`xsime`，回到 `xsime://sign-in`）。

## 配置

全部通过环境变量。

| 变量 | 默认 | 说明 |
|---|---|---|
| `XSIME_ORIGIN` | 必填 | 人们在 App 里填的地址，例如 `https://xsime.example.com`。页面用它核对请求来源。compose 里由 `XSIME_DOMAIN` 生成。 |
| `XSIME_LISTEN` | `:8080` | 监听地址。 |
| `XSIME_DATA_DIR` | `./data` | 数据目录。 |
| `XSIME_REGISTRATION` | `code` | 谁能注册：`code` 要注册码，`open` 谁都能，`closed` 不再接受新账号。 |
| `XSIME_TRUST_PROXY` | `off` | 前面有反向代理时设为 `on`，用代理追加的 `X-Forwarded-For` 作为来源地址（只用于限制次数）。直接对外时必须保持 `off`。 |
| `XSIME_PRACTICE` | `off` | 只给测试用，见下。只允许监听 `127.0.0.1`。 |

## 命令

```text
xsime-server                    运行
xsime-server code               显示注册码
xsime-server accounts           列出账号
xsime-server password 邮箱       给一个账号换新密码（会显示新密码，并让它的设备重新登录）
xsime-server backup 文件         把全部数据复制到一个新文件，运行中也可以做
```

## 开发与测试

需要 Go 1.26 或更新。

```bash
go test ./...
```

这些测试管的是 App 的测试够不到的地方：回答丢失时令牌怎么算、谁能注册、命令行、重启后还在不在。

**App 对服务的要求由 App 自己的测试来查**，和查官方服务用的是同一套（[`Shared/ServiceCore/tests/center_tests.cpp`](../Shared/ServiceCore/tests/center_tests.cpp)）：

```bash
XSIME_PRACTICE=on XSIME_REGISTRATION=open XSIME_LISTEN=127.0.0.1:18861 \
  XSIME_ORIGIN=http://127.0.0.1:18861 XSIME_DATA_DIR="$(mktemp -d)" go run ./cmd/xsime-server
```

```bash
XSIME_E2E_URL=http://127.0.0.1:18861 XSIME_E2E_OWN=1 ./build/xsime-service-core-tests center
```

`XSIME_PRACTICE=on` 多出 `/local/membership`、`/local/sign-out`、`/local/counts/clear`、`/local/clock` 几个接口，让测试扮演服务器的主人。`XSIME_E2E_OWN=1` 告诉测试这是自建服务器：没有犀术AI，App 也不显示会员。CI 在 [`server.yml`](../.github/workflows/server.yml) 里两种测试都跑，并构建一次镜像。

## 日志

只记录方法、路径、状态码和耗时。不记录请求内容、参数、请求头和来源地址。
