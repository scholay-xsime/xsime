#pragma once
// 发送到手机, as on the Mac (PhoneSending): what the Buffer, a Capsule entry and a text in
// Mailbox offer once a phone is paired with this computer. Nothing leaves it without the user
// choosing it here. For the drawing thread, on which nothing of this waits.
#include "account_client.hpp"
#include <gtk/gtk.h>
#include <optional>

namespace rimes::account {
class PhoneSending {
public:
    struct Phone { std::string id, name; };
    struct Text { std::string text, subject; };
    // Called back with the text of this moment, on the drawing thread; with nothing when there is none.
    using Give = std::function<void(std::optional<Text>)>;
    using Fetch = std::function<void(Give)>;
    using Report = std::function<void(const std::string& text, bool is_problem)>;
    using Popup = std::function<void(GtkWidget* menu, GtkWidget* button)>; // shows the menu, and destroys it in the end

    // `changed` when there is something else to offer.
    explicit PhoneSending(std::function<void()> changed);
    ~PhoneSending();
    PhoneSending(const PhoneSending&) = delete;
    PhoneSending& operator=(const PhoneSending&) = delete;

    // For every time the window comes into view. Whoever never paired a device starts nothing by it.
    void Look();
    void Show(const Json& message); // what rimes-account says; a picture for a test calls it itself

    // `except` is the device a text came from: it is not offered to that one again. While there is
    // no other phone, nothing is offered at all, so whoever does not use this never sees it.
    std::vector<Phone> Phones(const std::string& except = "") const;
    bool IsAllowed() const { return is_allowed_; } // sending is for members
    std::string Title() const;
    std::string Help(const std::string& except = "") const;

    // One phone gets the text at once. Of several the user picks one: from the menu below `button`,
    // or from the submenu of the item. The item is null when nothing is offered.
    void SendFrom(GtkWidget* button, const std::string& except, Fetch fetch, Report report, const Popup& popup = {});
    GtkWidget* MenuItem(Fetch fetch, Report report);
    // A text for a phone the user chose in a page of its own (手机 in 信箱).
    void SendText(const Phone& phone, const Text& text, const Report& report) { Send(phone, text, report); }

private:
    void Follow();
    void LookWhenThereIsOne();
    GtkWidget* Menu(const std::vector<Phone>& phones, Fetch fetch, Report report);
    void Send(const Phone& phone, const Fetch& fetch, const Report& report);
    void Send(const Phone& phone, const Text& text, const Report& report);

    const std::function<void()> changed_;
    std::vector<Phone> phones_;
    GFileMonitor* folder_ = nullptr; // for as long as this computer was never one of the devices
    bool is_allowed_ = false, is_followed_ = false;
    std::string members_only_;
    std::string last_; // what was sent last, and when: a double click asks for one text, not for two
    gint64 last_at_ = 0;
    const std::shared_ptr<std::atomic<bool>> gone_ = std::make_shared<std::atomic<bool>>(false);
};
} // namespace rimes::account
