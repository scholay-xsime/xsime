#include "configuration.hpp"
#include "shortcuts.hpp"
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>
using namespace rimes::runtime;
void Check(bool value, const char *message) {
  if (!value)
    throw std::runtime_error(message);
}
template <class F> void Reject(F operation) {
  bool failed = false;
  try {
    operation();
  } catch (...) {
    failed = true;
  }
  Check(failed, "invalid configuration accepted");
}
int main() {
  char path[] = "/tmp/xsime-configuration-XXXXXX";
  Check(mkdtemp(path), "fixture failed");
  const std::filesystem::path root(path);
  try {
    ConfigurationStore store(root / "settings");
    const auto first = store.Load();
    Check(first.at("resetOnAppSwitch") == false,
          "fresh install must preserve staged content across applications");
    auto next = first;
    const auto id = RandomID();
    auto provider = FieldDefaults(ProviderFields());
    provider["id"] = id;
    provider["name"] = "Local fixture";
    provider["baseURL"] = "http://127.0.0.1:12345/v1";
    provider["model"] = "fixture-model";
    next["providers"].push_back(provider);
    next["activeProvider"] = id;
    next["plugins"]["builtin.apple-translation"] = {
        {"sourceLanguage", "zh-Hans"}, {"targetLanguage", "en"}};
    const std::string secret = "fixture-credential-not-for-diagnostics";
    store.Save(next, first.at("revision"), {{id, secret}});
    const auto snapshot = store.Freeze("builtin.openai-compatible");
    Check(snapshot.credential == secret &&
              snapshot.provider.at("model") == "fixture-model",
          "credential did not reach frozen request");
    PrivateDirectory prefs(root / "settings");
    const auto route = ProviderRoute(store.Load().at("providers")[0]);
    auto selection = store.Load();
    auto second = provider;
    second["id"] = RandomID();
    second["model"] = "other-model";
    selection["providers"].push_back(second);
    selection["activeProvider"] = second.at("id");
    store.Save(selection, selection.at("revision"));
    Check(ConfigurationStore(root / "settings").FreezeProvider(route).credential == secret &&
              store.FreezeProvider(route).provider.at("model") == "fixture-model",
          "global selection rerouted saved conversation");
    selection = store.Load();
    selection["activeProvider"] = id;
    store.Save(selection, selection.at("revision"));
    auto legacy = store.Load();
    for (auto& item : legacy["providers"])
        item.erase("revision");
    legacy.erase("inputOptions");
    legacy.erase("autoSendSeconds");
    legacy.erase("gatewayEnabled"); legacy.erase("gatewayPort"); legacy.erase("gatewayBlockedSources");
    legacy.erase("shortcuts"); legacy.erase("globalShortcuts");
    prefs.Write("preferences.json", legacy.dump());
    Check(store.Load().at("autoSendSeconds") == 1 &&
          store.Load().at("revision") == legacy.at("revision"), "legacy auto-send migration lost revision");
    Check(store.Load().at("shortcuts") == DefaultShortcuts() && store.Load().at("globalShortcuts") == true,
          "legacy shortcut migration failed");
    Check(store.Load().at("gatewayEnabled") == true && store.Load().at("gatewayPort") == 47700 && store.Load().at("gatewayBlockedSources").empty(), "legacy gateway migration failed");
    for (const auto& invalid : std::vector<Json>{Json{{"gatewayPort", 80}}, Json{{"gatewayPort", 65536}}, Json{{"gatewayEnabled", "yes"}}, Json{{"gatewayBlockedSources", {"bad:source"}}}, Json{{"gatewayBlockedSources", {"http:one", "http:one"}}}}) {
      auto candidate = store.Load(); candidate.update(invalid);
      const auto original = store.Load();
      Reject([&] { store.Save(candidate, candidate.at("revision")); });
      Check(store.Load() == original, "invalid gateway settings changed durable data");
    }
    Check(store.Load().at("inputOptions").empty(), "legacy scheme options migration");
    // Preferences from before 词库学习: nothing is recorded or sent until asked for.
    Check(!store.Load().at("plugins").contains("builtin.lexicon-review"), "learned words fixture");
    auto learned = ConfigurationStore::NormalizePlugin("builtin.lexicon-review", Json::object());
    Check(learned.at("recordsDaily") == false && learned.at("scoringEnabled") == false && learned.at("scoringConnector") == "codex-cli" &&
          learned.at("scoringExcludesDigits") == true && learned.at("scoringExcludesLatin") == true && learned.at("scoringExcludesLong") == true,
          "learned words are private at first");
    auto recording = store.Load();
    learned["recordsDaily"] = true;
    recording["plugins"]["builtin.lexicon-review"] = learned;
    store.Save(recording, recording.at("revision"));
    Check(store.Load().at("plugins").at("builtin.lexicon-review").at("recordsDaily") == true, "daily record was not saved");
    for (const auto& invalid : std::vector<Json>{Json{{"scoringConnector", "elsewhere"}}, Json{{"scoringBatchSize", 5000}}, Json{{"recordsDaily", "yes"}}}) {
      auto candidate = store.Load();
      candidate["plugins"]["builtin.lexicon-review"].update(invalid);
      Reject([&] { store.Save(candidate, candidate.at("revision")); });
    }
    auto habits = store.Load();
    habits["inputOptions"]["builtin:wubi86"] = {{"rimes_wubi_manual_commit", true}};
    habits["inputOptions"]["fixture:wubi86"] = {{"rimes_wubi_fifth_code", false}};
    store.Save(habits, habits.at("revision"));
    Check(store.Load().at("inputOptions") == habits.at("inputOptions"), "scheme overrides persisted independently");
    auto invalid_habits = store.Load();
    invalid_habits["inputOptions"]["builtin:wubi86"]["rimes_wubi_manual_commit"] = "yes";
    Reject([&] { store.Save(invalid_habits, invalid_habits.at("revision")); });
    Check(store.Load().at("inputOptions") == habits.at("inputOptions"), "invalid settings overwrite saved choices");
    ValidateShortcuts(DefaultShortcuts());
    const auto defaults = DefaultShortcuts();
    Check(defaults.at("buffer") == "ALT+SHIFT+b" && defaults.at("capsule") == "ALT+SHIFT+c" &&
          defaults.at("mailbox") == "ALT+SHIFT+m" && defaults.at("settings") == "ALT+SHIFT+s",
          "fresh application shortcuts use Alt+Shift and Capsule uses C");
    for (const auto* chord : {"b", "SHIFT+b", "CTRL+a", "CTRL+v", "LOGO+v", "CTRL+CTRL+b", "CTRL+SHIFT+B", "SHIFT+CTRL+b", "CTRL+bad", "CTRL+b\n"})
      Reject([&] { ParseShortcut(chord); });
    Check(!ParseShortcut("") && ParseShortcut("CTRL+ALT+F12")->Fcitx() == "Control+Alt+F12", "shortcut encoding failed");
    auto customized = store.Load(); customized["shortcuts"]["capsule"] = "CTRL+SHIFT+v";
    store.Save(customized, customized.at("revision"));
    Check(store.Load().at("shortcuts").at("capsule") == "CTRL+SHIFT+v", "existing custom shortcuts remain unchanged when defaults change");
    auto duplicate = store.Load(); duplicate["shortcuts"]["capsule"] = duplicate["shortcuts"]["buffer"];
    Reject([&] { store.Save(duplicate, duplicate.at("revision")); });
    auto invalid_lifetime = store.Load();
    invalid_lifetime["autoSendSeconds"] = 4;
    Reject([&] { store.Save(invalid_lifetime, invalid_lifetime.at("revision")); });
    Check(prefs.Read("preferences.json", 1048576)->find(secret) ==
              std::string::npos,
          "credential leaked to ordinary preferences");
    Check(!snapshot.provider.contains("credential"),
          "credential reference leaked to provider request");
    Reject([&] { store.Save(next, first.at("revision")); });
    auto current = store.Load();
    next = current;
    next["providers"][0]["model"] = "next-model";
    store.Save(next, current.at("revision"), {{id, "replacement-credential"}});
    Check(snapshot.credential == secret &&
              snapshot.provider.at("model") == "fixture-model",
          "save mutated in-flight snapshot");
    Reject([&] { store.FreezeProvider(route); });
    const auto edited_route = ProviderRoute(store.Load().at("providers")[0]);
    Check(edited_route.at("profileRevision") == 2, "provider edit did not invalidate saved route");
    ConfigurationStore restarted(root / "settings");
    Check(restarted.Freeze("builtin.openai-compatible").credential ==
              "replacement-credential",
          "restart lost credential");
    current = store.Load();
    next = current;
    next["providers"][0]["credential"] = RandomID();
    Reject([&] { store.Save(next, current.at("revision")); });
    Check(store.Load() == current, "rejected save changed configuration");
    next = current;
    next["providers"][0]["apiKey"] = secret;
    Reject([&] { store.Save(next, current.at("revision")); });
    for (auto url :
         {"http://remote.example/v1", "https://user:pass@example.org/v1",
          "https://example.org/v1?key=secret", "file:///tmp/key"})
      Check(!ValidEndpoint(url), "unsafe endpoint accepted");
    Check(ValidEndpoint("https://example.org/v1") &&
              ValidEndpoint("http://[::1]:1234/v1"),
          "supported endpoint rejected");
    auto translated = ConfigurationStore::NormalizePlugin(
        "builtin.apple-translation", {{"provider", "old-cloud"}});
    Check(!translated.contains("provider") &&
              translated.at("continuous") == true,
          "translation retained cloud channel");
    Check(ConfigurationStore::NormalizePlugin("builtin.codex-cli",
                                              {{"model", "follow-default"}})
                  .at("model") == "gpt-6-sol",
          "CLI defaults migration missing");
    Check(ConfigurationStore::NormalizePlugin(
              "builtin.stream-input",
              {{"debounceSeconds", 0.35}, {"maximumWaitSeconds", 1.2}})
                  .at("latency") == "stable",
          "stream pace migration missing");
    Reject([&] {
      ConfigurationStore::NormalizePlugin("builtin.stream-input",
                                          {{"candidateCount", 6}});
    });
    Reject([&] {
      ConfigurationStore::NormalizePlugin(
          "builtin.apple-translation",
          {{"sourceLanguage", "en"}, {"targetLanguage", "en"}});
    });
    {
      ConfigurationStore own(root / "plug-in-settings");
      auto next = own.Load();
      next["plugins"]["builtin.scholay"] = {{"connector", "claude-code-cli"}, {"citationStyle", "ieee"}};
      next["plugins"]["builtin.claude-code-cli"] = {{"model", "sonnet"}};
      own.SavePluginSecret("builtin.scholay", "minicodAPIKey", "fixture-key");
      own.Save(next, next.at("revision"));
      const auto frozen = own.Freeze("builtin.scholay");
      Check(frozen.connector == "claude-code-cli" && frozen.connector_plugin.at("model") == "sonnet" &&
                frozen.connector_plugin.at("effort") == "medium" && frozen.plugin.at("citationStyle") == "ieee",
            "connector settings not frozen with the plug-in");
      Check(frozen.secrets.at("minicodAPIKey") == "fixture-key" && own.Load().dump().find("fixture-key") == std::string::npos,
            "plug-in key missing or in the preferences");
      Check(own.Freeze("builtin.polisher").connector == "codex-cli" && own.Freeze("builtin.polisher").secrets.empty(),
            "another plug-in sees the key");
      // Saving another field of a plug-in is not a choice of whom it asks.
      next = own.Load();
      next["plugins"]["builtin.polisher"] = own.Plugin("builtin.polisher");
      own.Save(next, next.at("revision"));
      next = own.Load();
      Check(!next.at("plugins").at("builtin.polisher").contains("connector"), "a default is saved as a choice");
      next["plugins"]["builtin.polisher"]["connector"] = "claude-code-cli";
      own.Save(next, next.at("revision"));
      next = own.Load();
      next["plugins"]["builtin.polisher"]["connector"] = "codex-cli";
      own.Save(next, next.at("revision"));
      Check(own.Load().at("plugins").at("builtin.polisher").at("connector") == "codex-cli", "a choice is lost");
      own.SavePluginSecret("builtin.scholay", "minicodAPIKey", "");
      Check(own.Freeze("builtin.scholay").secrets.at("minicodAPIKey").empty(), "removed key is back");
      Reject([&] { own.SavePluginSecret("builtin.scholay", "connector", "x"); });
      Reject([&] { own.SavePluginSecret("builtin.scholay", "minicodAPIKey", "a\nb"); });
      Reject([&] { ConfigurationStore::NormalizePlugin("builtin.scholay", {{"minicodAPIKey", "x"}}); });
    }
    // An unsafe retired blob must not turn an already committed preferences
    // transaction into a claimed rollback, nor follow/delete the other link.
    const auto retired =
        root / "settings" / "credentials" /
        (id + "." +
         current.at("providers")[0].at("credential").get<std::string>());
    const auto other_link = root / "retired-link";
    std::filesystem::create_hard_link(retired, other_link);
    Check(!store.Save(current, current.at("revision"), {{id, ""}}),
          "credential cleanup failure was hidden");
    Check(std::filesystem::exists(other_link),
          "cleanup touched an unsafe linked file");
    Check(store.Freeze("builtin.openai-compatible").credential.empty(),
          "explicit credential deletion failed");
    Reject([&] { store.FreezeProvider(edited_route); });
    Check(ProviderRoute(store.Load().at("providers")[0]).at("profileRevision") == 3,
          "credential rotation did not invalidate route");
    const auto intact = store.Load();
    prefs.Write("preferences.json", "invalid");
    Reject([&] { store.Load(); });
    Reject([&] { store.Save(intact, intact.at("revision")); });
    Check(prefs.Read("preferences.json", 1024) == "invalid",
          "corrupt settings silently reset");
    prefs.Write("preferences.json", intact.dump());
    Check(store.Load() == intact, "backup restoration failed");
    chmod((root / "settings").c_str(), 0755);
    Reject([&] { store.Freeze("builtin.openai-compatible"); });
    chmod((root / "settings").c_str(), 0700);
    std::cout << "Configuration transactions, immutable requests, credential "
                 "isolation and migration passed\n";
  } catch (...) {
    std::filesystem::remove_all(root);
    throw;
  }
  std::filesystem::remove_all(root);
}
