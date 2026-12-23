# iOS privacy disclosure

Publisher: Haiyang Cui. The bilingual [privacy page](../../ios/privacy/index.html) and
[support page](../../ios/support/index.html) are the public disclosure and carry the
contact information. This page and the app's own privacy page (`PrivacyView` in
[`RimesApp.swift`](../../../platforms/ios/App/RimesApp.swift)) state the same facts, so
the three are changed together. Do not include credentials or private typing in public
issues.

下文适用于 1.2.2 及以后的版本。1.2.1 及更早的版本没有账号、犀术AI、设备间传文字和设置同步。
每一句话的依据和核对状态见[1.2.2 送审核对表](../../../platforms/ios/AppStore/release-preparation/1.2.2.md)；
还没核对完的句子前面有“待核对”和编号的注释，发布前要全部去掉。

## 中文

### 留在这部 iPhone 上的

- 普通输入在设备上运行，不需要账号。学到的词、联想记录和自定义映射只保存在这台设备上，其中学到的词和
  联想记录不进系统备份，也不同步。没有广告，不使用广告标识符，不收集键盘输入正文。
- 缓冲区（Buffer）的草稿和插件结果只在键盘会话的内存里，会话结束时清除。明确插入的文字进入当前 App 的
  文档，适用那个 App 的隐私政策。
- 本地剪贴板只在你主动点“收录当前文字”时，通过系统的粘贴控件读取文字，这需要完全访问；不在后台监听。
  最多 40 条、总共 128 KiB、单条 16 KiB，保存在键盘私有目录，不进备份，不上传，不同步。可以逐条删除或清空。
  点条目只加入缓冲区，不自动上屏，也不运行插件。已保存的历史不需要完全访问。
- 联想记录可以在主 App 的“数据管理”里清除，键盘下次打开时生效，输入方案、词库和键位配置保留。
- 统计图片在本机生成，只含汇总数字，不含输入正文。主动保存时才申请添加照片的权限，不读取已有照片。App 保留
  最近一张主动保存的卡片和它的几个数字，不进备份，可以在卡片页面删除；相册里的副本在“照片”里管理。从键盘
  导出图片需要完全访问，不会自动发到聊天。

### 实验性语音与手写（可选）

语音输入需要在 App 里启用，授予麦克风和语音识别权限，打开完全访问，并在键盘里主动开始。设备支持时在本机识别，
否则音频发给 Apple 识别，适用 Apple 的数据政策。不保存录音文件。手写识别在设备上运行，不需要完全访问。

### 你自己的 AI 服务（可选）

由你填写 HTTPS 服务地址、模型和 API Key。你同意接收方并主动提交后，才发送缓冲区里的这段文字、操作指令、模型
标识和用于认证的 Key。不会自动发送其他 App 的全文、剪贴板或打字记录。服务方可能把请求关联到它的 API 账户；
保存、训练和删除由它的政策决定，我们不能替它承诺。

### 犀术账号（可选）

- 只有使用犀术AI、把文字发到自己的其他设备、同步设置时才需要账号。注册和登录用邮箱，在系统网页窗口里的
  xsime.com 上完成，App 看不到你的密码。只有注销账号时需要在 App 里输入一次密码，只用于那一次核对，不保存。
- 服务器保存邮箱、加盐散列后的密码、注册和登录时间，以及会员身份、发放和到期时间、运营者的备注（如果有）。
- <!-- 待核对 A15 -->服务器也记下你登录时同意过哪几版说明，以及每一版第一次和最近一次同意的时间，用来说明你同意的是什么，
  最多保留 20 个版本。
- <!-- 待核对 D1 D2 -->每台已登录设备的名称、类型、两把公钥、由公钥算出的设备编号、添加时间和最近在线时间也保存在服务器上，
  用来显示“我的设备”并在它们之间送达文字。移除设备、在它上面退出登录或登录失效时，这一条随即删除。
  <!-- 待核对 D3 -->移除过的设备留下编号和移除时间，让它不能用旧密钥重新加入，每个账号最多 200 个。
- <!-- 待核对 A14 -->账号的操作记录也保存在服务器上，依法留存，也用来查问题和防止滥用：注册、登录、发放会员、添加和移除
  设备等操作的时间和 IP 地址。它们记在账号编号和设备编号下面，不含邮箱、设备名称和你写的内容。每条保存 190 天，到期删除；删除后在加密
  备份里最多再留 8 周。
- App 把登录令牌、邮箱和会员状态保存在这台设备的钥匙串里。不要真实姓名、手机号和证件号。

### 犀术AI（可选）

