# iOS privacy disclosure

Publisher: Haiyang Cui. The website's bilingual [privacy page](../../ios/privacy/index.html)
and [support page](../../ios/support/index.html) provide the public disclosure and
contact information. Do not include credentials or private typing in public issues.

## 中文

本地剪贴板仅在你主动点击键盘内“收录当前文字”时，通过系统粘贴授权读取文字；
读取当前剪贴板需要完全访问，不后台监听。已收录的文字最多 40 条、总计 128 KiB、
单条 16 KiB，保存在键盘私有目录，排除备份，不上传或同步。你可逐条删除或清空。
点击历史条目只加入 Buffer，不自动上屏或运行插件。历史与会话结束即清除的 Buffer
草稿分别管理，已保存的本地历史无需完全访问即可使用。

犀术IME（RIMES）的普通输入在设备本地运行。学习词频只保存在当前设备，不提供账户或云同步。
我们不收集输入正文日志、广告标识符或使用遥测。Buffer 草稿保存在键盘会话内存中，
不写入文件；离开键盘会话时清除。
统计图片在本机生成，只含汇总统计，不含输入正文。主动保存图片时才申请相册添加权限，
不读取已有照片。App 保留最新一张主动保存的 PNG，不参与备份，可在卡片页面删除；
相册中的副本在照片 App 中管理。键盘图片导出需要完全访问，不会自动发送到聊天。
联想学习记录保存在键盘私有目录，不共享给主 App，也不参与备份。可在主 App 的“数据管理”
中确认清除，下次打开 RIMES 键盘时生效；只删除联想学习记录，保留输入方案、词库和键位配置。

实验性语音输入需要在 App 中启用、授予麦克风和语音识别权限，并在键盘中主动点击麦克风。
它需要完全访问；支持本机识别时使用设备端识别，否则音频会发送给 Apple 进行语音识别，
并受 Apple 的数据处理政策约束。XSIME 不保存录音文件。手写识别在设备上运行，无需完全访问。

AI 功能可选。你配置自己的 HTTPS 服务地址、模型和 API Key，并在明确同意接收方后
主动提交当前 Buffer 文本。请求包含这段文本、所选操作的指令、模型 ID 和用于向该
服务认证的 Key。不会自动发送宿主文档全文、剪贴板或后台打字记录。服务方会处理
请求并可能将它关联到其 API 账户；保留、训练和删除政策取决于你选用的服务，RIMES
不能替该服务承诺。请仅配置你信任的服务。

API Key 保存在本设备 Keychain，不包含在配置导出和备份中。请求不跟随重定向。
你可以删除服务配置及其 Key、撤销发送许可，或关闭键盘完全访问。关闭完全访问后，
普通输入及 Buffer 仍可用。卸载应用不会保证系统删除 Keychain 中的项目，因此建议
先在 AI 服务列表中删除配置，必要时到服务方撤销 API Key。

## English

Local clipboard reads text only when you explicitly tap Collect current text in
the keyboard, using the system paste control and Full Access. It never monitors
the clipboard. Up to 40 entries, 128 KiB total and 16 KiB each remain in private
keyboard storage, excluded from backup, never uploaded or synced. Delete entries
or clear the list. Tapping a record only adds it to Buffer, without automatic
insertion or plugin execution. Saved history is separate from ephemeral Buffer
drafts and remains usable without Full Access.

Ordinary typing runs locally. Learned word frequencies and learned next-word
associations stay in the keyboard on this device (never shared with the app, never
synced, excluded from backup). To clear learned associations, confirm the action
under Data management in the app; the keyboard applies it on its next presentation,
keeping input schemes, dictionaries and layouts. There
are no accounts, cloud sync, advertising identifiers, text logs or usage telemetry.
Buffer drafts stay in keyboard-session memory and are cleared when the session ends.
Stats images are generated on-device from aggregates, without typed text. An explicit
save requests add-only Photos authorization; existing photos are never read. The app
keeps the latest explicitly saved PNG, excluded from backup and deletable on its card
page. Photos copies are managed in Photos. Keyboard image export needs Full Access;
images are never automatically sent to a chat.

Experimental voice input must be enabled in the app, with microphone and speech
recognition permission, and started explicitly from the keyboard. It requires Full
Access. Recognition runs on-device when supported; otherwise audio is sent to Apple
for speech recognition and is subject to Apple's data practices. XSIME does not
save recordings as files. Handwriting recognition runs on-device without Full Access.

AI is optional. You configure an HTTPS provider, model and API key. After consenting
to the recipient, you explicitly submit the current Buffer text. The request includes
that text, the selected operation's instruction, model ID and authentication key.
Host documents, clipboard contents and background keystrokes are not sent automatically.
The provider processes the request and may link it to its API account. Retention,
training and deletion depend on that provider's policy; RIMES cannot promise them on
the provider's behalf. Configure only providers you trust.

