// What a text from another device and the settings that sync do to the files of this computer.
#include "device_inbox.hpp"
#include "device_settings.hpp"
#include "mailbox_store.hpp"
#include "official_catalog.hpp"
#include "capsule_hash.hpp"
#include "capsule_text.hpp"
#include <iostream>
#include <thread>
#include <unistd.h>

using namespace rimes;
using namespace xsime::service;
using Answer = DeviceInboxAnswer;
namespace {
void Check(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}
ReceivedDeviceText Text(const std::string& id, const std::string& text, const std::string& title = {}, const std::string& name = "手机") {
    return {id, text, title, *DeviceId::FromText(std::string(26, 'a')), name, Platform::Android, 0};
}
void Inbox(const std::filesystem::path& root) {
    std::vector<std::string> told;
    account::DeviceInbox inbox(root, [&](const std::string& thread) { told.push_back(thread); });
    mailbox::Store store(root / "mailbox");
    const auto thread = account::DeviceInbox::Thread("one");
    Check(capsule::LooksLikeUuid(thread) && thread != account::DeviceInbox::Thread("two"), "a thread has the form of the others");
    Check(inbox.Receive(Text("one", "你好\n世界", "标题\n第二行")) == Answer::Accepted, "stored");
    Check(inbox.Receive(Text("one", "你好\n世界", "标题\n第二行")) == Answer::Accepted, "stored before");
    Check(told == std::vector<std::string>{thread} && store.Read().document.at("threads").size() == 1, "one text is there once");
    const auto row = store.Get(thread);
    Check(row.at("messages")[0].at("body") == "你好\n世界" && row.at("title") == "标题 第二行", "as it was sent");
    Check(mailbox::FromDevice(row.at("source")) && mailbox::Module(row) == "inbox" && mailbox::Status(row) == "待处理" && !mailbox::WrittenByAI(row, row.at("messages")[0]), "it waits in 收件");
    Check(inbox.Receive(Text("blank", " \n\t")) == Answer::Blocked && inbox.Receive(Text("nothing", std::string("\0", 1))) == Answer::Blocked, "nothing to see");
    Check(inbox.Receive(Text("zero", std::string("a\0b", 3))) == Answer::Accepted && store.Get(account::DeviceInbox::Thread("zero")).at("messages")[0].at("body") == "ab", "a character no file can hold");
    std::string longest;
    for (int i = 0; i < 20'000; ++i) longest += "字";
    Check(inbox.Receive(Text("longest", longest)) == Answer::Accepted, "as much as can be sent");
    Check(inbox.Receive(Text("longer", longest + "字")) == Answer::TooLarge, "and no more");
    Check(inbox.Receive(Text("names", "x", std::string(400, 't'), " \n")) == Answer::Accepted, "a long title and no name");
    const auto named = store.Get(account::DeviceInbox::Thread("names"));
    Check(named.at("source").at("displayName") == "我的设备" && capsule::CharacterCount(named.at("title").get<std::string>()) == 256, "both are made to fit");
    Check(!inbox.IsOneWaiting(), "nothing waits");
    // Every text that does not fit stays at the service, and is taken again later.
    for (int i = 0; inbox.Receive(Text("many" + std::to_string(i), "x")) == Answer::Accepted; ++i) Check(i < 60, "no end");
    Check(store.Read().document.at("threads").size() == 50 && inbox.TakeWaiting() && !inbox.IsOneWaiting(), "fifty wait for the user");
    Check(inbox.WaitsFor() == account::DeviceInbox::Obstacle::ManyWait, "and that can be said");
    store.Remove(thread, mailbox::Revision(store.Get(thread)));
    Check(inbox.Receive(Text("later", "x")) == Answer::Accepted, "there is room again");
    inbox.Settle();
    Check(inbox.WaitsFor() == account::DeviceInbox::Obstacle::None, "nothing more to say");
    // What was read or put away does not wait, though nobody has decided anything about it.
    for (const char* one : {"zero", "longest"}) {
        const auto read = account::DeviceInbox::Thread(one);
        Check(inbox.Receive(Text(std::string("before ") + one, "x")) == Answer::Later, "full");
        if (one == std::string("zero")) store.MarkRead(read, mailbox::Revision(store.Get(read)));
        else store.Archive(read, mailbox::Revision(store.Get(read)), true);
        Check(store.Get(read).at("review").at("state") == "pending" && inbox.Receive(Text(std::string("after ") + one, "x")) == Answer::Accepted, "it still counts");
    }
    // Somebody is writing for a moment, or for long.
    store.Remove(named.at("id"), mailbox::Revision(named));
    auto held = std::make_unique<runtime::FileLock>(runtime::PrivateDirectory(root / "mailbox").Lock());
    std::thread release([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        held.reset();
    });
    Check(inbox.Receive(Text("busy", "x")) == Answer::Accepted, "waits for who writes");
    release.join();
    plugins::PackageStore packages(root / "plugins", plugins::OfficialCatalog(), plugins::BundledPackages(), plugins::CompiledAdapters(), RIMES_PRODUCT_VERSION);
    const auto module = packages.Inspect("builtin.mailbox.inbox");
    packages.Enable(module.id, false, module.grant);
    store.Remove(account::DeviceInbox::Thread("busy"), mailbox::Revision(store.Get(account::DeviceInbox::Thread("busy"))));
    Check(inbox.Receive(Text("off", "x")) == Answer::Later && inbox.TakeWaiting() && inbox.WaitsFor() == account::DeviceInbox::Obstacle::SwitchedOff, "收件 is switched off");
    packages.Enable(module.id, true, packages.Inspect(module.id).grant);
    runtime::PrivateDirectory(root / "mailbox").Write("mailbox.json", "{");
    Check(inbox.Receive(Text("broken", "x")) == Answer::Later && *runtime::PrivateDirectory(root / "mailbox").Read("mailbox.json", 10) == "{", "a file that cannot be read stays as it is");
}

void Settings(const std::filesystem::path& root) {
    const std::string punctuation = synced_settings::Habit("wubi86", "ascii_punct"), width = synced_settings::Habit("lingxi_wubi", "full_shape");
    const auto pair = [](const char* text) { return SettingValue::Text(text); };
    account::DeviceSettings settings(root);
    runtime::ConfigurationStore store(root / "configuration");
    const auto translation = [&] { return store.Load().at("plugins").value("builtin.apple-translation", runtime::Json::object()); };
    const auto choose = [&](const char* source, const char* target) {
        auto next = store.Load();
        next["plugins"]["builtin.apple-translation"]["sourceLanguage"] = source;
        next["plugins"]["builtin.apple-translation"]["targetLanguage"] = target;
        store.Save(next, next.at("revision"));
    };
    auto values = settings.Values();
    Check(values.size() == synced_settings::Names().size() && values[punctuation].is_standard() && values[synced_settings::kTranslationLanguages] == pair("zh-Hans>en") &&
              values[synced_settings::kSpeakTranslation] == SettingValue::Flag(false), "nobody has chosen anything");
    Check(!settings.HaveChanged(), "and nothing has changed");
    const auto before = store.Load().at("revision");
    settings.Apply(values);
    Check(store.Load().at("revision") == before, "what is so already is not written");
    settings.Apply({{punctuation, SettingValue::Flag(true)}, {width, SettingValue::Flag(false)}, {synced_settings::kSpeakTranslation, SettingValue::Flag(true)}});
    Check(store.Load().at("inputOptions") == runtime::Json{{"builtin:wubi86", {{"ascii_punct", true}}}, {"builtin:lingxi_wubi", {{"full_shape", false}}}} && translation().at("speech") == true, "applied");
    Check(!settings.HaveChanged(), "one's own change is none");
    settings.Apply({{punctuation, SettingValue::Standard()}});
    Check(store.Load().at("inputOptions") == runtime::Json{{"builtin:lingxi_wubi", {{"full_shape", false}}}}, "back to what the scheme says");
    settings.Apply({{synced_settings::kTranslationLanguages, pair("en>zh-Hans")}});
    Check(translation().at("sourceLanguage") == "en" && translation().at("targetLanguage") == "zh-Hans" && translation().at("speech") == true, "languages");
    // 自动识别 stays what the user chose for as long as it means the same.
    choose("auto", "en");
    Check(settings.HaveChanged() && settings.Values()[synced_settings::kTranslationLanguages] == pair("zh-Hans>en"), "the other language");
    settings.Apply({{synced_settings::kTranslationLanguages, pair("zh-Hans>en")}});
    Check(translation().at("sourceLanguage") == "auto", "kept");
    // A pair that Linux cannot translate is given back as it came, until the user chooses.
    settings.Apply({{synced_settings::kTranslationLanguages, pair("ja>zh-Hans")}});
    Check(translation().at("sourceLanguage") == "auto" && translation().at("targetLanguage") == "en" && settings.Values()[synced_settings::kTranslationLanguages] == pair("ja>zh-Hans"), "not ours");
    Check(account::DeviceSettings(root).Values()[synced_settings::kTranslationLanguages] == pair("ja>zh-Hans"), "also after a restart");
    settings.Apply({{punctuation, SettingValue::Flag(true)}});
    Check(settings.Values()[synced_settings::kTranslationLanguages] == pair("ja>zh-Hans"), "another setting does not touch it");
    choose("en", "zh-Hans");
    Check(settings.Values()[synced_settings::kTranslationLanguages] == pair("en>zh-Hans"), "the user chose");
    // The user goes on while a sync is under way. What they did stays, and is noticed.
    const auto habit = [&](const char* option, bool on) {
        auto next = store.Load();
        next["inputOptions"]["builtin:wubi86"][option] = on;
        store.Save(next, next.at("revision"));
    };
    const auto chosen = [&](const char* option) { return store.Load().at("inputOptions").at("builtin:wubi86").value(option, runtime::Json()); };
    settings.Apply({{punctuation, SettingValue::Flag(false)}});
    (void)settings.Values();
    habit("full_shape", true);
    settings.Apply({{synced_settings::kSpeakTranslation, SettingValue::Flag(false)}});
    Check(chosen("full_shape") == true && translation().at("speech") == false && settings.HaveChanged(), "another setting: both are there, and the user's is noticed");
    (void)settings.Values();
    habit("ascii_punct", true);
    habit("full_shape", false);
    settings.Apply({{punctuation, SettingValue::Standard()}, {synced_settings::kSpeakTranslation, SettingValue::Flag(true)}});
    Check(chosen("ascii_punct") == true && translation().at("speech") == true && settings.HaveChanged(), "the same setting: the user's is newer");
    (void)settings.Values();
    settings.Apply({{punctuation, SettingValue::Flag(false)}});
    settings.Apply({{punctuation, SettingValue::Flag(true)}});
    Check(chosen("ascii_punct") == true && !settings.HaveChanged(), "what was applied can be taken back");
    runtime::PrivateDirectory(root / "configuration").Write("preferences.json", "{");
    for (int i = 0; i < 3; ++i) {
        bool refused = false;
        try {
            if (i == 0) (void)settings.Values();
            else if (i == 1) (void)settings.HaveChanged();
            else settings.Apply({{punctuation, SettingValue::Flag(false)}});
        } catch (const std::exception&) { refused = true; }
        Check(refused, "a file that cannot be read says nothing");
    }
    Check(*runtime::PrivateDirectory(root / "configuration").Read("preferences.json", 10) == "{", "and is not written over");
}
} // namespace

int main() {
    const auto root = std::filesystem::temp_directory_path() / ("xsime-device-parts-" + std::to_string(getpid()));
    int result = 0;
    try {
        std::filesystem::create_directory(root);
        Inbox(root);
        Settings(root);
        std::cout << "device parts passed\n";
    } catch (const std::exception& error) {
        std::cerr << "device parts failed: " << error.what() << "\n";
        result = 1;
    }
    std::filesystem::remove_all(root);
    return result;
}
