#pragma once
// Devices of one account for the tests: a clock, an inbox and settings of their own, and a
// connection with places for a test to step in.
#include "../device_link.hpp"
#include "../memory_cloud.hpp"
#include "service_fakes.hpp"
#include <future>

namespace xsime::service::testing {
using ErrorKind = CloudError::Kind;
using PairingKind = DevicePairingState::Kind;
using FailureKind = DevicePairingFailure::Kind;
using ProblemKind = DeviceLinkProblem::Kind;
using SyncKind = SettingsSyncState::Kind;
using SyncTrouble = SettingsSyncProblem::Kind;
using TransferState = DeviceTransfer::State;
using MessageKind = DeviceMessage::Kind;
using EntryKind = DeviceOutbox::Kind::Type;

class TestClock {
  public:
    double offset() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return seconds_;
    }
    void SetOffset(double seconds) {
        const std::lock_guard<std::mutex> lock(mutex_);
        seconds_ = seconds;
    }
    void Pass(double seconds) {
        const std::lock_guard<std::mutex> lock(mutex_);
        seconds_ += seconds;
    }
    WallTime now() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return stopped_.value_or(Now() - lag_) + seconds_;
    }
    /// From here on time passes only when the test says so, and not while a slow machine works.
    void Stop() {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (!stopped_) stopped_ = Now() - lag_;
    }
    /// Goes on from where it stopped.
    void Start() {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_) lag_ = Now() - *stopped_;
        stopped_.reset();
    }

  private:
    mutable std::mutex mutex_;
    double seconds_ = 0, lag_ = 0;
    std::optional<WallTime> stopped_;
};

/// Keeps a text under its number, as an app has to: one that is handed in again is there already.
class TestInbox final : public DeviceTextInbox {
  public:
    std::vector<ReceivedDeviceText> all() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return texts_;
    }
    std::vector<std::string> texts() const {
        std::vector<std::string> out;
        for (const auto& one : all()) out.push_back(one.text);
        return out;
    }
    /// How many are being handed in at this moment.
    int held() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return held_;
    }
    void Set(DeviceInboxAnswer answer) {
        const std::lock_guard<std::mutex> lock(mutex_);
        answer_ = answer;
    }
    /// Lets whoever hands in a text wait until `Release`.
    void Hold() {
        const std::lock_guard<std::mutex> lock(mutex_);
        holds_ = true;
    }
    void Release() {
        const std::lock_guard<std::mutex> lock(mutex_);
        holds_ = false;
        changed_.notify_all();
    }
    DeviceInboxAnswer Receive(const ReceivedDeviceText& text) override {
        std::unique_lock<std::mutex> lock(mutex_);
        if (holds_) {
            ++held_;
            changed_.wait(lock, [&] { return !holds_; });
            --held_;
        }
        for (const auto& one : texts_)
            if (one.id == text.id) return DeviceInboxAnswer::Accepted;
        if (answer_ == DeviceInboxAnswer::Accepted) texts_.push_back(text);
        return answer_;
    }

  private:
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<ReceivedDeviceText> texts_;
    DeviceInboxAnswer answer_ = DeviceInboxAnswer::Accepted;
    bool holds_ = false;
    int held_ = 0;
};

/// A computer's clipboard and the switch for it, which is off until a test turns it on.
class TestClipboard final : public DeviceClipboardSource {
  public:
    void Allow(bool is_allowed) { Set([&] { is_allowed_ = is_allowed; }); }
    /// What there is to give, the clipboard's own text first. Nothing: it cannot be read now.
    void Hold(std::optional<std::vector<DeviceClipboardItem>> texts) { Set([&] { texts_ = std::move(texts); }); }
    void Hold(std::initializer_list<const char*> texts) {
        std::vector<DeviceClipboardItem> items;
        for (const char* text : texts) items.push_back({text, 0});
        Hold(std::move(items));
    }
    void SetThrows(bool throws) { Set([&] { throws_ = throws; }); }
    /// How often the clipboard was read.
    int reads() const { return Get(reads_); }
    /// The notices that were shown: whose phone, and how many texts.
    std::vector<std::pair<std::string, std::size_t>> notices() const { return Get(notices_); }
    /// What would be in a log.
    std::vector<std::string> lines() const { return Get(lines_); }

