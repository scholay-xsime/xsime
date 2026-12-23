import Foundation

// Settings sync as one device does it: docs/protocols/settings-sync.md.

/// What this device had when it last synced: the whole document, and its own values then. The
/// two differ where the document holds something this version cannot apply; that must not look
/// like a change made here.
struct SettingsSyncBase: Equatable, Sendable {
    var document: SettingsSyncDocument
    var values: [String: SyncedSettingValue]

    init(document: SettingsSyncDocument, values: [String: SyncedSettingValue]) {
        self.document = document
        self.values = values
    }

    init(decoding data: Data) throws {
        var reader = ByteReader(data)
        document = try SettingsSyncDocument(decoding: reader.raw(Int(reader.integer(UInt32.self))))
        let own = try SettingsSyncDocument(decoding: reader.raw(Int(reader.integer(UInt32.self))))
        try reader.finish()
        values = Dictionary(own.items.compactMap { item in item.setting.map { (item.name, $0) } }, uniquingKeysWith: { first, _ in first })
    }

    func encoded(device: DeviceID) throws -> Data {
        let own = try SettingsSyncDocument(values.map { try SettingsSyncItem(name: $0.key, value: $0.value, modifiedAt: 0, device: device) })
        var writer = ByteWriter()
        for part in [try document.encoded(), try own.encoded()] {
            writer.integer(UInt32(part.count))
            writer.raw(part)
        }
        return writer.data
    }

    /// What the others have by now, together with what was changed here since. A setting that is
    /// new to this version was not changed: there the others go first, as when joining.
    func merged(with current: SettingsSyncDocument, _ values: [String: SyncedSettingValue], device: DeviceID, now: UInt64) throws -> SettingsSyncDocument {
        let changes = values.filter { self.values[$0.key] != nil && self.values[$0.key] != $0.value }
        return try current.merged(with: document.recording(changes, device: device, now: now))
            .joined(by: values.filter { self.values[$0.key] == nil }, device: device, now: now)
    }
}

private struct SettingsNotApplied: Error {}

extension DeviceLink {
    private static let attempts = 6
    private static let maximumOffers = 8

    private var milliseconds: UInt64 { UInt64(max(0, now().timeIntervalSince1970 * 1_000)) }

    /// Turns settings sync on or off on this device. Turned on, the device takes over what the
    /// others have and adds only what nobody has set yet.
    public func setSync(_ isOn: Bool) async {
        do {
            try await ownVault()
            try await locked { link, stored in
                guard stored.sync?.enabled ?? false != isOn else { return }
                var sync = stored.sync ?? .init(enabled: isOn)
                sync.enabled = isOn
                // Off, it needs no key; on again, it finds out which one.
                sync.wanted = nil
                // Whatever is changed while sync is off stays here: turned on again, it joins anew.
                try link.storage.save(base: nil, device: stored.identity().id)
                try link.keep(stored, sync)
            }
            publish { $0.sync = isOn ? .working : .off }
        } catch {
            note(error)
            return
        }
        if isOn { await syncNow() }
    }

    /// Puts this device's settings in place of what the service holds, under a new key. For
    /// when no device can hand over the key, or the service lost what it had. Ask first.
    public func resetSync() async {
        guard vault?.sync?.enabled == true else { return }
        wantsReset = true
        await syncNow()
    }

    /// Turns sync off here and deletes what the service holds of it, for every device. No device
    /// loses a setting. Ask first.
    public func clearSync() async throws {
        if vault?.sync?.enabled == true { await setSync(false) }
        var seen: UInt32 = 0
        for attempt in 1...3 {
            let object = try await readObject()
            seen = max(seen, Self.generation(of: object, vault?.sync))
            do {
                try await cloud.clear(epoch: object.epoch)
                break
            } catch DeviceCloudError.epochChanged where attempt < 3 {}
        }
        guard vault != nil else { return }
        try await locked { [seen] link, stored in
            // Turned on again some day, sync starts with a key that the others can tell is a newer one.
            try link.keep(stored, DeviceVault.Sync(enabled: false, past: max(stored.sync?.generation ?? 0, seen)))
        }
    }

    /// A setting that syncs was changed on this device. Several changes in a row are synced once.
    public func settingsChanged() {
        guard vault?.sync?.enabled == true else { return }
        syncDelay?.cancel()
        syncDelay = Task { [weak self] in
            try? await Task.sleep(nanoseconds: 2_000_000_000)
            guard !Task.isCancelled else { return }
            await self?.syncNow()
        }
    }

    func syncNow() async {
        guard !isSyncing else {
            syncAgain = true
            return
        }
        isSyncing = true
        await Task {
            // Keys for other devices, or a request for one.
            if await syncAll() { await flush() }
        }.value
    }

