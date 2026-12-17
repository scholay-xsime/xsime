# MailCore

Portable C++17 mail core for the Linux and Windows Mailbox 「邮箱」 modules. The
macOS Swift implementation in `Sources/RimeBuffer/Mailbox/Mail/` is the behaviour
reference; this library follows it and adds sending.

| Piece | File | Notes |
| --- | --- | --- |
| IMAP parser and session | `imap.*` | literals, LOGIN, CAPABILITY, `ID` before SELECT (NetEase "Unsafe Login"), EXAMINE/SELECT, recent headers, `BODY.PEEK[]<0.N>`, `UID STORE \Seen`, LIST `\Sent`, SEARCH, APPEND |
| SMTP client | `smtp.*` | implicit TLS 465, EHLO, AUTH PLAIN/LOGIN, MAIL/RCPT/DATA with dot-stuffing |
| MIME decode | `mime.*` | RFC 2047/2231, multipart, base64/QP, GBK→GB18030, HTML→text, dates |
| MIME encode | `compose.*` | UTF-8 base64 body, RFC 2047 headers, Message-ID/Date, In-Reply-To/References, reply drafts |
| Provider presets | `providers.json` | IMAP+SMTP hosts, domains, MX suffixes; `sync-providers.py` writes `providers.generated.hpp` |
| Operations and cache | `mail_service.*`, `mail_store.*` | one short connection per operation; `accounts.json` + `cache/<UUID>.json` with the macOS field names |

Nothing here calls the operating system. Each platform supplies:

- a `Transport` (TLS socket with timeouts): OpenSSL on Linux, SChannel on Windows;
- a `SecretStore` for authorization codes: libsecret on Linux, Credential Manager on Windows;
- an `MxResolver` for hosted domains: `res_query` on Linux, `DnsQuery_W` on Windows;
- a charset converter: `adapters/charset_iconv.cpp` (POSIX) or `adapters/charset_win32.cpp`.

Authorization codes are passed in memory to the session and never written to the
cache files or logs. Mail content reaches Buffer only through the explicit
「加入 Buffer」 action in each platform's UI.

## Tests

```sh
python3 Shared/MailCore/sync-providers.py --check
g++ -std=c++17 -Wall -Wextra -Wpedantic -Werror -Iplatforms/windows/native/third_party \
  Shared/MailCore/*.cpp Shared/MailCore/adapters/charset_iconv.cpp Shared/MailCore/tests/mail_core_tests.cpp -o mail-core
./mail-core Shared/MailCore/fixtures/mail-samples.json
```

`fixtures/mail-samples.json` holds the cases from the Swift `mail-mime-smoke`
(`MailProbe.swift`) so every implementation can check the same samples. The test
also drives scripted IMAP and SMTP servers through a fake `Transport`. CI runs it on
Ubuntu and macOS (`ci.yml`), in the Linux CMake build, and in the Windows build.

To change a provider, edit `providers.json` and run `sync-providers.py`.