- 只接收你主动提交的文字和所选操作的指令。文字先到 xsime.com，再由它交给阿里云百炼，<!-- 待核对 A5 -->由通义千问大模型
  （备案号 ZheJiang-TongYiQianWen-20230901）生成回答。它不是端到端加密的。
- 第一次发送之前，App 会说明文字交给谁、保存多久，并请你同意。可以随时在“我的 → 服务与账号”里关掉发送许可。
  <!-- 待核对 A6 -->关掉以后，这部 iPhone 不再向犀术AI 发送，手表最迟一小时内停止。
- <!-- 待核对 A4 A8 -->每次的提问和回答保留 30 天，用来做内容安全审核和查找故障，到期自动删除，不进任何备份。它们存在散列后的
  账号编号下面，不带邮箱。想提前删除，可以写信到 pm@scholay.com。
- <!-- 待核对 A16 -->没有通过审核的请求不会得到回答，或者回答到一半就停止。这样的记录保留 190 天，包括提问、已经生成的部分
  回答、账号编号、时间和 IP 地址。觉得内容被误判，也写信到上面的地址。
- <!-- 待核对 A14 A17 -->每次请求还会记一条日志：账号编号、时间、IP 地址、模型和结果，不含内容。日志和每天的用量计数保留 190 天。
- 以上三样不能关掉。提供 AI 服务，要依法审核用户提交的内容和 AI 的回答，保存违法内容的记录并报告，网络日志要留存不少于
  六个月。依据是《网络安全法》《生成式人工智能服务管理暂行办法》和《互联网信息服务深度合成管理规定》。30 天是我们自己定的
  期限，法规没有写天数。
- <!-- 待核对 A18 -->“帮助改进犀术AI”是另一个选择，默认关闭。打开以后，提问和回答会另外保存，最长 6 个月，备份也算在内，用来改进
  回答。不打开也能正常使用。在“我的 → 服务与账号”里关掉时，这个账号为此保存的会全部删除。
- 保存的内容只有运营者本人能看，依法要报告或提供的除外。
- 回答由 AI 生成，可能有错。
- Apple Watch 上的犀术AI 借用 iPhone 上的登录。iPhone 把服务地址和一枚最长一小时有效的访问令牌交给手表，令牌只留在
  手表的内存里，用来续期的刷新令牌不离开 iPhone。只有已经登录、并且同意过向犀术AI 发送文字时，iPhone 才会给。
  手表上问的话由手表直接发给 xsime.com，处理方式相同。

<!-- 待核对 T1 T2 T3 T4 T5 -->
### 在自己的设备之间传文字（会员）

- iPhone 和 Mac 登录同一个账号并配对之后可以互相发文字：Mac 显示二维码，iPhone 扫描，再在 Mac 上点允许。
  文字不能发给别人。
- 文字在发出的设备上加密，只有收到的设备能解开，私钥只在你的设备上。服务器负责转交，读不到内容。它能看到的是：
  账号、两台设备的编号、消息的编号、大小和时间，以及 IP 地址。
- 收到的设备取走之后，服务器就删除这份密文；没有取走的最长留 7 天。等待取走的密文不进任何备份。
- 收到的文字存在这部 iPhone 的“信箱”里，不会自动上屏，也不进系统备份；退出登录后它们还在，要由你删除。
- 设备丢失时，从“我的设备”里移除它，之后就不再有内容发给它。
- 相机只用来扫描二维码，不保存也不上传画面。

对外的文字不能说得比[信封协议的边界](../../protocols/envelope.md)更满。

<!-- 待核对 S1 S2 S3 S4 -->
### 设置同步（会员）

- 默认关闭，在每台设备上分别打开。只同步一小部分设置，例如五笔的输入习惯、实时翻译的语言。不同步输入的文字、
  学到的词、剪贴板、缓冲区里的文字、API Key 和登录令牌。
- 设置在设备上加密，密钥只在你配对过的设备上。服务器保存密文，读不到内容。它能看到的是：账号、密文有几份、
  类别名、大小和版本、修改时间、是哪台设备改的，以及 IP 地址。
- 关闭同步只影响这台设备，服务器上的那份留给你的其他设备用，不要的话可以在 App 里清空。
- 会员结束后，保存的密文保留 90 天，然后删除。删除后的密文在加密备份里最多再留 8 周。

<!-- 待核对 A3 -->
### 退出登录与注销账号

- 退出登录结束这台设备上的登录。<!-- 待核对 D2 -->它随后不再是你的设备：配对解除，这台设备上的设置同步关闭，还没取走的
  文字会丢失。
