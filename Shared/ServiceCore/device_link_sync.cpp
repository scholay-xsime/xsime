// Settings sync as one device does it: docs/protocols/settings-sync.md.
#include "device_link_body.hpp"
#include <algorithm>

namespace xsime::service {
namespace object = settings_object;
namespace {

struct SettingsNotApplied : std::exception {};

/// A version nobody can have counted up to is not the object's.
CloudObject Checked(CloudObject found) {
    if (found.version > object::kMaximumVersion) throw CloudError::Other("bad_response");
    return found;
}

/// Which turn of the key an object says it is under, if that can be right. Nobody has vouched
/// for it: 0 where there is nothing to go by.
std::uint32_t GenerationOf(const CloudObject& found, const std::optional<DeviceVault::Sync>& sync) {
    if (!found.bytes) return 0;
    try {
        const auto generation = object::ReadHead(*found.bytes).generation;
        return sync.value_or(DeviceVault::Sync()).CanFollow(generation) ? generation : 0;
    } catch (const ProtocolError&) {
        return 0;
    }
}

SettingsSyncProblem ProblemFor(const std::exception_ptr& error) {
    using Kind = SettingsSyncProblem::Kind;
    try {
        std::rethrow_exception(error);
    } catch (const ProtocolError& reason) {
        if (reason.fault() == Fault::RolledBack || reason.fault() == Fault::Inconsistent) return {Kind::RolledBack};
        return {reason.fault() == Fault::UnsupportedVersion ? Kind::NeedsUpdate : Kind::Unreadable};
    } catch (const CloudError& reason) {
        if (reason.kind == CloudError::Kind::Membership) return {Kind::Membership};
        return {Kind::Service, reason};
    } catch (const SettingsNotApplied&) {
        return {Kind::CouldNotApply};
    } catch (...) {
        return {Kind::Storage};
    }
}

DeviceMessage Grant(const SettingsSyncKey& key, const std::optional<SettingsSyncMark>& mark, const DeviceVault& vault) {
    DeviceSyncKeyGrant grant{key, {}, vault.removed()};
    if (mark) grant.versions.push_back({object::kSettingsClass, object::kSettingsObject, mark->version});
    return DeviceMessage::SyncKey(std::move(grant));
}

} // namespace

std::uint64_t DeviceLinkBody::Milliseconds() const {
    const double time = Time() * 1'000;
    return time > 0 ? static_cast<std::uint64_t>(time) : 0;
}

void DeviceLinkBody::Keep(const DeviceVault& stored, const DeviceVault::Sync& sync) {
    DeviceVault next = stored;
    next.sync = sync;
    Keep(next);
}

void DeviceLinkBody::SetSync(bool is_on) {
    try {
        OwnVault();
        Locked([&](const DeviceVault& stored) {
            if ((stored.sync && stored.sync->enabled) == is_on) return;
            auto sync = stored.sync.value_or(DeviceVault::Sync());
            sync.enabled = is_on;
            // Off, it needs no key; on again, it finds out which one.
            sync.wanted.reset();
            // Whatever is changed while sync is off stays here: turned on again, it joins anew.
            storage_.Save(std::nullopt, stored.Identity().id());
            Keep(stored, sync);
        });
        Publish([&](auto& state) { state.sync = {is_on ? SettingsSyncState::Kind::Working : SettingsSyncState::Kind::Off}; });
    } catch (const std::exception&) {
        return NoteCurrent();
    }
    if (is_on) SyncNow();
}

void DeviceLinkBody::ResetSync() {
    if (!IsSyncOn()) return;
    wants_reset_ = true;
    SyncNow();
}

void DeviceLinkBody::ClearSync() {
    if (IsSyncOn()) SetSync(false);
    std::uint32_t seen = 0;
    for (int attempt = 1;; ++attempt) {
        const auto found = ReadObject();
        seen = std::max(seen, GenerationOf(found, vault_ ? vault_->sync : std::nullopt));
        try {
            Outside([&] { cloud_->Clear(found.epoch, closing_.token()); });
            break;
        } catch (const CloudError& error) {
            if (error.kind != ErrorKind::EpochChanged || attempt >= 3) throw;
        }
    }
    if (!vault_) return;
    Locked([&](const DeviceVault& stored) {
        // Turned on again some day, sync starts with a key that the others can tell is a newer one.
        DeviceVault::Sync sync;
        sync.past = std::max(stored.sync ? stored.sync->Generation() : 0, seen);
        Keep(stored, sync);
    });
}

void DeviceLinkBody::SettingsChanged() {
    if (!IsSyncOn()) return;
    if (sync_delay_) sync_delay_->Cancel();
    sync_delay_.emplace(std::vector<CancelToken>{closing_.token()});
    Spawn([this, cancel = sync_delay_->token()] {
        if (SleepUntil(ContinuousClock::now() + Span(2), cancel)) SyncNow();
    });
}

void DeviceLinkBody::SyncNow() {
    if (is_syncing_) {
        sync_again_ = true;
        return;
    }
    is_syncing_ = true;
    const bool has_synced = SyncAll();
    is_syncing_ = false;
    // Keys for other devices, or a request for one.
    if (has_synced) Flush();
}

bool DeviceLinkBody::SyncAll() {
    do {
        sync_again_ = false;
        if (!IsSyncOn() || !settings_) return false;
        const bool resetting = wants_reset_;
        wants_reset_ = false;
        SettingsSyncState result;
        try {
            Register();
            result = SyncOnce(resetting);
        } catch (const CancelledError&) {
            return false;
        } catch (const std::exception&) {
            RetryLater(std::current_exception());
            result = SettingsSyncState::Failed(ProblemFor(std::current_exception()));
        }
        Publish([&](auto& state) { state.sync = result; });
    } while (sync_again_ || wants_reset_);
    return true;
}

// The object at the service

CloudObject DeviceLinkBody::ReadObject() {
    return Checked(Outside([&] { return cloud_->Object(object::kSettingsClass, object::kSettingsObject, closing_.token()); }));
}

SettingsSyncState DeviceLinkBody::SyncOnce(bool resetting) {
    using State = SettingsSyncState::Kind;
    auto current = ReadObject();
    bool has_looked_again = false;
    for (int attempt = 0; attempt < 6; ++attempt) {
        const auto values = synced_settings::WithoutDefaults(Outside([&] { return settings_->Values(); }));
        Step step{Step::Kind::Done};
        try {
            step = Locked([&](const DeviceVault& stored) { return resetting ? Replace(current, stored, values) : Merge(current, stored, values); });
            if (step.kind == Step::Kind::Merge) {
                const Found found = *step.found;
                // Not while alone: how long the app takes to change its settings is not known here.
                const auto applied = Apply(found.merged, values);
                step = Locked([&](const DeviceVault& stored) { return Adopt(found, stored, applied); });
            }
        } catch (const ProtocolError& error) {
            if (error.fault() != Fault::RolledBack || has_looked_again) throw;
            // Another device may have written and told this one about it since the object was read.
            has_looked_again = true;
            current = ReadObject();
            continue;
        }
        if (step.kind == Step::Kind::NeedsKey) return {State::WaitingForKey};
        if (step.kind != Step::Kind::Write) return {State::UpToDate, Time()};
        try {
            const auto answer = Outside([&] { return cloud_->Write(step.bytes, object::kSettingsClass, object::kSettingsObject, current, closing_.token()); });
            if (answer.conflict) {
                current = Checked(*answer.conflict);
                continue;
            }
            // The version is part of what was encrypted. Under any other nobody can read it.
            if (answer.version != current.version + 1) throw CloudError::Other("bad_version");
            Locked([&](const DeviceVault& stored) {
                if (!stored.sync || !stored.sync->enabled) return;
                auto sync = *stored.sync;
                const auto mark = SettingsSyncMark::Of(step.bytes, step.key->generation(), answer.version);
                sync.mark = sync.mark ? sync.mark->Raised(mark) : mark;
                Use(*step.key, sync, stored);
            });
            return {State::UpToDate, Time()};
        } catch (const CloudError& error) {
            if (error.kind != ErrorKind::EpochChanged) throw;
            current = ReadObject();
        }
    }
    throw CloudError(ErrorKind::Busy);
}

DeviceLinkBody::Step DeviceLinkBody::Merge(const CloudObject& found, const DeviceVault& stored, const SettingValues& values) {
    if (!stored.sync || !stored.sync->enabled) return {Step::Kind::Done};
    auto sync = *stored.sync;
    const DeviceId me = stored.Identity().id();

    if (!found.bytes) {
        // This device knows better than to take that for a first time.
        if (sync.mark) throw ProtocolError(Fault::RolledBack);
        return StartAfter(sync.Generation(), found, sync, stored, values);
    }

    const auto head = object::ReadHead(*found.bytes);
    if (sync.mark && std::make_pair(head.generation, found.version) < std::make_pair(sync.mark->generation, sync.mark->version)) throw ProtocolError(Fault::RolledBack);
    std::optional<SettingsSyncKey> key;
    const auto consider = [&](const SettingsSyncKey& one) {
        if (!key && one.Id() == head.key_id) key = one;
    };
    if (sync.key) consider(*sync.key);
    if (sync.pending) consider(*sync.pending);
    for (const auto& one : sync.offered) consider(one);
    if (!key) {
        // Another device's key is in use, so one made here never will be.
        sync.pending.reset();
        // Asked for with every envelope that goes out, until it is here.
        sync.wanted = head.key_id;
        if (!sync.mark) storage_.Save(std::nullopt, me);
        Keep(stored, sync);
        return {Step::Kind::NeedsKey};
    }
    const auto document = SettingsSyncDocument::Decode(object::Open(*found.bytes, *key, found.version));
    if (head.generation != key->generation()) throw ProtocolError(Fault::BadContent);
    const auto mark = SettingsSyncMark::Of(*found.bytes, head.generation, found.version);
    if (sync.mark) sync.mark->Check(mark);

    // A base left by a first write that another device was quicker with is not one to merge from.
    const auto base = sync.mark || key == sync.pending ? storage_.SyncBase() : std::nullopt;
    const auto merged = base ? base->Merged(document, values, me, Milliseconds()) : document.Joined(values, me, Milliseconds());
    return {Step::Kind::Merge, Found{found, *key, mark, document, merged}};
}

SettingValues DeviceLinkBody::Apply(const SettingsSyncDocument& merged, const SettingValues& values) {
    SettingValues changes, before;
    for (const auto& item : merged.items()) {
        const auto value = item.Setting();
        const auto mine = values.find(item.name());
        if (!value || !synced_settings::Accepts(*value, item.name()) || mine == values.end()) continue;
        const auto wanted = synced_settings::WithoutDefaults({{item.name(), *value}});
        const auto found = wanted.find(item.name());
        if (found == wanted.end() || found->second == mine->second) continue;
        changes.emplace(item.name(), found->second);
        before.emplace(item.name(), mine->second);
    }
    if (changes.empty()) return values;
    const bool is_applied = Outside([&] {
        try {
            settings_->Apply(synced_settings::WithDefaults(changes));
            return true;
        } catch (const std::exception&) {
        }
        try {
            settings_->Apply(synced_settings::WithDefaults(before));
        } catch (const std::exception&) {
        }
        return false;
    });
    if (!is_applied) throw SettingsNotApplied();
    changes.insert(values.begin(), values.end()); // what has changed is there already, and stays
    return changes;
}

DeviceLinkBody::Step DeviceLinkBody::Adopt(const Found& found, const DeviceVault& stored, const SettingValues& values) {
    if (!stored.sync || !stored.sync->enabled) return {Step::Kind::Done};
    auto sync = *stored.sync;
    // Another device may have told of something newer meanwhile.
    if (sync.mark) sync.mark->Check(found.mark);
    storage_.Save(SettingsSyncBase{found.merged, values}, stored.Identity().id());
    sync.mark = found.mark;
    sync = Use(found.key, sync, stored);

    const auto version = found.object.version + 1;
    if (sync.NeedsNewKey(Time())) {
        // A device that knows this key was removed.
        const SettingsSyncKey next = sync.pending && sync.pending->generation() > found.key.generation() ? *sync.pending : SettingsSyncKey(found.key.generation() + 1);
        sync.pending = next;
        Keep(vault_ ? *vault_ : stored, sync);
        return {Step::Kind::Write, {}, object::Seal(found.merged.Encode(), next, version), next};
    }
    if (found.merged == found.document) return {Step::Kind::Done};
    return {Step::Kind::Write, {}, object::Seal(found.merged.Encode(), found.key, version), found.key};
}

DeviceLinkBody::Step DeviceLinkBody::Replace(const CloudObject& found, const DeviceVault& stored, const SettingValues& values) {
    if (!stored.sync || !stored.sync->enabled) return {Step::Kind::Done};
    return StartAfter(std::max(stored.sync->Generation(), GenerationOf(found, stored.sync)), found, *stored.sync, stored, values);
}

DeviceLinkBody::Step DeviceLinkBody::StartAfter(std::uint32_t generation, const CloudObject& found, DeviceVault::Sync sync, const DeviceVault& stored,
                                                const SettingValues& values) {
    const DeviceId me = stored.Identity().id();
    const SettingsSyncKey key(generation + 1);
    const auto document = SettingsSyncDocument().Recording(values, me, Milliseconds());
    // The write before this one may be there after all, or still on its way.
    if (sync.pending) sync.Offer(*sync.pending);
    // Kept before it is used: should the answer to the write be lost, this is what opens the object.
    sync.pending = key;
    sync.wanted.reset();
    Keep(stored, sync);
    storage_.Save(SettingsSyncBase{document, values}, me);
    return {Step::Kind::Write, {}, object::Seal(document.Encode(), key, found.version + 1), key};
}

DeviceVault::Sync DeviceLinkBody::Use(const SettingsSyncKey& key, DeviceVault::Sync sync, const DeviceVault& stored) {
    const bool is_new_from_here = key == sync.pending;
    sync.key = key;
    sync.wanted.reset();
    sync.offered.erase(std::remove_if(sync.offered.begin(), sync.offered.end(), [&](const auto& one) { return one.generation() <= key.generation(); }), sync.offered.end());
    if (is_new_from_here) {
        sync.pending.reset();
        // Nobody has had it so far, so none of those who were removed knows it.
        sync.exposed.clear();
    }
    DeviceVault next = stored;
    next.sync = sync;
    Keep(next);
    if (is_new_from_here && key.generation() > 1)
        for (const auto& peer : next.peers())
            if (peer.confirmed) Queue(Grant(key, sync.mark, next), Kind::Key(), peer.id, next);
    return sync;
}

// Keys between devices

bool DeviceLinkBody::AnswerKeyRequest(const Bytes& key_id, const Bytes& message, const DeviceId& from, const DeviceVault& vault) {
    // While somebody who was removed may know it, it is not passed on any more.
    if (!vault.sync || !vault.sync->enabled || !vault.sync->exposed.empty() || !vault.sync->key || vault.sync->key->Id() != key_id || !vault.FindPeer(from)) return false;
    Queue(Grant(*vault.sync->key, vault.sync->mark, vault), Kind::Answer(message), from, vault);
    return true;
}

bool DeviceLinkBody::TakeKey(const DeviceSyncKeyGrant& grant, const DeviceId& sender, const DeviceId& me, DeviceVault& vault) {
    if (!vault.sync || !vault.sync->enabled) return false;
    if (!vault.sync->CanFollow(grant.key.generation())) throw ProtocolError(Fault::BadContent);
    const std::uint32_t generation = vault.sync->key ? vault.sync->key->generation() : 0;
    if (grant.key.generation() < generation) return false;
    const bool is_newer = grant.key.generation() > generation;
    for (const auto& device : grant.removed) {
        if (device == me || device == sender) continue;
        // Nobody hands out a key that one it has removed may know.
        if (is_newer) vault.sync->exposed.erase(device);
        if (!vault.IsRemoved(device)) Learn(device, sender, is_newer, is_newer ? std::nullopt : std::optional(Time()), vault);
    }
    auto& sync = *vault.sync;
    // What a first write from here left behind is not something this device has synced.
    if (!sync.mark) storage_.Save(std::nullopt, me);
    if (sync.key != grant.key && std::find(sync.offered.begin(), sync.offered.end(), grant.key) == sync.offered.end()) sync.Offer(grant.key);
    for (const auto& told : grant.versions) {
        if (told.class_name != object::kSettingsClass || told.object != object::kSettingsObject) continue;
        const SettingsSyncMark mark{grant.key.generation(), told.version, {}};
        sync.mark = sync.mark ? sync.mark->Raised(mark) : mark;
    }
    return true;
}

} // namespace xsime::service
