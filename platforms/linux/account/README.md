# Account and 犀术AI (Linux)

**设置 → 账号** signs in through the system browser and shows the account, the membership, the allowance of 犀术AI, the switch 帮助改进犀术AI, signing out, deleting conversations and deleting the account. The rules and the words are those of [`Shared/ServiceCore`](../../../Shared/ServiceCore/README.md); this folder connects them to the desktop.

## One process holds the account

`rimes-account` alone opens the keyring and the network. The settings window, the Buffer and Mailbox ask it over a socket (`account_client.hpp`), and start it when it is not there. It ends by itself after a while without questions, with the session, and when an update has replaced it. The input method never asks it while someone types.

- The socket is a file in a folder that only this user can enter, in `$XDG_RUNTIME_DIR` or else in the data folder. A program in a sandbox or a container does not find it, and nobody else can take its place. A lock beside it keeps the process single. It knows only the calls that our programs make.
- The sign-in is in the Secret Service (GNOME Keyring, KWallet and others) and nowhere else. Without one, or when it stays locked, the page says so and offers 重试. There is no file to fall back to.
- The browser hands `xsime://sign-in` to `org.scholay.rimes.sign-in.desktop`, which passes the address on to the process that waits for it. An address nobody waits for is refused, starts nothing and changes no page, and no address is written to a log.
- Signing in makes 犀术AI one of the AI services under 连接器 → AI 模型. It is in use at once if the user chose no other one and there is no ChatGPT sign-in: then the text plug-ins and 词库学习 ask it, too, also those that are installed later. A file that cannot be read is no proof that there is none.
- What was in use before is kept beside the settings (`before-built-in-ai.json`) and is in use again after signing out.
- 意识流输入 does not use 犀术AI. It asks the Provider of the user's own, or says that there is none.

## Dependencies

libsecret, OpenSSL 3 and libcurl, which the package already needs for 邮箱, and `update-desktop-database` (desktop-file-utils) for the `xsime://` address.

## Tests

Nothing here talks to the real service. `tests/stand_in_site.py` is a stand-in on the loopback address, and each test that signs in has a GNOME Keyring of its own.

| Test | What it covers |
|---|---|
| `account_test.py` (`account-SignedOut`, `-SignedIn`, `-BuiltInAI`, `-Keyring`, `-NoKeyring`) | the process and the programs that ask it: cancelled, wrong answer, a second process that answers, two at once, a killed one, a foreign socket, a new computer, what comes back after signing out, offline, locked keyring, ended sign-in, used-up allowance, no membership |
| `account_window_test.py` (`account-window`) | the page by mouse, with a stand-in for the browser and the installed desktop entry |
| `account_buffer_test.py` (in `ime/tests/e2e/e2e.sh`) | 犀术AI in the real Buffer window over live Fcitx5, and ordinary typing in every state |
| `installed_account.py` (in `ime/tests/deb_lifecycle.sh`) | the installed program starts and answers |

Against the practice service of ServiceCore (its README, Tests), which is the service's own code on this computer:

```bash
XSIME_E2E_URL=http://127.0.0.1:8792 python3 platforms/linux/account/tests/account_test.py BUILD/…/rimes-account BUILD/…/rimes-account-probe Practice
```
