# ServiceCore

Signing in to xsime.com, 犀术AI, the user's own devices, texts between them, and settings
sync, for Android, Windows and Linux: one C++17 library. The Swift code of the Apple apps in
`Shared/Sources/RimesCore` is the behaviour reference, `docs/protocols/` the wire format. There
is no user interface here. This page is for whoever builds one.

| Layer | Files |
| --- | --- |
| Encodings, identity, pairing, envelopes, sync objects | `bytes`, `text`, `url`, `device_identity`, `device_pairing`, `device_envelope`, `settings_sync` |
| The site: account, AI, the devices' routes | `service_client`, `service_ai`, `site_cloud` |
| One sign-in shared by several processes | `service_account`, `file_lock`, `machine_store` |
| This device's part: queue, stream, receipts, sync, storage | `device_link`, `device_link_sync`, `device_storage`, `private_file` |
| What a page needs | `service_account_model`, `service_text`, `device_link_text`, `qr_code` |
| **All of it together: start here** | **`user_service`**, and `service_bridge` for a page in another language |
| Systems | `adapters/` |

## Put it in a program

CMake: `add_subdirectory(Shared/ServiceCore)`, then link `XsimeServicePlatform` (Linux, Windows)
or `XsimeServiceJni` (Android, `libxsime_service.so`).

```cpp
namespace service = xsime::service;
const auto folder = /* the user's own, not synced: ~/.local/share/…/service, %LOCALAPPDATA%\…\Service */;
const auto machine = service::platform::MachineId();
const auto secrets = service::platform::MakeSecretStore(folder / "secrets");

service::UserServiceParts parts;
parts.transport = service::platform::MakeTransport();
parts.secrets = std::make_shared<service::MachineBoundStore>(secrets, machine);
parts.device_secrets = service::platform::MakeDeviceSecretStore(secrets);
parts.folder = folder;
parts.machine = machine;
parts.platform = service::Platform::Linux;
parts.device_name = /* the computer's name */;
parts.inbox = /* DeviceTextInbox */;
parts.settings = /* SyncedSettingsSource */;
service::UserService user(std::move(parts));
user.Observe([] { /* hand on to the thread that draws */ });
if (user.WasUsed()) user.Start();
```

- **`DeviceTextInbox::Receive`** gets each text. It has to be on disk before `Accepted` is
  returned, and a text whose `id` is there already is `Accepted` again. A text waits for the
  user's confirmation like everything else in the Buffer. Never log it.
- **`SyncedSettingsSource::Values`** returns every setting of `synced_settings::Names()` that this
  app *has*, with `Standard` for one the user never chose. A setting that is missing is taken for
  one the app does not have, and is never applied. `Apply` takes over all it is given or throws.
- Call `devices().SettingsChanged()` after the user changed one of them, and
  `devices().InboxHasRoom()` after `Later` was returned for want of room.

## The server address (服务器地址)

The official service is the default. A user who runs a server of their own sets its address on
the account page; the rule for what may be typed is `docs/protocols/service-address.md`, the
same on every platform (`service_address.hpp`, held to `vectors/service-address-v1.json`).

- Leave `parts.address` unset. The core then keeps the user's choice in `folder` and reads it at
  the next start. Set it only for a test's practice service, which wins over the choice.
- The page shows `page().state().address` with `service_text::ServerValue`, and changes it with
  `page().UseServer(text)`: an empty text is the official service. It signs out first, at the
  service the user was signed in at, and this device stops being one of that account's. It may
  block like a sign-out; when it returns false, `state().error` says why (`address_needs_https` where the platform's `plain_http` takes less than the rule, `invalid_address` is
  worded as `service_text::ServerInvalid`) and the address is as it was.
- Ask first while someone is signed in: `service_text::ServerChangeWarning`.
- `page().IsOfficial()` is false on a server of the user's own. There `page().Membership()` is
  always nothing, so no membership is shown or asked for, and the card that invites to sign in
  says `service_text::OwnServerPitch` and `service_text::SignedOutNote(chinese, address)` in
  place of the sentences about 犀术AI and members. What the account may do still comes from the
  server's answer alone.
- Nor is there 犀术AI there: the server is not asked for it, `state().ai`, `ai_allowance` and
  `ai_model` stay empty and `state().Improvement()` is nothing, whatever the server answers. A
  page that draws from these needs no check of its own.