    bool IsAllowed() override {
        if (Get(throws_)) throw std::runtime_error("settings");
        return Get(is_allowed_);
    }
    std::optional<std::vector<DeviceClipboardItem>> Read(std::size_t) override {
        Set([&] { ++reads_; });
        if (Get(throws_)) throw std::runtime_error("clipboard");
        return Get(texts_);
    }
    void Gave(const std::string& phone_name, std::size_t count) override { Set([&] { notices_.emplace_back(phone_name, count); }); }
    void Note(const DeviceClipboardEvent& event) override { Set([&] { lines_.push_back(event.Line()); }); }

  private:
    template <typename Change> void Set(Change&& change) {
        const std::lock_guard<std::mutex> lock(mutex_);
        change();
    }
    template <typename T> T Get(const T& value) const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return value;
    }
    mutable std::mutex mutex_;
    bool is_allowed_ = false, throws_ = false;
    int reads_ = 0;
    std::optional<std::vector<DeviceClipboardItem>> texts_ = std::vector<DeviceClipboardItem>{};
    std::vector<std::pair<std::string, std::size_t>> notices_;
    std::vector<std::string> lines_;
};

class TestSettings final : public SyncedSettingsSource {
  public:
    explicit TestSettings(const SettingValues& start) {
        for (const auto& name : synced_settings::Names()) current_[name] = SettingValue::Standard();
        for (const auto& [name, value] : start) current_[name] = value;
    }
    SettingValue operator[](const std::string& name) const {
        const std::lock_guard<std::mutex> lock(mutex_);
        const auto found = current_.find(name);
        return found == current_.end() ? SettingValue() : found->second;
    }
    void Set(const std::string& name, SettingValue value) {
        const std::lock_guard<std::mutex> lock(mutex_);
        current_[name] = std::move(value);
    }
    void SetRefuses(bool refuses) {
        const std::lock_guard<std::mutex> lock(mutex_);
        refuses_ = refuses;
    }
    /// Runs once, while the app is changing its settings.
    void OnNextApply(std::function<void()> hook) {
        const std::lock_guard<std::mutex> lock(mutex_);
        before_apply_ = std::move(hook);
    }
    SettingValues Values() override {
        const std::lock_guard<std::mutex> lock(mutex_);
        return current_;
    }
    void Apply(const SettingValues& values) override {
        std::function<void()> hook;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            hook.swap(before_apply_);
        }
        if (hook) hook();
        const std::lock_guard<std::mutex> lock(mutex_);
        if (refuses_) throw std::runtime_error("refused");
        for (const auto& [name, value] : values) current_[name] = value;
    }

  private:
    mutable std::mutex mutex_;
    SettingValues current_;
    bool refuses_ = false;
    std::function<void()> before_apply_;
};

/// A device's connection to its service, with places for a test to step in.
class TestConnection final : public DeviceCloud {
  public:
    using Hook = std::function<void()>;
    explicit TestConnection(std::shared_ptr<DeviceCloud> base) : base(std::move(base)) {
        if (const auto* memory = dynamic_cast<MemoryDeviceConnection*>(this->base.get())) session = memory->session;
    }
    const std::shared_ptr<DeviceCloud> base;
    int session = 0;

    /// Runs once, after this device has read and before its write arrives.
    void OnNextWrite(Hook hook) { Set([&] { before_write_ = std::move(hook); }); }
    /// Runs once, before the next message of this device reaches the service.
    void OnNextSend(Hook hook) { Set([&] { before_send_ = std::move(hook); }); }
    /// Runs once, before the next record of this device reaches the service.
    void OnNextRegistration(Hook hook) { Set([&] { before_registration_ = std::move(hook); }); }
    /// Shows this device something else than what is there.
    void Show(std::optional<CloudObject> object) { Set([&] { shown_ = std::move(object); }); }
    void BreakInbox(int times) { Set([&] { broken_inboxes_ = times; }); }
    void BreakSends(int times) { Set([&] { broken_sends_ = times; }); }
    /// Whether the service loses what this device sends, although it says that it has taken it.
    /// Who asks for it, and when, makes no difference then.
    void LoseSends(bool loses) { Set([&] { loses_sends_ = loses; }); }
    /// The service refuses all that this device sends, until this is nothing again.
    void RefuseSends(std::optional<CloudError> error) { Set([&] { refusal_ = std::move(error); }); }
    /// Says once that the service already has a record with this number.
    void ClaimRecord(std::uint64_t sequence) { Set([&] { stale_record_ = sequence; }); }
    int registrations() const { return Get(registrations_); }
    /// How often this device has asked the service to pass something on, taken or not.
    int sends() const { return Get(attempts_); }
    /// How often a connection for events was opened.
    int streams() const { return Get(streams_); }

