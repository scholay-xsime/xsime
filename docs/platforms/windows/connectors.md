# Windows connectors and host shortcuts

The settings shell follows the macOS navigation structure: compact proportional
tabs, a top status/route area, and separate **AI 模型** / **本地网关** pages.

API Providers have independent identities and endpoint-bound Credential Manager
entries. Browsing a draft does not replace the current text model. “设为当前文本模型”
selects the route immediately. Text edits persist after a short debounce or on blur;
there is no Save footer. An empty key field preserves the stored key;
“清除密钥” explicitly deletes it immediately. Removing a Provider requires confirmation
and retires only its own credential in the same rollback-capable transaction.
Model discovery never follows redirects.

Codex uses `%LOCALAPPDATA%/RIMES/ai/codex-home` for both official CLI login and
generation. The connector never copies personal Codex credentials or reads its
MCP, hooks, rules, skills or projects. Login runs asynchronously, can be cancelled,
and is checked using the official CLI. Text generation continues to use the
existing restricted, ephemeral, tool-free process and validated JSONL output.
The AI page has ChatGPT, Claude and AI Provider selection cards. Selecting a supported
card immediately activates its connector. Claude runs through the locally installed
Claude Code CLI with tools disabled; its model and effort are kept apart from ChatGPT's.
OpenRouter Native Decisions/Jev routes are disabled until implemented. The ChatGPT panel shows availability,
authorization progress, cancellation and an explicit private login-link copy action;
path/model overrides live under Advanced. The Provider panel has documentation, model
discovery and route status, with unavailable actions disabled. Switching sidebar pages
remembers each subpage for the settings host lifetime. Small windows scroll the detail
content; disabled gateway configuration is dimmed and cannot be copied.

## Account and 犀术AI

设置 > 账号 stands on `Shared/ServiceCore` (WinHTTP, DPAPI, libsodium). Only the
interactive Broker has an `AccountService`: it opens `%LOCALAPPDATA%/RIMES/Service`
lazily, works on its own threads and is the one process that calls `Start`. Nothing
exists there for a user who never signed in, and no key or candidate path waits for it.

The password is typed in the system browser. Its answer comes back on
`xsime://sign-in`, which the installer registers for the current user as
`RimesBroker.exe --open-address "%1"`. That process hands the address to the running
Broker over the authenticated pipe (`sign_in_answer`) and ends. An address nobody
waits for, or one that does not belong to the page that is open, only opens the
settings; a sign-in under way goes on waiting. It is never logged or repeated in an error. The
sandboxed `.input` pipe refuses it.

The Broker is a console program for the sake of its diagnostic commands. Its manifest
asks Windows not to make a console of its own for it (`consoleAllocationPolicy`,
Windows 11 24H2 and later); started from a console or with redirected output it writes
as before. Earlier versions of Windows do not know the setting and show a console
window for a moment when the browser hands the address over.

Where another program had registered `xsime://`, the installer keeps that whole key,
with names, values and kinds, under `HKCU\Software\Scholay\XSIME Previous Address`.
Uninstalling removes only our own values and puts the kept key back; a failed step
restores both as they were. An address that a third program took over later is left alone.

犀术AI is one more OpenAI-compatible connection, `xsime-ai`, without a key: the
account answers for it. `SyncServiceAi` adds and removes it with the sign-in and makes
it the text model only where nobody uses another one; `text_ai_choice` keeps what the
user chose. ChatGPT that is seen in use once counts as chosen, and while its state
cannot be found out nothing is switched. `connection_before_service` remembers what was
in use before; that comes back when 犀术AI goes, and ChatGPT where it is gone as well. An
editor cannot change or delete the entry. 意识流输入 does not use it.

## The user's own devices

设置 > 账号 > 我的设备 and 设置同步 use the same `AccountService`; ServiceCore's `DeviceLink`
does the work, on its own threads or on a worker. Only devices of one account find each
other. Nobody who is not signed in has a request, a timer or a file for it.

- A phone is paired by a QR code that this computer draws (`MakeQrCode`), black on white
  whatever the theme. The code is never logged, and is void as soon as nobody can see it:
  the page, the tab or the window has gone for 300 ms, the window is minimised or the screen
  is locked. 允许 works only after it could be seen for a second without a break, so that a
  click meant for something else lets nobody in.
- The phone button sends a text the user points at: the result or the source in the Buffer,
  a message, a Capsule text or note. It is shown only where a phone is paired. The text is
  taken once, at the click; a second click with the same text within a second does nothing.
  What an AI wrote carries that in its title. How it went is said in a small notice.
- A text from another device becomes one unread record of Mailbox 收件 (`DeviceInbox`), with
  an id made from the message, so that it is there once however often it is delivered. It
  never reaches the Buffer or another program by itself. While 收件 is switched off or
  the record cannot be written, the text stays at the service and is fetched later: seen
  within ten seconds after 收件 is on again. What Mailbox shows stays selected when something
  arrives, also where a filter or a search hides it, so every button is about the text on
  the screen.
