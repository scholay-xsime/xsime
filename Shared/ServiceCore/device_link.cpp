#include "device_link_body.hpp"
#include "text.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <random>

namespace xsime::service {
namespace {

using Lock = std::lock_guard<std::mutex>;
using ProblemKind = DeviceLinkProblem::Kind;
using SendKind = DeviceSendError::Kind;

/// Somewhere around 1, so that not all devices ask at the same moment.
double AboutOnce() {
    static thread_local std::minstd_rand random{std::random_device{}()};
    return std::uniform_real_distribution<double>(0.75, 1.25)(random);
}

DevicePairingFailure::Kind FailureFor(PairingMessage::Reason reason) {
    switch (reason) {
    case PairingMessage::Reason::ClocksDiffer: return DevicePairingFailure::Kind::ClocksDiffer;
    case PairingMessage::Reason::Removed: return DevicePairingFailure::Kind::RemovedBefore;
    case PairingMessage::Reason::CodeSeen: return DevicePairingFailure::Kind::CodeSeenElsewhere;
    case PairingMessage::Reason::None:
    case PairingMessage::Reason::Declined: break;
    }
    return DevicePairingFailure::Kind::Declined;
}

std::optional<DeviceRecord> ReadRecord(const Bytes& signed_record) {
    try {
        return DeviceRecord(signed_record);
    } catch (const ProtocolError&) {
        return std::nullopt;
    }
}

bool Allows(const std::optional<std::set<std::string>>& entitlements, const char* name) { return entitlements && entitlements->count(name) != 0; }

template <typename Test> std::vector<LinkedDevice> Those(const std::vector<LinkedDevice>& devices, Test&& test) {
    std::vector<LinkedDevice> out;
    std::copy_if(devices.begin(), devices.end(), std::back_inserter(out), std::forward<Test>(test));
    return out;
}

} // namespace

std::vector<LinkedDevice> DeviceLinkState::Recipients() const {
    using Status = LinkedDevice::Status;
    return Those(devices, [&](const auto& device) {
        return device.status == Status::Paired
               || (device.status == Status::Away && std::none_of(devices.begin(), devices.end(), [&](const auto& other) {
                       return other.status == Status::Paired && other.name == device.name && other.platform == device.platform;
                   }));
    });
}
std::vector<LinkedDevice> DeviceLinkState::Phones() const {
    return Those(Recipients(), [](const auto& device) { return !IsComputer(device.platform); });
}
std::vector<LinkedDevice> DeviceLinkState::Computers() const {
    return Those(Recipients(), [](const auto& device) { return IsComputer(device.platform); });
}

// The outside

DeviceLink::DeviceLink(std::shared_ptr<DeviceCloud> cloud, DeviceStorage storage, Platform platform, std::string name, std::shared_ptr<DeviceTextInbox> inbox,
                       std::shared_ptr<SyncedSettingsSource> settings, double pace, WallClock now, std::shared_ptr<DeviceClipboardSource> clipboard)
    : body_(std::make_unique<DeviceLinkBody>(std::move(cloud), std::move(storage), platform, std::move(name), std::move(inbox), std::move(settings), pace, std::move(now),
                                             std::move(clipboard))) {}
DeviceLink::~DeviceLink() = default;

void DeviceLink::Close() { body_->Close(); }
DeviceLinkState DeviceLink::State() const { return body_->Shown(); }
void DeviceLink::Observe(std::function<void(const DeviceLinkState&)> handler) { body_->Observe(std::move(handler)); }
bool DeviceLink::IsAtWork() const {
    const DeviceLinkBody::Call call(*body_);
    return body_->IsAtWork();
}
void DeviceLink::Start() {
    const DeviceLinkBody::Call call(*body_);
    body_->Start();
}
void DeviceLink::Stop() {
    body_->Soon([body = body_.get()] { body->Stop(); });
}
void DeviceLink::Look() {
    const DeviceLinkBody::Call call(*body_);
    body_->Look();
}
void DeviceLink::Refresh() {
    const DeviceLinkBody::Call call(*body_);
    body_->Refresh();
}
void DeviceLink::AccountChanged() {
    const DeviceLinkBody::Call call(*body_);
    body_->AccountChanged();
}
void DeviceLink::SignedOut() {
    const DeviceLinkBody::Call call(*body_);
    body_->SignedOut();
}
void DeviceLink::LoadDevices() {
    const DeviceLinkBody::Call call(*body_);
    body_->LoadDevices();
}
void DeviceLink::Rename(const std::string& name) {
    const DeviceLinkBody::Call call(*body_);
    body_->AskAgain();
    body_->Rename(name);
}
void DeviceLink::Remove(const DeviceId& device) {
    const DeviceId gone = device;
    const DeviceLinkBody::Call call(*body_);
    body_->AskAgain();
    body_->Remove(gone);
}
void DeviceLink::ShowCode() {
    const DeviceLinkBody::Call call(*body_);
    body_->AskAgain();
    body_->ShowCode();
}
void DeviceLink::AllowPairing() {
    const DeviceLinkBody::Call call(*body_);
    body_->AskAgain();
    body_->AllowPairing();
}
void DeviceLink::DeclinePairing() {
    const DeviceLinkBody::Call call(*body_);
    body_->DeclinePairing();
}
void DeviceLink::Scan(const std::string& text) {
    const DeviceLinkBody::Call call(*body_);
    body_->AskAgain();
    body_->Scan(text);
}
void DeviceLink::ClosePairing() {
    const DeviceLinkBody::Call call(*body_);
    body_->ClosePairing();
}
DeviceTransfer DeviceLink::Send(const std::string& text, const DeviceId& to, const std::string& title) {
    const DeviceLinkBody::Call call(*body_);
    body_->AskAgain();
    return body_->Send(text, to, title);
}
void DeviceLink::InboxHasRoom() {
    const DeviceLinkBody::Call call(*body_);
    body_->Fetch();
}
std::vector<DeviceClipboardItem> DeviceLink::RequestClipboard(const DeviceId& computer, std::size_t limit, double wait) {
    const DeviceId asked = computer;
    const DeviceLinkBody::Call call(*body_);
    body_->AskAgain();
    return body_->RequestClipboard(asked, limit, wait);
}
void DeviceLink::SetSync(bool is_on) {
    const DeviceLinkBody::Call call(*body_);
    body_->AskAgain();
    body_->SetSync(is_on);
}
void DeviceLink::ResetSync() {
    const DeviceLinkBody::Call call(*body_);
    body_->AskAgain();
    body_->ResetSync();
}
void DeviceLink::ClearSync() {
    const DeviceLinkBody::Call call(*body_);
    body_->AskAgain();
    body_->ClearSync();
}
void DeviceLink::SettingsChanged() {
    body_->Soon([body = body_.get()] { body->SettingsChanged(); });
}
void DeviceLink::SyncNow() {
    const DeviceLinkBody::Call call(*body_);
    body_->SyncNow();
}

// Threads

DeviceLinkBody::DeviceLinkBody(std::shared_ptr<DeviceCloud> cloud, DeviceStorage storage, Platform platform, std::string name, std::shared_ptr<DeviceTextInbox> inbox,
                               std::shared_ptr<SyncedSettingsSource> settings, double pace, WallClock now, std::shared_ptr<DeviceClipboardSource> clipboard)
    : cloud_(std::move(cloud)), storage_(std::move(storage)), platform_(platform), system_name_(DisplayName(name, Name(platform))), inbox_(std::move(inbox)),
      settings_(std::move(settings)), clipboard_(std::move(clipboard)), pace_(pace), now_(std::move(now)) {}

void DeviceLinkBody::Close() {
    std::list<Worker> workers;
    {
        const Lock lock(mutex_);
        is_closed_ = true;
        is_running_ = false;
        workers.swap(workers_);
    }
    closing_.Cancel();
    for (auto& worker : workers) worker.thread.join();
    visits_.WaitForOthers();
    {
        const Lock lock(errands_mutex_);
        errands_are_over_ = true;
        errands_changed_.notify_all();
    }
    if (errander_.joinable()) errander_.join();
    {
        const Lock lock(notices_mutex_);
        notices_are_over_ = true;
        notices_changed_.notify_all();
    }
    if (notifier_.joinable()) notifier_.join();
}

void DeviceLinkBody::Soon(std::function<void()> work) {
    {
        const Lock lock(errands_mutex_);
        if (errands_are_over_) return;
        errands_.push_back(std::move(work));
    }
    if (mutex_.try_lock()) {
        const Lock lock(mutex_, std::adopt_lock);
        return RunErrands();
    }
    // Whoever has the lock may be waiting for a question of the store for secrets.
    const Lock lock(errands_mutex_);
    if (errands_are_over_ || errands_.empty()) return;
    errands_changed_.notify_all();
    if (errander_.joinable()) return;
    errander_ = std::thread([this] {
        for (;;) {
            {
                std::unique_lock<std::mutex> waiting(errands_mutex_);
                errands_changed_.wait(waiting, [&] { return errands_are_over_ || !errands_.empty(); });
                if (errands_are_over_) return;
            }
            const Lock lock(mutex_);
            RunErrands();
        }
    });
}

void DeviceLinkBody::RunErrands() {
    for (;;) {
        std::function<void()> work;
        {
            const Lock lock(errands_mutex_);
            if (errands_.empty()) return;
            work = std::move(errands_.front());
            errands_.pop_front();
        }
        work();
    }
}

void DeviceLinkBody::Spawn(std::function<void()> work) {
    if (is_closed_) return;
    for (auto worker = workers_.begin(); worker != workers_.end();) {
        if (*worker->has_ended) {
            // It has let go of the lock, or is about to: there is nothing left for it to do.
            worker->thread.join();
            worker = workers_.erase(worker);
        } else {
            ++worker;
        }
    }
    const auto has_ended = std::make_shared<bool>(false);
    workers_.push_back({std::thread([this, has_ended, work = std::move(work)] {
                            const Lock lock(mutex_);
                            try {
                                work();
                            } catch (const std::exception&) {
                                // Called off. Everything else is dealt with where it happens.
                            }
                            *has_ended = true;
                        }),
                        has_ended});
}

bool DeviceLinkBody::SleepUntil(Instant at, const CancelToken& cancel) {
    return Outside([&] {
        for (;;) {
            const double left = std::chrono::duration<double>(at - ContinuousClock::now()).count();
            if (left <= 0) return !cancel.IsCancelled();
            // The clock that a wait goes by may stand still while the device sleeps.
            if (!cancel.Sleep(std::min(left, 60.0))) return false;
        }
    });
}

// State

void DeviceLinkBody::Observe(std::function<void(const DeviceLinkState&)> handler) {
    const auto observer = std::make_shared<const std::function<void(const DeviceLinkState&)>>(std::move(handler));
    const Lock lock(notices_mutex_);
    if (notices_are_over_) return;
    observers_.push_back(observer);
    notices_.emplace_back(observer, shown_);
    notices_changed_.notify_all();
    if (notifier_.joinable()) return;
    notifier_ = std::thread([this] {
        std::unique_lock<std::mutex> waiting(notices_mutex_);
        for (;;) {
            notices_changed_.wait(waiting, [&] { return notices_are_over_ || !notices_.empty(); });
            if (notices_are_over_) return;
            const auto [observer, state] = std::move(notices_.front());
            notices_.pop_front();
            waiting.unlock();
            (*observer)(state);
            waiting.lock();
        }
    });
}

void DeviceLinkBody::Publish(const std::function<void(DeviceLinkState&)>& change) {
    DeviceLinkState next = state_;
    if (change) change(next);
    next.is_signed_in = entitlements_.has_value();
    next.can_send = Allows(entitlements_, kRelayEntitlement);
    next.can_sync = Allows(entitlements_, kSyncEntitlement);
    next.name = vault_ ? vault_->name : system_name_;
    next.devices.clear();
    if (vault_) {
        const auto& peers = vault_->peers();
        for (auto peer = peers.rbegin(); peer != peers.rend(); ++peer) {
            const auto record = vault_->RecordOf(peer->id);
            if (!record) continue;
            LinkedDevice device{peer->id, record->ShownName(), record->platform(), LinkedDevice::Status::Paired, peer->paired_at};
            const auto seen = listed_ ? listed_->find(peer->id) : std::map<DeviceId, LinkedDevice>::iterator();
            const bool is_listed = listed_ && seen != listed_->end();
            if (is_listed) device.last_seen = seen->second.last_seen;
            if (!peer->confirmed) device.status = LinkedDevice::Status::Waiting;
            else if (listed_ && !is_listed) device.status = LinkedDevice::Status::Away;
            next.devices.push_back(std::move(device));
        }
    }
    next.unpaired.clear();
    if (listed_)
        for (const auto& [id, device] : *listed_)
            if (!vault_ || !vault_->FindPeer(id)) next.unpaired.push_back(device);
    std::stable_sort(next.unpaired.begin(), next.unpaired.end(), [](const auto& a, const auto& b) { return b.last_seen < a.last_seen; });
    if (!IsSyncOn()) next.sync = {};
    else if (next.sync.kind == SettingsSyncState::Kind::Off) next.sync = {SettingsSyncState::Kind::Working};
    // It stands until the clock is right, whatever the service answers to other things.
    if (!next.problem || next.problem->kind == ProblemKind::ClockBehind)
        next.problem = is_clock_behind_ ? std::optional(DeviceLinkProblem{ProblemKind::ClockBehind}) : std::nullopt;
    if (!(next == state_)) {
        ++next.revision;
        state_ = std::move(next);
        const Lock lock(notices_mutex_);
        shown_ = state_;
        for (const auto& observer : observers_) notices_.emplace_back(observer, shown_);
        if (!observers_.empty()) notices_changed_.notify_all();
    }
    ReconsiderConnection();
}

void DeviceLinkBody::SetProblem(std::optional<DeviceLinkProblem> problem) {
    Publish([&](auto& state) { state.problem = std::move(problem); });
}

void DeviceLinkBody::ShowTransfers(const DeviceOutbox& outbox) {
    // Reading a device's name checks the signature on its record: once for all texts to it.
    std::map<DeviceId, std::string> names;
    std::vector<DeviceTransfer> transfers;
    for (auto entry = outbox.entries().rbegin(); entry != outbox.entries().rend(); ++entry) {
        if (entry->kind.type != Kind::Type::Text) continue;
        auto name = names.find(entry->recipient);
        if (name == names.end()) name = names.emplace(entry->recipient, ShownName(entry->recipient)).first;
        transfers.push_back(Transfer(*entry, name->second));
    }
    is_clock_behind_ = outbox.IsClockBehind(Time());
    Publish([&](auto& state) { state.transfers = std::move(transfers); });
}

std::string DeviceLinkBody::ShownName(const DeviceId& device) const {
    const auto record = vault_ ? vault_->RecordOf(device) : std::nullopt;
    return record ? record->ShownName() : std::string();
}

DeviceTransfer DeviceLinkBody::Transfer(const DeviceOutbox::Entry& entry, std::string name) const {
    using State = DeviceTransfer::State;
    using Type = DeviceOutbox::State::Type;
    using Reason = DeviceReceipt::Reason;
    DeviceTransfer transfer{Base64Encode(entry.id), entry.recipient, std::move(name), entry.created_at, State::Refused};
    switch (entry.state.type) {
    case Type::Waiting:
    case Type::Sent: transfer.state = Time() > entry.expires_at ? State::Expired : entry.state.type == Type::Waiting ? State::Waiting : State::Sent; break;
    case Type::Accepted: transfer.state = State::Delivered; break;
    case Type::Rejected:
        if (entry.state.reason == Reason::TooLarge) transfer.state = State::TooLong;
        if (entry.state.reason == Reason::Blocked) transfer.state = State::Blocked;
        if (entry.state.reason == Reason::Unsupported) transfer.state = State::Unsupported;
        if (entry.state.reason == Reason::Uncertain) transfer.state = State::Uncertain;
        break;
    case Type::Failed:
        transfer.state = State::Failed;
        transfer.failure = entry.state.failure;
        break;
    }
    return transfer;
}

void DeviceLinkBody::Note(const std::exception_ptr& error) {
    try {
        std::rethrow_exception(error);
    } catch (const CloudError& failure) {
        if (failure.kind == ErrorKind::SignedOut) entitlements_.reset();
        if (failure.kind == ErrorKind::NotRegistered || failure.kind == ErrorKind::DeviceBound || failure.kind == ErrorKind::SignedOut) is_registered_ = false;
        // Without keys there is nothing to be told about: they were deleted while this ran.
        SetProblem(failure.kind == ErrorKind::SignedOut || !vault_ ? std::nullopt : std::optional(DeviceLinkProblem{ProblemKind::Service, failure}));
    } catch (const StorageError& failure) {
        SetProblem(DeviceLinkProblem{failure.kind == StorageError::Kind::Newer ? ProblemKind::NewerData : ProblemKind::Storage});
    } catch (const CancelledError&) {
    } catch (...) {
        SetProblem(DeviceLinkProblem{ProblemKind::Storage});
    }
}

// Stored state

void DeviceLinkBody::Keep(const DeviceVault& next) {
    if (vault_ && *vault_ == next) return;
    storage_.Save(next);
    vault_ = next;
}

DeviceVault DeviceLinkBody::OwnVault() {
    return Alone([&] {
        if (auto stored = storage_.Vault()) {
            vault_ = stored;
            return *stored;
        }
        is_registered_ = false;
        const DeviceVault made(DeviceIdentity::Create(), storage_.host(), system_name_);
        storage_.Begin(made);
        vault_ = made;
        return made;
    });
}

void DeviceLinkBody::Forget() {
    Alone([&] { Erase(); });
    ShowForgotten();
}

void DeviceLinkBody::Erase() {
    storage_.Erase();
    vault_.reset();
    is_registered_ = false;
    listed_.reset();
    used_hosts_.clear();
    used_guests_.clear();
}

void DeviceLinkBody::ShowForgotten() {
    EndPairing(DevicePairingState());
    is_clock_behind_ = false;
    Publish([](auto& state) {
        state.transfers.clear();
        state.problem.reset();
    });
}

// Life

void DeviceLinkBody::Start() {
    is_running_ = !is_closed_;
    is_replaced_ = false;
    Look();
}

void DeviceLinkBody::Stop() {
    is_running_ = false;
    if (alarm_) alarm_->source.Cancel();
    alarm_.reset();
    ReconsiderConnection();
}

void DeviceLinkBody::Look() {
    try {
        // Throws when nobody can tell: what was known of the sign-in stands then.
        entitlements_ = Outside([&] { return cloud_->Entitlements(); });
        SettleKeys();
        // Now, and not with the first message: whatever was written before a record of seen
        // messages was started anew has to be refused.
        if (storage_.NeedsRepair(Clock())) Alone([&] { storage_.Repair(Clock()); });
        vault_ = storage_.Vault();
        if (vault_) {
            auto outbox = storage_.Outbox();
            outbox.Prune(Time());
            ShowTransfers(outbox);
        }
        Publish([](auto& state) {
            state.is_loaded = true;
            if (state.problem && (state.problem->kind == ProblemKind::Storage || state.problem->kind == ProblemKind::NewerData)) state.problem.reset();
        });
    } catch (const std::exception&) {
        Publish([](auto& state) { state.is_loaded = true; });
        NoteCurrent();
        // The keyring may be opened a while after the program has started.
        RetryLater(std::current_exception());
    }
}

void DeviceLinkBody::Refresh() {
    is_replaced_ = false;
    Round();
}

void DeviceLinkBody::Round() {
    Look();
    if (!entitlements_ || !vault_) return;
    Fetch();
    Flush();
    SyncNow();
}

void DeviceLinkBody::AccountChanged() {
    is_registered_ = false;
    listed_.reset();
    Refresh();
}

void DeviceLinkBody::SignedOut() {
    entitlements_.reset();
    try {
        Forget();
    } catch (const std::exception&) {
        NoteCurrent();
    }
    Publish();
}

void DeviceLinkBody::SettleKeys() {
    if (!entitlements_ || !Outside([&] { return cloud_->MayKeysBeLost(); })) return;
    // Throws when they cannot be read now. It is looked at again then, also after a restart.
    const bool are_gone = Alone([&] {
        for (int looks = 0; looks < 3; ++looks) {
            if (looks > 0 && !closing_.token().Sleep(0.2)) throw CancelledError();
            if (!storage_.AreKeysSealed()) return false;
        }
        Erase();
        return true;
    });
    if (are_gone) ShowForgotten();
    Outside([&] { cloud_->KeysAreSettled(); });
}

bool DeviceLinkBody::IsPairing() const {
    switch (state_.pairing.kind) {
    case PairingKind::Showing:
    case PairingKind::Asking:
    case PairingKind::Confirming:
    case PairingKind::Waiting: return true;
    case PairingKind::Idle:
    case PairingKind::Paired:
    case PairingKind::Failed: break;
    }
    return false;
}

void DeviceLinkBody::ReconsiderConnection() {
    const bool is_wanted = is_running_ && !is_replaced_ && entitlements_ && (IsPairing() || !used_hosts_.empty() || (vault_ && !vault_->peers().empty()) || IsSyncOn());
    if (is_wanted && !connection_) {
        connection_.emplace(std::vector<CancelToken>{closing_.token()});
        Spawn([this, cancel = connection_->token()] { Listen(cancel); });
    } else if (!is_wanted && connection_) {
        connection_->Cancel();
        connection_.reset();
    }
}

void DeviceLinkBody::Listen(const CancelToken& cancel) {
    int failures = 0;
    while (!cancel.IsCancelled()) {
        const Instant start = ContinuousClock::now();
        try {
            Register();
            Outside([&] {
                cloud_->Events(
                    [&](CloudEvent event) {
                        const Lock lock(mutex_);
                        // Closed here while it was busy with the last event. If it hears now that it was
                        // replaced, that is by the connection this device itself has opened since.
                        if (cancel.IsCancelled()) return false;
                        Take(event);
                        return true;
                    },
                    cancel);
            });
        } catch (const std::exception&) {
            if (!cancel.IsCancelled()) NoteCurrent();
            // The keys, or the sign-in, are gone: whatever brings them back starts this again.
            if (!entitlements_) break;
        }
        if (is_replaced_ || cancel.IsCancelled()) break;
        // One that held for a while starts over. One that is cut at once slows down.
        failures = ContinuousClock::now() - start > Span(60) ? 1 : failures + 1;
        const double wait = std::min(60.0, pace_ / 2 * std::pow(2, std::min(failures, 10) - 1));
        // A connection that cannot be held is made up for by asking.
        if (SleepUntil(ContinuousClock::now() + Span(wait * AboutOnce()), cancel) && failures > 1) {
            Fetch();
            Flush();
        }
    }
    if (!cancel.IsCancelled()) connection_.reset();
}

void DeviceLinkBody::Take(CloudEvent event) {
    switch (event) {
    case CloudEvent::Ready:
        is_fresh_start_ = true;
        LoadDevices();
        Fetch();
        Flush();
        SyncNow();
        break;
    case CloudEvent::Relay: Fetch(); break;
    case CloudEvent::Storage: SyncNow(); break;
    case CloudEvent::Devices:
        LoadDevices();
        if (state_.sync.kind == SettingsSyncState::Kind::WaitingForKey) SyncNow();
        break;
    case CloudEvent::Replaced:
        is_replaced_ = true;
        Wake(2 * Minute());
        break;
    }
}

void DeviceLinkBody::Wake(double seconds) {
    if (!is_running_) return;
    const Instant at = ContinuousClock::now() + Span(seconds);
    if (alarm_ && alarm_->at <= at) return;
    if (alarm_) alarm_->source.Cancel();
    alarm_.reset();
    alarm_.emplace(Alarm{at, CancelSource({closing_.token()})});
    Spawn([this, at, cancel = alarm_->source.token()] {
        if (!SleepUntil(at, cancel)) return;
        alarm_.reset();
        Round();
        if (is_replaced_) Wake(2 * Minute());
    });
}

void DeviceLinkBody::RetryLater(const std::exception_ptr& error) {
    bool helps = false;
    try {
        std::rethrow_exception(error);
    } catch (const CloudError& failure) {
        helps = failure.kind == ErrorKind::Offline || failure.kind == ErrorKind::Busy || failure.kind == ErrorKind::NotRegistered;
    } catch (const StorageError& failure) {
        helps = failure.kind == StorageError::Kind::Unavailable;
    } catch (...) {
    }
    if (helps) Wake(Minute() * AboutOnce());
}

// This device at the service

DeviceVault DeviceLinkBody::Register() {
    if (const auto other = registering_) {
        changed_.wait(mutex_, [&] { return other->is_done; });
        if (other->error) std::rethrow_exception(other->error);
        return *other->vault;
    }
    const auto mine = std::make_shared<Registering>();
    registering_ = mine;
    try {
        mine->vault = RegisterNow();
    } catch (...) {
        mine->error = std::current_exception();
    }
    mine->is_done = true;
    registering_.reset();
    changed_.notify_all();
    if (mine->error) std::rethrow_exception(mine->error);
    return *mine->vault;
}

DeviceVault DeviceLinkBody::RegisterNow() {
    auto granted = Outside([&] { return cloud_->Entitlements(); });
    if (!granted) throw CloudError(ErrorKind::SignedOut);
    entitlements_ = std::move(granted);
    DeviceVault own = OwnVault();
    if (is_registered_) return own;
    const auto list = Outside([&] { return cloud_->Devices(closing_.token()); });
    if (list.account != own.account) {
        // Keys and trust belong to one account.
        if (own.account) {
            Forget();
            OwnVault();
        }
        own = ChangeVault([&](auto& vault) { vault.account = list.account; });
    }
    const std::string name = own.chosen_name.value_or(system_name_);
    const auto mine = std::find_if(list.devices.begin(), list.devices.end(), [](const auto& device) { return device.is_current; });
    if (const auto current = mine == list.devices.end() ? std::nullopt : ReadRecord(mine->record)) {
        if (current->id() != own.Identity().id()) throw CloudError(ErrorKind::DeviceBound);
        if (current->sequence() == own.sequence && current->name() == name && own.name == name) {
            is_registered_ = true;
            TakeList(list);
            return own;
        }
    }
    Announce(name);
    is_registered_ = true;
    TakeList(list);
    if (!vault_) throw StorageError(StorageError::Kind::Unavailable);
    return *vault_;
}

void DeviceLinkBody::Announce(const std::string& name) {
    // How far the service's number for this device's record may be ahead of the one here. More
    // is not a count that was lost, and to follow it would use up all numbers there are.
    constexpr std::uint64_t kMaximumLead = 1'000'000;
    for (int attempt = 0; attempt < 4; ++attempt) {
        const auto own = ChangeVault([&](auto& vault) {
            ++vault.sequence;
            vault.name = name;
        });
        try {
            const Bytes record = OwnRecord(own).signed_bytes();
            Outside([&] { cloud_->Register(record, closing_.token()); });
            return;
        } catch (const CloudError& error) {
            if (error.kind == ErrorKind::StaleRecord && error.sequence <= own.sequence + kMaximumLead) {
                ChangeVault([&](auto& vault) { vault.sequence = std::max(vault.sequence, error.sequence); });
            } else if (error.kind == ErrorKind::DeviceRemoved) {
                // Another device of the account removed this one, which is for good. It starts
                // anew, with nobody it trusts and nobody who trusts it.
                Forget();
                OwnVault();
                ChangeVault([&](auto& vault) { vault.account = own.account; });
            } else {
                throw;
            }
        }
    }
    throw CloudError(ErrorKind::Busy);
}

/// Reads the service's list. It says who is signed in and what they call themselves. It never
/// makes a device trusted.
void DeviceLinkBody::TakeList(const CloudDeviceList& list) {
    if (!vault_) return;
    const DeviceId me = vault_->Identity().id();
    std::map<DeviceId, LinkedDevice> seen;
    for (const auto& device : list.devices) {
        const auto record = ReadRecord(device.record);
        if (!record || record->id() == me) continue;
        seen.insert_or_assign(record->id(),
                              LinkedDevice{record->id(), record->ShownName(), record->platform(), LinkedDevice::Status::Unpaired, std::nullopt, device.last_seen});
    }
    listed_ = std::move(seen);
}

void DeviceLinkBody::LoadDevices() {
    try {
        Register();
        const auto list = Outside([&] { return cloud_->Devices(closing_.token()); });
        TakeList(list);
        ChangeVault([&](auto& vault) {
            for (const auto& device : list.devices)
                if (const auto record = ReadRecord(device.record)) vault.Renew(*record);
        });
        Publish([](auto& state) {
            if (state.problem && state.problem->kind != ProblemKind::Clock) state.problem.reset();
        });
    } catch (const std::exception&) {
        NoteCurrent();
    }
}

void DeviceLinkBody::Rename(const std::string& name) {
    try {
        Register();
        const std::string chosen = DisplayName(name, "");
        ChangeVault([&](auto& vault) { vault.chosen_name = chosen.empty() ? std::nullopt : std::optional(chosen); });
        Announce(chosen.empty() ? system_name_ : chosen);
        SetProblem(std::nullopt);
    } catch (const std::exception&) {
        NoteCurrent();
    }
}

// Removing

void DeviceLinkBody::Remove(const DeviceId& device) {
    try {
        const bool is_waiting = Locked([&](const DeviceVault& stored) {
            if (device == stored.Identity().id()) return false;
            // It has not answered yet, so nobody else has heard of it, nor does the user mean for good.
            const auto* peer = stored.FindPeer(device);
            if (peer && !peer->confirmed) return true;
            DeviceVault next = stored;
            Drop(device, Time(), next);
            auto& reports = next.removals_to_report;
            if (std::find(reports.begin(), reports.end(), device) == reports.end()) reports.push_back(device);
            next.Announce(device, next.sync && next.sync->IsReplacingKey());
            Keep(next);
            return false;
        });
        if (is_waiting) {
            Withdraw(device);
        } else {
            if (listed_) listed_->erase(device);
            Publish();
        }
    } catch (const std::exception&) {
        NoteCurrent();
    }
    Flush();
    SyncNow();
}

void DeviceLinkBody::Drop(const DeviceId& device, std::optional<WallTime> replacing_key_from, DeviceVault& vault) {
    vault.Remove(device, replacing_key_from);
    DropMail(device);
}

void DeviceLinkBody::Learn(const DeviceId& device, const DeviceId& source, bool rotates, std::optional<WallTime> replacing_key_from, DeviceVault& vault) {
    Drop(device, replacing_key_from, vault);
    vault.Announce(device, rotates || (vault.sync && vault.sync->IsReplacingKey()), source);
}

void DeviceLinkBody::DropMail(const DeviceId& device) {
    auto outbox = storage_.Outbox();
    outbox.RemoveAll(device);
    storage_.Save(outbox);
    ShowTransfers(outbox);
}

// Pairing

void DeviceLinkBody::ShowCode() {
    ClosePairing();
    try {
        const auto own = Register();
        if (!Allows(entitlements_, kRelayEntitlement)) throw CloudError(ErrorKind::Membership);
        host_.emplace(own.Identity(), OwnRecord(own));
        Publish([&](auto& state) {
            state.pairing = DevicePairingState::Showing(host_->code().text(), Time() + PairingCode::kLifetime);
            state.problem.reset();
        });
        WatchPairing();
    } catch (const std::exception&) {
        FailPairing(std::current_exception());
    }
}

void DeviceLinkBody::AllowPairing() {
    if (!host_ || state_.pairing.kind != PairingKind::Asking) return;
    const std::string name = state_.pairing.name;
    try {
        PairingHost asked = *host_;
        const auto [device, answer] = asked.Allow(Time());
        // Trusted first, told second: an answer to a phone this device does not know would mislead it.
        host_.reset();
        asked_at_.reset();
        Locked([&, &device = device](const DeviceVault& stored) {
            DeviceVault next = stored;
            next.Add(device, false, Time());
            Keep(next);
        });
        host_ = asked;
        pairing_device_ = device.id();
        Publish([&](auto& state) { state.pairing = DevicePairingState::Confirming(name); });
        TryToDeliver(answer, device.id());
        // It may have signed in only after the list was read.
        LoadDevices();
    } catch (const std::exception&) {
        FailPairing(std::current_exception());
    }
}

void DeviceLinkBody::Refuse(const DevicePairingState& result) {
    if (!host_ || state_.pairing.kind != PairingKind::Asking) return;
    std::optional<std::pair<DeviceId, Bytes>> refusal;
    try {
        refusal = host_->Decline(PairingMessage::Reason::Declined, Time());
    } catch (const ProtocolError&) {
    }
    EndPairing(result);
    if (refusal) TryToDeliver(refusal->second, refusal->first);
}

void DeviceLinkBody::Scan(const std::string& text) {
    EndPairing(DevicePairingState());
    try {
        // Read first: a picture of something else must not make this a device.
        const auto code = PairingCode::Scanned(text);
        // Its keys are not wanted here any more, and asking would not change that.
        if (const auto stored = storage_.Vault(); stored && stored->IsRemoved(code.computer())) return EndPairing(FailureKind::ComputerRemovedBefore);
        const auto own = Register();
        const PairingGuest guest(text, own.Identity(), OwnRecord(own), Time());
        guest_ = guest;
        Publish([](auto& state) {
            state.pairing = {PairingKind::Waiting};
            state.problem.reset();
        });
        Deliver(guest.request(), guest.code().computer());
        WatchPairing();
    } catch (const std::exception&) {
        FailPairing(std::current_exception());
    }
}

void DeviceLinkBody::ClosePairing() {
    if (state_.pairing.kind == PairingKind::Asking) Refuse({});
    else EndPairing(DevicePairingState());
}

void DeviceLinkBody::EndPairing(const DevicePairingState& result) {
    const DevicePairingState shown = result; // it may be a part of what changes here
    if (host_ && !host_->IsOpen()) {
        used_hosts_.push_back(*host_);
        DropUsedCodesLater();
    }
    host_.reset();
    guest_.reset();
    asked_at_.reset();
    pairing_device_.reset();
    if (pairing_watch_) pairing_watch_->Cancel();
    pairing_watch_.reset();
    Publish([&](auto& state) { state.pairing = shown; });
}

void DeviceLinkBody::DropUsedCodesLater() {
    // Whichever was used last is also the last whose time is up.
    if (used_codes_) used_codes_->Cancel();
    used_codes_.emplace(std::vector<CancelToken>{closing_.token()});
    Spawn([this, at = ContinuousClock::now() + Span(PairingCode::kLifetime + 1), cancel = used_codes_->token()] {
        if (!SleepUntil(at, cancel)) return;
        used_codes_.reset();
        DropExpiredCodes();
        ReconsiderConnection();
    });
}

void DeviceLinkBody::DropExpiredCodes() {
    const auto drop = [](auto& used) { used.erase(std::remove_if(used.begin(), used.end(), [](const auto& one) { return one.IsExpired(); }), used.end()); };
    drop(used_hosts_);
    drop(used_guests_);
}

void DeviceLinkBody::FailPairing(const std::exception_ptr& error) {
    DevicePairingFailure failure{FailureKind::Storage};
    try {
        std::rethrow_exception(error);
    } catch (const ProtocolError& reason) {
        failure.kind = reason.fault() == Fault::Expired              ? FailureKind::Expired
                       : reason.fault() == Fault::UnsupportedVersion ? FailureKind::NeedsUpdate
                                                                     : FailureKind::NotACode;
    } catch (const CloudError& reason) {
        if (reason.kind == ErrorKind::UnknownRecipient) failure.kind = FailureKind::OtherAccount;
        else failure = {FailureKind::Service, reason};
    } catch (const CancelledError&) {
        failure.kind = FailureKind::Expired;
    } catch (...) {
    }
    EndPairing(DevicePairingState::Failed(failure));
}

void DeviceLinkBody::Deliver(const Bytes& message, const DeviceId& to) {
    Outside([&, message = message, to = to] { cloud_->Send(message, TheCrypto().Sha256(message).substr(0, 16), to, std::nullopt, closing_.token()); });
}

void DeviceLinkBody::TryToDeliver(const Bytes& message, const DeviceId& to) {
    try {
        Deliver(message, to);
    } catch (const std::exception&) {
    }
}

void DeviceLinkBody::WatchPairing() {
    if (pairing_watch_) pairing_watch_->Cancel();
    pairing_watch_.emplace(std::vector<CancelToken>{closing_.token()});
    Spawn([this, cancel = pairing_watch_->token()] {
        for (int round = 1; SleepUntil(ContinuousClock::now() + Span(pace_), cancel) && WatchPairingOnce(round); ++round) {}
    });
}

bool DeviceLinkBody::WatchPairingOnce(int round) {
    const bool is_over = (host_ && host_->IsExpired()) || (guest_ && guest_->IsExpired());
    // How long the user is asked about a phone. Less than the phone waits for an answer.
    constexpr double kAskingMinutes = 4;
    if (state_.pairing.kind == PairingKind::Asking && (is_over || (asked_at_ && ContinuousClock::now() - *asked_at_ >= Span(Minute() * kAskingMinutes)))) {
        // Nobody is there to say yes or no. The phone must not go on waiting for it.
        Refuse(DevicePairingState::Failed(FailureKind::Expired));
        return false;
    }
    if (is_over) {
        if (state_.pairing.kind == PairingKind::Confirming) EndPairing(DevicePairingState());
        else EndPairing(FailureKind::Expired);
        return false;
    }
    if (!IsPairing()) return false;
    if (guest_ && round % 8 == 0) TryToDeliver(guest_->request(), guest_->code().computer());
    // Only when none is under way: a slow one would be asked for again and again, and never end.
    if (!is_fetching_) Fetch();
    return IsPairing();
}

void DeviceLinkBody::ReceivePairing(const Bytes& data) {
    using HostEvent = PairingHost::Event::Kind;
    using GuestEvent = PairingGuest::Event::Kind;
    DropExpiredCodes();
    const std::set<DeviceId> removed = vault_ ? std::set<DeviceId>(vault_->removed().begin(), vault_->removed().end()) : std::set<DeviceId>();
    const RecordLookup stored = [this](const DeviceId& device) { return vault_ ? vault_->RecordOf(device) : std::nullopt; };
    const auto receive = [&](PairingHost& host) {
        try {
            return host.Receive(data, stored, removed, Time());
        } catch (const ProtocolError& error) {
            return PairingHost::Event{HostEvent::Ignored, error.fault()};
        }
    };
    for (auto& used : used_hosts_) {
        const auto event = receive(used);
        if (event.kind == HostEvent::Conflict) return CodeWasSeen(event.device, event.refusals);
        if (event.kind == HostEvent::Answer) return TryToDeliver(event.answer, *event.device);
    }
    if (host_) {
        const auto event = receive(*host_);
        switch (event.kind) {
        case HostEvent::Ask:
            asked_at_ = ContinuousClock::now();
            Publish([&](auto& state) { state.pairing = DevicePairingState::Asking(event.name, event.platform); });
            break;
        case HostEvent::Answer:
            TryToDeliver(event.answer, *event.device);
            if (event.refused != PairingMessage::Reason::None) EndPairing(FailureFor(event.refused));
            break;
        case HostEvent::Conflict: CodeWasSeen(event.device, event.refusals); break;
        case HostEvent::Ignored: break;
        }
        return;
    }
    if (guest_) {
        const PairingGuest current = *guest_;
        const auto event = current.Receive(data, stored);
        if (event.kind == GuestEvent::Accepted) return Accept(*event.record, current);
        if (event.kind == GuestEvent::Declined) return event.reason == PairingMessage::Reason::Removed ? Leave() : EndPairing(FailureFor(event.reason));
    }
    for (std::size_t index = 0; index < used_guests_.size(); ++index) {
        // It had said yes, and takes it back.
        const auto event = used_guests_[index].Receive(data, stored);
        if (event.kind != GuestEvent::Declined) continue;
        const PairingCode code = used_guests_[index].code();
        used_guests_.erase(std::remove_if(used_guests_.begin(), used_guests_.end(), [&](const auto& guest) { return guest.code() == code; }), used_guests_.end());
        TakeBack(code.computer());
        if (!IsPairing()) Publish([&](auto& state) { state.pairing = DevicePairingState::Failed(FailureFor(event.reason)); });
        return SyncNow();
    }
}

void DeviceLinkBody::CodeWasSeen(const std::optional<DeviceId>& allowed, const std::vector<PairingHost::Answered>& refusals) {
    EndPairing(FailureKind::CodeSeenElsewhere);
    if (allowed) TakeBack(*allowed);
    for (const auto& refusal : refusals) TryToDeliver(refusal.answer, refusal.device);
    if (allowed) SyncNow();
}

void DeviceLinkBody::Withdraw(const DeviceId& device) {
    TakeBack(device);
    std::optional<Bytes> refusal;
    const auto decline = [&](PairingHost& host) {
        try {
            refusal = host.Decline(PairingMessage::Reason::Declined, Time()).second;
        } catch (const ProtocolError&) {
        }
    };
    if (host_ && host_->Allowed() == device) {
        decline(*host_);
        EndPairing(DevicePairingState());
    } else {
        const auto used = std::find_if(used_hosts_.begin(), used_hosts_.end(), [&](const auto& host) { return host.Allowed() == device && !host.IsExpired(); });
        if (used != used_hosts_.end()) decline(*used);
    }
    // It listens for as long as the code is good. Later there is nothing it would believe.
    if (refusal) TryToDeliver(*refusal, device);
}

void DeviceLinkBody::TakeBack(const DeviceId& device) {
    try {
        Locked([&](const DeviceVault& stored) {
            DeviceVault next = stored;
            next.Revoke(device, Time());
            DropMail(device);
            Keep(next);
        });
        Publish();
    } catch (const std::exception&) {
        NoteCurrent();
    }
}

void DeviceLinkBody::Accept(const DeviceRecord& computer, const PairingGuest& guest) {
    try {
        Locked([&](const DeviceVault& stored) {
            DeviceVault next = stored;
            next.Add(computer, true, Time());
            Keep(next);
        });
        EndPairing(DevicePairingState::Paired(computer.ShownName()));
        used_guests_.push_back(guest.Accepted());
        DropUsedCodesLater();
        // Says hello, which is what the computer waits for.
        Flush();
    } catch (const std::exception&) {
        FailPairing(std::current_exception());
    }
}

void DeviceLinkBody::Leave() {
    try {
        Outside([&] { cloud_->SignOut(); });
        entitlements_.reset();
        Forget();
        EndPairing(FailureKind::RemovedBefore);
    } catch (const std::exception&) {
        FailPairing(std::current_exception());
    }
}

void DeviceLinkBody::FinishPairing(const DeviceId& device) {
    const auto* peer = vault_ ? vault_->FindPeer(device) : nullptr;
    if (device == pairing_device_ && peer && peer->confirmed && state_.pairing.kind == PairingKind::Confirming) EndPairing(DevicePairingState::Paired(state_.pairing.name));
}

// Sending

DeviceTransfer DeviceLinkBody::Send(const std::string& text, const DeviceId& to, const std::string& title) {
    if (Trimmed(text).empty()) throw DeviceSendError(SendKind::Empty);
    if (text.size() > DeviceMessage::kMaximumTextBytes || CharacterCount(text) > DeviceLink::kMaximumCharacters) throw DeviceSendError(SendKind::TooLong);
    try {
        entitlements_ = Outside([&] { return cloud_->Entitlements(); });
    } catch (const std::exception&) {
        // The sign-in cannot be read now.
        throw DeviceSendError(SendKind::Storage);
    }
    if (!entitlements_) throw DeviceSendError(SendKind::SignedOut);
    if (!Allows(entitlements_, kRelayEntitlement)) throw DeviceSendError(SendKind::Membership);
    Bytes id;
    try {
        id = Locked([&](const DeviceVault& stored) {
            const auto* peer = stored.FindPeer(to);
            if (!peer) throw DeviceSendError(SendKind::NotPaired);
            if (!peer->confirmed) throw DeviceSendError(SendKind::NotConfirmed);
            const auto queued = Queue(DeviceMessage::Text(PrefixBytes(title, DeviceMessage::kMaximumTitleBytes), text), Kind::Text(), to, stored);
            if (!queued) throw DeviceSendError(SendKind::NotPaired);
            return *queued;
        });
    } catch (const DeviceSendError&) {
        throw;
    } catch (const CloudError& error) {
        throw DeviceSendError(error.kind == ErrorKind::NotRegistered ? SendKind::NotPaired : SendKind::Storage);
    } catch (const std::exception&) {
        throw DeviceSendError(SendKind::Storage);
    }
    Flush();
    try {
        const auto outbox = storage_.Outbox();
        if (const auto* entry = outbox.Find(id)) return Transfer(*entry, ShownName(to));
    } catch (const StorageError&) {
    }
    throw DeviceSendError(SendKind::Storage);
}

std::optional<Bytes> DeviceLinkBody::Queue(const DeviceMessage& message, const Kind& kind, const DeviceId& to, const DeviceVault& vault) {
    const auto recipient = vault.RecordOf(to);
    if (!recipient) return std::nullopt;
    auto outbox = storage_.Outbox();
    outbox.Prune(Time());
    if (kind.type == Kind::Type::Answer && outbox.Contains(kind, to)) return std::nullopt;
    // Only the latest is of any use.
    if (kind.type == Kind::Type::Key) outbox.RemoveKeys(to);
    const auto sealed = Envelope::Seal(message, vault.Identity(), *recipient, Time());
    outbox.Add(sealed, kind, Time());
    storage_.Save(outbox);
    ShowTransfers(outbox);
    return sealed.id;
}

DeviceOutbox DeviceLinkBody::StockedOutbox(const DeviceVault& stored) {
    const auto before = storage_.Outbox();
    const auto identity = stored.Identity();
    auto outbox = before;
    outbox.Prune(Time());
    const auto is_confirmed = [&](const DeviceId& device) {
        const auto* peer = stored.FindPeer(device);
        return peer && peer->confirmed;
    };
    DeviceOutbox::Standing standing;
    for (const auto& notice : stored.notices())
        if (is_confirmed(notice.recipient)) standing.emplace_back(Kind::Removal(notice.removed, notice.rotates), notice.recipient);
    for (const auto& peer : stored.peers())
        if (peer.confirmed && peer.needs_hello) standing.emplace_back(Kind::Hello(), peer.id);
    if (stored.sync && stored.sync->wanted)
        for (const auto& peer : stored.peers())
            if (peer.confirmed) standing.emplace_back(Kind::KeyRequest(*stored.sync->wanted), peer.id);
    outbox.Keep(standing);
    for (const auto& [kind, recipient] : standing) {
        if (outbox.Contains(kind, recipient)) continue;
        const auto message = kind.Message();
        const auto record = stored.RecordOf(recipient);
        if (message && record) outbox.Add(Envelope::Seal(*message, identity, *record, Time()), kind, Time());
    }
    if (outbox != before) storage_.Save(outbox);
    ShowTransfers(outbox);
    return outbox;
}

void DeviceLinkBody::Flush() {
    if (const auto other = flushing_) {
        flush_again_ = true;
        changed_.wait(mutex_, [&] { return *other; });
        return;
    }
    const auto mine = std::make_shared<bool>(false);
    flushing_ = mine;
    do flush_again_ = false;
    while (FlushOnce() && flush_again_);
    // In one step with the end of the loop: what is asked for after it starts anew.
    *mine = true;
    flushing_.reset();
    changed_.notify_all();
}

bool DeviceLinkBody::FlushOnce() {
    const bool is_fresh = is_fresh_start_;
    is_fresh_start_ = false;
    if (!vault_) return false;
    try {
        const auto due = [&] {
            return Locked([&](const DeviceVault& stored) { return StockedOutbox(stored).Due(Time(), Minute(), is_fresh); });
        };
        bool is_member = true;
        if (!due().empty() || (vault_ && !vault_->removals_to_report.empty())) {
            Register();
            for (const auto& device : vault_ ? vault_->removals_to_report : std::vector<DeviceId>()) {
                Outside([&, device = device] { cloud_->Remove(device, closing_.token()); });
                ChangeVault([&](auto& vault) {
                    auto& reports = vault.removals_to_report;
                    reports.erase(std::remove(reports.begin(), reports.end(), device), reports.end());
                });
            }
            is_member = Allows(entitlements_, kRelayEntitlement);
            // Without a membership only a text the user has just sent is tried, to say so. The rest
            // waits. Asked for again, because registering may have made this a new device.
            for (const auto& entry : due()) {
                if (!is_member && !entry.IsNewText()) continue;
                try {
                    Offer(entry);
                } catch (const CloudError& error) {
                    if (error.kind != ErrorKind::Membership) throw;
                    is_member = false;
                }
            }
        }
        PlanNextRound(is_member);
        return true;
    } catch (const std::exception&) {
        if (is_fresh) is_fresh_start_ = true;
        NoteCurrent();
        RetryLater(std::current_exception());
        return false;
    }
}

void DeviceLinkBody::PlanNextRound(bool is_member) {
    std::optional<WallTime> next;
    const auto add = [&](WallTime time) { next = std::min(next.value_or(time), time); };
    const WallTime now = Time();
    if (is_member)
        if (const auto due = storage_.Outbox().NextDue(now, Minute())) add(*due);
    if (IsSyncOn())
        for (const auto& [device, date] : vault_->sync->exposed)
            if (date > now) add(date);
    // No event tells of a clock that was put right.
    if (is_clock_behind_) add(now + Minute() * 10);
    if (next) Wake(std::max(Minute(), *next - now));
}

void DeviceLinkBody::Offer(const DeviceOutbox::Entry& entry) {
    if (!entry.envelope) return;
    std::optional<TransferFailure> failure;
    bool was_taken = false;
    try {
        Outside([&] { cloud_->Send(*entry.envelope, entry.id, entry.recipient, entry.expires_at, closing_.token()); });
        was_taken = true;
    } catch (const CloudError& error) {
        switch (error.kind) {
        case ErrorKind::UnknownRecipient: failure = TransferFailure::RecipientAway; break;
        case ErrorKind::RecipientFull: failure = TransferFailure::RecipientFull; break;
        case ErrorKind::TooLarge: failure = TransferFailure::TooLarge; break;
        case ErrorKind::Membership:
            if (!entry.IsNewText()) throw;
            failure = TransferFailure::Membership;
            break;
        case ErrorKind::Expired:
            // It will be as late the next time. When it is about to be over by this clock too,
            // nothing is wrong with the clock.
            if (entry.expires_at - Time() > static_cast<double>(Envelope::kClockTolerance)) failure = TransferFailure::ClockBehind;
            break;
        case ErrorKind::Other: NoteCurrent(); break;
        default: throw;
        }
    }
    Locked([&](const DeviceVault&) {
        auto outbox = storage_.Outbox();
        outbox.Tried(entry.id, was_taken, failure, Time());
        storage_.Save(outbox);
        ShowTransfers(outbox);
    });
}

// Receiving

void DeviceLinkBody::Fetch() {
    if (is_fetching_) {
        fetch_again_ = true;
        return;
    }
    is_fetching_ = true;
    const bool was_reached = FetchAll();
    // In one step with the end of the loop, and before anything is sent: an event that comes while
    // a receipt is on its way must not be taken for one that is being looked after.
    is_fetching_ = false;
    // Receipts, and answers to other devices.
    if (was_reached) Flush();
}

bool DeviceLinkBody::FetchAll() {
    do {
        fetch_again_ = false;
        if (!vault_) return false;
        try {
            FetchPages();
        } catch (const std::exception&) {
            NoteCurrent();
            RetryLater(std::current_exception());
            return false;
        }
    } while (fetch_again_);
    return true;
}

void DeviceLinkBody::FetchPages() {
    Register();
    const auto read = [&](const std::optional<std::string>& after) {
        return Outside([&] { return cloud_->Inbox(after, closing_.token()); });
    };
    std::set<std::string> left;
    bool is_time_wrong = false;
    for (auto page = read(std::nullopt); !page.items.empty();) {
        std::vector<std::string> done;
        for (const auto& item : page.items) {
            const Taken taken = TakeItem(item.bytes);
            if (taken == Taken::Done) done.push_back(item.receipt);
            else left.insert(item.receipt);
            if (taken == Taken::WrongTime) is_time_wrong = true;
        }
        if (!done.empty()) Outside([&] { cloud_->Acknowledge(done, closing_.token()); });
        // What has to stay for now must not hide the pairing or the receipt behind it. Where it was
        // left is not remembered: the next round meets it again.
        if (!page.more) break;
        const std::string last = page.items.back().receipt;
        page = read(last);
        if (std::any_of(page.items.begin(), page.items.end(), [&](const auto& item) { return left.count(item.receipt) != 0; })) break;
    }
    Publish([&](auto& state) {
        // The service answers again. A keyboard asks for nothing else that would say so.
        if (state.problem && (state.problem->kind == ProblemKind::Storage || state.problem->kind == ProblemKind::NewerData)) return;
        state.problem = is_time_wrong ? std::optional(DeviceLinkProblem{ProblemKind::Clock}) : std::nullopt;
    });
    // No event tells of a clock that was put right.
    if (is_time_wrong) Wake(Minute() * 10);
}

DeviceLinkBody::Taken DeviceLinkBody::TakeItem(const Bytes& bytes) {
    if (PairingMessage::Matches(bytes)) {
        ReceivePairing(bytes);
        return Taken::Done;
    }
    const auto reading = Locked([&](const DeviceVault& stored) { return Read(bytes, stored); });
    if (reading.is_wrong_time) return Taken::WrongTime;
    if (reading.clipboard) {
        AnswerClipboard(*reading.clipboard);
        return Taken::Done;
    }
    if (!reading.text) {
        if (reading.wants_sync) SyncNow();
        return Taken::Done;
    }
    DeviceInboxAnswer answer = DeviceInboxAnswer::Later;
    // Not while alone: how long the app takes for this is not known here.
    if (CharacterCount(reading.text->text) > DeviceLink::kMaximumCharacters) {
        answer = DeviceInboxAnswer::TooLarge;
    } else if (inbox_) {
        try {
            answer = Outside([&] { return inbox_->Receive(*reading.text); });
        } catch (const std::exception&) {
            // It has not said that it has it.
        }
    }
    if (answer == DeviceInboxAnswer::Later) return Taken::Later;
    const auto receipt = answer == DeviceInboxAnswer::Accepted   ? DeviceReceipt::Accepted()
                         : answer == DeviceInboxAnswer::TooLarge ? DeviceReceipt::Rejected(DeviceReceipt::Reason::TooLarge)
                                                                 : DeviceReceipt::Rejected(DeviceReceipt::Reason::Blocked);
    Locked([&](const DeviceVault& stored) {
        const auto& envelope = *reading.envelope;
        auto log = storage_.ReplayLog(Clock());
        // The keyboard may have had it at the same moment. The app sorts out the two by the number.
        if (log.Find(envelope.id())) return;
        Queue(DeviceMessage::Receipt(envelope.id(), receipt), Kind::Answer(envelope.id()), envelope.sender().id(), stored);
        log.Record(envelope.id(), envelope.expiry(), receipt, true, Clock());
        storage_.Save(log);
    });
    return Taken::Done;
}

DeviceLinkBody::Reading DeviceLinkBody::Read(const Bytes& bytes, const DeviceVault& stored) {
    using MessageKind = DeviceMessage::Kind;
    const auto identity = stored.Identity();
    std::optional<AuthenticEnvelope> read;
    try {
        read = Envelope::Authenticate(bytes, identity.id(), stored.Records(), Time());
    } catch (const ProtocolError& error) {
        Reading reading;
        reading.is_wrong_time = error.fault() == Fault::Expired || error.fault() == Fault::FromFuture;
        return reading;
    }

    // From here on the sender is known.
    const AuthenticEnvelope& envelope = *read;
    const DeviceId sender = envelope.sender().id();
    const Bytes& id = envelope.id();
    auto log = storage_.ReplayLog(Clock());
    if (log.IsAnswered(id, Clock())) return {};
    const auto* entry = log.Find(id);
    const auto known = entry ? std::optional(*entry) : std::nullopt;
    const bool is_new = !known && !log.HasDropped(envelope.expiry());

    DeviceVault next = stored;
    std::optional<DeviceReceipt> receipt;
    bool is_receipt = false, is_answered = false;
    Reading reading;
    // What may have been here before says nothing about the other device now.
    if (is_new) next.HearFrom(sender);
    try {
        const Bytes content = envelope.Decrypt(identity);
        is_receipt = DeviceMessage::IsReceipt(content);
        const auto message = DeviceMessage::Decode(content);
        switch (message.kind) {
        case MessageKind::Text:
            if (known) {
                receipt = known->receipt;
            } else if (!is_new || !log.Covers(envelope.created_at())) {
                receipt = DeviceReceipt::Rejected(DeviceReceipt::Reason::Uncertain);
            } else {
                Keep(next);
                FinishPairing(sender);
                reading.text = ReceivedDeviceText{Base64Encode(id), message.text, message.title, sender, envelope.sender().ShownName(), envelope.sender().platform(),
                                                  static_cast<WallTime>(envelope.created_at())};
                reading.envelope = envelope;
                return reading;
            }
            break;
        case MessageKind::Receipt: {
            TakeClipboardReceipt(sender, message.about, message.receipt);
            auto outbox = storage_.Outbox();
            const auto about = outbox.Receive(message.receipt, message.about, sender);
            if (about && about->type == Kind::Type::Removal) next.Settle(*about->device, sender);
            storage_.Save(outbox);
            ShowTransfers(outbox);
            break;
        }
        case MessageKind::Hello:
            // The phone says it again and again until it hears something. It does not answer hello itself.
            if (IsComputer(platform_)) {
                Queue(DeviceMessage::Hello(), Kind::Answer(id), sender, next);
                is_answered = true;
            }
            break;
        case MessageKind::DeviceRemoved:
            // Known already, or pointless, it is answered all the same: the sender goes on until it is.
            receipt = DeviceReceipt::Accepted();
            if (*message.device != identity.id() && *message.device != sender && !next.IsRemoved(*message.device)) {
                Learn(*message.device, sender, message.rotates, message.rotates ? Time() + DeviceLink::kReplacementTime : Time(), next);
                reading.wants_sync = !message.rotates;
            }
            break;
        case MessageKind::SyncKeyRequest: is_answered = AnswerKeyRequest(message.about, id, sender, next); break;
        case MessageKind::SyncKey: reading.wants_sync = TakeKey(*message.grant, sender, identity.id(), next); break;
        case MessageKind::ClipboardRequest:
            // The answer is all there is to say, and it is said once: no receipt, and whatever
            // becomes of it, this request never gets a second one.
            reading.clipboard = ClipboardWish{id,
                                              sender,
                                              envelope.sender().ShownName(),
                                              envelope.sender().platform(),
                                              message.max_items,
                                              known.has_value() || !is_new || !log.Covers(envelope.created_at())
                                                  || Clock() > envelope.created_at() + device_clipboard::kFreshSeconds};
            is_answered = true;
            break;
        case MessageKind::ClipboardResponse: TakeClipboardAnswer(sender, *message.clipboard); break;
        }
    } catch (const ProtocolError& error) {
        if (error.fault() == Fault::UnsupportedVersion) {
            if (log.Refuses(sender, Clock())) receipt = DeviceReceipt::Rejected(DeviceReceipt::Reason::Unsupported);
        } else if (error.fault() == Fault::UnsupportedContent) {
            receipt = DeviceReceipt::Rejected(DeviceReceipt::Reason::Unsupported);
        } else if (error.fault() == Fault::BadContent) {
            // A receipt is never answered, whether it can be read or not.
            if (!is_receipt) receipt = DeviceReceipt::Rejected(DeviceReceipt::Reason::Invalid);
        }
        // Otherwise it is signed by a trusted device, and still not readable. There is nothing to say to that.
    }
    Keep(next);
    if (receipt) Queue(DeviceMessage::Receipt(id, *receipt), Kind::Answer(id), sender, next);
    log.Record(id, envelope.expiry(), receipt ? receipt : known ? known->receipt : std::nullopt, receipt.has_value() || is_answered, Clock());
    storage_.Save(log);
    FinishPairing(sender);
    Publish();
    return reading;
}

// The computer's clipboard

void DeviceLinkBody::AnswerClipboard(const ClipboardWish& wish) {
    using Refusal = DeviceClipboardRefusal;
    // What the app is asked takes its time, and may throw. The lock is not held meanwhile.
    const auto ask_app = [&](auto&& question, auto otherwise) {
        return Outside([&]() -> decltype(otherwise) {
            try {
                return question();
            } catch (const std::exception&) {
                return otherwise;
            }
        });
    };
    DeviceClipboardAnswer answer{wish.id, {}, {}};
    const bool is_phone = wish.platform == Platform::Ios || wish.platform == Platform::Android;
    if (!IsComputer(platform_) || !clipboard_ || !is_phone) {
        answer.refusal = Refusal::NotPaired;
    } else if (wish.is_stale) {
        answer.refusal = Refusal::Stale;
    } else if (!ask_app([&] { return clipboard_->IsAllowed(); }, false)) {
        answer.refusal = Refusal::Off;
    } else {
        const WallTime now = Time();
        const auto last = clipboard_asked_at_.find(wish.phone);
        // A clock that was set back says nothing about how long it has been.
        const bool is_soon = last != clipboard_asked_at_.end() && now >= last->second && now - last->second < device_clipboard::kMinimumInterval;
        // Being told to wait does not start the two seconds anew.
        if (!is_soon) clipboard_asked_at_[wish.phone] = now;
        if (is_soon) {
            answer.refusal = Refusal::Busy;
        } else if (auto read = ask_app([&] { return clipboard_->Read(std::min(wish.max_items, device_clipboard::kMaximumItems)); },
                                       std::optional<std::vector<DeviceClipboardItem>>())) {
            // As long as a text that is sent may be, counted the way this platform counts.
            read->erase(std::remove_if(read->begin(), read->end(),
                                       [](const auto& item) { return !IsUtf8(item.text) || CharacterCount(item.text) > DeviceLink::kMaximumCharacters; }),
                        read->end());
            answer.items = device_clipboard::Fitted(*read, wish.max_items);
        } else {
            answer.refusal = Refusal::Unavailable;
        }
    }

    // Sealed for the key that was stored when the phone was paired. A phone that was removed in
    // the meantime gets nothing.
    const auto sealed = Locked([&](const DeviceVault& stored) -> std::optional<SealedEnvelope> {
        const auto phone = stored.RecordOf(wish.phone);
        if (!phone) return std::nullopt;
        return Envelope::Seal(DeviceMessage::ClipboardResponse(answer), stored.Identity(), *phone, Time());
    });
    if (!sealed) return;
    bool was_taken = false;
    try {
        // Once, and gone from the service soon: an answer that comes late is of no use.
        Outside([&] { cloud_->Send(sealed->bytes, sealed->id, wish.phone, Time() + static_cast<double>(device_clipboard::kFreshSeconds), closing_.token()); });
        was_taken = true;
    } catch (const CloudError&) {
        // The phone hears nothing, and says so after a few seconds.
    }
    if (!clipboard_) return;
    const DeviceClipboardEvent event{Base64Encode(wish.id).substr(0, 8), answer.items.size(), answer.refusal};
    ask_app(
        [&] {
            clipboard_->Note(event);
            if (was_taken && !answer.items.empty()) clipboard_->Gave(wish.phone_name, answer.items.size());
            return true;
        },
        false);
}

void DeviceLinkBody::TakeClipboardAnswer(const DeviceId& from, const DeviceClipboardAnswer& answer) {
    using Refusal = DeviceClipboardRefusal;
    using Kind = DeviceClipboardError::Kind;
    const auto found = clipboard_asks_.find(from);
    // Not asked for, asked of another computer, or answered already: it is shown nowhere.
    if (found == clipboard_asks_.end() || found->second->id != answer.request || found->second->IsOver()) return;
    auto& ask = *found->second;
    if (!answer.refusal) {
        ask.items = answer.items;
    } else {
        switch (*answer.refusal) {
        case Refusal::Off: ask.failure = Kind::Off; break;
        case Refusal::NotPaired: ask.failure = Kind::NotPaired; break;
        case Refusal::Busy: ask.failure = Kind::Busy; break;
        case Refusal::Stale: ask.failure = Kind::Stale; break;
        case Refusal::Unavailable: ask.failure = Kind::Unavailable; break;
        case Refusal::Other: ask.failure = Kind::Refused; break;
        }
    }
    changed_.notify_all();
}

void DeviceLinkBody::TakeClipboardReceipt(const DeviceId& from, const Bytes& about, const DeviceReceipt& receipt) {
    const auto found = clipboard_asks_.find(from);
    if (found == clipboard_asks_.end() || found->second->id != about || found->second->IsOver()) return;
    if (receipt.status != DeviceReceipt::Status::Rejected) return;
    // A version from before this could be asked says that it does not know the kind.
    found->second->failure = receipt.reason == DeviceReceipt::Reason::Unsupported ? DeviceClipboardError::Kind::NeedsUpdate : DeviceClipboardError::Kind::Refused;
    changed_.notify_all();
}

std::vector<DeviceClipboardItem> DeviceLinkBody::RequestClipboard(const DeviceId& computer, std::size_t limit, double wait) {
    using Failure = DeviceClipboardError;
    using Kind = DeviceClipboardError::Kind;
    try {
        entitlements_ = Outside([&] { return cloud_->Entitlements(); });
    } catch (const std::exception&) {
        throw Failure(Kind::Storage);
    }
    if (!entitlements_) throw Failure(Kind::SignedOut);
    if (!Allows(entitlements_, kRelayEntitlement)) throw Failure(Kind::Membership);
    if (clipboard_asks_.count(computer) != 0) throw Failure(Kind::Pending);
    const auto ask = std::make_shared<ClipboardAsk>();
    // From here on nobody else asks that computer, also while this waits without the lock.
    clipboard_asks_[computer] = ask;
    struct Over {
        DeviceLinkBody& body;
        const DeviceId& computer;
        ~Over() { body.clipboard_asks_.erase(computer); }
    } over{*this, computer};

    try {
        // The service has to know which device this sign-in runs on before it passes anything on.
        Register();
        const auto sealed = Locked([&](const DeviceVault& stored) {
            const auto* peer = stored.FindPeer(computer);
            const auto record = stored.RecordOf(computer);
            // Whom this device trusts is in its own list alone, never in the service's.
            if (!peer || !peer->confirmed || !record || !IsComputer(record->platform())) throw Failure(Kind::UnknownComputer);
            return Envelope::Seal(DeviceMessage::ClipboardRequest(std::clamp<std::size_t>(limit, 1, device_clipboard::kMaximumItems)), stored.Identity(), *record, Time());
        });
        ask->id = sealed.id;
        // Once. It is in no outbox and on no disk, and the service drops it after two minutes.
        Outside([&] { cloud_->Send(sealed.bytes, sealed.id, computer, Time() + static_cast<double>(device_clipboard::kFreshSeconds), closing_.token()); });
    } catch (const Failure&) {
        throw;
    } catch (const CloudError& error) {
        if (error.kind == ErrorKind::SignedOut) throw Failure(Kind::SignedOut);
        if (error.kind == ErrorKind::Membership) throw Failure(Kind::Membership);
        if (error.kind == ErrorKind::NotRegistered) throw Failure(Kind::UnknownComputer);
        throw Failure(Kind::Service, error);
    } catch (const StorageError&) {
        throw Failure(Kind::Storage);
    }

    // With a connection the service says when something waits. Without one, as in a keyboard,
    // this looks four times.
    const Instant start = ContinuousClock::now(), end = start + Span(wait);
    std::size_t looks = 0;
    while (!ask->IsOver()) {
        if (closing_.token().IsCancelled()) throw CancelledError();
        const Instant now = ContinuousClock::now();
        if (now >= end) break;
        const Instant next_look = start + Span(wait * static_cast<double>(2 * looks + 1) / 8);
        if (!connection_ && looks < 4 && now >= next_look) {
            ++looks;
            Fetch();
            continue;
        }
        const Instant until = std::min({end, now + Span(0.05), !connection_ && looks < 4 ? next_look : end});
        changed_.wait_for(mutex_, std::chrono::duration<double>(until - now), [&] { return ask->IsOver(); });
    }
    if (ask->items) return *ask->items;
    throw Failure(ask->failure.value_or(Kind::NoAnswer));
}

} // namespace xsime::service