Keys stay in this device's Keychain, outside configuration exports and backups.
Requests do not follow redirects. You can delete a provider and its key, withdraw
sending consent, or disable Full Access while continuing offline typing and Buffer.
Uninstalling does not guarantee Keychain deletion; delete configured providers first
and revoke the key at the provider when needed.

## Optional service account and 犀术AI (not yet released)

This section describes a feature that is built but switched off in release builds. It
takes effect, and moves into the public privacy page, in the release that turns it on.
The steps for that release are in
[service-accounts-20261208.md](../../../platforms/ios/AppStore/release-preparation/service-accounts-20261208.md).

### 中文

**账号是可选的。** 不登录时没有账户，输入法的全部本地功能照常可用。可以登录官方服务，
也可以登录自己部署的服务；以下说的“服务”指你填写地址的那一个。

登录时发给服务的有：邮箱地址、这台设备的名称和系统类型、设备的两把公钥（由此得出设备
ID）、一次性验证码。服务保存：邮箱、设备记录、设备最近一次使用的时间、登录令牌的哈希
（不存令牌本身）。来源地址只在内存里用于限速，不写入数据库，服务程序的日志也不记录
来源地址、邮箱和令牌。输入内容、词库和设置不会上传。

登录令牌保存在本设备 Keychain，由 App 和键盘共用。可以在“服务与账号”里查看和移除
已登录的设备、退出登录、注销账号。注销需要邮件确认码；确认后所有设备立即退出，账号及
其设备、会话和用量记录在 7 天后删除，7 天内重新登录可以撤销。

**犀术AI 是可选的，而且不是端到端加密的。** 它由登录的服务提供。同意接收方并主动提交
后，当前 Buffer 文本、所选操作的指令和模型名发到该服务，服务换上自己的凭据转给模型
提供方，回复原路返回。服务不保存也不记录请求和回复的正文，不把账号告诉模型提供方；
只按账号记录每个月的请求次数和 token 数，用于额度，保留一年。模型提供方能看到正文，
其保留和训练政策适用。不会自动发送宿主文档全文、剪贴板或后台打字记录。自己配置的
AI 服务不受影响，仍按上文“AI 功能可选”一段处理。

### English

**Accounts are optional.** Without signing in there is no account and every local feature
works. You can sign in to the official service or to one you host; "the service" below is
whichever address you entered.

Signing in sends the service your email address, this device's name and platform, the
device's two public keys (its device ID is derived from them) and the one-time code. The
service stores the email, the device record, when the device was last used, and hashes of
the session tokens, not the tokens. The caller's address is used in memory for rate
limiting only; it is not written to the database, and the server program does not log
addresses, emails or tokens. Typed text, dictionaries and settings are not uploaded.

Session tokens stay in this device's Keychain, shared by the app and the keyboard. Under
Service & account you can list and remove signed-in devices, sign out, or delete the
account. Deletion needs a code sent by email; once confirmed, every device is signed out
and the account with its devices, sessions and usage records is deleted after 7 days.
Signing in again within those 7 days cancels it.

**犀术AI (XSIME AI) is optional, and it is not end-to-end encrypted.** It is provided by the
service you are signed in to. After you consent to the recipient and explicitly submit,
the current Buffer text, the selected operation's instruction and the model name go to the
service, which forwards them to its model provider under its own credential and relays the
reply. The service does not store or log request or reply text and does not tell the model
provider which account asked. It records only request and token counts per account and
month, for the allowance, kept for a year. The model provider sees the text, and its
retention and training policy applies. Host documents, clipboard contents and background
keystrokes are not sent automatically. Providers you configure yourself are unaffected and
remain as described under "AI is optional" above.

## Packaged privacy declarations

The [privacy manifest](../../../platforms/ios/Resources/PrivacyInfo.xcprivacy)
declares **Other User Content** and **User ID**, used for app functionality,
linked to the user and not used for tracking. These declarations cover optional
BYOK requests: selected text is transmitted, and the provider credential identifies
an API account. It also declares **Email Address**, **Device ID** and **Other Usage
Data**, with the same purpose and linkage, for the optional service account: the
sign-in email, the device identifier derived from the device's public key, and the
monthly AI request and token counts. These three are declared ahead of the feature
being switched on; release builds do not collect them until then. Ordinary local typing does not create a collection event; optional
AI must not be described as keeping all data on the device.

## Local translation and preferences

The keyboard stores its last selected input scheme, haptics preference and language
pair in its own preferences container. Buffer text and plugin results remain in
memory and are cleared when the keyboard session ends. These preferences do not
require Full Access or contain API keys or typed text.

Apple translation uses downloaded on-device language models through Translation.
The containing app offers the system model-download flow, which can require a
network connection. The keyboard does not fall back to an external AI endpoint
when local translation is unavailable. Existing explicitly selected AI providers
retain their separate recipient consent and Keychain behavior.