- 注销在 App 里完成：“我的 → 服务与账号 → 注销账号”。会删除账号连同邮箱和密码、所有设备上的登录、会员、同意
  说明的记录、还保留着的犀术AI 提问和回答、设备列表和移除过的设备编号、还没取走的密文和同步的设置。使用同一个账号的其他网站
  也不能再用它登录。
- <!-- 待核对 A14 A16 A17 -->有些记录会留到各自的 190 天期满：上面说的操作记录（包括这次注销），犀术AI 的请求日志和用量计数，
  以及没有通过审核的请求记录。它们都不带邮箱。除了等待取走的密文和最近 30 天的提问和回答，删除的数据在加密备份里最多
  再留 8 周。手机上的数据不受影响。

### 数据交给谁

- 阿里云百炼：只在使用犀术AI 时，交这一次请求的文字。
- 邮件服务商：只在发验证码时，交你的邮箱。
- Apple：只在设备自己不能识别时，交实验性语音输入的音频。
- 你自己的 AI 服务：你提交给它的内容。
- 主管部门和司法机关：发现违法内容时依法报告；依法要求提供时，按要求的范围提供。

<!-- 待核对 A9 -->替我们处理数据的公司，对数据的保护不能低于本页所写的程度。我们不出售数据，也不用它做广告。

### 其他

- API Key 保存在这台设备的钥匙串里，不随配置导出和备份。请求不跟随重定向。可以删除服务和 Key、关掉发送许可，或关闭
  完全访问，普通输入和缓冲区照常可用。卸载 App 不保证系统会删除钥匙串里的项目，请先退出登录并删除服务配置，必要时
  到服务方撤销 Key。打字记录不会发到服务器，也不会存在服务器上。
- App 或浏览器访问 xsime.com 时，服务器会记下时间、访问的地址、客户端类型和 IP 地址，保留 190 天。<!-- 待核对 A17 -->点“检查更新”时，
  App 向 Apple 的 App Store 查询当前版本。1.2.1 及更早的版本下载官方插件时，还会从 GitHub 取文件。这两种请求都不带
  输入的内容。
- 犀术账号和犀术AI 不面向未满 14 周岁的儿童。
- 要查看、导出、更正或删除数据，写信到 pm@scholay.com，15 个工作日内答复。要完全停用犀术AI，在每台设备上关掉
  发送许可。为改进回答保存的对话，关掉“帮助改进犀术AI”就会删除。登录时请你同意的那份说明在 <https://xsime.com/privacy/>。

## English

Applies to 1.2.2 and later. Versions up to 1.2.1 have no account, XSIME AI, text transfer
or settings sync.

### Kept on this iPhone

- Ordinary typing runs locally and needs no account. Learned words, word associations and
  custom mappings stay on this device; learned words and associations are left out of
  device backups and are not synced. There are no ads, advertising identifiers or
  keyboard-text telemetry.
- Buffer drafts and plugin results stay in keyboard-session memory and are cleared when the
  session ends. Text you explicitly insert is governed by the host app's privacy practices.
- The local clipboard reads text only when you explicitly tap Collect current text, using the
  system paste control and Full Access. It never monitors the clipboard. Up to 40 entries,
  128 KiB total and 16 KiB each stay in private keyboard storage, excluded from backup, not
  uploaded or synced. Delete entries or clear the list. Tapping an entry only adds it to
  Buffer. Saved history works without Full Access.
- To clear learned associations, confirm the action under Data management in the app; the
  keyboard applies it on its next presentation and keeps schemes, dictionaries and layouts.
- Stats images are generated on the device from aggregates, without typed text. An explicit
  save requests add-only Photos access; existing photos are never read. The app keeps the
  latest card you saved and its figures, excluded from backup and deletable on the card's
  page. Copies in Photos are managed there. Keyboard image export needs Full Access; images
  are never sent to a chat automatically.

### Experimental voice and handwriting (optional)

Voice input must be enabled in the app, with microphone and speech-recognition permission and
Full Access, and is started explicitly from the keyboard. Recognition runs on the device when
supported; otherwise audio is sent to Apple and is subject to Apple's data practices. No
recording is saved as a file. Handwriting recognition runs on the device without Full Access.

### An AI service of your own (optional)

You enter an HTTPS address, a model and an API key. After you consent to the recipient, you
explicitly submit the current Buffer text. The request holds that text, the operation's
instruction, the model identifier and the key. Host documents, the clipboard and typing
history are not sent automatically. The provider may link requests to its API account; its
retention, training and deletion practices apply and XSIME cannot promise them for it.

### XSIME account (optional)