    private func syncAll() async -> Bool {
        defer { isSyncing = false }
        repeat {
            syncAgain = false
            guard vault?.sync?.enabled == true, let settings else { return false }
            let resetting = wantsReset
            wantsReset = false
            let result: SettingsSyncState
            do {
                try await register()
                result = try await syncOnce(settings, resetting: resetting)
            } catch is CancellationError {
                return false
            } catch {
                retryLater(after: error)
                result = .failed(Self.problem(error))
            }
            publish { $0.sync = result }
        } while syncAgain || wantsReset
        return true
    }

    private static func problem(_ error: Error) -> SettingsSyncProblem {
        switch error {
        case DeviceProtocolError.rolledBack, DeviceProtocolError.inconsistent: return .rolledBack
        case DeviceProtocolError.unsupportedVersion: return .needsUpdate
        case is DeviceProtocolError: return .unreadable
        case DeviceCloudError.membership: return .membership
        case let error as DeviceCloudError: return .service(error)
        case is SettingsNotApplied: return .couldNotApply
        default: return .storage
        }
    }

    // MARK: The object at the service

    /// What the service holds, as it was found.
    private struct Found: Sendable {
        let object: CloudObject
        let key: SettingsSyncKey
        let mark: SettingsSyncMark
        let document: SettingsSyncDocument
        /// The document with what was changed here.
        let merged: SettingsSyncDocument
    }

    private enum Step: Sendable {
        case done
        case needsKey
        /// Apply it here, then go on with `adopt`.
        case merge(Found)
        case write(Data, SettingsSyncKey)
    }

    private func readObject() async throws -> CloudObject {
        try Self.checked(await cloud.object(className: SettingsSyncObject.settingsClass, object: SettingsSyncObject.settingsObject))
    }

    /// A version nobody can have counted up to is not the object's.
    private static func checked(_ object: CloudObject) throws -> CloudObject {
        guard object.version <= SettingsSyncObject.maximumVersion else { throw DeviceCloudError.other("bad_response") }
        return object
    }

    /// Which turn of the key an object says it is under, if that can be right. Nobody has vouched
    /// for it: 0 where there is nothing to go by.
    private static func generation(of object: CloudObject, _ sync: DeviceVault.Sync?) -> UInt32 {
        guard let bytes = object.bytes, let head = try? SettingsSyncObject.head(of: bytes),
              (sync ?? .init(enabled: false)).canFollow(head.generation)
        else { return 0 }
        return head.generation
    }

    /// Reads, merges, applies, and writes only if there is something to add. Whoever wrote in
    /// between is read again first.
    private func syncOnce(_ settings: SyncedSettingsSource, resetting: Bool) async throws -> SettingsSyncState {
        var object = try await readObject(), hasLookedAgain = false
        for _ in 0..<Self.attempts {
            let current = object, values = SyncedSettings.withoutDefaults(try await settings.values())
            var step: Step
            do {
                step = try await locked { link, stored in
                    try resetting ? link.replace(current, stored, values) : link.merge(current, stored, values)
                }
                if case .merge(let found) = step {
                    // Not while locked: how long the app takes to change its settings is not known here.
                    let applied = try await apply(found.merged, to: values, settings)
                    step = try await locked { link, stored in try link.adopt(found, stored, applied) }
                }
            } catch DeviceProtocolError.rolledBack where !hasLookedAgain {
                // Another device may have written and told this one about it since the object was read.
                hasLookedAgain = true
                object = try await readObject()
                continue
            }
            switch step {
            case .done, .merge:
                return .upToDate(now())
            case .needsKey:
                return .waitingForKey
            case .write(let bytes, let key):
                do {
                    let answer = try await cloud.write(bytes, className: SettingsSyncObject.settingsClass, object: SettingsSyncObject.settingsObject, over: current)
                    switch answer {
                    case .written(let version):
                        // The version is part of what was encrypted. Under any other nobody can read it.
                        guard version == current.version + 1 else { throw DeviceCloudError.other("bad_version") }
                        try await locked { link, stored in
                            guard var sync = stored.sync, sync.enabled else { return }
                            let mark = SettingsSyncMark(object: bytes, generation: key.generation, version: version)
                            sync.mark = sync.mark?.raised(to: mark) ?? mark
                            try link.use(key, sync, stored)
                        }
                        return .upToDate(now())
                    case .conflict(let newer):
                        object = try Self.checked(newer)
                    }
                } catch DeviceCloudError.epochChanged {
                    object = try await readObject()
                }
            }
        }
        throw DeviceCloudError.busy
    }

