#pragma once
#include <exception>
#include <string_view>

namespace xsime::service {

/// Why a device message, code or synced object was refused. The names are the
/// ones the protocol documents and test vectors use. They carry no content, keys
/// or identifiers.
enum class Fault {
    Malformed,
    UnsupportedVersion,
    BadSignature,
    BadKey,
    BadContent,
    Undecryptable,
    // Envelopes
    NotForMe,
    UnknownSender,
    FromFuture,
    Expired,
    Replayed,
    UnsupportedContent,
    // Pairing
    WrongSession,
    WrongDevice,
    BadMac,
    BadRecord,
    // Settings sync
    UnknownKey,
    RolledBack,
    Inconsistent,
};

constexpr const char* Name(Fault fault) {
    switch (fault) {
    case Fault::Malformed: return "malformed";
    case Fault::UnsupportedVersion: return "unsupported_version";
    case Fault::BadSignature: return "bad_signature";
    case Fault::BadKey: return "bad_key";
    case Fault::BadContent: return "bad_content";
    case Fault::Undecryptable: return "undecryptable";
    case Fault::NotForMe: return "not_for_me";
    case Fault::UnknownSender: return "unknown_sender";
    case Fault::FromFuture: return "from_future";
    case Fault::Expired: return "expired";
    case Fault::Replayed: return "replayed";
    case Fault::UnsupportedContent: return "unsupported_content";
    case Fault::WrongSession: return "wrong_session";
    case Fault::WrongDevice: return "wrong_device";
    case Fault::BadMac: return "bad_mac";
    case Fault::BadRecord: return "bad_record";
    case Fault::UnknownKey: return "unknown_key";
    case Fault::RolledBack: return "rolled_back";
    case Fault::Inconsistent: return "inconsistent";
    }
    return "";
}

class ProtocolError : public std::exception {
  public:
    explicit ProtocolError(Fault fault) : fault_(fault) {}
    Fault fault() const { return fault_; }
    const char* what() const noexcept override { return Name(fault_); }

  private:
    Fault fault_;
};

} // namespace xsime::service