- An account is needed only for XSIME AI, for sending text to your other devices and for
  settings sync. You register and sign in with an email address on xsime.com, in a web window
  of the system, where the app does not see your password. You type the password in the app
  only to delete the account; it is used for that one check and is not stored.
- The server keeps your email address, your password as a salted hash, the times of your
  registration and sign-ins and, if you were given one, a membership with the dates it was
  granted and ends, and a note by the operator.
- <!-- 待核对 A15 -->It also keeps which versions of the notice you agreed to when you signed in, each with
  the first and the latest time, to be able to say what you agreed to. At most 20 versions are
  kept.
- <!-- 待核对 D1 D2 -->For each device that is signed in it also keeps the name, the type, its two public keys, a
  device number made from them, when it was added and when it was last online, to show you your
  devices and to deliver text between them. The entry is deleted when you remove the device,
  sign out on it, or its sign-in ends in another way. <!-- 待核对 D3 -->Of a device you removed, the
  number and the time of removal are kept, so that it cannot come back with its old keys: at most
  200 for an account.
- <!-- 待核对 A14 -->It also keeps a log of actions on the account, as the law requires, and to find problems and
  prevent abuse: when, and from which IP address, it was registered and signed in to, a membership
  was granted, a device was added or removed, and the like. The log is kept under the account number and the device number. It does
  not contain the email address, the names of devices or anything you wrote. Each entry is
  deleted after 190 days; it can remain in encrypted backups for up to eight weeks more.
- The app keeps the sign-in tokens, your email address and your membership in this device's
  Keychain. It does not ask for your real name, phone number or identity number.

### XSIME AI (optional)

- It receives only the text you submit and the instruction of the action you chose. The text
  goes to xsime.com, which passes it to Alibaba Cloud Model Studio (阿里云百炼).
  <!-- 待核对 A5 -->The answer is written by its Qwen model (通义千问大模型, filing number in China
  ZheJiang-TongYiQianWen-20230901). XSIME AI is not end-to-end encrypted.
- Before the first request the app tells you who receives the text and how long it is kept, and
  asks for your permission. You can turn the permission off at any time under Me → Service &
  account. <!-- 待核对 A6 -->This iPhone then sends nothing more to XSIME AI, and the Apple Watch
  stops within an hour.
- <!-- 待核对 A4 A8 -->Each question and answer is kept for 30 days, to review content for safety and to find
  the cause of faults, and is then deleted automatically. It is in no backup. It is kept under a
  hashed account number, without your email address. Write to pm@scholay.com to have it deleted
  earlier.
- <!-- 待核对 A16 -->A request that does not pass the review gets no answer, or the answer stops. The record of
  it is kept for 190 days: the question, the part of the answer already written, the account
  number, the time and the IP address. Write to the same address if you think text was refused by
  mistake.
- <!-- 待核对 A14 A17 -->For every request the account number, the time, the IP address, the model and the result
  are logged as well, without the text. This log and the daily counts of use are kept for 190
  days.
- These three cannot be turned off. The law asks providers of AI services to review what users
  submit and what the AI answers, to keep records of illegal content and report it, and to keep
  network logs for at least six months. The rules are China's Cybersecurity Law, the Interim
  Measures for the Management of Generative AI Services and the Provisions on Deep Synthesis in
  Internet Information Services. The 30 days are our own choice; the rules name no number.
- <!-- 待核对 A18 -->Help improve XSIME AI is a separate choice and is off by default. When it is on, questions
  and answers are also kept for up to six months, backups included, to make the answers better.
  XSIME AI works the same without it. Turning it off under Me → Service & account deletes
  everything the account kept for this.
- Only the operator of the service can read what is kept, except where the law requires a report
  or disclosure.
- Answers are generated by AI and can be wrong.
- On Apple Watch, XSIME AI uses the sign-in on your iPhone. The iPhone gives the watch the
  service address and an access token that is valid for at most one hour and stays in the
  watch's memory; the refresh token never leaves the iPhone. It does so only when you are
  signed in and have allowed text to be sent to XSIME AI. Questions go from the watch straight
  to xsime.com and are handled in the same way.

<!-- 待核对 T1 T2 T3 T4 T5 -->
### Text between your own devices (members)

- An iPhone and a Mac that are signed in to the same account and paired can send text to each
  other: the Mac shows a QR code, the iPhone scans it, and you confirm on the Mac. Text cannot
  be sent to other people.
- The text is encrypted on the sending device and can be decrypted only on the receiving one.
  The private keys stay on your devices. The server passes the encrypted text on and cannot
  read it. It can see the account, the numbers of the two devices, the number, size and times
  of a message, and the IP address.
