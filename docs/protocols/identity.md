# 协议：设备身份与设备记录（v1 草案）

状态：草案。2026-12-08 随[官方服务提案](../plans/official-service-accounts-sync-ai.md)的 S1 提前定稿，供账号登录绑定设备使用。2026-12-23 随 1.2.2 补上[存放](#存放)和公钥不变的检查，记录格式没有改动，等主会话审查。审查前格式可能调整，调整时提升版本号。

建立在它上面的协议：[设备互认](pairing.md)、[信封](envelope.md)、[设置同步](settings-sync.md)。

实现：Swift 在 `Shared/Sources/RimesCore/DeviceIdentity.swift`，Go 在 [server/internal/identity](../../server/internal/identity/identity.go)。测试向量：[vectors/identity-v1.json](vectors/identity-v1.json)。

## 设备密钥

每台设备在本机生成并长期保存两把密钥，私钥不离开设备：

| 密钥 | 算法 | 用途 |
|---|---|---|
| 签名密钥 | Ed25519 | 签设备记录、登录挑战、互认消息和信封 |
| 协商密钥 | X25519 | 信封加密 |

一个设备的密钥永不更换。换密钥就是换设备。

### 存放

设备私钥、[互认](pairing.md)过的设备记录和[同步密钥](settings-sync.md)放在同一个钥匙串条目里，不同步到 iCloud，App 也不提供导出。

| 平台 | 位置 | 可读时机 | 限于本机 |
|---|---|---|---|
| iOS | App 和键盘共用的钥匙串组 | 重启后首次解锁起 | 由系统保证，不进备份，不随换机迁移 |
| macOS | 登录钥匙串 | 登录后 | **系统不保证**，见下 |

macOS 版没有钥匙串权限声明，用不了数据保护钥匙串，只能放登录钥匙串。登录钥匙串是磁盘上的一个加密文件，会被“时间机器”备份，也会被“迁移助理”带到新电脑。所以条目里另存一个由硬件编号算出的摘要，读取时核对；不相符说明已经换了一台机器，本机就删掉整个条目，当作一台新设备重新开始。这能防止两台电脑用同一个 deviceID，但挡不住能解开登录钥匙串的人取出私钥。

## deviceID

`deviceID` = SHA-256(签名公钥) 的前 16 字节，用 RFC 4648 base32 编码，小写，不带填充，共 26 个字符。

## 设备记录

### 规范编码

所有整数为大端序。`str` 表示 2 字节长度加 UTF-8 字节。

| 字段 | 类型 | 说明 |
|---|---|---|
| `version` | u8 | 固定为 `1` |
| `sign_pub` | 32 字节 | Ed25519 公钥 |
| `kex_pub` | 32 字节 | X25519 公钥 |
| `seq` | u64 | 每次修改记录时增大；不超过 2^63−1 |
| `platform` | str | `macos`、`ios`、`android`、`windows`、`linux` 之一 |
| `name` | str | 显示名，1–128 字节，不含控制字符 |
| `inbox_relay` | str | 收件中继地址；可以为空，否则是 `https://` 或 `wss://` 地址，不含用户名密码，最长 512 字节。只走 Center 时为空 |

记录里不写 deviceID，它由 `sign_pub` 算出。

### 签名

```
signature     = Ed25519(签名私钥, "xsime-device-record-v1" ‖ 0x00 ‖ 规范编码)
signed_record = 规范编码 ‖ signature        // signature 为 64 字节
```

在 JSON 里传输时，`signed_record` 用不带填充的 base64url。

### 接收方的检查

1. 版本号为 `1`，各字段满足上表约束，末尾没有多余字节。
2. 用记录里的 `sign_pub` 验证签名。
3. 已经保存过同一 deviceID 的记录时，新记录的 `seq` 不得小于已保存的值，`kex_pub` 必须和已保存的相同。

任何一项不满足都拒绝整条记录。

## 登录签名

设备登录账号时，对服务端给出的 32 字节挑战签名：

```
signature = Ed25519(签名私钥,
              "xsime-login-v1" ‖ 0x00 ‖ str(服务地址) ‖ str(邮箱) ‖ 挑战)
```

- **服务地址**是服务端在 `/.well-known/xsime-server` 里公布的 `origin`，例如 `https://xsime.example`，逐字节使用。签名因此只对这一个服务有效。
- **邮箱**是去掉首尾空白并转为小写后的地址。

## 签名用途分离

每种签名各用一个前缀，任何一方都拿不到可以挪作他用的签名：

| 用途 | 前缀 |
|---|---|
| 设备记录 | `xsime-device-record-v1` |
| 登录 | `xsime-login-v1` |
| 互认消息 | `xsime-pair-sig-v1` |
| 信封 | `xsime-envelope-sig-v1` |

前缀后面都有一个 `0x00`。以后新增用途时，新前缀不能和已有的相同，也不能互为开头。

## 测试向量

[vectors/identity-v1.json](vectors/identity-v1.json) 由参考实现生成（签名私钥种子为字节 `00`…`1f`）。各端实现必须：

- 对同样的输入得到相同的 `device_id`、`encoding` 和 `login_message`；
- 能验证向量里的 `signed_record` 和 `login_signature`。

Go 的 Ed25519 签名是确定的，CryptoKit 的带随机数，所以**不要求**各端签出的字节与向量相同，只要求能互相验证。