    /// Whether the store for the sign-in does not open.
    std::atomic<bool> is_store_locked{false};

    std::optional<std::set<std::string>> Entitlements() override {
        if (is_store_locked) throw StorageError(StorageError::Kind::Unavailable);
        return base->Entitlements();
    }
    void SignOut() override { base->SignOut(); }
    void Register(const Bytes& record, const CancelToken& cancel) override {
        std::optional<std::uint64_t> stale;
        Hook hook;
        Set([&] {
            ++registrations_;
            stale.swap(stale_record_);
            if (!stale) hook.swap(before_registration_);
        });
        if (stale) throw CloudError::StaleRecord(*stale);
        if (hook) hook();
        base->Register(record, cancel);
    }
    CloudDeviceList Devices(const CancelToken& cancel) override { return base->Devices(cancel); }
    void Remove(const DeviceId& device, const CancelToken& cancel) override { base->Remove(device, cancel); }
    void Send(const Bytes& bytes, const Bytes& id, const DeviceId& to, std::optional<WallTime> expires_at, const CancelToken& cancel) override {
        Hook hook;
        Set([&] {
            ++attempts_;
            hook.swap(before_send_);
        });
        if (hook) hook();
        bool is_broken = false, is_lost = false;
        std::optional<CloudError> refusal;
        Set([&] {
            is_broken = broken_sends_ > 0;
            if (is_broken) --broken_sends_;
            refusal = refusal_;
            is_lost = loses_sends_;
        });
        if (is_broken) throw CloudError(ErrorKind::Offline);
        if (refusal) throw *refusal;
        if (!is_lost) base->Send(bytes, id, to, expires_at, cancel);
    }
    CloudInbox Inbox(const std::optional<std::string>& after, const CancelToken& cancel) override {
        bool is_broken = false;
        Set([&] {
            is_broken = broken_inboxes_ > 0;
            if (is_broken) --broken_inboxes_;
        });
        if (is_broken) throw CloudError(ErrorKind::Offline);
        return base->Inbox(after, cancel);
    }
    void Acknowledge(const std::vector<std::string>& receipts, const CancelToken& cancel) override { base->Acknowledge(receipts, cancel); }
    CloudObject Object(const std::string& class_name, const std::string& object, const CancelToken& cancel) override {
        if (const auto shown = Get(shown_)) return *shown;
        return base->Object(class_name, object, cancel);
    }
    CloudWrite Write(const Bytes& bytes, const std::string& class_name, const std::string& object, const CloudObject& current, const CancelToken& cancel) override {
        Hook hook;
        Set([&] { hook.swap(before_write_); });
        if (hook) hook();
        return base->Write(bytes, class_name, object, current, cancel);
    }
    void Clear(std::int64_t epoch, const CancelToken& cancel) override { base->Clear(epoch, cancel); }
    void Events(const std::function<bool(CloudEvent)>& event, const CancelToken& cancel) override {
        Set([&] { ++streams_; });
        base->Events(event, cancel);
    }

  private:
    template <typename Change> void Set(Change&& change) {
        const std::lock_guard<std::mutex> lock(mutex_);
        change();
    }
    template <typename T> T Get(const T& value) const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return value;
    }
    mutable std::mutex mutex_;
    Hook before_write_, before_send_, before_registration_;
    std::optional<CloudObject> shown_;
    int broken_inboxes_ = 0, broken_sends_ = 0, registrations_ = 0, attempts_ = 0, streams_ = 0;
    bool loses_sends_ = false;
    std::optional<CloudError> refusal_;
    std::optional<std::uint64_t> stale_record_;
};

/// One device: a sign-in, keys, files, and what the app would show.
class TestDevice {
  public:
    static constexpr double kPace = 0.03;