- `SyncedSettings` gives and takes the settings that sync, by the names all platforms use:
  the options of the two Wubi schemes, the translation languages and reading aloud. What
  arrives waits until no answer is being written and is applied like a change made in the
  settings; the engine takes it up between two words. After 20 seconds it is given up and
  asked for again once nothing is being written. A setting the user has changed in the
  meantime is left alone and goes out with the next sync. A language code with a region, such
  as `en-GB`, is kept as it came until the user chooses another language, and is translated
  like the language it belongs to. A language that only this computer's
  user typed in stays here. One that arrives is kept also when the translation on this
  computer cannot do it: the Buffer then says that it needs an AI translation.

- 允许我的手机取这台电脑的剪贴板, a switch in 传文字 that is off until the user turns it on,
  lets a paired phone fetch the clipboard's text when its user taps for it
  ([clipboard-fetch.md](../../architecture/clipboard-fetch.md)). `PhoneClipboard` reads the
  clipboard at that moment with the reader Capsule's history uses, so whatever is marked with
  `ExcludeClipboardContentFromMonitorProcessing`, `CanIncludeInClipboardHistory` 0 or
  `CanUploadToCloudClipboard` 0 is not given, nor are files; then come the text entries of
  Capsule's 剪贴板 while that module is on. Passwords are never read. The switch is kept in
  Capsule's `preferences.json` on this computer and does not sync. Afterwards the bottom of
  the screen says which phone it was; `logs\clipboard-fetch.log` gets one line for each
  request with its number and the count or the reason, and never a text.

Neither the key path nor the candidates wait for any of this. The window looks for news
every 250 ms from memory, and at the settings once a second.

## Gateway

The local gateway binds only `127.0.0.1:47700`. `GET /v1/health` is inert;
`POST /v1/inbound` and `POST /mcp` require a dedicated bearer credential. Host and
Origin checks, bounded HTTP/JSON parsing, receive deadlines and exclusive binding
are enforced. The MCP tools are `buffer_push`, `buffer_stream_begin`,
`buffer_stream_append` and `buffer_stream_end`. Accepted content enters Mailbox
for review; no ingress endpoint reads private content, binds an input target or
delivers text. Streams are bounded and become reviewable when completed.
Disabling the gateway closes its listener and discards unfinished streams.
E2E IME brokers do not start a gateway.

Cursor, Codex, Claude Code and generic MCP configuration previews are redacted.
Only an explicit Copy action retrieves/generates the local gateway token.
Clipboard exclusion prevents copied credentials from entering Capsule collection
or Windows clipboard history. Client configuration files are never overwritten.

`Alt+Shift+B`, `Alt+Shift+C` and `Alt+Shift+M` toggle Buffer, Capsule and Mailbox.
A visible component closes even if it no longer owns input capture. Normal close
behavior, including saving Mailbox drafts and protecting Capsule edits, remains.

While Buffer owns the active TSF input lease, `Alt+Shift+Up/Down` cycles Input and
installed, enabled Buffer plugins in the same order as the mode menu. Extra
modifiers and peripheral leases do not trigger cycling. Repeats do not switch
again; the matching key release remains owned after modifiers are released.
Pending chord/preedit is settled into Buffer, never injected into the host.
Switching cancels an old producer without submitting a request or delivering text;
an outstanding delivery/ack blocks switching. API and ChatGPT plugin selection
uses the matching connector profile without overwriting the saved default route.

Validation targets: RimesRuntime, RimesConnections, RimesCodexConnector,
RimesLocalGateway, RimesSettingsUi, RimesBufferLayout, RimesBrokerClientContract.
RimesMetricsUiTests renders settings across all four themes; RimesPeripheralTests
`--ui <directory>` exercises the native component toggles. RimesConnectorProbe is
opt-in local setup/live testing and is never invoked by CTest. It emits only status
for a synthetic generation, never credentials or provider response text.


ChatGPT generation uses the app-server stdio protocol, with an application-scoped
Codex home, the same text-only permission profile and disabled tools as macOS.
The initialize and empty-MCP check precede any user prompt. Explicit model
selection is verified against thread/start; silent reroutes fail with the source
retained. `item/agentMessage/delta` updates provisional chips, public summary
notifications update a separate row, and successful turn/completed finalizes the
same chip identities. Raw reasoning is never rendered. SSE connectors provide
incremental answer chips and an activity indicator; public `reasoning_summary`
is separate from deliverable text. Unsupported CLI/failed/incomplete streams do
not silently fall back to non-streaming output.

`RimesCodexProbe <codex.exe> --streaming-handshake` is a prompt-free local protocol
check in an isolated home. It does not start a thread or invoke a model.
