# Account, 犀术AI and 我的设备 (Linux)

**设置 → 账号** signs in through the system browser and shows the account, the membership, the allowance of 犀术AI, the switch 帮助改进犀术AI, signing out, deleting conversations and deleting the account. The rules and the words are those of [`Shared/ServiceCore`](../../../Shared/ServiceCore/README.md); this folder connects them to the desktop.

## One process holds the account

`rimes-account` alone opens the keyring and the network. The settings window, the Buffer and Mailbox ask it over a socket (`account_client.hpp`), and start it when it is not there. It ends by itself after a while without questions unless this computer is a device of the account, with the session, and when an update has replaced it. The input method never asks it while someone types.

- The socket is a file in a folder that only this user can enter, in `$XDG_RUNTIME_DIR` or else in the data folder. A program in a sandbox or a container does not find it, and nobody else can take its place. A lock beside it keeps the process single. It knows only the calls that our programs make.
- The sign-in is in the Secret Service (GNOME Keyring, KWallet and others) and nowhere else. Without one, or when it stays locked, the page says so and offers 重试. There is no file to fall back to.
- The browser hands `xsime://sign-in` to `org.scholay.rimes.sign-in.desktop`, which passes the address on to the process that waits for it. An address nobody waits for is refused, starts nothing and changes no page, and no address is written to a log.
- Signing in makes 犀术AI one of the AI services under 连接器 → AI 模型. It is in use at once if the user chose no other one and there is no ChatGPT sign-in: then the text plug-ins and 词库学习 ask it, too, also those that are installed later. A file that cannot be read is no proof that there is none.
- What was in use before is kept beside the settings (`before-built-in-ai.json`) and is in use again after signing out.
- 意识流输入 does not use 犀术AI. It asks the Provider of the user's own, or says that there is none.

## 我的设备 and 设置同步

Both are for the devices of one account, and for members. What they are allowed to do and say is in ServiceCore; nothing is encrypted, paired or merged here.

- **Pairing.** The page shows a QR code (made by ServiceCore, black on white in every theme) for five minutes. The code is void as soon as it cannot be seen: the page is left, or the window is closed, minimised or on another workspace. Wayland does not tell a window so; there it is noticed, within three seconds, by the window not being drawn any more. 允许 cannot be pressed until the question was on the screen for a second, and Return is never an answer to it.
- **Sending.** `phone_sending.cpp` is the one button 发送到手机 in the Buffer, Mailbox and Capsule. It appears when a phone is paired, also in a window that is open already, and sends what the user points at: one phone gets it at once, of several one is picked. Passwords are never offered, and a text is not offered to the device it came from. A text of an AI says so on the phone, too.
- **Receiving.** A text goes into Mailbox and is announced (`device_inbox.cpp`). It is never typed, copied or put into the Buffer by itself. The service forgets it after it is safely stored here; one that comes twice is stored once. When fifty wait to be looked at, or 收件 is off, the next one stays at the service, and 我的设备 says so in one line; one that was read or archived does not count.
- **Settings.** `device_settings.cpp` gives ServiceCore the settings that all platforms share and writes what comes back into `preferences.json`, with every other setting untouched. A change in the settings window is noticed by itself, and what the user changes while a sync is under way is not written over.
- **Without a window.** Fcitx5 starts `rimes-account` when it starts itself, if this computer has been a device of an account, and does not look at it again. Whoever never signs in has no such process.

## Dependencies

libsecret, OpenSSL 3 and libcurl, which the package already needs for 邮箱, and `update-desktop-database` (desktop-file-utils) for the `xsime://` address.

## Tests

Nothing here talks to the real service. `tests/stand_in_site.py` is a stand-in on the loopback address, and each test that signs in has a GNOME Keyring of its own.

| Test | What it covers |
|---|---|
| `account_test.py` (`account-SignedOut`, `-SignedIn`, `-BuiltInAI`, `-Keyring`, `-NoKeyring`) | the process and the programs that ask it: cancelled, wrong answer, a second process that answers, two at once, a killed one, a foreign socket, a new computer, what comes back after signing out, offline, locked keyring, ended sign-in, used-up allowance, no membership |
| `devices_test.py` (`devices-Alone`, `-Pairing`, `-Texts`, `-Settings`) | this computer and a phone, `xsime-service-device`, another client of ServiceCore: not signed in, no member, no device, a code that is refused, expired or used twice, a phone that is off, a device removed while a text is on its way, the same text twice, settings changed on both sides, locked keyring; and the drawn QR code, read back |
| `device_parts_tests.cpp` (`device-parts`) | the Mailbox entry and the shared settings by themselves |
| `devices_window_test.py` (`devices-window`) | both pages by mouse; the phone reads the code from the screen |
| `devices_desktop_test.py` (in `ime/tests/e2e/e2e.sh`) | texts each way through the real Buffer, Mailbox and Capsule over live Fcitx5, also after a restart and offline |
| `account_window_test.py` (`account-window`) | the page by mouse, with a stand-in for the browser and the installed desktop entry |
| `account_buffer_test.py` (in `ime/tests/e2e/e2e.sh`) | 犀术AI in the real Buffer window over live Fcitx5, and ordinary typing in every state |
| `installed_account.py` (in `ime/tests/deb_lifecycle.sh`) | the installed program starts and answers |

Against the practice service of ServiceCore (its README, Tests), which is the service's own code on this computer:

```bash
XSIME_E2E_URL=http://127.0.0.1:8792 python3 platforms/linux/account/tests/account_test.py BUILD/…/rimes-account BUILD/…/rimes-account-probe Practice
XSIME_E2E_URL=http://127.0.0.1:8792 python3 platforms/linux/account/tests/devices_test.py BUILD/…/rimes-account BUILD/…/rimes-account-probe BUILD/…/xsime-service-device BUILD/…/rimes-clock-shift Practice
```