    /// One look at the object. Call it while locked.
    private func merge(_ object: CloudObject, _ stored: DeviceVault, _ values: [String: SyncedSettingValue]) throws -> Step {
        guard var sync = stored.sync, sync.enabled else { return .done }
        let me = try stored.identity().id

        guard let bytes = object.bytes else {
            // This device knows better than to take that for a first time.
            guard sync.mark == nil else { throw DeviceProtocolError.rolledBack }
            return try start(after: sync.generation, over: object, sync, stored, values)
        }

        let head = try SettingsSyncObject.head(of: bytes)
        if let mark = sync.mark, (head.generation, object.version) < (mark.generation, mark.version) { throw DeviceProtocolError.rolledBack }
        guard let key = ([sync.key, sync.pending].compactMap { $0 } + sync.offered).first(where: { $0.id == head.keyID }) else {
            // Another device's key is in use, so one made here never will be.
            sync.pending = nil
            // Asked for with every envelope that goes out, until it is here.
            sync.wanted = head.keyID
            if sync.mark == nil { try storage.save(base: nil, device: me) }
            try keep(stored, sync)
            return .needsKey
        }
        let document = try SettingsSyncDocument(decoding: SettingsSyncObject.open(bytes, key: key, version: object.version))
        guard head.generation == key.generation else { throw DeviceProtocolError.badContent }
        let mark = SettingsSyncMark(object: bytes, generation: head.generation, version: object.version)
        try sync.mark?.check(mark)

        // A base left by a first write that another device was quicker with is not one to merge from.
        let base = sync.mark != nil || key == sync.pending ? try storage.syncBase() : nil
        let merged = try base?.merged(with: document, values, device: me, now: milliseconds) ?? document.joined(by: values, device: me, now: milliseconds)
        return .merge(Found(object: object, key: key, mark: mark, document: document, merged: merged))
    }

    /// Changes the settings here that the merged document says are different, or none of them.
    /// Returns this device's settings as they are then.
    private func apply(_ merged: SettingsSyncDocument, to values: [String: SyncedSettingValue], _ settings: SyncedSettingsSource) async throws -> [String: SyncedSettingValue] {
        var changes: [String: SyncedSettingValue] = [:]
        for item in merged.items {
            guard let value = item.setting, SyncedSettings.accepts(value, for: item.name), let mine = values[item.name] else { continue }
            if let wanted = SyncedSettings.withoutDefaults([item.name: value])[item.name], wanted != mine { changes[item.name] = wanted }
        }
        guard !changes.isEmpty else { return values }
        do {
            try await settings.apply(SyncedSettings.withDefaults(changes))
        } catch {
            try? await settings.apply(SyncedSettings.withDefaults(values.filter { changes[$0.key] != nil }))
            throw SettingsNotApplied()
        }
        return values.merging(changes) { $1 }
    }

    /// The object has been taken over here. Notes that, and says what to write back. Call it while locked.
    private func adopt(_ found: Found, _ stored: DeviceVault, _ values: [String: SyncedSettingValue]) throws -> Step {
        guard var sync = stored.sync, sync.enabled else { return .done }
        let me = try stored.identity().id
        // Another device may have told of something newer meanwhile.
        try sync.mark?.check(found.mark)
        try storage.save(base: SettingsSyncBase(document: found.merged, values: values), device: me)
        sync.mark = found.mark
        sync = try use(found.key, sync, stored)

        let version = found.object.version + 1
        if sync.needsNewKey(at: now()) {
            // A device that knows this key was removed.
            let next = try sync.pending.flatMap { $0.generation > found.key.generation ? $0 : nil } ?? SettingsSyncKey(generation: found.key.generation + 1)
            sync.pending = next
            try keep(vault ?? stored, sync)
            return .write(try SettingsSyncObject.seal(found.merged.encoded(), key: next, version: version), next)
        }
        guard found.merged != found.document else { return .done }
        return .write(try SettingsSyncObject.seal(found.merged.encoded(), key: found.key, version: version), found.key)
    }

    /// A new start from this device's settings, over whatever is there. Call it while locked.
    private func replace(_ object: CloudObject, _ stored: DeviceVault, _ values: [String: SyncedSettingValue]) throws -> Step {
        guard let sync = stored.sync, sync.enabled else { return .done }
        return try start(after: max(sync.generation, Self.generation(of: object, sync)), over: object, sync, stored, values)
    }