- The server deletes an encrypted message once the receiving device has taken it, and after
  seven days at the latest. Messages that wait there are in no backup.
- Received text is kept in the inbox on the iPhone until you delete it, also after you sign out.
  It is never inserted on its own and is left out of device backups.
- A lost device should be removed from your devices; it then receives nothing new.
- The camera is used only to scan the QR code. Pictures are neither saved nor sent.

Public wording must not claim more than the [envelope protocol's limits](../../protocols/envelope.md).

<!-- 待核对 S1 S2 S3 S4 -->
### Settings sync (members)

- Off until you turn it on, on each device. It covers a small set of settings, such as Wubi
  typing habits and the languages for live translation. Typed text, learned words, the
  clipboard, Buffer text, API keys and sign-in tokens are not synced.
- The settings are encrypted on your device with a key that only your paired devices have. The
  server stores the encrypted settings and cannot read them. It can see the account, how
  many encrypted items there are, their category names, sizes and versions, the time of a change
  and the device that made it, and the IP address.
- Turning sync off affects only that device: the copy on the server stays for your other devices
  until you clear it in the app.
- If the membership ends, the stored settings are kept for 90 days and then deleted. Deleted
  settings can remain in encrypted backups for up to eight weeks.

<!-- 待核对 A3 -->
### Signing out and deleting the account

- Signing out ends the sign-in on this device. <!-- 待核对 D2 -->It is then no longer one of
  your devices: its pairing ends, settings sync is turned off on it, and text still waiting for
  it is lost.
- Delete the account in the app: Me → Service & account → Delete account. This removes the
  account with its email address and password, every sign-in on all devices, the membership,
  the record of the notices you agreed to, the questions and answers still kept, the device list and
  the numbers of removed devices, the encrypted messages still waiting and the synced settings.
  Other websites that use the same account can no longer sign you in with it.
- <!-- 待核对 A14 A16 A17 -->Some records remain until their 190 days are over: the log of actions described above, including
  the deletion; the log of requests to XSIME AI and the counts of its use; and the records of
  requests that did not pass the safety review. They are kept without the email address. Except
  for the messages that were waiting and the questions and answers of the last 30 days, deleted
  data can remain in encrypted backups for up to eight weeks. Data on the iPhone is not affected.

### Who receives data

- Alibaba Cloud Model Studio: the text of a request to XSIME AI, only when you make one.
- The mail provider: your email address, only to send you a verification code.
- Apple: audio for experimental voice input, only when the device cannot recognize speech
  itself.
- Your own AI service: what you submit to it.
- Authorities and courts: reports of illegal content and other disclosures, as far as the law
  requires them.

<!-- 待核对 A9 -->The companies that process data for us must protect it at least as well as this page
describes. Data is not sold and not used for advertising.

### Other

- API keys stay in this device's Keychain, outside configuration exports and backups. Requests
  do not follow redirects. You can delete a provider and its key, turn off the permission to
  send or disable Full Access; ordinary typing and Buffer keep working. Uninstalling does not guarantee
  Keychain deletion: sign out and delete providers first, and revoke keys at the provider when
  needed. Typing history is neither sent to a server nor kept on one.
- When the app or a browser contacts xsime.com, the server records the time, the address
  requested, the type of client and the IP address, and keeps this record for 190 days.<!-- 待核对 A17 --> Check for
  updates asks Apple's App Store for the current version. Versions up to 1.2.1 also fetch an
  official plugin from GitHub when you download one. Neither request carries anything typed.
- The account and XSIME AI are not meant for children under 14.
- To see, export, correct or delete the data, write to pm@scholay.com; the answer comes within 15
  working days. To stop using XSIME AI altogether, turn the permission off on each device. What
  was kept to improve the answers is deleted when you turn that choice off. The notice you agree
  to when you sign in is at <https://xsime.com/privacy/>.

## Packaged privacy declarations

<!-- 待核对 P1 -->The [privacy manifest](../../../platforms/ios/Resources/PrivacyInfo.xcprivacy) and the App
Privacy answers in App Store Connect must list the same types. For 1.2.2 they are **Email
Address**, **User ID**, **Device ID**, **Other User Content**, **Other Usage Data**, **Other
Diagnostic Data** and **Other Data Types**; all are linked to the user and none is used for
tracking. Text submitted to a provider the user set up is covered by the same types. The reason for
each, and the types that are deliberately not listed, are in the
[1.2.2 submission check list](../../../platforms/ios/AppStore/release-preparation/1.2.2.md).
Ordinary local typing does not create a collection event. Optional AI must not be described as
keeping all data on the device.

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