    TestDevice(const std::shared_ptr<MemoryDeviceCloud>& cloud, Platform platform, std::string name, const SettingValues& settings = {})
        : TestDevice(std::make_shared<TestConnection>(cloud->SignIn()), platform, std::move(name), settings) {}
    TestDevice(std::shared_ptr<TestConnection> connection, Platform platform, std::string name, const SettingValues& settings = {},
               std::optional<DeviceStorage> storage = std::nullopt, double pace = kPace, std::shared_ptr<TestClock> clock = std::make_shared<TestClock>())
        : connection(std::move(connection)), folder(std::make_shared<TemporaryFolder>()),
          storage(storage ? *storage : DeviceStorage(std::make_shared<MemoryDeviceSecretStore>(), folder->path() / "devices")), inbox(std::make_shared<TestInbox>()),
          settings(std::make_shared<TestSettings>(settings)), clipboard(std::make_shared<TestClipboard>()), clock(std::move(clock)), platform(platform),
          name(std::move(name)), pace(pace), link(MakeLink()) {}

    /// The app after a restart: same sign-in, same storage, nothing in memory.
    TestDevice Restarted() const { return {*this, connection, std::make_shared<TestInbox>()}; }
    /// A second process of the same device, such as the keyboard.
    TestDevice SameDevice() const { return {*this, connection, inbox}; }
    TestDevice SignedInAgain(const std::shared_ptr<MemoryDeviceCloud>& cloud) const { return {*this, std::make_shared<TestConnection>(cloud->SignIn()), inbox}; }

    const std::shared_ptr<TestConnection> connection;
    const std::shared_ptr<TemporaryFolder> folder;
    const DeviceStorage storage;
    const std::shared_ptr<TestInbox> inbox;
    const std::shared_ptr<TestSettings> settings;
    /// Every device has one. Only a computer is ever asked for it.
    const std::shared_ptr<TestClipboard> clipboard;
    const std::shared_ptr<TestClock> clock;
    const Platform platform;
    const std::string name;
    const double pace;
    const std::unique_ptr<DeviceLink> link;

    DeviceSecretStore& secrets() const { return *storage.secrets(); }
    DeviceVault Vault() const {
        const auto vault = storage.Vault();
        REQUIRE(vault.has_value());
        return *vault;
    }
    DeviceVault::Sync Sync() const {
        const auto sync = Vault().sync;
        REQUIRE(sync.has_value());
        return *sync;
    }
    DeviceIdentity Identity() const { return Vault().Identity(); }
    DeviceId Id() const { return Identity().id(); }
    DeviceRecord OwnRecord() const {
        const auto vault = Vault();
        return {vault.Identity(), platform, vault.name, vault.sequence};
    }
    DeviceLinkState State() const { return link->State(); }
    PairingKind pairing() const { return State().pairing.kind; }
    std::optional<FailureKind> PairingFailure() const {
        const auto failure = State().pairing.failure;
        return failure ? std::optional(failure->kind) : std::nullopt;
    }
    SyncKind sync() const { return State().sync.kind; }
    std::optional<SyncTrouble> SyncProblem() const {
        const auto problem = State().sync.problem;
        return problem ? std::optional(problem->kind) : std::nullopt;
    }
    std::optional<ProblemKind> problem() const {
        const auto problem = State().problem;
        return problem ? std::optional(problem->kind) : std::nullopt;
    }
    std::optional<ErrorKind> ServiceProblem() const {
        const auto problem = State().problem;
        return problem && problem->error ? std::optional(problem->error->kind) : std::nullopt;
    }
    std::vector<TransferState> transfers() const {
        std::vector<TransferState> out;
        for (const auto& one : State().transfers) out.push_back(one.state);
        return out;
    }
    std::vector<LinkedDevice::Status> statuses() const {
        std::vector<LinkedDevice::Status> out;
        for (const auto& one : State().devices) out.push_back(one.status);
        return out;
    }
    std::size_t OutboxSize() const { return storage.Outbox().entries().size(); }

