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
| `XSIME_TRUST_PROXY` | `off` | 前面有反向代理时设为 `on`，用代理追加的 `X-Forwarded-For` 的最后一项作为来源地址（只用于限制次数）。这时服务器只能让代理连到（例如 `-p 127.0.0.1:8080:8080`）；直接对外时必须保持 `off`，否则谁都能冒充来源。 |
| `XSIME_PRACTICE` | `off` | 只给测试用，见下。只允许监听 `127.0.0.1`。 |

## 命令

```text
xsime-server                    运行
xsime-server code               显示注册码（第一次启动时生成，只在那次的日志里显示一回）
xsime-server code --new         换一个注册码，旧的立刻失效
xsime-server accounts           列出账号
xsime-server password 邮箱       给一个账号换新密码（会显示新密码，并让它的设备重新登录）
xsime-server backup 文件         把全部数据复制到一个新文件，运行中也可以做；文件已经存在就拒绝
```

## 开发与测试

需要 Go 1.26 或更新。

```bash
go test ./...
```

这些测试管的是 App 的测试够不到的地方：回答丢失时令牌怎么算、谁能注册、两个账号互相够不着对方的设备、信封和对象、猜密码的次数限制、陌生人能让服务器记住多少东西、来源地址怎么认、配置里哪些会被拒绝、命令行、重启后还在不在。

**App 对服务的要求由 App 自己的测试来查**，和查官方服务用的是同一套（[`Shared/ServiceCore/tests/center_tests.cpp`](../Shared/ServiceCore/tests/center_tests.cpp)）：

```bash
XSIME_PRACTICE=on XSIME_REGISTRATION=open XSIME_LISTEN=127.0.0.1:18861 \
  XSIME_ORIGIN=http://127.0.0.1:18861 XSIME_DATA_DIR="$(mktemp -d)" go run ./cmd/xsime-server
```

```bash
XSIME_E2E_URL=http://127.0.0.1:18861 XSIME_E2E_OWN=1 ./build/xsime-service-core-tests center
```

`XSIME_PRACTICE=on` 多出 `/local/membership`、`/local/sign-out`、`/local/counts/clear`、`/local/clock` 几个接口，让测试扮演服务器的主人。`XSIME_E2E_OWN=1` 告诉测试这是自建服务器：没有犀术AI，App 也不显示会员。CI 在 [`server.yml`](../.github/workflows/server.yml) 里两种测试都跑，并构建一次镜像。

## 几处设计

- **一把锁，密码运算在锁外。** 所有请求排队用一个数据库连接，一家人用不需要别的。唯一慢的是把密码算成摘要（PBKDF2-SHA256，60 万轮，故意的）：这一步不拿锁，同时最多两个，等不到位置的请求会被告知稍后再试。所以有人不停地试密码，也不会让设备的请求等着。
- **登录次数。** 同一来源 15 分钟 30 次；同一来源试同一个邮箱 10 次；同一个邮箱不论来源 100 次。前两条挡的是一个地方来的猜测，又不会让知道邮箱的陌生人把主人锁在外面；最后一条挡的是很多地方一起猜。IPv6 按 /64 算一个来源。
- **只是打开页面不留记录。** 页面的防跨站值由浏览器的 cookie 和服务器的一个密钥算出来，登录成功才写一行记录，退出就删。一个账号最多留 20 个浏览器。
- **限次的计数有上限。** 最多记 5 万个，满了先清过期的，还满就丢掉十分之一。
- **删除标记。** 删除一个对象留下一个标记，保留 90 天；一个账号的标记不超过 5000 个，多出来的最旧的提前清掉（离开很久的设备因此要重新取一遍）。删除从不因为空间不够被拒绝；删除一个从来没有过的对象会被拒绝。
- **旧数据。** 更早的草稿版本把数据放在 `xsime.db`。现在不读它，启动时看到这个文件会在日志里说一声。

## 日志

只记录方法、路径、状态码和耗时。不记录请求内容、参数、请求头和来源地址。
