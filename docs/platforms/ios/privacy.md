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

犀术IME（RIMES）的普通输入在设备本地运行。学习词频只保存在当前设备。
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

犀术账号是可选的，1.2.1 及更早的版本没有。注册和登录在系统网页窗口里的 xsime.com 完成，密码不经过 App。
在 iPhone 或手表上使用犀术AI 时，你提交的内容经 xsime.com 交给阿里云百炼，由通义千问大模型
（备案号 ZheJiang-TongYiQianWen-20230901）生成回答；对话保存在服务器上，也用来改进回答。不愿意的可以在
“服务与账号”里关掉“帮助改进犀术AI”，照样能用；关掉后，对话只为安全审核保留 30 天。会员在自己的设备之间
传的文字和同步的设置，在设备上加密，服务器看不到内容；收到的文字存在这部 iPhone 上，直到你删除；相机只用来
扫描配对的二维码。注销账号也在“服务与账号”里完成，要再输入一次密码，App 只用它来确认，不保存。
服务器存什么、存多久、交给谁，见[《隐私说明》](https://xsime.com/privacy/)。替我们处理数据的公司，
对数据的保护不低于其中所写。

Apple Watch 上的犀术AI 借用这部 iPhone 的登录：手表向 iPhone App 要犀术AI 的地址和一枚
一小时内有效的访问令牌，令牌只留在手表内存里；用来续期的刷新令牌不离开 iPhone。

API Key 保存在本设备 Keychain，不包含在配置导出和备份中。请求不跟随重定向。
你可以删除服务配置及其 Key、撤销发送许可，或关闭键盘完全访问。关闭完全访问后，
普通输入及 Buffer 仍可用。卸载应用不会保证系统删除 Keychain 中的项目，因此建议
先在 AI 服务列表中删除配置，必要时到服务方撤销 API Key。

## English

Local clipboard reads text only when you explicitly tap Collect current text in
the keyboard, using the system paste control and Full Access. It never monitors
the clipboard. Up to 40 entries, 128 KiB total and 16 KiB each remain in private
keyboard storage, excluded from backup, never uploaded or synced. Delete entries
or clear the list. Tapping a record adds it to Buffer or, while Buffer
is off, inserts it into the field being typed in; nothing is inserted without
that tap, and no plugin runs. Notes kept in Capsule stay on this iPhone, in the
App Group storage the app and the keyboard share; they are not uploaded or
synced and can be deleted one by one. The keyboard asks a paired computer for
the text on its clipboard only on a tap on Fetch clipboard, and only if that
computer allows it. The texts travel end-to-end encrypted, are held in memory
while the page is open, and are saved only if the user takes or keeps one. Saved history is separate from ephemeral Buffer
drafts and remains usable without Full Access.

Ordinary typing runs locally. Learned word frequencies and learned next-word
associations stay in the keyboard on this device (never shared with the app, never
synced, excluded from backup). To clear learned associations, confirm the action
under Data management in the app; the keyboard applies it on its next presentation,
keeping input schemes, dictionaries and layouts. There
are no advertising identifiers, text logs or usage telemetry.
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

An XSIME account is optional; versions up to 1.2.1 have none. You register and sign in on
xsime.com in a system web sheet, so your password does not pass through the app. When you use
XSIME AI, on the iPhone or on Apple Watch, what you submit goes through xsime.com to Alibaba Cloud
Model Studio, where a Qwen model (通义千问大模型, China filing no. ZheJiang-TongYiQianWen-20230901)
writes the answer. The conversation is kept on the server and is also used to improve the
answers. You can turn off Help improve XSIME AI under Service & account and go on using it;
conversations are then kept for 30 days for safety review only. Text that members send between
their own devices and settings they sync are encrypted on the device, so the server cannot read
them. Received text stays on this iPhone until you delete it. The camera is used only to scan the
pairing code. You can delete the account in the app, under Service & account. It asks for your
password once more, only to confirm, and the app does not store it. What the server keeps, for how
long and who receives it is in the [privacy notice](https://xsime.com/privacy/). Companies that
process data for us must protect it at least as well.

Keys stay in this device's Keychain, outside configuration exports and backups.
Requests do not follow redirects. You can delete a provider and its key, withdraw
sending consent, or disable Full Access while continuing offline typing and Buffer.
Uninstalling does not guarantee Keychain deletion; delete configured providers first
and revoke the key at the provider when needed.

## Packaged privacy declarations

The [privacy manifest](../../../platforms/ios/Resources/PrivacyInfo.xcprivacy) and the App
Privacy answers in App Store Connect list the same seven types: **Email Address**, **User ID**,
**Device ID**, **Other User Content**, **Other Usage Data**, **Other Diagnostic Data** and **Other
Data Types**. All are linked to the user and none is used for tracking. The reason for each is in
the [1.2.2 check list](../../../platforms/ios/AppStore/release-preparation/1.2.2.md). They also
cover text sent to a provider the user set up. Ordinary local typing collects nothing.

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