- Plain HTTP is taken only for this machine and the user's own network, so a browser that is
  handed the sign-in page must not refuse `http://` outright.

## Rules

1. **Nothing on the thread that draws or types.** Every call may wait for the network. Only
   these return at once: `state()`, `State()`, `Observe`, `Stop`, `SettingsChanged`, `ClearError`,
   `SignInPage::Answer`, `Cancel` and `Close`. Calls may run at the same time from any threads.
2. **The observer runs on a thread of its own**, without a lock. Several changes may come as one
   call. Hand it on, then read both states on the thread that draws.
3. **One `UserService` in a program, and only one process calls `Start`.** The service takes one
   connection from each sign-in. Other processes may use everything else: they share the folder
   and the secrets and take turns by locks on files.
4. **`Start` at the start of a program only when `WasUsed()`**, so that whoever never signed in
   causes no traffic and sees no question of a keyring. The pages start it by themselves.
5. **`Close` ends whatever is under way and waits for it**, also for calls of other threads, which
   end with an error. What was not finished is on disk and goes on next time. `Close` a `SignInPage`
   first: the call that signs in waits for it. Never close from the observer or from `progress`.
6. **Never log** a text, the pairing code, an address that `Answer` gets, or a token.
7. Sending is for what the user chose to send, never by itself.

## Account page

`user.ShowAccount()` when it comes into view, then draw from `user.page()` (`ServiceAccountModel`).

| State | Show |
| --- | --- |
| `!loaded` | nothing yet: whether anybody is signed in is not known |
| `!loaded` with an `error` | the error, and the button 登录: the store for secrets does not open now |
| `SignedOut` | the button 登录, and `SignedOutNote` under it |
| `SigningIn` | 取消, which calls `SignInPage::Cancel`: a browser does not say when it is closed |
| `SignedIn` | `credentials->DisplayName()`, `MembershipValidity`, `MembershipAiBenefit`, the allowance |
| `busy` | the buttons disabled |
| `error` | `service_text::Message`, then `ClearError()` |
| `ai_checked`, `ai_allowance` | nothing until `ai_checked`; then for each window `AllowanceTitle`, `AllowanceCount`, `AllowanceReset`; `AllowanceNote` once; `NoAllowance` when there are none; `ModelNotice(built_in_ai::ModelNotice(ai_model))` |
| `Improvement()` | the switch `ImproveName` with `ImproveNote`; no value: no switch |

**Signing in.** `page().SignIn([&](const std::string& url) { return sign_in_page.Open(url); })`
opens the system's browser and waits. The site answers on `xsime://sign-in?…`: register the
scheme for this user, and have the new process pass the address on to the running one, which
calls `sign_in_page.Answer(address)`. Only this sign-in's own answer ends the wait,
whether the user agreed or declined there. For any other address, which every web page can open,
`Answer` returns false and the sign-in goes on: show nothing then.
Windows adds a slash (`xsime://sign-in/?…`), which is accepted.

**Deleting the account.** Ask with `DeleteConsequences`. With `credentials->HasPassword()` ask for the
password and call `DeleteAccount`. Without one show `DeleteOnSiteSteps`, open `AccountPage()`, and
call `ConfirmDeletedOnSite()` when the user says it is done; `StillThere` when it returns false.

**Conversations.** `DeleteConversations` is the button, `DeleteConversationsQuestion` the question;
then `ForgetConversations()`, and `ConversationsDeleted`.

Membership is given by the owner of XSIME. No page may sound as if it could be bought.

## 犀术AI

`user.account().AskAi(question, progress, cancel)` returns the whole answer; `progress` gets the
answer and the thinking so far. On `ServiceError` show `account().Explain(error, chinese)`, which
also words the refusal of the safety review and names the time a used-up period starts again. On
`SystemError`, as while a keyring is locked, show `Message(account().Trouble(error), chinese)`. On
any failure take what `progress` showed off the screen. The label `AiGenerated` stays beside every
answer.

## Page 我的设备

`user.ShowDevices()` when it comes into view, then draw from `user.devices().State()`.

- Signed out: `SignInFirst`. Without `can_send`: `MembersOnly`, and nothing more. Receiving,
  pairing and reading synced settings need no membership.
- `devices` with `Status`; `unpaired` are in the account and not trusted. Before `Remove` ask with
  `Removal`. `problem`: `Problem`.

