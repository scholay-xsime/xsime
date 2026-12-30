#pragma once
// Where a text from another of the user's devices goes: into Mailbox, to wait there for the user.
#include "device_link.hpp"
#include "plugin_store.hpp"
#include <atomic>
#include <filesystem>
#include <functional>
#include <mutex>

namespace rimes::account {
class DeviceInbox final : public xsime::service::DeviceTextInbox {
public:
    // `received` tells the user that a new one is there, by the name of its thread.
    DeviceInbox(std::filesystem::path root, std::function<void(const std::string& thread)> received) : root_(std::move(root)), received_(std::move(received)) {}
    xsime::service::DeviceInboxAnswer Receive(const xsime::service::ReceivedDeviceText& text) override;
    // Whether one had to stay at the service since that was taken note of.
    bool IsOneWaiting() const;
    bool TakeWaiting();
    // Why texts have to stay there, for the user. It is said until they were asked for again
    // (Settle) and none was turned away.
    enum class Obstacle { None, SwitchedOff, ManyWait, Full };
    Obstacle WaitsFor() const;
    void Settle();
    // Mailbox or the plug-ins have changed: one that is refused just now is tried once more.
    void Changed() { ++changes_; }
    // The thread of a message. The same for the same one, so that it is never there twice.
    static std::string Thread(const std::string& message);
private:
    const std::filesystem::path root_;
    const std::function<void(const std::string&)> received_;
    void Wait(Obstacle obstacle);

    mutable std::mutex mutex_;
    bool is_one_waiting_ = false;
    Obstacle obstacle_ = Obstacle::None;
    std::atomic<unsigned> changes_{0};
};
} // namespace rimes::account
