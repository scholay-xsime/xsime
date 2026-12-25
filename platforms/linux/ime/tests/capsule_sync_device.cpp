// One pretend computer for capsule_sync_e2e.py: the real CapsuleService on a
// real Fcitx event loop, or one operation on its Capsule folder from another
// process, as the Capsule window does it. Paths come from the environment.
#include "capsule/capsule_service.hpp"
#include "capsule_password.hpp"
#include <csignal>
#include <fcitx-utils/eventdispatcher.h>
#include <fcitx/addonmanager.h>
#include <iostream>
#include <nlohmann/json.hpp>
#include <unistd.h>

using namespace rimes::capsule;
using Json = nlohmann::json;

namespace {
int Serve() {
    char name[] = "xsime-capsule-device", disabled[] = "--disable=all";
    char* args[] = {name, disabled};
    fcitx::Instance instance(2, args);
    instance.addonManager().registerDefaultLoader(nullptr);
    fcitx::EventDispatcher dispatcher;
    dispatcher.attach(&instance.eventLoop());
    auto service = std::make_unique<fcitx::CapsuleService>(
        &instance, [&](std::function<void()> work) { dispatcher.schedule(std::move(work)); });
    std::string incoming;
    auto input = instance.eventLoop().addIOEvent(STDIN_FILENO, fcitx::IOEventFlag::In,
        [&](fcitx::EventSourceIO* source, int fd, fcitx::IOEventFlags) {
            char block[4096];
            const auto count = read(fd, block, sizeof(block));
            if (count <= 0) {
                source->setEnabled(false);
                instance.eventLoop().exit();
                return true;
            }
            incoming.append(block, static_cast<std::size_t>(count));
            for (auto end = incoming.find('\n'); end != incoming.npos; end = incoming.find('\n')) {
                const auto line = incoming.substr(0, end);
                incoming.erase(0, end + 1);
                if (line == "lock" || line == "unlock") service->OnSessionProtection(line == "lock");
                else if (line == "quit") instance.eventLoop().exit();
                // Everything else is a request of the settings page.
                std::cout << (line[0] == '{' ? service->CloudSync(line).dump() : "ok") << std::endl;
            }
            return true;
        });
    std::cout << "ready" << std::endl;
    instance.eventLoop().exec();
    input.reset();
    service.reset();
    dispatcher.detach();
    std::cout << "left" << std::endl;
    return 0;
}
void Require(StoreStatus status, const std::string& error) {
    if (status != StoreStatus::Ok) throw std::runtime_error(error.empty() ? "store refused" : error);
}
int Store(int count, char** values) {
    const std::string op = values[0];
    const auto value = [&](int index) { return index < count ? std::string(values[index]) : std::string(); };
    ContentStore store(ContentStore::DefaultRoot());
    std::string error;
    Record record;
    if (op == "seed") Require(store.SeedIfNeeded(&error), error);
    else if (op == "put") { // title content [kind]
        record.title = value(1);
        record.content = value(2);
        if (value(3) == "image") record.kind = Kind::Image;
        if (value(3) == "skill") record.kind = Kind::Skill;
        if (value(3) == "project") {
            record.kind = Kind::Resource;
            record.resource_type = "project";
        }
        Require(store.Put(record, "", &record, &error), error);
    } else if (op == "many") { // prefix count
        for (int i = 0; i < std::stoi(value(2)); ++i) {
            Record one;
            one.title = value(1) + " " + std::to_string(i);
            one.content = one.title + "\n" + std::string(2000, 'x');
            Require(store.Put(one, "", nullptr, &error), error);
        }
    } else if (op == "edit") { // id content [revision]
        Require(store.Get(value(1), &record, &error), error);
        record.content = value(2);
        Require(store.Put(record, value(3).empty() ? record.revision : value(3), &record, &error), error);
    } else if (op == "remove") {
        Require(store.Get(value(1), &record, &error), error);
        Require(store.Remove(record.id, record.revision, &error), error);
    } else if (op == "password") { // title body
        PasswordRecord secret;
        secret.title = value(1);
        secret.body = value(2);
        PasswordStore(store.root()).Put(secret, "");
    } else if (op != "list") {
        return 2;
    }
    std::vector<Record> records;
    Require(store.ListAll(&records, &error), error);
    Json out = Json::array();
    for (const auto& item : records)
        out.push_back({{"id", item.id}, {"title", item.title}, {"content", item.content}, {"revision", item.revision},
                       {"kind", KindRaw(item.kind)}});
    std::cout << out.dump() << '\n';
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string(argv[1]) == "serve") return Serve();
        if (argc > 2 && std::string(argv[1]) == "store") return Store(argc - 2, argv + 2);
        return 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