    /// Writes this device's settings, and nothing else, under a key made for it. It is never one
    /// from before: where the versions begin again at 1, an object from the first time would
    /// otherwise fit in the place of a new one.
    private func start(after generation: UInt32, over object: CloudObject, _ sync: DeviceVault.Sync, _ stored: DeviceVault, _ values: [String: SyncedSettingValue]) throws -> Step {
        let me = try stored.identity().id, key = try SettingsSyncKey(generation: generation + 1)
        let document = try SettingsSyncDocument().recording(values, device: me, now: milliseconds)
        var sync = sync
        // The write before this one may be there after all, or still on its way.
        if let pending = sync.pending { sync.offered = (sync.offered + [pending]).suffix(Self.maximumOffers) }
        // Kept before it is used: should the answer to the write be lost, this is what opens the object.
        sync.pending = key
        sync.wanted = nil
        try keep(stored, sync)
        try storage.save(base: SettingsSyncBase(document: document, values: values), device: me)
        return .write(try SettingsSyncObject.seal(document.encoded(), key: key, version: object.version + 1), key)
    }

    private func keep(_ stored: DeviceVault, _ sync: DeviceVault.Sync) throws {
        var next = stored
        next.sync = sync
        try keep(next)
    }

    /// The object at the service is known to use this key. A key that was made here to replace
    /// another is handed to the other devices now, and not a moment earlier.
    @discardableResult
    private func use(_ key: SettingsSyncKey, _ sync: DeviceVault.Sync, _ stored: DeviceVault) throws -> DeviceVault.Sync {
        var sync = sync
        let isNewFromHere = key == sync.pending
        sync.key = key
        sync.wanted = nil
        sync.offered.removeAll { $0.generation <= key.generation }
        if isNewFromHere {
            sync.pending = nil
            // Nobody has had it so far, so none of those who were removed knows it.
            sync.exposed = [:]
        }
        var next = stored
        next.sync = sync
        try keep(next)
        if isNewFromHere, key.generation > 1 {
            for peer in next.peers where peer.confirmed { try queue(grant(key, sync.mark, next), as: .key, to: peer.id, vault: next) }
        }
        return sync
    }

    // MARK: Keys between devices

    private func grant(_ key: SettingsSyncKey, _ mark: SettingsSyncMark?, _ vault: DeviceVault) -> DeviceMessage {
        .syncKey(.init(key: key, versions: mark.map { [.init(className: SettingsSyncObject.settingsClass, object: SettingsSyncObject.settingsObject, version: $0.version)] } ?? [],
                       removed: vault.removed))
    }

    /// Hands the key to a device that asks for the one this device has, if sync is on here.
    /// Returns whether it did. Call it while locked.
    func answerKeyRequest(_ keyID: Data, _ message: Data, from device: DeviceID, vault: DeviceVault) throws -> Bool {
        // While somebody who was removed may know it, it is not passed on any more.
        guard let sync = vault.sync, sync.enabled, sync.exposed.isEmpty, let key = sync.key, key.id == keyID, vault.peer(device) != nil else { return false }
        try queue(grant(key, sync.mark, vault), as: .answer(message), to: device, vault: vault)
        return true
    }

    /// Takes a key another device sent. It counts only once the object at the service uses it.
    /// The devices the sender no longer trusts are removed here first, so that whoever has a
    /// new key also knows who must not get it. Returns whether to sync now. Call it while locked.
    func take(_ grant: DeviceSyncKeyGrant, from sender: DeviceID, me: DeviceID, vault: inout DeviceVault) throws -> Bool {
        guard let held = vault.sync, held.enabled else { return false }
        guard held.canFollow(grant.key.generation) else { throw DeviceProtocolError.badContent }
        let generation = held.key?.generation ?? 0, isNewer = grant.key.generation > generation
        guard grant.key.generation >= generation else { return false }
        for device in grant.removed where device != me && device != sender {
            // Nobody hands out a key that one it has removed may know.
            if isNewer { vault.sync?.exposed[device] = nil }
            if !vault.removed.contains(device) { try learn(device, from: sender, rotates: isNewer, replacingKeyFrom: isNewer ? nil : now(), in: &vault) }
        }
        guard var sync = vault.sync else { return false }
        // What a first write from here left behind is not something this device has synced.
        if sync.mark == nil { try storage.save(base: nil, device: me) }
        if sync.key != grant.key, !sync.offered.contains(grant.key) { sync.offered = (sync.offered + [grant.key]).suffix(Self.maximumOffers) }
        for told in grant.versions where told.className == SettingsSyncObject.settingsClass && told.object == SettingsSyncObject.settingsObject {
            let mark = SettingsSyncMark(generation: grant.key.generation, version: told.version, digest: nil)
            sync.mark = sync.mark?.raised(to: mark) ?? mark
        }
        vault.sync = sync
        return true
    }
}
