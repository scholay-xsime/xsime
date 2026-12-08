# 协议：设备身份与设备记录（v1 草案）

状态：草案。2026-12-08 随[官方服务提案](../plans/official-service-accounts-sync-ai.md)的 S1 提前定稿，供账号登录绑定设备使用；**尚未经过加密审查**，审查前格式可能调整，调整时提升版本号。配对、会话和信封不在本文范围，见[设备间传字提案](../plans/device-transfer-lan-relay.md)。

参考实现：[server/internal/identity](../../server/internal/identity/identity.go)。测试向量：[vectors/identity-v1.json](vectors/identity-v1.json)。

## 设备密钥

每台设备在本机生成并长期保存两把密钥，私钥不离开设备：

| 密钥 | 算法 | 用途 |
|---|---|---|
| 签名密钥 | Ed25519 | 签设备记录、登录挑战，以后签信封 |
| 协商密钥 | X25519 | 以后用于信封加密 |

一个设备的密钥永不更换。换密钥就是换设备。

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
| `inbox_relay` | str | 收件中继地址；可以为空，否则是 `https://` 或 `wss://` 地址，不含用户名密码，最长 512 字节 |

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
3. 已经保存过同一 deviceID 的记录时，新记录的 `seq` 不得小于已保存的值。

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

设备记录和登录各用不同的前缀，以后的信封、局域网握手和中继挑战也各用自己的前缀。任何一方都拿不到可以挪作他用的签名。

## 测试向量

[vectors/identity-v1.json](vectors/identity-v1.json) 由参考实现生成（签名私钥种子为字节 `00`…`1f`）。各端实现必须：

- 对同样的输入得到相同的 `device_id`、`encoding` 和 `login_message`；
- 能验证向量里的 `signed_record` 和 `login_signature`。

Go 的 Ed25519 签名是确定的，CryptoKit 的带随机数，所以**不要求**各端签出的字节与向量相同，只要求能互相验证。
