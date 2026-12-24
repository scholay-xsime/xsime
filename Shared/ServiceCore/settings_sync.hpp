#pragma once
// Encrypted settings shared by an account's paired devices: docs/protocols/settings-sync.md.
#include "device_identity.hpp"
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xsime::service {

/// A setting's value, in the terms all platforms share.
class SettingValue {
  public:
    enum class Kind {
        /// Nothing chosen: the scheme's or the app's own default applies.
        Standard,
        Flag,
        Text,
    };

    SettingValue() = default;
    static SettingValue Standard() { return {}; }
    static SettingValue Flag(bool flag) { return SettingValue(Kind::Flag, flag, {}); }
    static SettingValue Text(std::string text) { return SettingValue(Kind::Text, false, std::move(text)); }

    Kind kind() const { return kind_; }
    bool is_standard() const { return kind_ == Kind::Standard; }
    bool flag() const { return flag_; }
    const std::string& text() const { return text_; }

    friend bool operator==(const SettingValue& a, const SettingValue& b) { return a.kind_ == b.kind_ && a.flag_ == b.flag_ && a.text_ == b.text_; }
    friend bool operator!=(const SettingValue& a, const SettingValue& b) { return !(a == b); }

  private:
    SettingValue(Kind kind, bool flag, std::string text) : kind_(kind), flag_(flag), text_(std::move(text)) {}
    Kind kind_ = Kind::Standard;
    bool flag_ = false;
    std::string text_;
};

using SettingValues = std::map<std::string, SettingValue>;

/// The settings that sync, by the names all platforms use for them.
namespace synced_settings {

/// One line of the list a person sees before turning sync on.
struct Group {
    std::string id;
    std::vector<std::string> names;
    std::string zh, en, zh_detail, en_detail;
    const std::string& Title(bool chinese) const { return chinese ? zh : en; }
    const std::string& Detail(bool chinese) const { return chinese ? zh_detail : en_detail; }
};

/// The two languages of live translation as one value, `source>target`, so that two
/// devices changing one each can never add up to the same language twice.
inline constexpr char kTranslationLanguages[] = "translation/languages";
inline constexpr char kSpeakTranslation[] = "translation/speak";

/// Scheme names here belong to no platform: `wubi86` and `lingxi_wubi`.
std::string Habit(std::string_view scheme, std::string_view option);
const std::vector<std::string>& WubiSchemes();
const std::vector<std::string>& WubiOptions();
const std::vector<Group>& Groups();
bool IsKnown(std::string_view name);
/// All twelve, in byte order.
const std::vector<std::string>& Names();

/// A device that never chose anything must not look like one that chose the default.
SettingValues WithoutDefaults(const SettingValues& values);
SettingValues WithDefaults(SettingValues values);

SettingValue Languages(std::string_view source, std::string_view target);
/// Reads a language pair. Anything that is not two different, plain language codes is refused.
std::optional<std::pair<std::string, std::string>> Languages(const SettingValue& value);
/// Whether a value another device wrote may be applied here.
bool Accepts(const SettingValue& value, std::string_view name);

} // namespace synced_settings

/// The account data key: 32 random bytes only the user's own devices hold, and which
/// turn of the key it is.
class SettingsSyncKey {
  public:
    static constexpr std::size_t kLength = 32;
    static constexpr std::size_t kIdLength = 16;
    /// The turns there are, from 1, so that counting on never runs over.
    static constexpr std::uint32_t kLastGeneration = INT32_MAX;

    /// With a fresh secret.
    explicit SettingsSyncKey(std::uint32_t generation);
    SettingsSyncKey(std::uint32_t generation, Bytes secret);

    std::uint32_t generation() const { return generation_; }
    const Bytes& secret() const { return secret_; }
    /// Names the key without giving it away.
    Bytes Id() const;
    Bytes ClassKey(std::string_view name) const;

    static bool IsGeneration(std::uint32_t generation) { return generation >= 1 && generation <= kLastGeneration; }

    friend bool operator==(const SettingsSyncKey& a, const SettingsSyncKey& b) { return a.generation_ == b.generation_ && Crypto::Equal(a.secret_, b.secret_); }
    friend bool operator!=(const SettingsSyncKey& a, const SettingsSyncKey& b) { return !(a == b); }

  private:
    std::uint32_t generation_;
    Bytes secret_;
};

/// The encrypted form of one object at the service.
namespace settings_object {

inline constexpr char kSettingsClass[] = "settings";
inline constexpr char kSettingsObject[] = "shared";
inline constexpr std::uint64_t kMaximumVersion = INT64_MAX;
inline constexpr std::size_t kHeadLength = 24;

/// What an object says about itself before it is decrypted. Not to be believed until then.
struct Head {
    std::uint32_t generation;
    Bytes key_id;
};

bool IsValidClass(std::string_view name);
bool IsValidObject(std::string_view name);
Head ReadHead(std::string_view data);

/// `nonce` is given only by the test vectors; every other object gets a fresh random one.
Bytes Seal(std::string_view plaintext, const SettingsSyncKey& key, std::uint64_t version, std::string_view class_name = kSettingsClass,
           std::string_view object = kSettingsObject, std::optional<Bytes> nonce = std::nullopt);
Bytes Open(std::string_view received, const SettingsSyncKey& key, std::uint64_t version, std::string_view class_name = kSettingsClass,
           std::string_view object = kSettingsObject);

} // namespace settings_object

/// One setting as it is synced: what it is, and which device chose it when.
class SettingsSyncItem {
  public:
    static constexpr std::size_t kMaximumNameBytes = 200;
    static constexpr std::size_t kMaximumTextBytes = 4096;
    /// The end of the year 9999, in milliseconds.
    static constexpr std::uint64_t kMaximumTime = 253'402'300'799'999;

    SettingsSyncItem(std::string name, std::uint64_t modified_at, DeviceId device, std::uint8_t type, Bytes value);
    SettingsSyncItem(std::string name, const SettingValue& value, std::uint64_t modified_at, DeviceId device);

    const std::string& name() const { return name_; }
    std::uint64_t modified_at() const { return modified_at_; }
    const DeviceId& device() const { return device_; }
    std::uint8_t type() const { return type_; }
    const Bytes& value() const { return value_; }
    /// Nothing for a kind of value this version does not know: it is kept and passed
    /// on, not applied.
    std::optional<SettingValue> Setting() const;
    /// The order that decides between two changes of one setting. It never calls
    /// different items equal, so every device picks the same one.
    bool Wins(const SettingsSyncItem& other) const;

    friend bool operator==(const SettingsSyncItem& a, const SettingsSyncItem& b) {
        return a.name_ == b.name_ && a.modified_at_ == b.modified_at_ && a.device_ == b.device_ && a.type_ == b.type_ && a.value_ == b.value_;
    }

  private:
    std::string name_;
    std::uint64_t modified_at_;
    DeviceId device_;
    std::uint8_t type_;
    Bytes value_;
};

/// All synced settings: the content of the one object they share. It has a single encoding.
class SettingsSyncDocument {
  public:
    static constexpr std::size_t kMaximumItems = 1000;
    static constexpr std::size_t kMaximumLength = 98'304;

    SettingsSyncDocument() = default;
    explicit SettingsSyncDocument(std::vector<SettingsSyncItem> items);
    static SettingsSyncDocument Decode(std::string_view data);
    Bytes Encode() const;

    /// By name, in byte order.
    const std::vector<SettingsSyncItem>& items() const { return items_; }
    const SettingsSyncItem* Find(std::string_view name) const;
    void Set(SettingsSyncItem item);

    /// The later change of each setting. The result does not depend on the order or
    /// number of merges.
    SettingsSyncDocument Merged(const SettingsSyncDocument& other) const;
    /// Notes what the person changed on this device since this document was written.
    /// The new time is always later than the one it replaces, so a device whose clock
    /// runs ahead cannot keep its choice in place against someone who has seen it.
    SettingsSyncDocument Recording(const SettingValues& values, const DeviceId& device, std::uint64_t now) const;
    /// Joining settings that already exist: what is there stays, and this device only
    /// adds settings nobody has set yet.
    SettingsSyncDocument Joined(const SettingValues& values, const DeviceId& device, std::uint64_t now) const;

    friend bool operator==(const SettingsSyncDocument& a, const SettingsSyncDocument& b) { return a.items_ == b.items_; }
    friend bool operator!=(const SettingsSyncDocument& a, const SettingsSyncDocument& b) { return !(a == b); }

  private:
    std::vector<SettingsSyncItem> items_;
};

/// The newest state of the object this device has accepted.
struct SettingsSyncMark {
    std::uint32_t generation = 0;
    std::uint64_t version = 0;
    /// SHA-256 of the object. Absent when another device told us the version and we have
    /// not seen it.
    std::optional<Bytes> digest;

    static SettingsSyncMark Of(std::string_view object, std::uint32_t generation, std::uint64_t version);
    /// The newer of two. What has been seen counts more than what was told.
    SettingsSyncMark Raised(const SettingsSyncMark& next) const;
    /// Refuses an object older than this one, or another object with the same number.
    void Check(const SettingsSyncMark& next) const;

    friend bool operator==(const SettingsSyncMark& a, const SettingsSyncMark& b) {
        return a.generation == b.generation && a.version == b.version && a.digest == b.digest;
    }
    friend bool operator!=(const SettingsSyncMark& a, const SettingsSyncMark& b) { return !(a == b); }
};

/// What this device had when it last synced: the whole document, and its own values then. The
/// two differ where the document holds something this version cannot apply; that must not look
/// like a change made here.
struct SettingsSyncBase {
    SettingsSyncDocument document;
    SettingValues values;

    static SettingsSyncBase Decode(std::string_view data);
    Bytes Encode(const DeviceId& device) const;
    /// What the others have by now, together with what was changed here since. A setting that is
    /// new to this version was not changed: there the others go first, as when joining.
    SettingsSyncDocument Merged(const SettingsSyncDocument& current, const SettingValues& now_here, const DeviceId& device, std::uint64_t now) const;
};

/// Where a platform keeps the settings that sync. Implemented by each app; called from any
/// thread, one call at a time.
class SyncedSettingsSource {
  public:
    virtual ~SyncedSettingsSource() = default;
    /// The current value of every setting in `synced_settings::Names` this device has.
    /// `Standard` is only for input preferences: the scheme decides.
    virtual SettingValues Values() = 0;
    /// Applies values that came from another device. Called only with names from `Values`
    /// and values that passed `synced_settings::Accepts`. When it throws, it is called once
    /// more with the values from before.
    virtual void Apply(const SettingValues& values) = 0;
};

} // namespace xsime::service
