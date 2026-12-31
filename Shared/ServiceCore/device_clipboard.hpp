#pragma once
// A phone asks one of its computers for the clipboard's text, once, when the user taps for it:
// docs/architecture/clipboard-fetch.md. Follows `DeviceClipboard.swift` in RimesCore.
#include "bytes.hpp"
#include "device_cloud.hpp"
#include <cstdint>
#include <exception>
#include <optional>
#include <string>
#include <vector>

namespace xsime::service {

/// One text of a computer's clipboard. Never to be logged, and kept nowhere by this library.
struct DeviceClipboardItem {
    std::string text;
    /// When it was copied, in seconds since 1970. 0 when nobody knows.
    std::uint64_t copied_at = 0;
    friend bool operator==(const DeviceClipboardItem& a, const DeviceClipboardItem& b) { return a.text == b.text && a.copied_at == b.copied_at; }
};

/// Why a computer gives nothing. The numbers are those on the wire.
enum class DeviceClipboardRefusal : std::uint8_t {
    /// The switch on that computer is off.
    Off = 1,
    /// The one asked is no computer, or the one asking is no phone.
    NotPaired = 2,
    /// The same phone asked less than two seconds ago.
    Busy = 3,
    /// The request was not made just now, or may have been here before.
    Stale = 4,
    /// The clipboard cannot be read now: the screen is locked, or the system does not let it.
    Unavailable = 5,
    /// A reason a newer version gives.
    Other = 255,
};

/// What a computer answers: texts, or one reason and no text.
struct DeviceClipboardAnswer {
    /// The number of the envelope that asked.
    Bytes request;
    std::optional<DeviceClipboardRefusal> refusal = {};
    std::vector<DeviceClipboardItem> items = {};
    friend bool operator==(const DeviceClipboardAnswer& a, const DeviceClipboardAnswer& b) {
        return a.request == b.request && a.refusal == b.refusal && a.items == b.items;
    }
};

namespace device_clipboard {
inline constexpr std::size_t kMaximumItems = 10;
inline constexpr std::size_t kMaximumTextBytes = 65'536;
/// The largest content of an answer, filled up: as many whole blocks as an envelope holds.
inline constexpr std::size_t kMaximumContentBytes = 66'304;
/// How old a request may be, by the computer's clock, and how long the service keeps either message.
inline constexpr std::uint64_t kFreshSeconds = 120;
/// Between two requests of one phone.
inline constexpr double kMinimumInterval = 2;
/// How long a phone waits for the answer.
inline constexpr double kWait = 8;

/// Whether a text is nothing but white space (Unicode `White_Space`), or empty.
bool IsBlank(std::string_view text);
/// What of `offered`, in its order, goes into one answer: nothing blank, nothing over the limit
/// of one text, nothing twice, at most `max_items` and ten, and only as long as the answer has
/// room. Where one does not fit the list ends; no text is ever cut. Returns the places in `offered`.
std::vector<std::size_t> Fit(const std::vector<DeviceClipboardItem>& offered, std::size_t max_items);
/// The same, as the texts themselves.
std::vector<DeviceClipboardItem> Fitted(const std::vector<DeviceClipboardItem>& offered, std::size_t max_items);
} // namespace device_clipboard

/// What happened to one request on the computer, with nothing of the clipboard in it: this is
/// all that may be written to a log.
struct DeviceClipboardEvent {
    /// The first eight characters of the request's number.
    std::string id;
    /// How many texts were given. 0 with a refusal.
    std::size_t count = 0;
    std::optional<DeviceClipboardRefusal> refusal = {};
    /// `clipboard-fetch id=Ab3dE9xQ count=3`, or `clipboard-fetch id=Ab3dE9xQ refused=off`.
    std::string Line() const;
};

/// What a computer provides so that its phones can ask. A device without one, and every phone,
/// answers `NotPaired`. Called from any thread, one call at a time for each `DeviceLink`, and
/// never while a lock of the library is held. What throws counts as unavailable.
class DeviceClipboardSource {
  public:
    virtual ~DeviceClipboardSource() = default;
    /// Whether the user has turned on 允许我的手机取这台电脑的剪贴板. Off unless the user chose otherwise.
    virtual bool IsAllowed() = 0;
    /// Reads the clipboard now, never earlier: its text first, if it is plain text and not marked
    /// as hidden, then the newest texts of the computer's own clipboard history, if that is on.
    /// About `limit` of them are of use. Nothing from a store of passwords, no file, no picture.
    /// No value when the clipboard cannot be read now. The library drops what is blank, too long
    /// or there twice, and takes as many as fit.
    virtual std::optional<std::vector<DeviceClipboardItem>> Read(std::size_t limit) = 0;
    /// Texts were given to the phone with this name, and the service has taken the answer: show
    /// a short notice that does not get in the way (`device_link_text::ClipboardTaken`).
    virtual void Gave(const std::string& phone_name, std::size_t count) = 0;
    /// For a log. Called for every request that was answered, given or refused.
    virtual void Note(const DeviceClipboardEvent&) {}
};

/// Why `DeviceLink::RequestClipboard` returned no texts.
class DeviceClipboardError : public std::exception {
  public:
    enum class Kind {
        // The computer's answer
        Off,
        NotPaired,
        Busy,
        Stale,
        Unavailable,
        /// It gave nothing, for a reason this version does not know.
        Refused,
        /// The computer's XSIME is too old to know the question.
        NeedsUpdate,
        /// Nothing came within eight seconds.
        NoAnswer,
        // Not asked
        SignedOut,
        Membership,
        /// Not a computer this device is paired with, or the pairing is not confirmed yet.
        UnknownComputer,
        /// That computer is being asked already.
        Pending,
        Storage,
        /// The service did not take the request: `error` says why.
        Service,
    };
    explicit DeviceClipboardError(Kind kind, std::optional<CloudError> error = {}) : kind(kind), error(std::move(error)) {}
    Kind kind;
    std::optional<CloudError> error;
    /// A name for the kind, for a page in another language: `off`, `notPaired`, `busy`, `stale`,
    /// `unavailable`, `refused`, `needsUpdate`, `noAnswer`, `signedOut`, `membership`,
    /// `unknownComputer`, `pending`, `storage`, `service`.
    const char* Name() const;
    const char* what() const noexcept override { return "device clipboard"; }
};

} // namespace xsime::service
