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
    /// How long to wait before asking a device for the same key again.
    private static let askingInterval: TimeInterval = 3_600
    private static let maximumOffers = 8

    private var milliseconds: UInt64 { UInt64(max(0, now().timeIntervalSince1970 * 1_000)) }

    /// Turns settings sync on or off on this device. Turned on, the device takes over what the
    /// others have and adds only what nobody has set yet.
    public func setSync(_ isOn: Bool) async {
        do {
            _ = try await ownVault()
            try await locked { stored in
                guard stored.sync?.enabled ?? false != isOn else { return }
                var next = stored
                if next.sync == nil { next.sync = .init(enabled: isOn) }
                next.sync?.enabled = isOn
                // Whatever is changed while sync is off stays here: turned on again, it joins anew.
                try storage.save(base: nil, device: stored.identity().id)
                try keep(next)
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
        var generation: UInt32 = 0
        for attempt in 1...3 {
            let object = try await readObject()
            generation = max(generation, object.bytes.flatMap { try? SettingsSyncObject.head(of: $0).generation } ?? 0)
            do {
                try await cloud.clear(epoch: object.epoch)
                break
            } catch DeviceCloudError.epochChanged where attempt < 3 {}
        }
        guard vault != nil else { return }
        try await locked { stored in
            // Turned on again some day, sync starts under a key that the others can tell is a newer one.
            let known = [stored.sync?.key?.generation, stored.sync?.pending?.generation, stored.sync?.mark?.generation, generation]
            try keep(stored, DeviceVault.Sync(enabled: false, pending: SettingsSyncKey(generation: (known.compactMap { $0 }.max() ?? 0) + 1)))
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

    private enum Step: Sendable {
        case done
        case write(Data, SettingsSyncKey)
        case needsKey(Data)
    }

    private func readObject() async throws -> CloudObject {
        try await cloud.object(className: SettingsSyncObject.settingsClass, object: SettingsSyncObject.settingsObject)
    }

    /// Reads, merges, applies, and writes only if there is something to add. Whoever wrote in
    /// between is read again first.
    private func syncOnce(_ settings: SyncedSettingsSource, resetting: Bool) async throws -> SettingsSyncState {
        var object = try await readObject(), hasLookedAgain = false
        for _ in 0..<Self.attempts {
            let current = object, step: Step
            do {
                step = try await locked { stored in
                    try await resetting ? replace(current, stored, settings) : merge(current, stored, settings)
                }
            } catch DeviceProtocolError.rolledBack where !hasLookedAgain {
                // Another device may have written and told this one about it since the object was read.
                hasLookedAgain = true
                object = try await readObject()
                continue
            }
            switch step {
            case .done:
                return .upToDate(now())
            case .needsKey(let id):
                try await askForKey(id)
                return .waitingForKey
            case .write(let bytes, let key):
                do {
                    let answer = try await cloud.write(bytes, className: SettingsSyncObject.settingsClass, object: SettingsSyncObject.settingsObject, over: current)
                    switch answer {
                    case .written(let version):
                        // The version is part of what was encrypted. Under any other nobody can read it.
                        guard version == current.version + 1 else { throw DeviceCloudError.other("bad_version") }
                        try await locked { stored in
                            guard var sync = stored.sync else { return }
                            let mark = SettingsSyncMark(object: bytes, generation: key.generation, version: version)
                            sync.mark = sync.mark?.raised(to: mark) ?? mark
                            try use(key, sync, stored)
                        }
                        return .upToDate(now())
                    case .conflict(let newer):
                        object = newer
                    }
                } catch DeviceCloudError.epochChanged {
                    object = try await readObject()
                }
            }
        }
        throw DeviceCloudError.busy
    }

    /// One look at the object: what of it to apply here, and what to write back.
    private func merge(_ object: CloudObject, _ stored: DeviceVault, _ settings: SyncedSettingsSource) async throws -> Step {
        guard var sync = stored.sync, sync.enabled else { return .done }
        let me = try stored.identity().id

        guard let bytes = object.bytes else {
            // This device knows better than to take that for a first time.
            guard sync.mark == nil else { throw DeviceProtocolError.rolledBack }
            return try await start(sync.pending ?? SettingsSyncKey(generation: 1), over: object, sync, stored, settings)
        }

        let head = try SettingsSyncObject.head(of: bytes)
        if let mark = sync.mark, (head.generation, object.version) < (mark.generation, mark.version) { throw DeviceProtocolError.rolledBack }
        guard let key = ([sync.key, sync.pending].compactMap { $0 } + sync.offered).first(where: { $0.id == head.keyID }) else {
            // Another device's key is in use, so one made here never will be.
            sync.pending = nil
            if sync.mark == nil { try storage.save(base: nil, device: me) }
            try keep(stored, sync)
            return .needsKey(head.keyID)
        }
        let document = try SettingsSyncDocument(decoding: SettingsSyncObject.open(bytes, key: key, version: object.version))
        guard head.generation == key.generation else { throw DeviceProtocolError.badContent }
        let mark = SettingsSyncMark(object: bytes, generation: head.generation, version: object.version)
        try sync.mark?.check(mark)

        var values = SyncedSettings.withoutDefaults(try await settings.values())
        // A base left by a first write that another device was quicker with is not one to merge from.
        let base = sync.mark != nil || key == sync.pending ? try storage.syncBase() : nil
        let merged = try base?.merged(with: document, values, device: me, now: milliseconds) ?? document.joined(by: values, device: me, now: milliseconds)
        try await apply(merged, to: &values, settings)
        try storage.save(base: SettingsSyncBase(document: merged, values: values), device: me)
        sync.mark = mark
        sync = try use(key, sync, stored)

        if sync.needsNewKey {
            // A device that knows this key was removed.
            let next = try sync.pending.flatMap { $0.generation > key.generation ? $0 : nil } ?? SettingsSyncKey(generation: key.generation + 1)
            sync.pending = next
            try keep(vault ?? stored, sync)
            return .write(try SettingsSyncObject.seal(merged.encoded(), key: next, version: object.version + 1), next)
        }
        guard merged != document else { return .done }
        return .write(try SettingsSyncObject.seal(merged.encoded(), key: key, version: object.version + 1), key)
    }

    /// Changes the settings here that the merged document says are different, or none of them.
    private func apply(_ merged: SettingsSyncDocument, to values: inout [String: SyncedSettingValue], _ settings: SyncedSettingsSource) async throws {
        var changes: [String: SyncedSettingValue] = [:]
        for item in merged.items {
            guard let value = item.setting, SyncedSettings.accepts(value, for: item.name), let mine = values[item.name] else { continue }
            if let wanted = SyncedSettings.withoutDefaults([item.name: value])[item.name], wanted != mine { changes[item.name] = wanted }
        }
        guard !changes.isEmpty else { return }
        let before = values.filter { changes[$0.key] != nil }
        do {
            try await settings.apply(SyncedSettings.withDefaults(changes))
        } catch {
            try? await settings.apply(SyncedSettings.withDefaults(before))
            throw SettingsNotApplied()
        }
        values.merge(changes) { $1 }
    }

    /// A new start from this device's settings, over whatever is there.
    private func replace(_ object: CloudObject, _ stored: DeviceVault, _ settings: SyncedSettingsSource) async throws -> Step {
        guard let sync = stored.sync, sync.enabled else { return .done }
        let known = [sync.key?.generation, sync.pending?.generation, sync.mark?.generation, object.bytes.flatMap { try? SettingsSyncObject.head(of: $0).generation }]
        return try await start(SettingsSyncKey(generation: (known.compactMap { $0 }.max() ?? 0) + 1), over: object, sync, stored, settings)
    }

    /// Writes this device's settings, and nothing else, under a key made here.
    private func start(_ key: SettingsSyncKey, over object: CloudObject, _ sync: DeviceVault.Sync, _ stored: DeviceVault, _ settings: SyncedSettingsSource) async throws -> Step {
        let me = try stored.identity().id, values = SyncedSettings.withoutDefaults(try await settings.values())
        let document = try SettingsSyncDocument().recording(values, device: me, now: milliseconds)
        var sync = sync
        // Kept before it is used: should the answer to the write be lost, this is what opens the object.
        sync.pending = key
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
        sync.offered.removeAll { $0.generation <= key.generation }
        if isNewFromHere {
            sync.pending = nil
            sync.needsNewKey = false
        }
        var next = stored
        next.sync = sync
        try keep(next)
        if isNewFromHere, key.generation > 1 { try queue(grant(key, sync.mark, next), to: next.peers.filter(\.confirmed).map(\.id), vault: next) }
        return sync
    }

    // MARK: Keys between devices

    private func grant(_ key: SettingsSyncKey, _ mark: SettingsSyncMark?, _ vault: DeviceVault) -> DeviceMessage {
        .syncKey(.init(key: key, versions: mark.map { [.init(className: SettingsSyncObject.settingsClass, object: SettingsSyncObject.settingsObject, version: $0.version)] } ?? [],
                       removed: vault.removed))
    }

    private func askForKey(_ id: Data) async throws {
        try await locked { stored in
            let due = stored.peers.filter(\.confirmed).map(\.id).filter { device in
                guard let last = askedForKey[device] else { return true }
                return last.key != id || now().timeIntervalSince(last.at) >= Self.askingInterval
            }
            try queue(.syncKeyRequest(keyID: id), to: due, vault: stored)
            due.forEach { askedForKey[$0] = (id, now()) }
        }
    }

    /// Hands the key to a device that asks for the one this device has, if sync is on here.
    func answerKeyRequest(_ keyID: Data, from device: DeviceID, vault: DeviceVault) throws {
        // While a removal waits for a new key, the old one is not passed on any more.
        guard let sync = vault.sync, sync.enabled, !sync.needsNewKey, let key = sync.key, key.id == keyID, vault.peer(device) != nil else { return }
        try queue(grant(key, sync.mark, vault), to: [device], vault: vault)
    }

    /// Takes a key another device sent. It counts only once the object at the service uses it.
    /// The devices the sender no longer trusts are removed here first, so that whoever has a
    /// new key also knows who must not get it. Returns whether to sync now.
    func take(_ grant: DeviceSyncKeyGrant, from sender: DeviceID, me: DeviceID, vault: inout DeviceVault) throws -> Bool {
        guard let sync = vault.sync, sync.enabled, grant.key.generation >= (sync.key?.generation ?? 0) else { return false }
        for device in grant.removed where device != me && device != sender && !vault.removed.contains(device) {
            // The sender replaces the key itself.
            let neededNewKey = vault.sync?.needsNewKey ?? false
            try drop(device, from: &vault)
            vault.sync?.needsNewKey = neededNewKey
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