**Pairing.** The computer shows a code, the phone scans it, the computer is asked.

| `pairing.kind` | On the computer | On the phone |
| --- | --- | --- |
| `Idle` | `PairingSteps`, a button for `ShowCode()` | a button for the camera, then `Scan(text)` |
| `Showing` | `MakeQrCode(code)` until `until` | |
| `Asking` | `PairingQuestion` and `PairingConsequences`; `AllowPairing()` or `DeclinePairing()` | |
| `Confirming` | 等待手机确认 | |
| `Waiting` | | wait for the computer; `ClosePairing()` gives up |
| `Paired`, `Failed` | the `name`, or `Pairing(failure)` | the same |

Call `ClosePairing()` when the page goes while it is `Showing` or `Asking`: a code that is not on
the screen is void. 允许 must not be the button that Return presses.

`MakeQrCode` gives the modules and draws nothing. Draw them black on white with four modules of white
all round, whatever the theme, and each as a whole number of pixels.

**Texts.** `Send(text, device, title)` for one of `State().Recipients()`. It throws
`DeviceSendError`, worded by `Sending`, only for what cannot be sent at all. After that the text is
on its way, now or when the network is back, and `transfers` says how far, worded by `Transfer`.
`Protection` says how texts are protected.

**Settings sync.** `SyncNote` beside the switch, `SyncExplanation` and `synced_settings::Groups()`
before it is turned on, `Sync(state.sync, !state.Recipients().empty(), …)` while it is. The button for
`ResetSync()` belongs to `WaitingForKey`, `RolledBack` and `Unreadable` alone; ask with
`ResetConsequences` first, and with `ClearConsequences` before `ClearSync()`.

The sentences in `service_text` and `device_link_text` are those of the Apple apps, word for word.
Change them in both places or not at all.

## Android

`adapters/android/java/org/scholay/xsime/service/` is plain Java for API 26 and later without
dependencies. Add the folder to the app's sources, `XsimeServiceJni` to its native build, and
`adapters/android/consumer-rules.pro` to its rules.

```java
File folder = new File(context.getNoBackupFilesDir(), "service");
System.loadLibrary("xsime_service");
ServiceCore core = new ServiceCore(folder.getPath(), Build.MODEL, null, new UrlHttpClient(),
        new KeystoreSecrets(new File(folder, "secrets")), host);
```

`core.call(name, json)` returns `{"result": …}` or `{"error": {"kind", "code", "message"}}`.
`message` is ready to show, in Chinese unless `"chinese": false` is among the arguments. One object
in the main process; the rules above hold, and so do the pages. `Host.openPage` opens a custom tab,
and the activity for `xsime://sign-in` calls `answer`.

| Call | Arguments | Result |
| --- | --- | --- |
| `state` | | `account` and `devices`, with every sentence for them; at once |
| `words` | | the sentences that never change; at once |
| `showAccount`, `showDevices`, `load`, `refreshAccount` | | |
| `signIn` | | whether somebody is signed in; waits for `answer` or `cancelSignIn` |
| `answer` | `address` | whether a sign-in waited for it; at once |
| `cancelSignIn`, `clearError` | | at once |
| `signOut`, `confirmDeletedOnSite`, `forgetConversations` | | |
| `useServer` | `address` (left out or empty: the official service) | whether that is the address now; if not, see `account.error` |
| `deleteAccount` / `setImprovement` | `password` / `on` | whether it was done; if not, see `account.error` |
| `ask` | `source`, `instruction`, `chat`, `thinking` (`off`, `minimal`, `low`, `medium`, `high`, `auto`) | the answer; takes a `Progress` and a `Cancellation` |
| `wasUsed`, `start`, `stop`, `look`, `refresh` | | |
| `rename` / `remove` | `name` / `device` | |
| `showCode`, `allowPairing`, `declinePairing`, `closePairing` | | |
| `scan` | `text` | |
| `send` | `text`, `device`, `title` | the transfer |
| `inboxHasRoom`, `resetSync`, `clearSync`, `syncNow` | | |
| `settingsChanged` | | at once |
| `setSync` | `on` | |

In `state`, `devices.sync.problemKind` names what a sync that `failed` failed of: `rolledBack`,
`needsUpdate`, `unreadable`, `couldNotApply`, `membership`, `storage` or `service`. `needsReset` is true
for the two that only a reset puts right; `waitingForKey` is the third state with that button.
`devices.problemKind` names what is wrong with this device: `clock`, `clockBehind`, `storage`,
`newerData` or `service`. Both are null while nothing is.

