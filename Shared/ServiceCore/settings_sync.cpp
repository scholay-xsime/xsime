#include "settings_sync.hpp"
#include <algorithm>
#include <tuple>

namespace xsime::service {
namespace synced_settings {
namespace {
const SettingValues& Defaults() {
    // What the app's own settings are when nobody has chosen anything. The same on all
    // platforms. Input preferences have none: there `Standard` leaves it to the scheme.
    static const SettingValues defaults{{kTranslationLanguages, Languages("zh-Hans", "en")}, {kSpeakTranslation, SettingValue::Flag(false)}};
    return defaults;
}

bool IsLanguageCode(std::string_view code) {
    return code.size() >= 2 && code.size() <= 35 && std::all_of(code.begin(), code.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
    });
}
} // namespace

std::string Habit(std::string_view scheme, std::string_view option) { return "habit/" + std::string(scheme) + "/" + std::string(option); }

const std::vector<std::string>& WubiSchemes() {
    static const std::vector<std::string> schemes{"wubi86", "lingxi_wubi"};
    return schemes;
}

const std::vector<std::string>& WubiOptions() {
    static const std::vector<std::string> options{"rimes_wubi_manual_commit", "rimes_wubi_fifth_code", "full_shape", "extended_charset", "ascii_punct"};
    return options;
}

const std::vector<Group>& Groups() {
    static const std::vector<Group> groups = [] {
        std::vector<std::string> habits;
        for (const auto& scheme : WubiSchemes())
            for (const auto& option : WubiOptions()) habits.push_back(Habit(scheme, option));
        return std::vector<Group>{
            {"habits", habits, "五笔输入习惯", "Wubi preferences", "五笔 86 和犀术五笔各 5 项：四码唯一上屏、第五码顶字、全角或半角、常用或增广字集、中英标点",
             "Five for Wubi 86 and five for XSIME Wubi: commit at four codes, commit on the fifth, character width, character set, punctuation"},
            {"translation", {kTranslationLanguages}, "实时翻译的语言", "Live translation languages", "源语言和目标语言", "Source and target language"},
            {"speech", {kSpeakTranslation}, "朗读译文", "Read translations aloud", "发送译文时是否朗读", "Whether a translation is read aloud when it is sent"},
        };
    }();
    return groups;
}

const std::vector<std::string>& Names() {
    static const std::vector<std::string> names = [] {
        std::vector<std::string> all;
        for (const auto& group : Groups()) all.insert(all.end(), group.names.begin(), group.names.end());
        std::sort(all.begin(), all.end());
        return all;
    }();
    return names;
}

bool IsKnown(std::string_view name) { return std::binary_search(Names().begin(), Names().end(), name, [](std::string_view a, std::string_view b) { return a < b; }); }

SettingValues WithoutDefaults(const SettingValues& values) {
    SettingValues result;
    for (const auto& [name, value] : values) {
        if (!IsKnown(name)) continue;
        const auto standard = Defaults().find(name);
        result[name] = standard != Defaults().end() && standard->second == value ? SettingValue::Standard() : value;
    }
    return result;
}

SettingValues WithDefaults(SettingValues values) {
    for (auto& [name, value] : values) {
        const auto standard = Defaults().find(name);
        if (value.is_standard() && standard != Defaults().end()) value = standard->second;
    }
    return values;
}

SettingValue Languages(std::string_view source, std::string_view target) { return SettingValue::Text(std::string(source) + ">" + std::string(target)); }

std::optional<std::pair<std::string, std::string>> Languages(const SettingValue& value) {
    if (value.kind() != SettingValue::Kind::Text) return std::nullopt;
    const auto middle = value.text().find('>');
    if (middle == std::string::npos) return std::nullopt;
    std::string source = value.text().substr(0, middle), target = value.text().substr(middle + 1);
    if (source == target || !IsLanguageCode(source) || !IsLanguageCode(target)) return std::nullopt;
    return std::make_pair(std::move(source), std::move(target));
}

bool Accepts(const SettingValue& value, std::string_view name) {
    if (!IsKnown(name)) return false;
    switch (value.kind()) {
    case SettingValue::Kind::Standard: return true;
    case SettingValue::Kind::Flag: return name != kTranslationLanguages;
    case SettingValue::Kind::Text: return name == kTranslationLanguages && Languages(value).has_value();
    }
    return false;
}

} // namespace synced_settings

