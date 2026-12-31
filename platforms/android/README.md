# XSIME Android

Native Java Android input method for daily Chinese input and local dictionary
learning, requiring Android 8.0 / API 26 or later. The source version is defined
in [`VERSION`](VERSION), with `versionCode` in [`app/build.gradle.kts`](app/build.gradle.kts).
See the [1.2.0 release record](../../docs/releases/1.2.0.md) for that delivery's
packages and verification, and the [release guide](../../docs/platforms/android/release.md)
for build, signing and upgrade requirements.

Install the signed APK, enable XSIME in the system input-method settings, then
select it as the active keyboard. The release identity is `org.scholay.rimes.android`;
the independent development package is `org.scholay.rimes.android.debug`.
Upgrade with the same package and signing identity, preserving application data.

## Main app settings

Open **XSIME** from the launcher (**XSIME Dev** for a debug build), or the system input-method settings entry.
Four pages sit at the bottom, as on the iPhone:

- **首页 (Home)**: brand card, typing figures as a mosaic, getting started and
  the practice page, whose text is never restored.
- **插件 (Plug-ins)**: 缓冲区 (Buffer plug-ins, assistants, poem forms and word
  cards), 信箱 (Mailbox: what the user's computers sent, once signed in) and
  内置扩展 (official plug-ins, slide chords and chord maps). Capsule gets its
  segment when it does something on Android.
- **设置 (Settings)**: default scheme, Rime scheme import with per-scheme
  switches, typing habits, layouts and skins, AI services, settings sync, data management.
- **我的 (Me)**: the account, one's own devices, updates, privacy and licenses.

The keyboard and main app share validated preferences. Nine-key selects Pinyin;
another Chinese scheme returns it to QWERTY. Selecting a regular scheme exits
chord mode. The demonstration AI (Mock) exists in debug builds only; a release
without a configured AI service says so instead of answering.

## Account and 犀术AI

Signing in is optional. Typing, dictionaries and one's own AI service work without
it, offline, and when the account's store cannot be opened. 服务与账号 shows the
membership, what is left of 犀术AI, the switch 帮助改进犀术AI, signing out and
deleting the account.

- [Shared/ServiceCore](../../Shared/ServiceCore/README.md) does the work, as
  `libxsime_service.so`. [UserAccount](app/src/main/java/org/scholay/rimes/android/UserAccount.java)
  owns its one object, in the main process, which the app and the keyboard share.
  It is loaded on a background thread when the app is opened or 犀术AI is asked,
  never by the keyboard starting or by typing.
- [BuiltInAi](app/src/main/java/org/scholay/rimes/android/BuiltInAi.java) is what
  the keyboard reads: whether 犀术AI is there and whether it is the service in use.
  It holds no name, address or token. A service with a key of one's own that was
  enabled before signing in stays the one in use until the user chooses.
- The browser returns through `xsime://sign-in`. An answer without a sign-in that
  waits for it does nothing.
- Translation uses the offline dictionary, or one's own service, which goes on translating while 犀术AI does the rest.
- Tokens are in `no_backup/service/secrets`, encrypted with a Keystore key.

A debug build can use a practice service on the developer's machine instead of the
official one. A release build cannot, and only debug builds may use plain HTTP, to
`127.0.0.1` alone:

```sh
./gradlew -PxsimePracticeService=http://127.0.0.1:18850 :app:assembleDebug
adb reverse tcp:18850 tcp:18850
```

The instrumentation mode `account` needs no service: it brings an invented one
along. With `-e pictures <folder>` it saves a picture of each page in the app's
external files.

## One's own devices

Members can pair this phone with their computers by scanning a code, send text
from the Buffer to them, receive text from them and keep a few settings the same.
All devices belong to one account. What leaves is encrypted on the device.

- [Shared/ServiceCore](../../Shared/ServiceCore/README.md) holds the keys, the
  pairing and the delivery. `UserAccount` runs its connection while the app is in
  front. The keyboard asks once shortly after it appears, never before its keys
  work, and nothing it does waits for an answer.
- The paper-plane key sends the Buffer to the computer once one is paired, and
  inserts as before when none is. Holding it shows the computers, which is the
  page 电脑 of 信箱. The Buffer is
  emptied only when the text was handed over; what was written behind it meanwhile
  stays, and so does everything if the text was edited. A text that is refused after
  its field was left comes back into the empty Buffer of the next field that may have
  one. Until then it is in memory only.
- A text that waits for a connection goes out when the network returns. `UserAccount`
  listens for that only while one waits.
- A text that arrives is kept by [DeviceInbox](app/src/main/java/org/scholay/rimes/android/DeviceInbox.java)
  in `no_backup`, one file each, until the user deletes it. In the keyboard the
  entry 信箱 shows a red dot while one was not seen, and a tap on a text of its page 收件
  puts it into the Buffer; it never goes into an app by itself. The same text
  delivered twice is kept once.
- [SyncedSettings](app/src/main/java/org/scholay/rimes/android/SyncedSettings.java)
  names what is synced: the five habits of the two Wubi schemes and the translation
  languages. A setting that was never chosen here is not sent.
- The scan page asks for the camera when it opens. Pictures stay in memory and are
  dropped after one look; neither they nor the code are kept or logged.
  [CodeReader](app/src/main/java/org/scholay/rimes/android/CodeReader.java) uses
  ZXing Core, pinned by checksum in the build.

The instrumentation mode `devices` needs no service. The mode `device-transfer`
pairs the app with a real second client on a practice service and sends both ways;
[device-transfer.py](scripts/device-transfer.py) describes how to run it.

## Typing figures

While ordinary Buffer is open, the keyboard measures characters, keystrokes and
speed for the current session, never the text itself. Password and private fields
and plug-ins are not counted. Nothing is stored until the person keeps a card:
its five figures then appear on 首页, and the card can be saved or shared as a
picture through the system share sheet.

## Own layouts and chord maps

**设置 → 键盘布局与换肤 → 自由排列与导入布局** starts from three templates, moves,
adds and resizes keys, and imports layouts exported by the iPhone or taken from
Hamster keyboard files. **插件 → 内置扩展 → 滑动并击与键位** holds own chord maps,
which begin as a copy of the built-in map or as a file exported by the iPhone.
Both formats are the iPhone's own: files work in either direction. An incomplete
layout or map can be saved as a draft but not used. Choosing a standard layout
leaves the own one at once; nothing is deleted.

## Input

- Offline librime 1.17.0: simplified Pinyin, natural-code Shuangpin and Wubi 86.
  Default Pinyin; the last Chinese schema is remembered. English and numeric
  input remain available while Chinese resources initialize; failures show Retry.
- The footer 中/英 control changes language. The idle candidate row holds the four
  entries described under [The four entries](#the-four-entries): 键盘 opens layout, Chinese
  schema and palette choices, and 缓冲区 switches the Buffer. There
  are nine candidates per page, with tap selection and previous/next buttons.
  Composing text is displayed through the host's `InputConnection` when Buffer
  is off, and in the Buffer input rail when it is on. Hosts that publish `TYPE_NULL`
  for their own editor (the Douyin live-room chat box does) still get Chinese input;
  only numeric and password fields stay on the literal route, and unknown classes
  keep private, non-learning resources without Buffer.
- Space selects the first candidate on the current page. Without composition it
  inserts a space. Return during composition confirms the raw input code only;
  the same press never also sends Buffer. Delete edits composition first.
- Hold Delete, slide left and release to clear the unfinished word, or, while the
  Buffer is open, everything in it. Text already in the editor is not touched. The key shows 清空 while release would clear;
  sliding back cancels. Leaving the key in any other direction stops deleting.
- After a word is committed the candidate row can offer continuations (联想),
  taken from the bundled dictionary and from what was chosen before. The switch
  is under 输入习惯, the clearing under 数据管理. Private fields never learn.
- Switching language/schema settles raw code into the current route. Buffer's
  existing blocks remain. Buffer cannot toggle during composition or queued work;
  turning it off never sends stored blocks.
- Buffer keeps composition/candidates inside the keyboard. Each confirmed Rime
  string is a whole block; English still forms word blocks. Insert sends the next
  block, Insert all sends the remainder, and Delete removes a whole last block.
  Failed framework acceptance retains text for retry, including already queued
  results. Storage is bounded to 16,384 UTF-16 units in the block store.
- Changing fields, hiding/switching the keyboard or destroying the service
  revokes queued engine work and delivery authority, and clears transient state.
  Ordinary keys also retire held touch streams and queued native clicks; a late
  pointer cannot acquire a different key after the target or mode has changed.
  Android hosts may finish and retain the already displayed preedit in the *old*
  editor before disconnecting it. XSIME never replays it into the next editor.

## The four entries

One rule: the top row chooses the host, the left column chooses that host's plug-in or
page, the right side is the content, and the paper plane sends away. A horizontal bar
appears only for filters inside a page; no list of plug-ins stands in the top row.

With nothing being composed, the candidate row holds a switch and a selector. While the
user composes, candidates take the row as before, with the pet at its left and the mark
of the Buffer at its right.

- **缓冲区** (Buffer) at the left is a switch, drawn as a capsule: an outline while the Buffer
  is off, filled while it is on and then showing the picture of the tool in use. A thin divider
  stands between it and the places. The Buffer
  is a layer above the lower area and not a place: a tap turns it on or off and changes
  nothing below; a hold turns it on and opens the Buffer's and its plug-ins' settings.
  The mark of the Buffer beside the candidates toggles the same layer.
- **键盘 · 胶囊 · 信箱** (Keyboard, Capsule, Mailbox), set apart in one track, choose what
  fills the lower area. Exactly one is selected.

| Place | Tap | Tap again, or hold |
|---|---|---|
| 键盘 | the keys; closes whatever panel is open. Every new field starts here | the keyboard's settings, as a panel |
| 胶囊 | a panel with the pages 剪贴板 (the local clipboard) and 笔记 (kept texts); it opens on the page it was left on | closes the panel, back to 键盘 |
| 信箱 | a panel with the pages 收件 (texts that came) and 电脑 (the computers to send to, or what to do before one can) | closes the panel, back to 键盘 |

Opening or closing a panel leaves the Buffer as it was. Without the Buffer a panel of
胶囊 or 信箱 has the height the Buffer would take, so the keyboard is as high either way.

What an item of 剪贴板, 笔记 or 收件 does depends on the Buffer:

| | Tap | Hold: a menu with |
|---|---|---|
| Buffer on | adds the text to the Buffer | 直接上屏, then 存进胶囊 (a note: 编辑), 删除 |
| Buffer off | puts the text into the app, once (上屏) | 加入缓冲区 (turns the Buffer on), then 存进胶囊 (a note: 编辑), 删除 |

Only that tap or that menu item puts a text into the app; nothing that arrives or is
collected is ever inserted by itself. Opening 收件 marks its texts read. On the page
电脑, with the Buffer off, a tap on a computer turns the Buffer on with the keys, to write
what is to be sent; with text in the Buffer it sends as before.

### 胶囊 › 笔记

缓冲区 is what is being typed now, 胶囊 what is kept and ready-made, 信箱 what comes in from
outside. 笔记 are texts the user keeps to use again
([CapsuleNotes](app/src/main/java/org/scholay/rimes/android/CapsuleNotes.java)).

- **Storage.** One file, `capsule-notes/notes-v1.json`, in the app's `getNoBackupFilesDir()`,
  beside the clipboard records and under the same rules: private to the app (directory 0700,
  file 0600), on this phone only, left out of cloud backup and device transfer
  (`allowBackup="false"`, and the data extraction rules exclude every domain), and deleted with
  the app. No sync and no network in 1.2.3. Each note has an id, a text, an optional title
  (80 characters), and the times it was made and last changed. At most 200 notes, each within the
  Buffer's limit of 16,384 UTF-16 units. Writes are atomic (`AtomicFile`); a missing or damaged
  file reads as no notes and is replaced by the next save; the 201st note is refused and none is
  dropped for it; a text that is kept already moves to the front and is not kept twice.
- **Keeping (存进胶囊).** In the menu of a held item of 剪贴板 or 收件; 存当前缓冲区文字 at the
  top of the page 笔记, enabled while the Buffer holds text; and 存进胶囊 on 键盘's settings ›
  更多操作, beside 清空缓冲区 and 全部插入. Keeping leaves the text where it was.
- **Using.** The list shows the title, or the first line, and one line of the rest. Tap and
  hold follow the table above.
- **编辑.** The note's text is loaded into the Buffer, which must be empty (otherwise the
  keyboard says 先清空缓冲区), and the panel closes. While it is being changed, the Buffer's
  lower row has 存回笔记: it writes the Buffer's text back into the note and empties the Buffer;
  nothing goes into the app. Switching the Buffer off, sending its text or changing the field
  gives the change up and leaves the note as it was. Titles are changed in the app.
- **In the app.** 插件 › 胶囊 lists the same notes, with 新建笔记, and a tap to change or
  delete one.
- An empty page shows one line, 还没有笔记, and the action that adds.

Where everything went:

| Before | Now |
|---|---|
| Pet in the idle row → panel with skins, layout, actions | 键盘, tapped while selected, or held |
| Buffer mark in the idle row | the switch 缓冲区 |
| Tool row above the Buffer (翻译, 快问, …) | the column beside the keys while the Buffer is on; folded away, the button at the left of the Buffer's lower row |
| 插件 button → plug-in settings | the gear of that column; a held tool; the held switch 缓冲区 |
| 信箱 button in the idle row | 信箱 › 收件 |
| Held paper plane → computers | unchanged, and 信箱 › 电脑 |
| Pet panel › 剪贴板 | 胶囊 › 剪贴板 |
| Pet panel › 打字统计 | 键盘's settings › 打字统计 (with the Buffer on) |
| Pet panel › emoji, Insert all, Clear Buffer, paste, keyboard picker | 键盘's settings › 更多操作 |
| Picking a clipboard entry or a received text: always into the Buffer | into the Buffer while it is on, into the app while it is off; the other one in the held item's menu |

- A panel covers the key surface and has a **ribbon**: a 44 dp column of icons at the
  left, the selected one highlighted, each with a description for TalkBack, and the
  content to its right. A host's own settings, where it has any, is a gear pinned at
  the bottom of the column ([KeyboardRibbon](app/src/main/java/org/scholay/rimes/android/KeyboardRibbon.java)).
- The keyboard's settings have the pages 宠物与皮肤, 键位与方案, 打字统计 and 更多操作
  (emoji, Insert all, Clear Buffer, paste the clipboard into Buffer, the system keyboard picker).
- While a panel of 键盘, 胶囊 or 信箱 is open under a Buffer that is on, the Buffer's lower
  row is hidden and the panel has its height.
- The Buffer's tools exist only while the Buffer is on and the lower area is the keys.
  They are a column that the user unfolds and folds away; it
  starts folded away, the choice is stored (`buffer_tools_open_v1`), and nothing but a tap
  changes it. Folded away, the keys have the whole width and a button at the left of the
  Buffer's lower row shows the tool in use: a tap unfolds the column, a hold opens that
  tool's settings. Unfolded, the button is hidden and the column stands at the left of the
  key area (44 dp; 40 dp on a screen of 375 dp or less; 2 dp from the keys): a chevron that
  folds it away, 缓冲区 for the plain Buffer, then the user's tools in their order, and a
  gear pinned at the bottom. Choosing a tool leaves it unfolded.
  A tap picks a tool; holding a tool opens its settings in the place of the keys, with the
  column still beside them; the gear opens and closes the settings of the tool in use, or
  of all tools while the Buffer is plain. The keys are laid out in the width that is left,
  every row in proportion (26 keys at 393 dp: 38.3 dp a key folded, 33.7 dp unfolded; at
  360 dp: 35.0 and 30.8 dp). With a chord layout
  the column stands beside the chord keys; the row of 123, Shift, Space, 中/英 and Return
  below them keeps the whole width. The tool last used is stored (`buffer_tool_v1`, its
  name only) and returns with the Buffer, also after the keyboard's process ended.
- A field that may have no Buffer (passwords, private fields) offers 键盘 alone.

## Keyboard layouts and appearance

The entry 键盘, the pet in the Buffer area (held) and Setup open the
layout and appearance pages. The layout and theme are stored with the existing
schema/learning preferences; changing colors does not settle composition or reset
Buffer. The page 更多操作 also exposes Clear Buffer and the system
keyboard picker. There is no persistent toolbar or separate 20 dp preedit row.
A 28 dp status row appears only during preparation, failure or pending delivery.

The normal stack follows iOS: optional Buffer, candidates, optional nine-key
spelling choices, then the key surface. Each chrome row is separated by 4 dp.
Root padding is 5 dp plus Android navigation/cutout insets.

| Region | Portrait | Landscape |
|---|---:|---:|
| Buffer above candidates | 76 dp: 36 + 4 + 36 | 60 dp: 28 + 4 + 28 |
| Candidate row | 32 dp | 32 dp |
| Nine-key spelling row, while open | 34 dp | 34 dp |
| Standard 26/9/numeric/symbol/emoji key surface | 206 dp | 143 dp |
| Standard visible key cap / vertical gap | 44 / 10 dp | 32 / 5 dp |
| Standard horizontal cap gap | 6 dp | 5 dp |
| Chord footer | 40 dp | 34 dp |

Letter touch cells remain continuous and equal-width, extending into the visible
cap gaps. The four standard touch rows are 51.5 / 35.75 dp; cap geometry is
independent of their hit areas. Nine-key Return spans two visible rows (98 / 69 dp).

- **26-key QWERTY** centers its staggered letter rows, with Shift/Delete flanking
  row three. The footer has numbers, emoji, language, a wide Space, and Return.
  Return displays the real editor action, raw-code confirmation or Buffer insert.
- **9-key Pinyin** uses the iOS telephone arrangement, `ABC` through `WXYZ`, a
  double-height Return, separator, punctuation and spelling selection. The nine middle keys are wider
  than the side columns, as in the iPhone's redesign. Choosing
  this layout selects Pinyin. Natural-code, Wubi, English and protected fields
  use QWERTY; returning to Pinyin restores the chosen nine-key preference.
  `64426` offers `你好` through librime. “选拼音” opens a separate spelling row
  without replacing the candidate row; deleting a pinned syllable's separator
  returns it to its digit spelling. The punctuation key lists
  `，。？！、：；…“”（）` in the candidate row; a mark confirms the first
  candidate of any composition before it, and any other key closes the list.
- **Orthogonal / split orthogonal chord** uses the iOS built-in 427 mappings and
  Natural Code encoding through the existing `rimes_ziranma` engine, including
  private/off-learning variants. The split surface has a 12 dp hand gap. Its
  letter-grid height is `3 × (min(width, 480) / 10 − 1)` dp, or
  `3 × ((min(width, 480) − 12) / 10 − 1)` dp for split mode. The separate footer
  follows below. English or
  Shift uses ordinary literal letters on the same surface. Choosing another
  Chinese schema returns to QWERTY. Mapping provenance and all 427 independently
  generated iOS encoding fixtures are in [resources/chord-provenance.md](resources/chord-provenance.md).
- **Numbers / symbols / emoji** have dedicated pages. In Chinese input the 123
  and #+= pages show and type Chinese marks (`，。、？！：；（）“”` and
  `【】《》—…·‘’「」〈〉`), keeping a half-width `.` for decimals; English and
  password/numeric fields keep the half-width pages. A sentence mark
  (`，。？！、：；`) typed as the first key after opening 123 returns to letters;
  digits and other marks stay on the page. iOS uses the same table, checked on
  both sides against `Shared/Tests/RimesCoreTests/Fixtures/punctuation-layout.tsv`.
  Numeric/symbol rows keep the letter-key width; the emoji page offers 30 fixed choices without recording
  recents. Emoji are committed through the existing native input route.
