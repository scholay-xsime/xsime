#include "device_inbox.hpp"
#include "mailbox_store.hpp"
#include "official_catalog.hpp"
#include "capsule_text.hpp"
#include <algorithm>
#include <thread>
#include <utility>

namespace rimes::account {
using Answer = xsime::service::DeviceInboxAnswer;

std::string DeviceInbox::Thread(const std::string& message) {
    auto hash = runtime::Sha256(std::string("xsime-device-text\0", 18) + message).substr(0, 32);
    hash[12] = '8'; // a UUID made from something else, in the form of RFC 9562
    hash[16] = "89ab"[(hash[16] <= '9' ? hash[16] - '0' : hash[16] - 'a' + 10) & 3];
    for (const auto at : {20, 16, 12, 8}) hash.insert(at, "-");
    return hash;
}

bool DeviceInbox::IsOneWaiting() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return is_one_waiting_;
}
bool DeviceInbox::TakeWaiting() {
    const std::lock_guard<std::mutex> lock(mutex_);
    return std::exchange(is_one_waiting_, false);
}
DeviceInbox::Obstacle DeviceInbox::WaitsFor() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return obstacle_;
}
void DeviceInbox::Settle() {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (!is_one_waiting_) obstacle_ = Obstacle::None;
}
void DeviceInbox::Wait(Obstacle obstacle) {
    const std::lock_guard<std::mutex> lock(mutex_);
    is_one_waiting_ = true;
    obstacle_ = obstacle;
}

Answer DeviceInbox::Receive(const xsime::service::ReceivedDeviceText& text) {
    using Receipt = mailbox::Store::DeviceReceipt;
    // No file of Mailbox can hold this character, and nobody can see it.
    auto body = text.text;
    body.erase(std::remove(body.begin(), body.end(), '\0'), body.end());
    const auto thread = Thread(text.id);
    auto obstacle = Obstacle::None;
    for (int tries = 0;; ++tries) {
        const auto changes = changes_.load();
        const auto may_be_retried = [&](Obstacle why) {
            Wait(obstacle = why);
            return changes_ != changes && tries < 40;
        };
        try {
            if (capsule::TrimText(body).empty()) return Answer::Blocked;
            // With 收件 switched off nobody would see it. It stays at the service until that is on.
            plugins::PackageStore packages(root_ / "plugins", plugins::OfficialCatalog(), plugins::BundledPackages(), plugins::CompiledAdapters(), RIMES_PRODUCT_VERSION, false);
            const auto inbox = packages.Inspect("builtin.mailbox.inbox");
            if (!inbox.available || !inbox.installed || !inbox.enabled) {
                if (may_be_retried(Obstacle::SwitchedOff)) continue;
                break;
            }
            bool is_new = false;
            mailbox::Store store(root_ / "mailbox", {}, [&](const auto& publish) {
                packages.WithEnabledGrant(inbox.id, inbox.grant, publish, false);
                is_new = true;
            });
            const auto receipt = store.ReceiveDevice(thread, text.device.text(), text.device_name, text.title, body);
            if (receipt == Receipt::TooLarge) return Answer::TooLarge;
            if (receipt == Receipt::Full || receipt == Receipt::ManyWait) {
                if (may_be_retried(receipt == Receipt::Full ? Obstacle::Full : Obstacle::ManyWait)) continue;
                break;
            }
            if (is_new) received_(thread);
            return Answer::Accepted;
        } catch (const runtime::StorageBusy&) {
            // Mailbox or the input method is writing. That takes no time.
            if (tries == 40) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        } catch (const std::exception&) {
            break; // the disk is full, or the file is not to be read: the text is safe at the service
        }
    }
    Wait(obstacle);
    return Answer::Later;
}
} // namespace rimes::account