    std::string ShowCode() const {
        link->ShowCode();
        const auto state = State().pairing;
        REQUIRE(state.kind == PairingKind::Showing);
        return state.code;
    }
    bool IsAskedAbout(const TestDevice& guest) const {
        const auto state = State().pairing;
        return state.kind == PairingKind::Asking && state.name == guest.name && state.platform == guest.platform;
    }
    bool IsPairedWith(const std::string& other) const {
        const auto state = State().pairing;
        return state.kind == PairingKind::Paired && state.name == other;
    }
    /// As another process would find it.
    bool IsLockFree() const {
        if (!std::filesystem::exists(storage.directory() / "lock")) return true;
        return FileLock(storage.directory() / "lock").TryLock();
    }

  private:
    TestDevice(const TestDevice& other, std::shared_ptr<TestConnection> connection, std::shared_ptr<TestInbox> inbox)
        : connection(std::move(connection)), folder(other.folder), storage(other.storage), inbox(std::move(inbox)), settings(other.settings), clipboard(other.clipboard), clock(other.clock),
          platform(other.platform), name(other.name), pace(other.pace), link(MakeLink()) {}
    std::unique_ptr<DeviceLink> MakeLink() const {
        return std::make_unique<DeviceLink>(connection, storage, platform, name, inbox, settings, pace, [clock = clock] { return clock->now(); }, clipboard);
    }
};

/// Work on a thread of its own, waited for at the latest when the test ends.
inline std::future<void> Meanwhile(std::function<void()> work) { return std::async(std::launch::async, std::move(work)); }

/// Waits for what nobody waits for any more, such as a fetch that a pairing began. On a slow
/// machine it could still take in what the test is about to lose.
inline void Rest(std::initializer_list<const TestDevice*> devices) {
    for (const auto* device : devices) EVENTUALLY(!device->link->IsAtWork());
}

/// Nothing is under way any more when this returns.
inline void Pair(const TestDevice& host, const TestDevice& guest) {
    const auto code = host.ShowCode();
    guest.link->Scan(code);
    EVENTUALLY(host.IsAskedAbout(guest));
    host.link->AllowPairing();
    EVENTUALLY(guest.IsPairedWith(host.name));
    EVENTUALLY(host.IsPairedWith(guest.name));
    host.link->ClosePairing();
    guest.link->ClosePairing();
    // The computer answers hello. A phone that shows the code does not.
    if (IsComputer(host.platform)) {
        const auto id = host.Id();
        const auto is_answered = [&] {
            guest.link->Refresh();
            const auto vault = guest.Vault();
            const auto* peer = vault.FindPeer(id);
            return peer && !peer->needs_hello;
        };
        EVENTUALLY(is_answered());
        // Where a minute is short, hello may have been said twice before the answer came.
        host.link->Refresh();
    }
    Rest({&host, &guest});
}

/// A computer and a phone of one account. Their clocks stand still from the pairing on. A test
/// that waits for what a device does after some time, by itself, starts them again.
struct PairedDevices {
    explicit PairedDevices(const SettingValues& mac_settings = {}, const SettingValues& phone_settings = {})
        : mac(cloud, Platform::MacOs, "测试 Mac", mac_settings), phone(cloud, Platform::Ios, "测试 iPhone", phone_settings) {
        Pair(mac, phone);
        mac.clock->Stop();
        phone.clock->Stop();
    }
    const std::shared_ptr<MemoryDeviceCloud> cloud = std::make_shared<MemoryDeviceCloud>();
    const TestDevice mac, phone;
};

inline void Pass(double seconds, std::initializer_list<const TestDevice*> devices) {
    for (const auto* device : devices) device->clock->Pass(seconds);
}

/// The kind of refusal `work` ends with, or nothing.
template <typename Work> std::optional<DeviceSendError::Kind> SendRefusal(Work&& work) {
    try {
        work();
    } catch (const DeviceSendError& error) {
        return error.kind;
    }
    return std::nullopt;
}
template <typename Work> std::optional<ErrorKind> CloudRefusal(Work&& work) {
    try {
        work();
    } catch (const CloudError& error) {
        return error.kind;
    }
    return std::nullopt;
}
template <typename Work> std::optional<StorageError::Kind> StorageRefusal(Work&& work) {
    try {
        work();
    } catch (const StorageError& error) {
        return error.kind;
    }
    return std::nullopt;
}

} // namespace xsime::service::testing