- **18 palettes** mirror iOS: native, Rhino, hermit crab, kitten, puppy, piglet,
  dog, poodle, pig, rabbit, crab, penguin, fox, panda, turtle, octopus, frog and
  chick. Every palette has light/dark colors, functional caps and visible press
  feedback. Palette names and colors are retained; controls use one pinned Lucide vector family. Tap the pet to cycle through the 18 skins; hold it to open the keyboard's settings at the pet chooser. The pet stands in the Buffer area, and at the left of the candidates while Buffer is off. The animal skins move while the keyboard is open, with a coloured light while a plug-in works, finishes or fails; they stand still when the system animations are off. **宠物轮换** in the app chooses which of them take turns.
- **Buffer's two rows** match the iOS source/output positions: ordinary Buffer
  has source above statistics; a selected plugin has output above source. Send
  stays at the upper right; the tool button (while the column of tools is folded away) and
  the optional Run button occupy the lower row. The duplicate edit and close buttons have been removed; explicit paste and clear remain in the keyboard's settings, on the page 更多操作. Only one pet control is visible while Buffer is open. Long-press Send inserts all ordinary Buffer blocks.
  A confirmed block has its own rounded chip, and preedit stays in the active chip. Visual block gaps never become spaces in delivered text. Near
  the 16,384-unit limit only visible chips are drawn; unchanged confirmed blocks
  are not remeasured when composition changes. Target loss clears both drawing
  and accessibility projections.
