# Turning on service accounts and 犀术AI — privacy and store steps

Prepared 2026-12-08. Nothing here has been published or entered in App Store Connect.

The account and 犀术AI code is in the app but switched off in release builds
(`ServiceFeature.isEnabled()`). The public privacy page and the App Privacy answers
still say there is no account system, which is true of every released build. They must
change in the same release that turns the feature on, not before and not after.

## Decide first

These go into the public text, so they block it.

| Open item | Where it appears |
|---|---|
| Address of the official service | Privacy page, review notes |
| Which model provider 犀术AI uses, and a link to its data policy | Privacy page. DeepSeek or Qwen series is the stated direction; the specific provider and whether it is reached directly or through a reseller is not decided. |
| Who operates the official service and how to reach them about privacy | Privacy page. Today the publisher is an individual and the contact is the project's GitHub page. |
| Where the server is | Privacy page. Hong Kong is decided. |
| Whether the reverse proxy keeps access logs with addresses, and for how long | Privacy page. The server program logs no addresses, but a proxy in front of it may. |

## Already done in the repository

- In-app privacy screen: shows the account and 犀术AI sections, and says "without signing
  in there is no account", only when the feature is on. With it off the text is unchanged.
- Privacy manifest: declares Email Address, Device ID and Other Usage Data (linked, app
  functionality, no tracking) next to the existing User ID and Other User Content.
- `docs/platforms/ios/privacy.md`: the full description, marked as not yet released.
- macOS: the account window states what sign-in sends and that 犀术AI is not end-to-end
  encrypted. macOS has no separate public privacy page today.

## At the release that turns it on

### 1. Public privacy page

File: `docs/ios/privacy/index.html` (served at the privacy URL in the store metadata).
`platforms/ios/AppStore/web/ios/privacy/index.html` is an older copy that lacks the voice
and clipboard sections; bring it in line or remove it.

Change the effective date in both languages.

Replace, English:

> XSIME has no account system, cloud synchronization, ads, advertising identifiers or
> keyboard-text telemetry.

with:

> XSIME works without an account. It has no ads, advertising identifiers or keyboard-text
> telemetry, and it does not sync your typing to a server.

Replace, Chinese: `犀术IME 不提供账户、云同步、广告，也不收集键盘输入正文日志。` with
`犀术IME 不登录即可使用；没有广告，不收集键盘输入正文日志，也不会把输入内容同步到服务器。`

In "Keys, storage and deletion", the sentence "XSIME does not operate a server containing
your typing history" stays true and stays.

Add two sections after "Optional provider-based AI". Fill the bracketed parts.

**Optional account**

> Signing in is optional. If you sign in to the XSIME service at [address], operated by
> [operator] on servers in Hong Kong, or to a service you host yourself, the app sends that
> service your email address, your device's name and platform, and the device's public
> keys. The service stores them with the time the device was last used, so you can see and
> remove signed-in devices. It stores hashes of session tokens, not the tokens. It does not
> receive your typing, dictionaries or settings. [Sentence on proxy access logs.]
>
> You can remove a device, sign out or delete your account in the app under Service &
> account. Deleting needs a code sent to your email. Every device is then signed out, and
> the account with its devices, sessions and usage records is deleted after 7 days; signing
> in again within 7 days cancels the deletion.

**Optional XSIME AI (犀术AI)**

> XSIME AI is available after you sign in and consent. It is not end-to-end encrypted. Text
> you explicitly submit from Buffer, with the instruction for the chosen operation, goes to
> the XSIME service, which forwards it to [model provider] ([link to its data policy]) and
> returns the reply. The service does not store or log the text of requests or replies and
> does not tell the model provider which account sent them. It keeps monthly request and
> token counts per account for one year, to apply the allowance. Host documents, clipboard
> contents and background typing are never sent automatically.

Chinese, to add as paragraphs in the 中文隐私政策 block:

> 登录是可选的。登录[地址]的犀术服务（由[运营者]运营，服务器在香港）或你自己部署的服务时，
> App 会把邮箱、设备名称、系统类型和设备公钥发给该服务。服务保存这些信息和设备最近一次
> 使用的时间，供你查看和移除已登录的设备；只保存登录令牌的哈希。它收不到你的输入内容、
> 词库和设置。[关于反向代理访问日志的一句。]可以在 App 的“服务与账号”里移除设备、退出
> 登录或注销账号。注销需要邮件确认码，确认后所有设备退出，账号及其设备、会话和用量记录
> 在 7 天后删除；7 天内重新登录可以撤销。
>
> 犀术AI 需要登录并经你同意后才使用，而且不是端到端加密的。你从 Buffer 主动提交的文本和
> 所选操作的指令发到犀术服务，由它转给[模型提供方]（[其数据政策链接]）并把回复传回。服务
> 不保存、不记录请求和回复的正文，也不把账号告诉模型提供方；只按账号保留每月的请求次数和
> token 数一年，用于额度。不会自动发送宿主文档全文、剪贴板或后台打字记录。

### 2. App Privacy answers in App Store Connect

Compare with what is there now before changing anything. The manifest implies:

| Data type | Collected for | Linked to the user | Used for tracking |
|---|---|---|---|
| Contact Info → Email Address | App Functionality | Yes | No |
| Identifiers → User ID | App Functionality | Yes | No |
| Identifiers → Device ID | App Functionality | Yes | No |
| User Content → Other User Content | App Functionality | Yes | No |
| Usage Data → Other Usage Data | App Functionality | Yes | No |

Email, Device ID and Other Usage Data are the new rows. Device ID is declared because the
service keeps an identifier derived from a key generated on the device; if Apple's
definition at submission time excludes app-generated identifiers, drop that row from both
the answers and the manifest together.

### 3. App Review

- Review needs to sign in. Sign-in is by emailed code, so give Review an account whose
  mailbox they can read, or a service address set up for review. Put it in
  `review-notes.txt`. This is not prepared.
- Account deletion is in the app (Service & account → 注销账号), as the guideline on
  account creation requires.
- Sign-in stays optional; nothing unrelated to the account is behind it.

### 4. Switch on

Remove the DEBUG-or-default check in `ServiceFeature.isEnabled()`, or default it to on.
On macOS also move the account window from the `service-account` command into Settings;
that touches `SettingsWindow.swift`, which the Linux contracts pin.

## Not covered here

- Other stores and platforms (Android, Windows, Linux) have no client for this yet.
- Whether offering a generative AI service to users in mainland China needs its own filing.
  The design document flags it; it is not a privacy-text question and needs advice.