## Where things are kept

| | Sign-in and device keys | Bound to the machine by |
| --- | --- | --- |
| Linux | Secret Service (GNOME Keyring, KWallet) | `/etc/machine-id` |
| Windows | files encrypted for the user by the system (DPAPI) | `MachineGuid` |
| Android | files encrypted with a key in the Android Keystore | the key, which cannot leave the phone |

On Windows it is not the Credential Manager: an item there holds at most 2,560 bytes, and the
device keys are longer. DPAPI is what protects its items too. Everything else is in `folder`: the
queue, the record of what has arrived, and what sync knows, encrypted where it is private. A home
folder that is copied to another machine does not become a second copy of the same device.

A store answers one of three ways, and a new one has to as well: the item; nothing, also for one that
can never be opened again (it is damaged, or its key stayed on another machine), which is left where
it is until something new replaces it; or an error, when it cannot tell now, as while a keyring is
locked. Taking an error for nothing would sign the user out and give up the keys of the device.

A keyring that is locked asks the user for its password. When the user closes that question it does
not come back by itself for half an hour, but it does for what the user does: opening a page
(`ShowAccount`, `ShowDevices`), signing in or out, pairing, sending a text and so on. A question of
犀术AI does not count, because a plug-in may ask while the user types. A store that asks for a password
throws `StoreLockedError` when it does not get one, and takes `AskAgain` as the user's own wish.

A new sign-in takes the place of one that does not open. It carries a note of that until the keys of
the device have been looked at, also over a restart. If the system refuses to decrypt them as well,
they are given up, and the computer is a new device to the others. `SealedError` says exactly that and
nothing else: a store throws it for an item that is there, whole and made on this machine. Keys that
cannot be read for any other reason stay, and are looked at again.

## Encryption

`crypto.hpp` is the one interface: Ed25519, X25519, ChaCha20-Poly1305, HKDF and HMAC with SHA-256,
always from a library. Linux has OpenSSL 3. Windows 10 and Android before 13 lack Ed25519, so
Windows and Android take libsodium 1.0.23. CMake fetches its official source archive, refuses one
with another checksum (`libsodium/libsodium.lock.json`) and links it in: there is no file more to
ship. Without a network, `-DFETCHCONTENT_SOURCE_DIR_XSIME_LIBSODIUM=<unpacked archive>` names a copy.

With `-DXSIME_SERVICE_LIBSODIUM=ON` Linux takes it too. The tests then hold the two libraries
against each other.

## Not in here

- Typing from the phone straight into the computer. It will be one more kind of message: the next
  number in `DeviceMessage::Kind`. A device that does not know a kind answers that it needs an
  update, which `Transfer` words.
- Sending to other people's accounts; the provider list and conversations of the Apple apps; the
  hand-over to the watch.

## Tests

```sh
cmake -S Shared/ServiceCore -B build -DXSIME_SERVICE_JNI=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure --parallel 8
Shared/ServiceCore/tests/android/jvm.sh build          # the same suites from Java
```

The suites follow the Swift tests of the same names. The `platform` suite wants a Secret Service
of its own (`XSIME_TEST_SECRET_SERVICE=1` inside `dbus-run-session`, see
`.github/workflows/service-core.yml`), `center` a practice service: the Center's
`node rssd/local-site/serve.cjs --client xsime=xsime://sign-in --port 18850`, with
`XSIME_E2E_URL=http://127.0.0.1:18850`. A slow machine takes `XSIME_TEST_PATIENCE=4`.
The same suite holds a server of the user's own to the rules: `server/` of this repository,
started with `XSIME_PRACTICE=on`, and `XSIME_E2E_OWN=1` beside the address (see `server/README.md`).
`tests/android/device.sh` packs the suites into an app and runs them on an Android device.

`xsime-service-device` is one device on the command line, for a practice service on the same
machine only. `tools/swift_device.swift` is the same over RimesCore, and `tools/java_device.py`
over `ServiceCore.java`:

```sh
python3 Shared/ServiceCore/tools/two_devices.py http://127.0.0.1:18850 <computer> <phone>
```

makes two of them sign in, pair, exchange texts both ways, sync settings, and go through a removal.