- Candidate refreshes reuse the keyboard surface. Candidates are plain text with
  press feedback, natural widths and horizontal scrolling. With no composition,
  candidates or held chord, this row shows the four entries, each with its picture and
  its name. The Buffer plugin shortcuts (翻译, 快问, 润色, 作诗 and 画画 by default) are
  the icons of the column beside the keys while the Buffer is on.
  A tap selects the plugin; 缓冲区, at the top of the column, returns to ordinary
  Buffer. Long-press opens its settings; switching keeps source blocks intact.
  Translation defaults to the bundled local Chinese–English dictionary. Configure
  an OpenAI-compatible provider in the main app for real AI and optional contextual AI translation;
  otherwise AI entries say that no AI service is configured. What an AI wrote carries the mark “AI 生成” at the end of the output line; the mark is not inserted with the text. Translation runs automatically 400 ms after confirmed Buffer input; further edits cancel the older result. Other AI plugins use Run; Cancel stops work,
  and Send/Return insert only a completed result. Private/password fields have no entries.
  Punctuation remains on the numeric/symbol page and nine-key punctuation control.
  Key labels size within fixed touch cells for system fonts.

During a Chinese chord, each hand has one finger with a fixed start and movable
endpoint. Held keys and eligible next keys are highlighted; the candidate row
shows both hand fragments and the combined preview. Holding or releasing only
one hand sends nothing to the engine or host; the released hand remains frozen.
The final finger lift resolves once into Natural Code input, then normal Rime
candidate selection confirms Chinese through the direct or Buffer route. The
nine built-in endpoint slide shortcuts also follow iOS. With an own chord map the
keys, endpoints and results come from that map.

