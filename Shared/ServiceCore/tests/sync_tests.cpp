// Settings sync between devices of one account over a service in memory.
#include "link_fakes.hpp"

namespace xsime::service::testing {
namespace {
using Names = std::vector<std::string>;
using Ids = std::vector<DeviceId>;
using Value = SettingValue;

const std::string kCommit = synced_settings::Habit("wubi86", "rimes_wubi_manual_commit");
const std::string kWidth = synced_settings::Habit("wubi86", "full_shape");
const std::string kPunctuation = synced_settings::Habit("lingxi_wubi", "ascii_punct");
const std::string kLanguages = synced_settings::kTranslationLanguages;
const std::string kSpeak = synced_settings::kSpeakTranslation;
const std::string kObject = "settings/shared";
const Value kOn = Value::Flag(true), kOff = Value::Flag(false);

Value ValueOf(const TestDevice& device, const std::string& name) { return (*device.settings)[name]; }
bool IsUpToDate(const TestDevice& device) { return device.sync() == SyncKind::UpToDate; }

/// Lets the devices talk until nothing is left to say.
void Settle(std::initializer_list<const TestDevice*> devices) {
    for (int round = 0; round < 4; ++round)
        for (const auto* device : devices) device->link->Refresh();
}

MemoryDeviceCloud::Object ObjectIn(const MemoryDeviceCloud& cloud) {
    const auto objects = cloud.objects();
    REQUIRE(objects.count(kObject) == 1);
    return objects.at(kObject);
}
std::uint32_t GenerationIn(const MemoryDeviceCloud& cloud) { return settings_object::ReadHead(ObjectIn(cloud).bytes).generation; }

/// What is really stored, opened with the key of one of the devices.
SettingsSyncDocument Stored(const MemoryDeviceCloud& cloud, const TestDevice& device) {
    const auto object = ObjectIn(cloud);
    const auto key = device.Sync().key;
    REQUIRE(key.has_value());
    return SettingsSyncDocument::Decode(settings_object::Open(object.bytes, *key, object.version));
}
std::optional<Value> SettingIn(const SettingsSyncDocument& document, const std::string& name) {
    const auto* item = document.Find(name);
    return item ? item->Setting() : std::nullopt;
}
Names NamesIn(const SettingsSyncDocument& document) {
    Names out;
    for (const auto& item : document.items()) out.push_back(item.name());
    return out;
}

struct SyncedDevices : PairedDevices {
    explicit SyncedDevices(const SettingValues& mac_settings = {}, const SettingValues& phone_settings = {}) : PairedDevices(mac_settings, phone_settings) {
        mac.link->SetSync(true);
        phone.link->SetSync(true);
        Settle({&mac, &phone});
        CHECK(IsUpToDate(mac) && IsUpToDate(phone));
    }
};

struct ThreeDevices : SyncedDevices {
    ThreeDevices() : SyncedDevices({{kCommit, kOn}}), lost(cloud, Platform::Ios, "丢了的手机") {
        Pair(mac, lost);
        lost.link->SetSync(true);
        Settle({&mac, &lost, &phone});
        CHECK(IsUpToDate(lost));
        CHECK(lost.Sync().key == mac.Sync().key);
    }
    void CheckLockedOut(std::uint32_t generation) const {
        const auto object = ObjectIn(*cloud);
        const auto sync = lost.Sync();
        CHECK(settings_object::ReadHead(object.bytes).generation >= generation);
        auto keys = sync.offered;
        if (sync.key) keys.push_back(*sync.key);
        if (sync.pending) keys.push_back(*sync.pending);
        for (const auto& key : keys) CHECK_REFUSED(settings_object::Open(object.bytes, key, object.version));
    }
    const TestDevice lost;
};

/// An object nobody can read. What it says about its key is not vouched for by anybody.
Bytes Unreadable(std::uint32_t generation) {
    ByteWriter writer{Bytes("XSS")};
    writer.Integer(std::uint8_t{1});
    writer.Integer(generation);
    writer.Raw(Bytes(16 + 12 + 16 + 3, '\0'));
    return writer.data();
}
} // namespace

// Joining

TEST(sync, TheSecondDeviceTakesOverWhatIsThereAndAddsTheRest) {
    PairedDevices d({{kCommit, kOn}, {kLanguages, Value::Text("ja>en")}}, {{kCommit, kOff}, {kWidth, kOn}});
    d.mac.link->SetSync(true);
    CHECK(IsUpToDate(d.mac));
    d.phone.link->SetSync(true);
    CHECK_EQ(d.phone.sync(), SyncKind::WaitingForKey);
    CHECK_MSG(ValueOf(d.phone, kCommit) == kOff, "nothing changes before the key is here");
    Settle({&d.mac, &d.phone});
    CHECK(ValueOf(d.phone, kCommit) == kOn);
    CHECK(ValueOf(d.phone, kLanguages) == Value::Text("ja>en"));
    CHECK(ValueOf(d.phone, kWidth) == kOn);
    CHECK(ValueOf(d.mac, kWidth) == kOn);
    CHECK(ValueOf(d.mac, kCommit) == kOn);
    CHECK(IsUpToDate(d.phone));

    // One key, the same on both, and the service saw neither it nor a setting.
    const auto key = d.mac.Sync().key;
    REQUIRE(key.has_value());
    CHECK(d.phone.Sync().key == key);
    auto seen = d.cloud->written();
    for (const auto& bytes : d.cloud->sent()) seen.push_back(bytes);
    for (const auto& bytes : seen) CHECK(bytes.find(key->secret()) == Bytes::npos && bytes.find("habit") == Bytes::npos);
}

TEST(sync, DefaultsAreNotChoices) {
    SyncedDevices d({}, {{kLanguages, Value::Text("en>ja")}, {kSpeak, kOn}});
    CHECK_EQ_MSG(NamesIn(Stored(*d.cloud, d.mac)), (Names{kLanguages, kSpeak}), "the first device had chosen nothing");
    CHECK(ValueOf(d.mac, kLanguages) == Value::Text("en>ja"));
    CHECK(ValueOf(d.mac, kSpeak) == kOn);
    // Going back to the default is a choice like any other, and arrives as the default itself.
    d.phone.settings->Set(kLanguages, Value::Text("zh-Hans>en"));
    Settle({&d.phone, &d.mac});
    CHECK(ValueOf(d.mac, kLanguages) == Value::Text("zh-Hans>en"));
    CHECK(SettingIn(Stored(*d.cloud, d.mac), kLanguages) == Value::Standard());
}

TEST(sync, TwoDevicesTurningItOnAtOnceEndUpWithOneKey) {
    PairedDevices d({{kCommit, kOn}}, {{kWidth, kOn}});
    d.mac.connection->OnNextWrite([&] { d.phone.link->SetSync(true); });
    d.mac.link->SetSync(true);
    CHECK_EQ(d.mac.sync(), SyncKind::WaitingForKey);
    CHECK_MSG(!d.mac.Sync().pending, "the key that lost is gone");
    Settle({&d.phone, &d.mac});
    CHECK(d.mac.Sync().key == d.phone.Sync().key);
    for (const TestDevice* device : {&d.mac, &d.phone}) {
        CHECK(ValueOf(*device, kCommit) == kOn && ValueOf(*device, kWidth) == kOn);
        CHECK(IsUpToDate(*device));
    }
    CHECK_EQ(ObjectIn(*d.cloud).version, 2u);
}

TEST(sync, TurningItOffAndOnAgainJoinsAnew) {
    SyncedDevices d({{kCommit, kOn}});
    d.phone.link->SetSync(false);
    d.phone.settings->Set(kCommit, kOff);
    d.phone.settings->Set(kWidth, kOn);
    d.mac.settings->Set(kPunctuation, kOn);
    Settle({&d.mac, &d.phone});
    CHECK(ValueOf(d.phone, kCommit) == kOff && ValueOf(d.phone, kPunctuation) == Value::Standard());
    CHECK_EQ(d.phone.sync(), SyncKind::Off);
    d.phone.link->SetSync(true);
    CHECK_MSG(IsUpToDate(d.phone), "it still has the key");
    for (const auto& name : {kCommit, kPunctuation, kWidth}) CHECK(ValueOf(d.phone, name) == kOn);
}

TEST(sync, ASettingThatIsNewToThisVersionIsNotAChange) {
    SyncedDevices d({{kCommit, kOn}});
    // The phone's version did not know `width` yet when it last synced.
    auto base = d.phone.storage.SyncBase();
    REQUIRE(base.has_value());
    base->values.erase(kWidth);
    d.phone.storage.Save(base, d.phone.Id());
    d.mac.settings->Set(kWidth, kOn);
    d.mac.link->Refresh();
    d.phone.settings->Set(kWidth, kOff);
    Settle({&d.phone, &d.mac});
    CHECK(ValueOf(d.phone, kWidth) == kOn && ValueOf(d.mac, kWidth) == kOn);
}

// Changes

TEST(sync, ChangesOnBothSidesAreKept) {
    SyncedDevices d;
    d.mac.settings->Set(kCommit, kOn);
    d.phone.settings->Set(kWidth, kOn);
    // The phone writes between the Mac's reading and writing.
    d.mac.connection->OnNextWrite([&] { d.phone.link->Refresh(); });
    Settle({&d.mac, &d.phone});
    for (const TestDevice* device : {&d.mac, &d.phone}) CHECK(ValueOf(*device, kCommit) == kOn && ValueOf(*device, kWidth) == kOn);
    // The later change of one setting wins on both.
    d.mac.settings->Set(kPunctuation, kOn);
    d.mac.link->Refresh();
    d.phone.clock->SetOffset(5);
    d.phone.settings->Set(kPunctuation, kOff);
    Settle({&d.phone, &d.mac});
    CHECK(ValueOf(d.mac, kPunctuation) == kOff && ValueOf(d.phone, kPunctuation) == kOff);

    // Nothing is written when there is nothing to say.
    const auto before = d.cloud->written().size();
    Settle({&d.mac, &d.phone});
    CHECK_EQ(d.cloud->written().size(), before);
}

TEST(sync, AChangeArrivesByItself) {
    SyncedDevices d;
    d.mac.link->Start();
    EVENTUALLY(d.cloud->ListenerCount() == 1);
    d.phone.settings->Set(kCommit, kOn);
    d.phone.link->SettingsChanged();
    d.phone.link->SettingsChanged();
    EVENTUALLY(ValueOf(d.mac, kCommit) == kOn);
    d.mac.link->Stop();
}

TEST(sync, ALostAnswerIsNotASecondWrite) {
    PairedDevices d({{kCommit, kOn}});
    d.cloud->LoseNextWriteAnswer();
    d.mac.link->SetSync(true);
    CHECK(d.mac.State().sync == SettingsSyncState::Failed({SyncTrouble::Service, CloudError(ErrorKind::Offline)}));
    const auto restarted = d.mac.Restarted();
    restarted.link->Refresh();
    CHECK(IsUpToDate(restarted));
    CHECK_EQ(ObjectIn(*d.cloud).version, 1u);
    CHECK(!d.mac.Sync().pending);
    CHECK(d.mac.Sync().key.has_value());
}

TEST(sync, WhatThisVersionDoesNotKnowIsKept) {
    SyncedDevices d({{kCommit, kOn}});
    const auto key = d.mac.Sync().key;
    const auto object = ObjectIn(*d.cloud);
    const auto device = d.phone.Id();
    auto document = Stored(*d.cloud, d.mac);
    document.Set(SettingsSyncItem("zz/later", 5, device, 9, "\1\2\3"));
    document.Set(SettingsSyncItem("zz/text", 5, device, 2, "新的"));
    // A known setting with a value that makes no sense here.
    document.Set(SettingsSyncItem(kLanguages, Value::Text("en>en"), 9'999'999'999'999, device));
    d.cloud->ReplaceObject(kObject, object.version + 1, settings_object::Seal(document.Encode(), *key, object.version + 1));
    d.mac.settings->Set(kWidth, kOn);
    d.mac.link->Refresh();
    const auto after = Stored(*d.cloud, d.mac);
    REQUIRE(after.Find("zz/later"));
    CHECK(after.Find("zz/later")->value() == "\1\2\3");
    CHECK(SettingIn(after, "zz/text") == Value::Text("新的"));
    CHECK_MSG(SettingIn(after, kLanguages) == Value::Text("en>en"), "not applied, and not overwritten either");
    CHECK(SettingIn(after, kWidth) == kOn);
    CHECK(ValueOf(d.mac, kLanguages) == Value::Standard());
}

TEST(sync, SettingsThatCannotBeAppliedAreLeftAlone) {
    SyncedDevices d;
    d.mac.settings->Set(kCommit, kOn);
    d.mac.link->Refresh();
    d.phone.settings->SetRefuses(true);
    d.phone.link->Refresh();
    CHECK_EQ(d.phone.SyncProblem(), std::optional(SyncTrouble::CouldNotApply));
    CHECK(ValueOf(d.phone, kCommit) == Value::Standard());
    const auto version = ObjectIn(*d.cloud).version;
    d.phone.settings->SetRefuses(false);
    d.phone.link->Refresh();
    CHECK(ValueOf(d.phone, kCommit) == kOn);
    CHECK_EQ_MSG(ObjectIn(*d.cloud).version, version, "the phone had nothing to add");
}

TEST(sync, ReadingNeedsNoMembership) {
    SyncedDevices d;
    d.mac.settings->Set(kCommit, kOn);
    d.mac.link->Refresh();
    d.cloud->SetMember(false);
    d.phone.link->Refresh();
    CHECK(ValueOf(d.phone, kCommit) == kOn);
    CHECK(IsUpToDate(d.phone));
    d.phone.settings->Set(kWidth, kOn);
    d.phone.link->Refresh();
    CHECK_EQ(d.phone.SyncProblem(), std::optional(SyncTrouble::Membership));
    d.cloud->SetMember(true);
    Settle({&d.phone, &d.mac});
    CHECK_MSG(ValueOf(d.mac, kWidth) == kOn, "the change was not forgotten");
}

// A service that cannot be trusted

TEST(sync, AnOldObjectIsRefused) {
    SyncedDevices d({{kCommit, kOn}});
    const auto old = ObjectIn(*d.cloud);
    d.mac.settings->Set(kCommit, kOff);
    Settle({&d.mac, &d.phone});
    const auto current = ObjectIn(*d.cloud);
    CHECK(current.version > old.version);

    d.cloud->ReplaceObject(kObject, old.version, old.bytes);
    d.mac.link->Refresh();
    CHECK_EQ(d.mac.SyncProblem(), std::optional(SyncTrouble::RolledBack));
    CHECK(ValueOf(d.mac, kCommit) == kOff);

    // Old content under the number of the current one, and another content under the same number.
    d.cloud->ReplaceObject(kObject, current.version, old.bytes);
    d.mac.link->Refresh();
    CHECK_EQ(d.mac.SyncProblem(), std::optional(SyncTrouble::Unreadable));
    d.cloud->ReplaceObject(kObject, current.version, settings_object::Seal(SettingsSyncDocument().Encode(), *d.mac.Sync().key, current.version));
    d.mac.link->Refresh();
    CHECK_EQ(d.mac.SyncProblem(), std::optional(SyncTrouble::RolledBack));
    CHECK(ValueOf(d.mac, kCommit) == kOff);

    // Also after a restart, and nothing was written over it.
    const auto writes = d.cloud->written().size();
    const auto restarted = d.mac.Restarted();
    d.cloud->ReplaceObject(kObject, old.version, old.bytes);
    restarted.link->Refresh();
    CHECK_EQ(restarted.SyncProblem(), std::optional(SyncTrouble::RolledBack));
    CHECK_EQ(d.cloud->written().size(), writes);
}

TEST(sync, ANewDeviceKnowsHowFarTheOthersAre) {
    PairedDevices d({{kCommit, kOn}});
    d.mac.link->SetSync(true);
    const auto old = ObjectIn(*d.cloud);
    d.mac.settings->Set(kCommit, kOff);
    d.mac.link->Refresh();
    d.phone.connection->Show(CloudObject{1, old.version, old.bytes});
    d.phone.link->SetSync(true);
    Settle({&d.mac, &d.phone});
    CHECK_EQ(d.phone.SyncProblem(), std::optional(SyncTrouble::RolledBack));
    CHECK(ValueOf(d.phone, kCommit) == Value::Standard());
    d.phone.connection->Show(std::nullopt);
    Settle({&d.phone});
    CHECK(ValueOf(d.phone, kCommit) == kOff);
}

TEST(sync, AChangedByteIsRefused) {
    SyncedDevices d({{kCommit, kOn}});
    const auto object = ObjectIn(*d.cloud);
    for (const std::size_t offset : {std::size_t{4}, std::size_t{9}, std::size_t{30}, object.bytes.size() - 1}) {
        auto bytes = object.bytes;
        bytes[offset] = static_cast<char>(bytes[offset] ^ 1);
        d.cloud->ReplaceObject(kObject, object.version + 1, bytes);
        d.phone.link->Refresh();
        CHECK_MSG(!IsUpToDate(d.phone), "byte " + std::to_string(offset));
        CHECK(ValueOf(d.phone, kCommit) == kOn);
    }
    d.cloud->ReplaceObject(kObject, object.version + 1, Bytes("XSS\2") + object.bytes.substr(4));
    d.phone.link->Refresh();
    CHECK_EQ(d.phone.SyncProblem(), std::optional(SyncTrouble::NeedsUpdate));
}

TEST(sync, EmptiedStorageStopsUntilTheUserResets) {
    SyncedDevices d({{kCommit, kOn}});
    d.cloud->EmptyStorage();
    Settle({&d.mac, &d.phone});
    for (const TestDevice* device : {&d.mac, &d.phone}) CHECK_EQ(device->SyncProblem(), std::optional(SyncTrouble::RolledBack));
    CHECK(d.cloud->objects().empty());

    d.phone.settings->Set(kWidth, kOn);
    d.phone.link->ResetSync();
    CHECK(IsUpToDate(d.phone));
    CHECK_EQ(ObjectIn(*d.cloud).version, 1u);
    CHECK_EQ(GenerationIn(*d.cloud), 2u);
    Settle({&d.mac, &d.phone});
    CHECK(IsUpToDate(d.mac));
    CHECK(ValueOf(d.mac, kWidth) == kOn);
}

TEST(sync, ClearingWhatTheServiceHolds) {
    SyncedDevices d({{kCommit, kOn}});
    d.mac.link->ClearSync();
    Settle({&d.mac, &d.phone});
    CHECK_EQ(d.mac.sync(), SyncKind::Off);
    CHECK_EQ(d.phone.SyncProblem(), std::optional(SyncTrouble::RolledBack));
    CHECK(ValueOf(d.mac, kCommit) == kOn && ValueOf(d.phone, kCommit) == kOn);
    CHECK(d.cloud->objects().empty());
    // Turned on again, the others follow by themselves.
    d.mac.settings->Set(kWidth, kOn);
    d.mac.link->SetSync(true);
    Settle({&d.mac, &d.phone});
    CHECK(IsUpToDate(d.mac) && IsUpToDate(d.phone));
    CHECK(ValueOf(d.phone, kWidth) == kOn);
    CHECK_EQ(d.mac.Sync().key->generation(), 2u);

    // Also when it was a device that never had sync on.
    const TestDevice other(d.cloud, Platform::Ios, "另一部手机");
    Pair(d.mac, other);
    other.link->ClearSync();
    other.link->SetSync(true);
    Settle({&d.mac, &d.phone, &other, &d.mac});
    CHECK(IsUpToDate(d.mac) && IsUpToDate(other));
    CHECK_EQ(d.mac.Sync().key->generation(), 3u);

    // Without a connection nothing is cleared, and the user is told so.
    d.cloud->SetOffline(true);
    CHECK_EQ(CloudRefusal([&] { other.link->ClearSync(); }), std::optional(ErrorKind::Offline));
    CHECK_EQ(d.cloud->objects().size(), 1u);
    CHECK(ValueOf(other, kWidth) == kOn);
}

TEST(sync, TurningItOffWhileItRuns) {
    SyncedDevices d;
    d.mac.connection->OnNextWrite([&] { d.mac.link->SetSync(false); });
    d.mac.settings->Set(kCommit, kOn);
    d.mac.link->Refresh();
    CHECK_EQ(d.mac.sync(), SyncKind::Off);
    CHECK(!d.mac.Sync().enabled);
}

TEST(sync, ResettingWhenNobodyHasTheKey) {
    PairedDevices d({{kCommit, kOn}}, {{kWidth, kOn}});
    d.mac.link->SetSync(true);
    d.mac.link->SignedOut();
    d.phone.link->SetSync(true);
    Settle({&d.phone});
    CHECK_EQ(d.phone.sync(), SyncKind::WaitingForKey);
    // Pressed while something else is under way, it still happens.
    {
        auto other = Meanwhile([&] { d.phone.link->Refresh(); }), reset = Meanwhile([&] { d.phone.link->ResetSync(); });
    }
    EVENTUALLY(IsUpToDate(d.phone));
    CHECK_EQ(ObjectIn(*d.cloud).version, 2u);
    CHECK_EQ(NamesIn(Stored(*d.cloud, d.phone)), Names{kWidth});
}

// Removing a device

TEST(sync, RemovingADeviceReplacesTheKey) {
    ThreeDevices d;
    // The last answer is lost, so the key has to be found again.
    d.cloud->LoseNextWriteAnswer();
    d.mac.link->Remove(d.lost.Id());
    CHECK(d.mac.Sync().IsReplacingKey());
    Settle({&d.mac, &d.phone});
    CHECK(!d.mac.Sync().IsReplacingKey());
    CHECK_EQ(d.mac.Sync().key->generation(), 2u);
    CHECK(d.mac.Sync().key == d.phone.Sync().key);
    CHECK_MSG(d.phone.Vault().removed() == Ids{d.lost.Id()}, "whoever has the new key knows whom not to give it");
    d.CheckLockedOut(2);
    d.phone.settings->Set(kWidth, kOn);
    Settle({&d.phone, &d.mac});
    CHECK(ValueOf(d.mac, kWidth) == kOn);
}

TEST(sync, AnotherDeviceReplacesTheKeyWhenTheOneRemovingCannot) {
    // Off, and on but without the key.
    for (const bool waits : {false, true}) {
        ThreeDevices d;
        d.mac.link->SetSync(false);
        if (waits) {
            auto vault = d.mac.Vault();
            DeviceVault::Sync sync;
            sync.enabled = true;
            vault.sync = sync;
            d.mac.storage.Save(vault);
            d.mac.link->Look();
        }
        d.mac.link->Remove(d.lost.Id());
        Settle({&d.phone, &d.mac});
        CHECK_EQ(d.phone.Sync().key->generation(), 2u);
        CHECK(!d.phone.Sync().IsReplacingKey());
        d.CheckLockedOut(2);
    }
}

TEST(sync, AComputerNobodyToldLearnsOfTheRemovalWithTheKey) {
    ThreeDevices d;
    // Computers are not paired with each other: this one hears of the removal only from the phone.
    const TestDevice other(d.cloud, Platform::MacOs, "另一台 Mac");
    Pair(other, d.phone);
    Pair(other, d.lost);
    other.link->SetSync(true);
    Settle({&other, &d.phone, &d.lost, &d.mac});
    CHECK(IsUpToDate(other));
    d.mac.link->Remove(d.lost.Id());
    Settle({&d.mac, &d.phone, &other});
    CHECK(other.Sync().key == d.mac.Sync().key);
    CHECK_EQ_MSG(other.Sync().key->generation(), 2u, "the lost phone cannot know it, so it is not replaced once more");
    CHECK_MSG(other.Vault().removed() == Ids{d.lost.Id()}, "or it would hand the new key to the lost phone");
    const auto phones = other.State().Phones();
    CHECK(phones.size() == 1 && phones[0].id == d.phone.Id());
    d.CheckLockedOut(2);
}

TEST(sync, TwoDevicesReplacingTheKeyAtOnceAgreeInTheEnd) {
    ThreeDevices d;
    const auto gone = d.lost.Id();
    d.mac.connection->OnNextWrite([&] { d.phone.link->Remove(gone); });
    d.mac.link->Remove(gone);
    Settle({&d.mac, &d.phone});
    CHECK(d.mac.Sync().key == d.phone.Sync().key);
    CHECK(!d.mac.Sync().IsReplacingKey() && !d.phone.Sync().IsReplacingKey());
    CHECK(IsUpToDate(d.mac) && IsUpToDate(d.phone));
    d.CheckLockedOut(2);
}

TEST(sync, AnOldKeyIsNotGivenAwayAfterARemoval) {
    ThreeDevices d;
    const auto old = d.mac.Sync().key;
    REQUIRE(old.has_value());
    const auto answers = [&] {
        const auto count = [&] {
            int count = 0;
            const auto outbox = d.mac.storage.Outbox();
            for (const auto& entry : outbox.entries()) count += entry.kind.type == EntryKind::Answer;
            return count;
        };
        const int before = count();
        d.cloud->Inject(Envelope::Seal(DeviceMessage::SyncKeyRequest(old->Id()), d.phone.Identity(), d.mac.OwnRecord(), Now()).bytes, d.mac.Id(), d.phone.Id());
        d.mac.link->Refresh();
        return count() - before;
    };
    // Without a membership nothing is sent or written, so what the Mac wants to say stays in its outbox.
    d.cloud->SetMember(false);
    CHECK_EQ(answers(), 1);
    d.mac.link->Remove(d.lost.Id());
    CHECK(d.mac.Sync().IsReplacingKey());
    CHECK_EQ(answers(), 0);
    CHECK_EQ(d.mac.SyncProblem(), std::optional(SyncTrouble::Membership));
    d.cloud->SetMember(true);
    Settle({&d.mac, &d.phone});
    d.CheckLockedOut(2);
    CHECK(d.mac.Sync().key == d.phone.Sync().key);
}

/// The one that removed a device says that it replaces the key, and is not seen again.
TEST(sync, TheOthersReplaceTheKeyAfterADay) {
    ThreeDevices d;
    d.mac.connection->OnNextWrite([] { throw CloudError(ErrorKind::Offline); });
    d.mac.link->Remove(d.lost.Id());
    CHECK_EQ(d.mac.Sync().key->generation(), 1u);
    for (const int hours : {0, 23}) {
        d.phone.clock->SetOffset(hours * 3'600);
        d.phone.link->Refresh();
        CHECK(d.phone.Vault().removed() == Ids{d.lost.Id()});
        CHECK_EQ_MSG(d.phone.Sync().key->generation(), 1u, "somebody else does it");
        CHECK(d.phone.Sync().IsReplacingKey());
    }
    d.phone.clock->SetOffset(25 * 3'600);
    d.phone.Restarted().link->Refresh();
    CHECK_EQ(d.phone.Sync().key->generation(), 2u);
    CHECK(!d.phone.Sync().IsReplacingKey());
    d.CheckLockedOut(2);
    d.mac.clock->SetOffset(25 * 3'600);
    Settle({&d.mac, &d.phone});
    CHECK(d.mac.Sync().key == d.phone.Sync().key);
    CHECK_EQ_MSG(d.mac.Sync().key->generation(), 2u, "once is enough");
}

/// While the app runs nobody has to open anything for that.
TEST(sync, TheDayIsNotForgotten) {
    ThreeDevices d;
    d.mac.connection->OnNextWrite([] { throw CloudError(ErrorKind::Offline); });
    d.mac.link->Remove(d.lost.Id());
    d.phone.link->Refresh();
    d.phone.clock->SetOffset(DeviceLink::kReplacementTime - 2);
    d.phone.clock->Start();
    d.phone.link->Start();
    CHECK_EQ(d.phone.Sync().key->generation(), 1u);
    EVENTUALLY(d.phone.Sync().key->generation() == 2);
    d.phone.link->Stop();
}

/// Somebody else read the code from the screen as well. By the time that shows, the phone that was
/// allowed may have been given the key.
TEST(sync, APairingThatIsUndoneTakesTheKeyWithIt) {
    const auto cloud = std::make_shared<MemoryDeviceCloud>();
    const TestDevice mac(cloud, Platform::MacOs, "Mac", {{kCommit, kOn}}), phone(cloud, Platform::Ios, "手机"), other(cloud, Platform::Ios, "别人的");
    mac.link->SetSync(true);
    const auto code = mac.ShowCode();
    phone.link->Scan(code);
    EVENTUALLY(mac.IsAskedAbout(phone));
    mac.link->AllowPairing();
    EVENTUALLY(mac.IsPairedWith("手机"));
    phone.link->SetSync(true);
    Settle({&mac, &phone});
    const auto known = phone.Sync().key;
    REQUIRE(known.has_value());
    CHECK(mac.Sync().key == known);
    other.link->Scan(code);
    mac.link->Refresh();
    EVENTUALLY(mac.PairingFailure() == FailureKind::CodeSeenElsewhere);
    EVENTUALLY(mac.Sync().key->generation() == 2);
    const auto object = ObjectIn(*cloud);
    CHECK_REFUSED(settings_object::Open(object.bytes, *known, object.version));
    CHECK(mac.Vault().removed().empty());
}

// Limits

TEST(sync, StartingAnewOverWhateverTheServiceShows) {
    constexpr std::uint32_t kLast = INT32_MAX;
    // Followed as far as it can be true, and not beyond: one large number would otherwise use up all there are.
    const std::pair<std::uint32_t, std::uint32_t> cases[] = {{0, 2}, {1, 2}, {7, 8}, {1'001'000, 1'001'001}, {1'001'001, 2}, {kLast - 1, 2}, {kLast, 2}, {kLast + 1, 2}, {UINT32_MAX, 2}};
    for (const auto& [shown, expected] : cases) {
        for (const bool clears : {false, true}) {
            PairedDevices d;
            d.mac.link->SetSync(true);
            d.cloud->ReplaceObject(kObject, 5, Unreadable(shown));
            if (clears) {
                d.mac.link->ClearSync();
                d.mac.link->SetSync(true);
            } else {
                d.mac.link->ResetSync();
            }
            CHECK_MSG(IsUpToDate(d.mac), std::to_string(shown));
            CHECK_EQ_MSG(d.mac.Sync().key->generation(), expected, std::to_string(shown));
        }
    }
}

TEST(sync, AVersionNobodyCanHaveCountedToIsNotUsed) {
    const auto wrong = SettingsSyncState::Failed({SyncTrouble::Service, CloudError::Other("bad_response")});
    for (const std::uint64_t version : {std::uint64_t{INT64_MAX} + 1, std::uint64_t{UINT64_MAX}}) {
        PairedDevices d;
        d.mac.link->SetSync(true);
        const auto good = ObjectIn(*d.cloud);
        d.cloud->ReplaceObject(kObject, version, Unreadable(1));
        d.mac.link->Refresh();
        CHECK(d.mac.State().sync == wrong);
        d.mac.link->ResetSync();
        CHECK(d.mac.State().sync == wrong);
        // The same in the answer to a write.
        d.mac.connection->Show(CloudObject{1, good.version, good.bytes});
        d.mac.link->ResetSync();
        CHECK(d.mac.State().sync == wrong);
    }
}

TEST(sync, AKeyFromFarAheadIsNotTaken) {
    SyncedDevices d;
    const auto before = d.mac.Vault();
    for (const std::uint32_t generation : {std::uint32_t{1'001'001}, std::uint32_t{INT32_MAX}}) {
        const DeviceSyncKeyGrant grant{SettingsSyncKey(generation), {{"settings", "shared", 99}}, {DeviceIdentity::Create().id()}};
        d.cloud->Inject(Envelope::Seal(DeviceMessage::SyncKey(grant), d.phone.Identity(), d.mac.OwnRecord(), Now()).bytes, d.mac.Id(), d.phone.Id());
        d.mac.link->Refresh();
        CHECK_MSG(d.mac.Vault() == before, "nothing of it is used");
    }
    CHECK(IsUpToDate(d.mac));
}

/// Where the versions begin again at 1, an object from the first time fits in the place of the new
/// one in everything but the key.
TEST(sync, EveryNewStartHasANewKey) {
    PairedDevices d;
    d.mac.link->SetSync(true);
    std::vector<SettingsSyncKey> keys{*d.mac.Sync().key};
    std::vector<Bytes> old;
    for (int round = 0; round < 4; ++round) {
        old.push_back(ObjectIn(*d.cloud).bytes);
        if (round == 0) {
            d.cloud->EmptyStorage();
            d.mac.link->Refresh();
            CHECK_EQ_MSG(d.mac.SyncProblem(), std::optional(SyncTrouble::RolledBack), "that is for the user to decide");
            d.mac.link->ResetSync();
        } else if (round == 1) {
            d.mac.link->ClearSync();
            d.mac.link->SetSync(true);
        } else if (round == 2) {
            // The first write is lost on its way, and the second is another start.
            d.cloud->EmptyStorage();
            d.mac.connection->OnNextWrite([] { throw CloudError(ErrorKind::Offline); });
            d.mac.link->ResetSync();
            // It may have arrived all the same, so its key is used up as well.
            REQUIRE(d.mac.Sync().pending.has_value());
            keys.push_back(*d.mac.Sync().pending);
            d.mac.link->ResetSync();
        } else {
            d.mac.link->ResetSync();
        }
        CHECK_MSG(IsUpToDate(d.mac), "round " + std::to_string(round));
        const auto key = *d.mac.Sync().key;
        const auto object = ObjectIn(*d.cloud);
        CHECK(key.generation() > keys.back().generation());
        for (const auto& one : keys) CHECK(one.secret() != key.secret());
        for (const auto& bytes : old) CHECK_REFUSED(settings_object::Open(bytes, key, object.version));
        keys.push_back(key);
    }
}

TEST(sync, AClockThatRanAheadDoesNotKeepItsChoice) {
    SyncedDevices d;
    d.phone.clock->SetOffset(86'400. * 365);
    d.phone.settings->Set(kCommit, kOn);
    d.phone.link->SyncNow();
    d.mac.link->SyncNow();
    d.mac.settings->Set(kCommit, kOff);
    d.mac.link->SyncNow();
    d.phone.link->SyncNow();
    CHECK(ValueOf(d.mac, kCommit) == kOff && ValueOf(d.phone, kCommit) == kOff);
}

TEST(sync, EveryNameHasAPlaceInTheListShownToTheUser) {
    using namespace synced_settings;
    std::size_t grouped = 0;
    for (const auto& group : Groups()) grouped += group.names.size();
    CHECK_EQ(synced_settings::Names().size(), 12u);
    CHECK_EQ(grouped, 12u);
    for (const auto& name : synced_settings::Names()) CHECK(Accepts(Value::Standard(), name));
    CHECK(!Accepts(kOn, "ai/key"));
    CHECK(!Accepts(kOn, kLanguages));
    CHECK(!Accepts(Value::Text("x"), kCommit));
    for (const char* text : {"en>en", "en", "en>", ">en", "en>zh-Hans>ja", "e>zh", "en> zh", "en>中文"}) CHECK_MSG(!Languages(Value::Text(text)), text);
    CHECK(Languages(Value::Text("zh-Hans>en")).has_value());
}

} // namespace xsime::service::testing