SettingsSyncKey::SettingsSyncKey(std::uint32_t generation) : SettingsSyncKey(generation, TheCrypto().Random(kLength)) {}

SettingsSyncKey::SettingsSyncKey(std::uint32_t generation, Bytes secret) : generation_(generation), secret_(std::move(secret)) {
    if (!IsGeneration(generation_) || secret_.size() != kLength) throw ProtocolError(Fault::BadContent);
}

Bytes SettingsSyncKey::Id() const { return TheCrypto().HkdfSha256(secret_, std::string_view("xsime-sync-key-id-v1\0", 21), kIdLength); }

Bytes SettingsSyncKey::ClassKey(std::string_view name) const {
    return TheCrypto().HkdfSha256(secret_, Bytes("xsime-sync-class-v1\0", 20) + Bytes(name), Crypto::kKeyLength);
}

namespace settings_object {
namespace {
constexpr std::string_view kMarker = "XSS";
constexpr std::size_t kShortest = kHeadLength + Crypto::kNonceLength + Crypto::kTagLength;

bool IsValid(std::string_view name, std::size_t maximum) {
    return !name.empty() && name.size() <= maximum
           && std::all_of(name.begin(), name.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}

/// Ties the ciphertext to its key, its place and its version number, so the service
/// can neither move an object nor pass an old one off as new.
Bytes Associated(std::string_view head, std::string_view class_name, std::string_view object, std::uint64_t version) {
    ByteWriter writer(Bytes("xsime-sync-object-v1\0", 21));
    writer.Raw(head);
    writer.String(class_name);
    writer.String(object);
    writer.Integer(version);
    return writer.data();
}
} // namespace

bool IsValidClass(std::string_view name) { return IsValid(name, 32); }
bool IsValidObject(std::string_view name) { return IsValid(name, 64); }

Head ReadHead(std::string_view data) {
    if (data.size() < kShortest || data.size() > kShortest + SettingsSyncDocument::kMaximumLength || data.substr(0, 3) != kMarker) throw ProtocolError(Fault::Malformed);
    ByteReader reader(Bytes(data.substr(3, kHeadLength - 3)));
    if (reader.Integer<std::uint8_t>() != 1) throw ProtocolError(Fault::UnsupportedVersion);
    Head head{reader.Integer<std::uint32_t>(), {}};
    head.key_id = reader.Raw(SettingsSyncKey::kIdLength);
    if (!SettingsSyncKey::IsGeneration(head.generation)) throw ProtocolError(Fault::Malformed);
    return head;
}

Bytes Seal(std::string_view plaintext, const SettingsSyncKey& key, std::uint64_t version, std::string_view class_name, std::string_view object, std::optional<Bytes> nonce) {
    if (!IsValidClass(class_name) || !IsValidObject(object) || version > kMaximumVersion) throw ProtocolError(Fault::Malformed);
    ByteWriter writer{Bytes(kMarker)};
    writer.Integer(std::uint8_t{1});
    writer.Integer(key.generation());
    writer.Raw(key.Id());
    const Bytes& head = writer.data();
    const Bytes once = nonce ? *std::move(nonce) : TheCrypto().Random(Crypto::kNonceLength);
    return head + once + TheCrypto().Seal(key.ClassKey(class_name), once, Associated(head, class_name, object, version), plaintext);
}

Bytes Open(std::string_view received, const SettingsSyncKey& key, std::uint64_t version, std::string_view class_name, std::string_view object) {
    if (version > kMaximumVersion) throw ProtocolError(Fault::Malformed);
    if (ReadHead(received).key_id != key.Id()) throw ProtocolError(Fault::UnknownKey);
    const auto head = received.substr(0, kHeadLength), nonce = received.substr(kHeadLength, Crypto::kNonceLength);
    auto plaintext = TheCrypto().Open(key.ClassKey(class_name), nonce, Associated(head, class_name, object, version), received.substr(kHeadLength + Crypto::kNonceLength));
    if (!plaintext) throw ProtocolError(Fault::Undecryptable);
    return *std::move(plaintext);
}

} // namespace settings_object

SettingsSyncItem::SettingsSyncItem(std::string name, std::uint64_t modified_at, DeviceId device, std::uint8_t type, Bytes value)
    : name_(std::move(name)), modified_at_(modified_at), device_(std::move(device)), type_(type), value_(std::move(value)) {
    bool is_good = !name_.empty() && name_.size() <= kMaximumNameBytes && modified_at_ <= kMaximumTime;
    switch (type_) {
    case 0: is_good = is_good && value_.empty(); break;
    case 1: is_good = is_good && value_.size() == 1 && (value_[0] == 0 || value_[0] == 1); break;
    case 2:
        if (value_.size() > kMaximumTextBytes) is_good = false;
        if (is_good) try {
                (void)ByteReader::Text(value_);
            } catch (const ProtocolError&) {
                is_good = false;
            }
        break;
    default: break;
    }
    if (!is_good) throw ProtocolError(Fault::BadContent);
}

namespace {
std::uint8_t TypeOf(const SettingValue& value) { return static_cast<std::uint8_t>(value.kind()); }

Bytes BytesOf(const SettingValue& value) {
    switch (value.kind()) {
    case SettingValue::Kind::Standard: return {};
    case SettingValue::Kind::Flag: return Bytes(1, value.flag() ? '\1' : '\0');
    case SettingValue::Kind::Text: return value.text();
    }
    return {};
}
} // namespace

SettingsSyncItem::SettingsSyncItem(std::string name, const SettingValue& value, std::uint64_t modified_at, DeviceId device)
    : SettingsSyncItem(std::move(name), modified_at, std::move(device), TypeOf(value), BytesOf(value)) {}

std::optional<SettingValue> SettingsSyncItem::Setting() const {
    switch (type_) {
    case 0: return SettingValue::Standard();
    case 1: return SettingValue::Flag(value_[0] == 1);
    case 2: return SettingValue::Text(value_);
    default: return std::nullopt;
    }
}

bool SettingsSyncItem::Wins(const SettingsSyncItem& other) const {
    return std::tie(modified_at_, device_, type_, value_) > std::tie(other.modified_at_, other.device_, other.type_, other.value_);
}

namespace {
bool IsOrdered(const std::vector<SettingsSyncItem>& items) {
    return std::adjacent_find(items.begin(), items.end(), [](const auto& a, const auto& b) { return !(a.name() < b.name()); }) == items.end();
}
} // namespace

SettingsSyncDocument::SettingsSyncDocument(std::vector<SettingsSyncItem> items) : items_(std::move(items)) {
    std::sort(items_.begin(), items_.end(), [](const auto& a, const auto& b) { return a.name() < b.name(); });
    if (!IsOrdered(items_)) throw ProtocolError(Fault::BadContent);
}

SettingsSyncDocument SettingsSyncDocument::Decode(std::string_view data) {
    try {
        if (data.size() > kMaximumLength) throw ProtocolError(Fault::BadContent);
        ByteReader reader{Bytes(data)};
        if (reader.Integer<std::uint8_t>() != 1) throw ProtocolError(Fault::UnsupportedVersion);
        const std::size_t count = reader.Integer<std::uint16_t>();
        if (count > kMaximumItems) throw ProtocolError(Fault::BadContent);
        SettingsSyncDocument document;
        for (std::size_t index = 0; index < count; ++index) {
            std::string name = reader.String();
            const auto modified_at = reader.Integer<std::uint64_t>();
            const auto device = DeviceId::FromBytes(reader.Raw(DeviceId::kLength));
            const auto type = reader.Integer<std::uint8_t>();
            Bytes value = reader.Raw(reader.Integer<std::uint32_t>());
            document.items_.emplace_back(std::move(name), modified_at, *device, type, std::move(value));
        }
        reader.Finish();
        if (!IsOrdered(document.items_)) throw ProtocolError(Fault::BadContent);
        return document;
    } catch (const ProtocolError& error) {
        if (error.fault() == Fault::Malformed) throw ProtocolError(Fault::BadContent);
        throw;
    }
}

Bytes SettingsSyncDocument::Encode() const {
    if (items_.size() > kMaximumItems) throw ProtocolError(Fault::BadContent);
    ByteWriter writer(Bytes(1, '\1'));
    writer.Integer(static_cast<std::uint16_t>(items_.size()));
    for (const auto& item : items_) {
        writer.String(item.name());
        writer.Integer(item.modified_at());
        writer.Raw(item.device().bytes());
        writer.Integer(item.type());
        writer.Integer(static_cast<std::uint32_t>(item.value().size()));
        writer.Raw(item.value());
    }
    if (writer.data().size() > kMaximumLength) throw ProtocolError(Fault::BadContent);
    return writer.data();
}

const SettingsSyncItem* SettingsSyncDocument::Find(std::string_view name) const {
    const auto found = std::find_if(items_.begin(), items_.end(), [&](const auto& item) { return item.name() == name; });
    return found == items_.end() ? nullptr : &*found;
}

void SettingsSyncDocument::Set(SettingsSyncItem item) {
    const auto place = std::lower_bound(items_.begin(), items_.end(), item, [](const auto& a, const auto& b) { return a.name() < b.name(); });
    if (place != items_.end() && place->name() == item.name())
        *place = std::move(item);
    else
        items_.insert(place, std::move(item));
}

SettingsSyncDocument SettingsSyncDocument::Merged(const SettingsSyncDocument& other) const {
    SettingsSyncDocument result = *this;
    for (const auto& item : other.items_) {
        const auto* known = result.Find(item.name());
        if (known == nullptr || item.Wins(*known)) result.Set(item);
    }
    return result;
}

SettingsSyncDocument SettingsSyncDocument::Recording(const SettingValues& values, const DeviceId& device, std::uint64_t now) const {
    SettingsSyncDocument result = *this;
    for (const auto& [name, value] : values) {
        const auto* known = Find(name);
        if (known != nullptr ? known->Setting() == value : value.is_standard()) continue;
        const std::uint64_t after = known != nullptr ? known->modified_at() + 1 : 0;
        result.Set(SettingsSyncItem(name, value, std::min(std::max(now, after), SettingsSyncItem::kMaximumTime), device));
    }
    return result;
}

SettingsSyncDocument SettingsSyncDocument::Joined(const SettingValues& values, const DeviceId& device, std::uint64_t now) const {
    SettingValues missing;
    for (const auto& [name, value] : values)
        if (Find(name) == nullptr) missing.emplace(name, value);
    return Recording(missing, device, now);
}

SettingsSyncMark SettingsSyncMark::Of(std::string_view object, std::uint32_t generation, std::uint64_t version) { return {generation, version, TheCrypto().Sha256(object)}; }

SettingsSyncMark SettingsSyncMark::Raised(const SettingsSyncMark& next) const {
    const auto mine = std::tie(generation, version), theirs = std::tie(next.generation, next.version);
    if (mine == theirs) return next.digest ? next : *this;
    return mine < theirs ? next : *this;
}

void SettingsSyncMark::Check(const SettingsSyncMark& next) const {
    const auto mine = std::tie(generation, version), theirs = std::tie(next.generation, next.version);
    if (theirs < mine) throw ProtocolError(Fault::RolledBack);
    if (mine == theirs && digest && digest != next.digest) throw ProtocolError(Fault::Inconsistent);
}

SettingsSyncBase SettingsSyncBase::Decode(std::string_view data) {
    ByteReader reader{Bytes(data)};
    const auto part = [&] { return SettingsSyncDocument::Decode(reader.Raw(reader.Integer<std::uint32_t>())); };
    SettingsSyncBase base{part(), {}};
    const auto own = part();
    reader.Finish();
    for (const auto& item : own.items())
        if (auto setting = item.Setting()) base.values.emplace(item.name(), *std::move(setting));
    return base;
}

Bytes SettingsSyncBase::Encode(const DeviceId& device) const {
    std::vector<SettingsSyncItem> own;
    for (const auto& [name, value] : values) own.emplace_back(name, value, 0, device);
    ByteWriter writer;
    for (const Bytes& part : {document.Encode(), SettingsSyncDocument(std::move(own)).Encode()}) {
        writer.Integer(static_cast<std::uint32_t>(part.size()));
        writer.Raw(part);
    }
    return writer.data();
}

SettingsSyncDocument SettingsSyncBase::Merged(const SettingsSyncDocument& current, const SettingValues& now_here, const DeviceId& device, std::uint64_t now) const {
    SettingValues changes, added;
    for (const auto& [name, value] : now_here) {
        const auto before = values.find(name);
        if (before == values.end()) added.emplace(name, value);
        else if (before->second != value) changes.emplace(name, value);
    }
    return current.Merged(document.Recording(changes, device, now)).Joined(added, device, now);
}

} // namespace xsime::service
