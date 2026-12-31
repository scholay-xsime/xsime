#pragma once
// The one-time check that makes two devices trust each other: docs/protocols/pairing.md.
#include "clock.hpp"
#include "device_identity.hpp"
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace xsime::service {

/// The one-time code a computer shows and a phone scans.
class PairingCode {
  public:
    static constexpr std::size_t kSecretLength = 32;
    static constexpr std::string_view kPrefix = "XSIME-PAIR:";
    static constexpr double kLifetime = 300;

    explicit PairingCode(DeviceId computer) : PairingCode(std::move(computer), TheCrypto().Random(kSecretLength)) {}
    PairingCode(DeviceId computer, Bytes secret) : secret_(std::move(secret)), computer_(std::move(computer)) {}
    static PairingCode Scanned(std::string_view text);

    /// What the picture holds. Never to be logged: whoever has it can ask to be paired.
    std::string text() const;
    const DeviceId& computer() const { return computer_; }
    Bytes Session() const;
    Bytes MacKey() const;

    friend bool operator==(const PairingCode& a, const PairingCode& b) { return a.computer_ == b.computer_ && Crypto::Equal(a.secret_, b.secret_); }

  private:
    Bytes secret_;
    DeviceId computer_;
};

/// One pairing message, in the single layout all three kinds share.
class PairingMessage {
  public:
    enum class Kind : std::uint8_t { Request = 1, Accept, Decline };
    enum class Reason : std::uint8_t {
        None = 0,
        Declined = 1,
        ClocksDiffer,
        Removed,
        /// Two devices came with one code. Also said to one that had been allowed.
        CodeSeen,
    };
    static constexpr std::size_t kMaximumLength = 1024;

    static bool Matches(std::string_view data) { return data.substr(0, 3) == "XSP"; }

    /// Reads the layout only. Nothing in it may be believed before `Verified`.
    explicit PairingMessage(Bytes received);
    /// Signs and authenticates a message.
    static PairingMessage Make(Kind kind, Reason reason, const PairingCode& code, const DeviceIdentity& from, const DeviceRecord& record, const DeviceId& to,
                               const std::optional<Bytes>& answering, WallTime now);

    Kind kind() const { return kind_; }
    /// `None` unless it declines.
    Reason reason() const { return reason_; }
    const Bytes& session() const { return session_; }
    const DeviceId& from() const { return *from_; }
    const DeviceId& to() const { return *to_; }
    std::uint64_t sent_at() const { return sent_at_; }
    const Bytes& previous() const { return previous_; }
    const Bytes& bytes() const { return bytes_; }

    /// The checks both sides make after the addresses: the code was seen by the sender,
    /// the record is the sender's own, and the sender holds the record's signing key.
    DeviceRecord Verified(const PairingCode& code) const;

  private:
    Bytes bytes_;
    Kind kind_ = Kind::Request;
    Reason reason_ = Reason::None;
    Bytes session_;
    std::optional<DeviceId> from_, to_;
    std::uint64_t sent_at_ = 0;
    Bytes previous_, record_, signed_, signature_, mac_;
};

/// The computer's side of one pairing: from showing a code until that code's five
/// minutes are over. Pure state; sending, storing and asking the user are the caller's.
class PairingHost {
  public:
    /// What one request was answered with. The same request gets the same answer.
    struct Answered {
        DeviceId device;
        Bytes request, answer;
        friend bool operator==(const Answered& a, const Answered& b) { return a.device == b.device && a.request == b.request && a.answer == b.answer; }
    };

    struct Event {
        enum class Kind {
            /// Not for this pairing or not valid: `fault`. The code stays usable.
            Ignored,
            /// The first valid request: `name` and `platform`. The code is used up; ask the user.
            Ask,
            /// Send `answer` to `device` without asking the user: the same one as before,
            /// or a refusal for the reason in `refused`.
            Answer,
            /// A second device used the same code. Nobody can tell which one is the user's,
            /// so neither is trusted: take back `device` if it was allowed, then tell both.
            Conflict,
        };
        Kind kind;
        Fault fault = Fault::Malformed;
        std::string name = {};
        Platform platform = Platform::Linux;
        std::optional<DeviceId> device = {};
        Bytes answer = {};
        PairingMessage::Reason refused = PairingMessage::Reason::None;
        std::vector<Answered> refusals = {};
    };

    PairingHost(DeviceIdentity identity, DeviceRecord record, std::optional<PairingCode> code = std::nullopt, Instant started = ContinuousClock::now());

    const PairingCode& code() const { return code_; }
    bool IsExpired(Instant at = ContinuousClock::now()) const { return at >= deadline_; }
    /// Whether the code may still be on screen.
    bool IsOpen() const { return state_ == State::Open; }

    /// Takes one message from the relay. `stored` is this device's record of an already
    /// paired device, and `removed` the devices that may not come back.
    Event Receive(const Bytes& data, const RecordLookup& stored, const std::set<DeviceId>& removed, WallTime now, Instant at = ContinuousClock::now());
    /// The user allowed it: store the record first, then send the answer.
    std::pair<DeviceRecord, Bytes> Allow(WallTime now);
    /// Says no to the device that asked. One that was allowed is told that this is taken back.
    std::pair<DeviceId, Bytes> Decline(PairingMessage::Reason reason, WallTime now);
    /// The device that was allowed with this code, if one was.
    std::optional<DeviceId> Allowed() const;

  private:
    enum class State { Open, Asked, Allowed, Refused, Seen };
    Answered Refusal(PairingMessage::Reason reason, const DeviceId& device, const Bytes& request, WallTime now) const;
    Event RefuseAll(const std::vector<std::pair<DeviceId, Bytes>>& asked, std::optional<DeviceId> allowed, WallTime now);

    DeviceIdentity identity_;
    DeviceRecord record_;
    PairingCode code_;
    Instant deadline_;
    State state_ = State::Open;
    /// Asked: who, and with what.
    std::optional<DeviceRecord> asker_;
    Bytes request_;
    /// Allowed and Refused: one. Seen: all who came.
    std::vector<Answered> answered_;
};

/// The phone's side: one scan, one request, one answer.
class PairingGuest {
  public:
    struct Event {
        enum class Kind { Ignored, Accepted, Declined };
        Kind kind;
        Fault fault = Fault::Malformed;
        std::optional<DeviceRecord> record = {};
        PairingMessage::Reason reason = PairingMessage::Reason::None;
    };

    PairingGuest(std::string_view scanned, const DeviceIdentity& identity, const DeviceRecord& record, WallTime now, Instant started = ContinuousClock::now());
    /// For the test vectors: answers to a request made elsewhere.
    PairingGuest(PairingCode code, Bytes request, DeviceId me, Instant started = ContinuousClock::now());

    const PairingCode& code() const { return code_; }
    /// Send these bytes; when in doubt, send the same bytes again.
    const Bytes& request() const { return request_; }
    bool IsExpired(Instant at = ContinuousClock::now()) const { return at >= deadline_; }
    /// The same, once the computer has said yes: for as long again it may take that back.
    PairingGuest Accepted(Instant at = ContinuousClock::now()) const;
    Event Receive(const Bytes& data, const RecordLookup& stored, Instant at = ContinuousClock::now()) const;

  private:
    PairingCode code_;
    DeviceId me_;
    Bytes request_;
    Instant deadline_;
};

} // namespace xsime::service
