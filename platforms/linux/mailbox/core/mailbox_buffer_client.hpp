#pragma once
#include "mailbox_store.hpp"
namespace rimes::mailbox {
// An explicit receipt command carries identities only. Fcitx loads the trusted
// source and checks its revision again; no renderer-supplied body is accepted.
std::string ReceiveInBuffer(const Json& thread, const std::string& message,
                            const std::function<bool()>& current);
// 邮箱: names a cached message by account and IMAP UID; `text` only yields the
// revision hash the host checks against its own read of the mail cache.
std::string ReceiveMailInBuffer(const std::string& account_id, std::uint32_t uid,
                                const std::string& text, const std::function<bool()>& current);
// The text that waits in the Buffer right now, as its own window shows it; empty when there is none.
// Throws with the reason when the Buffer cannot be asked or the input is a protected one.
std::string BufferText(const std::function<bool()>& current);
}
