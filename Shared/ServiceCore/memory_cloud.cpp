#include "memory_cloud.hpp"
#include <algorithm>

namespace xsime::service {
using Lock = std::lock_guard<std::mutex>;
using ErrorKind = CloudError::Kind;

std::shared_ptr<DeviceCloud> MemoryDeviceCloud::SignIn() {
    const Lock lock(mutex_);
    const int id = static_cast<int>(sessions_.size()) + 1;
    sessions_[id];
    return std::make_shared<MemoryDeviceConnection>(shared_from_this(), id);
}

void MemoryDeviceCloud::SetMember(bool is_member) {
    const Lock lock(mutex_);
    is_member_ = is_member;
}
void MemoryDeviceCloud::SetOffline(bool is_offline) {
    const Lock lock(mutex_);
    is_offline_ = is_offline;
    if (is_offline)
        for (auto& [id, session] : sessions_) Close(session, CloudError(ErrorKind::Offline));
}
void MemoryDeviceCloud::SetUnavailable(bool is_unavailable) {
    const Lock lock(mutex_);
    is_unavailable_ = is_unavailable;
}
void MemoryDeviceCloud::SetClock(double ahead) {
    const Lock lock(mutex_);
    ahead_ = ahead;
}
void MemoryDeviceCloud::EndSignIns() {
    const Lock lock(mutex_);
    for (auto& [id, session] : sessions_) End(id);
}
void MemoryDeviceCloud::SetAccount(std::string account) {
    const Lock lock(mutex_);
    account_ = std::move(account);
}
void MemoryDeviceCloud::SetInboxPage(std::size_t size) {
    const Lock lock(mutex_);
    inbox_page_ = size;
}
void MemoryDeviceCloud::LoseNextWriteAnswer() {
    const Lock lock(mutex_);
    loses_next_write_answer_ = true;
}
void MemoryDeviceCloud::ReplaceObject(const std::string& name, std::uint64_t version, Bytes bytes) {
    const Lock lock(mutex_);
    objects_[name] = {version, std::move(bytes)};
    Notify(CloudEvent::Storage);
}
void MemoryDeviceCloud::EmptyStorage() {
    const Lock lock(mutex_);
    Empty();
}
void MemoryDeviceCloud::LoseWaiting() {
    const Lock lock(mutex_);
    waiting_.clear();
}
void MemoryDeviceCloud::Inject(const Bytes& bytes, const DeviceId& to, const DeviceId& from) {
    const Lock lock(mutex_);
    waiting_[to].push_back({++receipts_, TheCrypto().Random(16), from, bytes, NowThere() + 86'400});
    Notify(CloudEvent::Relay, to);
}
void MemoryDeviceCloud::EndSession(int session) {
    const Lock lock(mutex_);
    End(session);
}

std::map<DeviceId, MemoryDeviceCloud::Stored> MemoryDeviceCloud::devices() const {
    const Lock lock(mutex_);
    return devices_;
}
std::set<DeviceId> MemoryDeviceCloud::removed() const {
    const Lock lock(mutex_);
    return removed_;
}
std::map<DeviceId, std::vector<MemoryDeviceCloud::Waiting>> MemoryDeviceCloud::waiting() const {
    const Lock lock(mutex_);
    return waiting_;
}
std::size_t MemoryDeviceCloud::WaitingFor(const DeviceId& device) const {
    const Lock lock(mutex_);
    const auto found = waiting_.find(device);
    return found == waiting_.end() ? 0 : found->second.size();
}
std::map<std::string, MemoryDeviceCloud::Object> MemoryDeviceCloud::objects() const {
    const Lock lock(mutex_);
    return objects_;
}
std::vector<Bytes> MemoryDeviceCloud::sent() const {
    const Lock lock(mutex_);
    return sent_;
}
std::vector<Bytes> MemoryDeviceCloud::written() const {
    const Lock lock(mutex_);
    return written_;
}
std::size_t MemoryDeviceCloud::ListenerCount() const {
    const Lock lock(mutex_);
    std::size_t count = 0;
    for (const auto& [id, session] : sessions_) count += session.listeners.size();
    return count;
}

MemoryDeviceCloud::Session& MemoryDeviceCloud::Enter(int id, const CancelToken& cancel) {
    cancel.ThrowIfCancelled();
    if (is_offline_) throw CloudError(ErrorKind::Offline);
    auto& session = sessions_[id];
    if (session.ended) throw CloudError(ErrorKind::SignedOut);
    if (is_unavailable_) throw CloudError(ErrorKind::Unavailable);
    if (session.device)
        if (const auto stored = devices_.find(*session.device); stored != devices_.end()) stored->second.last_seen = NowThere();
    return session;
}

DeviceId MemoryDeviceCloud::DeviceOf(const Session& session) const {
    if (!session.device) throw CloudError(ErrorKind::NotRegistered);
    return *session.device;
}

void MemoryDeviceCloud::End(int id) {
    auto& session = sessions_[id];
    if (session.device) {
        const auto stored = devices_.find(*session.device);
        if (stored != devices_.end() && stored->second.session == id) {
            waiting_.erase(stored->first);
            devices_.erase(stored);
        }
    }
    session.ended = true;
    session.device.reset();
    Close(session, CloudError(ErrorKind::SignedOut));
    Notify(CloudEvent::Devices);
}

void MemoryDeviceCloud::Close(Session& session, std::optional<CloudError> error) {
    for (const auto& listener : session.listeners) listener->has_ended = true, listener->error = error;
    session.listeners.clear();
    changed_.notify_all();
}

void MemoryDeviceCloud::Notify(CloudEvent event, const std::optional<DeviceId>& device) {
    for (auto& [id, session] : sessions_)
        if (!device || session.device == device)
            for (const auto& listener : session.listeners) listener->events.push_back(event);
    changed_.notify_all();
}

void MemoryDeviceCloud::Empty() {
    objects_.clear();
    ++epoch_;
    Notify(CloudEvent::Storage);
}

// One sign-in

std::optional<std::set<std::string>> MemoryDeviceConnection::Entitlements() {
    const Lock lock(cloud_->mutex_);
    if (cloud_->sessions_[session].ended) return std::nullopt;
    return cloud_->is_member_ ? std::set<std::string>{kRelayEntitlement, kSyncEntitlement} : std::set<std::string>();
}

void MemoryDeviceConnection::SignOut() { cloud_->EndSession(session); }

void MemoryDeviceConnection::Register(const Bytes& signed_record, const CancelToken& cancel) {
    const Lock lock(cloud_->mutex_);
    auto& mine = cloud_->Enter(session, cancel);
    std::optional<DeviceRecord> record;
    try {
        record.emplace(signed_record);
    } catch (const ProtocolError&) {
        throw CloudError::Other("account_device_invalid");
    }
    if (cloud_->removed_.count(record->id()) != 0) throw CloudError(ErrorKind::DeviceRemoved);
    if (mine.device && *mine.device != record->id()) throw CloudError(ErrorKind::DeviceBound);
    if (const auto stored = cloud_->devices_.find(record->id()); stored != cloud_->devices_.end()) {
        const auto body = [](const DeviceRecord& one) { return one.signed_bytes().substr(0, one.signed_bytes().size() - Crypto::kSignatureLength); };
        const int other = stored->second.session;
        if (other == session && body(stored->second.record) == body(*record)) return;
        if (record->sequence() <= stored->second.record.sequence()) throw CloudError::StaleRecord(stored->second.record.sequence());
        if (other != session) {
            auto& theirs = cloud_->sessions_[other];
            theirs.ended = true;
            theirs.device.reset();
            cloud_->Close(theirs, CloudError(ErrorKind::SignedOut));
        }
    }
    cloud_->devices_.insert_or_assign(record->id(), MemoryDeviceCloud::Stored{*record, session, cloud_->NowThere()});
    mine.device = record->id();
    cloud_->Notify(CloudEvent::Devices);
}

CloudDeviceList MemoryDeviceConnection::Devices(const CancelToken& cancel) {
    const Lock lock(cloud_->mutex_);
    cloud_->Enter(session, cancel);
    std::vector<MemoryDeviceCloud::Stored> sorted;
    for (const auto& [id, stored] : cloud_->devices_) sorted.push_back(stored);
    std::sort(sorted.begin(), sorted.end(), [&](const auto& a, const auto& b) {
        return (a.session == session) != (b.session == session) ? a.session == session : a.last_seen > b.last_seen;
    });
    CloudDeviceList list{cloud_->account_, {}};
    for (const auto& stored : sorted) list.devices.push_back({stored.record.signed_bytes(), stored.last_seen, stored.session == session});
    return list;
}

void MemoryDeviceConnection::Remove(const DeviceId& device, const CancelToken& cancel) {
    const Lock lock(cloud_->mutex_);
    cloud_->Enter(session, cancel);
    const auto stored = cloud_->devices_.find(device);
    if (stored == cloud_->devices_.end()) return;
    cloud_->removed_.insert(device);
    cloud_->End(stored->second.session);
}

void MemoryDeviceConnection::Send(const Bytes& bytes, const Bytes& id, const DeviceId& to, std::optional<WallTime> expires_at, const CancelToken& cancel) {
    const Lock lock(cloud_->mutex_);
    const auto from = cloud_->DeviceOf(cloud_->Enter(session, cancel));
    if (!cloud_->is_member_) throw CloudError(ErrorKind::Membership);
    const WallTime now = cloud_->NowThere(), longest = now + 7 * 86'400, end = std::min(expires_at.value_or(longest), longest);
    if (end <= now) throw CloudError(ErrorKind::Expired);
    if (bytes.size() > 98'304) throw CloudError(ErrorKind::TooLarge);
    if (cloud_->devices_.count(to) == 0) throw CloudError(ErrorKind::UnknownRecipient);
    auto& waiting = cloud_->waiting_[to];
    if (std::any_of(waiting.begin(), waiting.end(), [&](const auto& one) { return one.id == id && one.from == from; })) return;
    if (waiting.size() >= cloud_->inbox_limit_) throw CloudError(ErrorKind::RecipientFull);
    waiting.push_back({++cloud_->receipts_, id, from, bytes, end});
    cloud_->sent_.push_back(bytes);
    cloud_->Notify(CloudEvent::Relay, to);
}

CloudInbox MemoryDeviceConnection::Inbox(const std::optional<std::string>& after, const CancelToken& cancel) {
    const Lock lock(cloud_->mutex_);
    const auto device = cloud_->DeviceOf(cloud_->Enter(session, cancel));
    const std::int64_t last = after ? std::stoll(*after) : 0;
    CloudInbox inbox;
    for (const auto& one : cloud_->waiting_[device]) {
        if (one.expires_at <= cloud_->NowThere() || one.receipt <= last) continue;
        inbox.more = inbox.items.size() == cloud_->inbox_page_;
        if (inbox.more) break;
        inbox.items.push_back({std::to_string(one.receipt), one.bytes});
    }
    return inbox;
}

void MemoryDeviceConnection::Acknowledge(const std::vector<std::string>& receipts, const CancelToken& cancel) {
    const Lock lock(cloud_->mutex_);
    auto& waiting = cloud_->waiting_[cloud_->DeviceOf(cloud_->Enter(session, cancel))];
    waiting.erase(std::remove_if(waiting.begin(), waiting.end(),
                                 [&](const auto& one) { return std::find(receipts.begin(), receipts.end(), std::to_string(one.receipt)) != receipts.end(); }),
                  waiting.end());
}

CloudObject MemoryDeviceConnection::Object(const std::string& class_name, const std::string& object, const CancelToken& cancel) {
    const Lock lock(cloud_->mutex_);
    cloud_->Enter(session, cancel);
    const auto found = cloud_->objects_.find(class_name + "/" + object);
    if (found == cloud_->objects_.end()) return {cloud_->epoch_, 0, {}};
    return {cloud_->epoch_, found->second.version, found->second.bytes};
}

CloudWrite MemoryDeviceConnection::Write(const Bytes& bytes, const std::string& class_name, const std::string& object, const CloudObject& current, const CancelToken& cancel) {
    const Lock lock(cloud_->mutex_);
    cloud_->Enter(session, cancel);
    if (!cloud_->is_member_) throw CloudError(ErrorKind::Membership);
    if (current.epoch != cloud_->epoch_) throw CloudError(ErrorKind::EpochChanged);
    const std::string name = class_name + "/" + object;
    const auto found = cloud_->objects_.find(name);
    const std::uint64_t version = found == cloud_->objects_.end() ? 0 : found->second.version;
    if (version != current.version)
        return {0, CloudObject{cloud_->epoch_, version, found == cloud_->objects_.end() ? std::nullopt : std::optional(found->second.bytes)}};
    cloud_->objects_[name] = {version + 1, bytes};
    cloud_->written_.push_back(bytes);
    cloud_->Notify(CloudEvent::Storage);
    if (cloud_->loses_next_write_answer_) {
        cloud_->loses_next_write_answer_ = false;
        throw CloudError(ErrorKind::Offline);
    }
    return {version + 1};
}

void MemoryDeviceConnection::Clear(std::int64_t epoch, const CancelToken& cancel) {
    const Lock lock(cloud_->mutex_);
    cloud_->Enter(session, cancel);
    if (epoch != cloud_->epoch_) throw CloudError(ErrorKind::EpochChanged);
    cloud_->Empty();
}

void MemoryDeviceConnection::Events(const std::function<bool(CloudEvent)>& event, const CancelToken& cancel) {
    const auto listener = std::make_shared<MemoryDeviceCloud::Listener>();
    {
        const Lock lock(cloud_->mutex_);
        auto& mine = cloud_->Enter(session, cancel);
        for (const auto& other : mine.listeners) other->events.push_back(CloudEvent::Replaced);
        cloud_->Close(mine, std::nullopt);
        listener->events.push_back(CloudEvent::Ready);
        mine.listeners.push_back(listener);
    }
    const auto leave = [&] {
        const Lock lock(cloud_->mutex_);
        auto& listeners = cloud_->sessions_[session].listeners;
        listeners.erase(std::remove(listeners.begin(), listeners.end(), listener), listeners.end());
    };
    const auto calling_off = cancel.OnCancel([this] {
        const Lock lock(cloud_->mutex_);
        cloud_->changed_.notify_all();
    });
    for (;;) {
        std::unique_lock<std::mutex> lock(cloud_->mutex_);
        cloud_->changed_.wait(lock, [&] { return !listener->events.empty() || listener->has_ended || cancel.IsCancelled(); });
        const bool is_cancelled = cancel.IsCancelled();
        if (is_cancelled || listener->events.empty()) {
            const auto error = listener->error;
            lock.unlock();
            leave();
            if (is_cancelled) throw CancelledError();
            if (error) throw *error;
            return;
        }
        const CloudEvent next = listener->events.front();
        listener->events.pop_front();
        lock.unlock();
        if (!event(next)) return leave();
    }
}

} // namespace xsime::service