Chord Space is a single “空格” tap target for candidate selection or a space.
iOS's divided Space with two glyphs supports left-half hold/drag for Buffer
selection and right-half hold/drag for caret movement. Those split-Space visuals
and editing gestures are deferred with full Buffer editing on Android.

A second finger on the same hand, an extra pointer on a gap/utility, or Android
`ACTION_CANCEL` cancels the batch. Cancellation remains in force until every
finger lifts. Field/selection changes, hiding, keyboard switches, surface
resizing/detachment and layout/language changes retire the old touch stream;
delayed releases cannot restore candidates or type into a new target. Candidate
selection, Buffer-send and chord-footer mode controls are blocked while fingers
are held; opening settings cancels the held gesture.

These are iOS-derived logical dimensions and keycap styles, not a pixel-perfect
claim across platforms. Android dp/sp density and font scale, system fonts and
emoji, navigation insets and rasterization differ from iOS pt and Apple fonts.
Plugin execution, full Buffer editing and system keyboard actions also differ.
Compare cropped key/Buffer regions at the same logical width, and keep system
bottom rows and host chrome out of the geometry comparison.

Layout/language/page changes settle pending raw code through the current input
route and preserve confirmed Buffer blocks. Switching a theme only changes colors.
Nine-key schemas have the same private/off-learning variants and share the
existing Pinyin user dictionary; they are compiled on the build machine.

## Translation and AI

Translation performs CC-CEDICT word/phrase lookup in both directions, using a
pinned **125,166-entry** source. Automatic direction follows the source script;
Buffer settings also expose Chinese → English and English → Chinese. The build
machine precompiles a compact radix index; phones lazily load it on the dedicated
plugin worker. No dictionary downloads or compilation occur on the phone. Unknown
fragments retain their original Unicode text; partial coverage is labelled and
zero matches fail without consuming source. This is lexical lookup, not contextual
sentence translation. [Source, license and conversion](resources/dictionary/README.md)
include CC BY-SA 4.0 attribution for both original and derived dictionary data.

**Online AI is opt-in.** In **AI services → Connection settings**, enter an HTTPS API
URL, model and key, enable online AI, optionally enable AI translation, and save.
A base URL or full `/chat/completions` URL is accepted. DeepSeek defaults to
`https://api.deepseek.com` with `deepseek-flash`
([official documentation](https://api-docs.deepseek.com/api/create-chat-completion/));
other OpenAI-compatible providers can use their own URL and model. Legacy profiles
without a URL retain their original CometAPI recipient and encrypted key.
Changing to another host or port requires entering that provider's key.
Ask, polish, poem and art send the current Buffer source only after explicit Run.
When the user enables AI translation, confirmed input in the selected Translation plugin is sent automatically after the same debounce. Local dictionary lookup, ordinary non-plugin typing, password and private fields do not call the service. Ask, polish and poem
produce real text; art draws a small text picture on a fixed grid. Poem forms (free, first-letter and last-letter acrostics, characters per line, quatrain, regulated verse, couplet, modern) and word cards are chosen in the panel or in the app. Online AI
translation translates sentences rather than performing dictionary lookup.

The key is encrypted with AES-GCM using a non-exportable Android Keystore key.
Settings show only a blank masked input; blank on Save preserves the existing key for the same service.
Remove key disables the online route. Configuration changes revoke in-flight and
completed results. There are no embedded credentials, key/prompt/response logs,
request history, automatic retries, or redirects. Network errors preserve source
and never fall back to invented replies. HTTP 401/403, 402, 429, redirects, server
errors, wrong content types, truncation and invalid UTF-8 fail closed.

Requests have a 10-second connect timeout, 20-second read timeout and 60-second
total deadline. Cancellation disconnects the network asynchronously. Output is
limited to 2,048 tokens and 16,384 UTF-16 units; wire size is limited to 1 MiB.
DeepSeek requests disable thinking. The JSON/SSE codec requires a successful
`finish_reason` plus `[DONE]` and complete stream validation before Send is enabled.

In debug builds an optional **Mock** is an explicitly labelled local demo. Its fragmented UTF-8 SSE frames and 40 ms delays test the same streaming
interface; they are not real model inference or provider-performance evidence.

Type source into the lower Buffer rail. Translation runs automatically after confirmed input; other AI plugins start with Run or a clean Return.
During execution Run becomes Cancel; preview remains unsendable. Complete output
appears in the upper scrollable rail. Send, long-press Send or a subsequent Return
inserts the complete result as **one block**. Only framework acceptance consumes
its exact captured source. A failed host insertion retains source and completed
output for retry; execution failure retains source and discards partial output. Repeated
Return while running cannot duplicate the request. Composition Return still
settles raw code only, without executing on that same press.

Every callback carries a frozen source capture, plugin request identity and input
lease. Source edits, cancellation, direction/plugin changes, host selection/field
changes, hiding or service destruction invalidate old output. Settings reselecting
the same plugin preserve the current result. Source/output stay in memory only;
there is no request/response history or prompt logging. Both are bounded to 16,384
UTF-16 units. Ordinary Buffer retains its existing next/all block delivery behavior.

## Local learning and privacy

“Learn words on this device” in Setup is on by default. Rime candidate selections,
including Buffer selections, update local user dictionaries. There is no complete
input-history log, and learned words are never synchronized. In the keyboard's settings, 粘贴剪贴板文字 on the page 更多操作
explicitly reads the current clipboard text; it is appended as a preserved block,
without inserting into the host or running a plugin. Empty/non-text and over-capacity
clips leave the draft intact. Composition, private fields, hidden keyboards and
changed targets cannot read or apply a paste. There is no clipboard monitoring.
**Local clipboard** is the page 剪贴板 of the entry 胶囊. **Collect current text** explicitly saves plain text in
`no_backup/text-clipboard/history-v1.json`: at most 40 entries, 16 KiB each and
128 KiB total, exact duplicates move to the front and oldest entries are evicted.
Entries can be deleted or cleared and tapped into Buffer; no AI or host insertion
runs automatically. Private fields cannot view, collect or insert the history.
This is local explicit collection, not a background clipboard history or sync service.
The INTERNET
permission serves explicitly configured and invoked online AI, user-requested
official plugin downloads, and the account and own devices of a user who has
signed in. The CAMERA permission serves the pairing scan alone, and
ACCESS_NETWORK_STATE a text that waits for a connection.
Turning learning off preserves existing data and uses precompiled schema variants
with `enable_user_dict: false`. A live setting change settles unfinished raw code
through the current route, preserves confirmed Buffer blocks, and switches the
engine before subsequent keys. Private editors use the same variants and disable
Buffer. Password/numeric input bypasses Chinese composition; passwords have no
candidate UI. An OEM may independently substitute its own secure keyboard.

Own layouts, chord maps, imported schemes and the kept card live in the app's
private files as well and survive updates.

System assets live in versioned `no_backup/rime-system/<manifest hash>` directories.
User dictionaries live separately in `no_backup/rime-user`; upgrades do not replace
this directory. Preferences stay in `shared_prefs/keyboard.xml`. User dictionaries
are excluded from backup; cloud/device-transfer rules also exclude app data.
Only validated, precompiled resources are extracted on-device. There is no runtime
maintenance/deployment or dictionary compiler invocation. Official plugin packages
are separately verified against the bundled catalog before installation.

A provider may reject a request with `403 / region_restricted`. XSIME shows the
provider error and preserves the source; service availability depends on the
configured provider and network.

## Build

Product builds and automated tests run through [Android CI](../../.github/workflows/android.yml).
For maintainer-requested local work, use JDK 21 and set `JAVA_HOME` and `ANDROID_HOME`. Gradle 9.7.1 and AGP 9.4.0 are
pinned. Install compile SDK 37.2, build tools 36.0.0, NDK 29.0.14206865 and CMake 3.22.1:

```sh
sdkmanager 'platforms;android-37.2' 'build-tools;36.0.0' 'ndk;29.0.14206865' 'cmake;3.22.1'
python3 scripts/prepare-official-plugins.py
cd platforms/android
python3 scripts/build-engine.py
./gradlew --no-daemon :core:test :app:assembleDebug :app:lintDebug
"$ANDROID_HOME/build-tools/36.0.0/zipalign" -c -P 16 -v 4 app/build/outputs/apk/debug/app-debug.apk
```

The Android-only builder reads the iOS dependency lock, three minimal mobile schemas and
licenses, plus the Android-owned nine-key resources in `resources/`. It never invokes iOS generation or writes iOS resources. Its `.native/`
cache, generated assets and ABI libraries are ignored. Optional
`--source-cache /path/to/Vendor/ios-build` exports the exact pinned Git commits and
checks the Boost archive checksum; it does not copy source modifications or builds.
Boost and the dictionaries are fetched over HTTPS with retries, and a download is
kept only when its SHA-256 matches the lock.
Both `arm64-v8a` and `x86_64` are built by default. Gradle fails if assets, native
inputs, receipts or library alignment do not match.

Output: `app/build/outputs/apk/debug/app-debug.apk`. The existing development key
is used; install with `adb -s "$RIMES_ANDROID_SERIAL" install -r ...` to preserve data.
Never uninstall or clear application data during an ordinary upgrade.

The APK includes third-party licenses in `assets/licenses/`. Dictionary sources
are pinned by URL and SHA-256 in `platforms/ios/dependencies.lock.json`; Wubi data
is LGPL-3.0 and Pinyin data Apache-2.0. librime and every linked dependency retain
their original license notices. The official Lucide icon subset is pinned and hash-verified; its complete ISC/MIT
notice is packaged too. No iOS executable code or Apple framework is linked.

## Checks and diagnostics

`core:test` covers Buffer boundaries, editor revocation, immutable snapshots,
keyboard geometry and gesture cancellation. App instrumentation exercises the
real JNI bridge, resources, rendering and delivery policies. The separate
`testhost` app verifies actual host text in native, private, password and WebView
fields; it is not included in the keyboard APK. The [workflow](../../.github/workflows/android.yml)
is the source for the complete automated command sequence.

From `platforms/android`, the host-side native contract runs with:

```sh
python3 scripts/test-linux-native.py
```

It requires x86_64 Linux and e2fsprogs, downloads a checksum-pinned AOSP runtime,
and exercises Android native libraries through Bionic. This does not replace
Android UI or physical-device testing.

For device diagnostics, build the instrumentation and test-host packages:

```sh
./gradlew :app:assembleDebugAndroidTest :testhost:assembleDebug :testhost:assembleDebugAndroidTest
```

Install the test APKs with `adb install -r`. Keep another enabled IME selected
while running [EngineInstrumentation](app/src/androidTest/java/org/scholay/rimes/android/EngineInstrumentation.java),
then force-stop the instrumented keyboard process before selecting XSIME for
[InputContractInstrumentation](testhost/src/androidTest/java/org/scholay/rimes/testhost/InputContractInstrumentation.java).
This isolates the test engine from the live keyboard service. Both runners accept
`-e mode <mode>`; the host runner includes layout, chord, touch, plugin, soak and
benchmark modes. Record the exact package, build and mode with each result.

Benchmarks report worker/JNI or host TextWatcher timings, not hardware touch-to-frame
latency. Use a consistent device, theme, orientation and sample count; engine
benchmarks use separate synthetic dictionaries. A short benchmark is not a soak
test. Preserve and restore the original default IME and rotation settings, and
record OEM secure-keyboard substitution or skipped password cases separately.
Keep screenshots and raw diagnostic output local or in CI artifacts.
