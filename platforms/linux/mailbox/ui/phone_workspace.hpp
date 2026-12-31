#pragma once
// 手机, a page of 信箱: the phones paired with the account that is signed in, and a text for one
// of them. It sends by the way 发送到手机 always went (account::PhoneSending); nothing else
// leaves the computer, and what is written here is never put into a log.
#include "phone_sending.hpp"
#include <memory>

namespace rimes::mailbox {
class PhoneWorkspace {
public:
    struct Options {
        // The text that waits in the Buffer, or the reason there is none; called on a thread of its own.
        std::function<std::string()> buffer_text;
        // False while the session is a protected one: nothing is sent then.
        std::function<bool()> allowed;
    };
    // `phones` may be null (a picture without an account): the page then says that no phone is paired.
    PhoneWorkspace(account::PhoneSending* phones, Options options);
    ~PhoneWorkspace();
    PhoneWorkspace(const PhoneWorkspace&) = delete;
    PhoneWorkspace& operator=(const PhoneWorkspace&) = delete;
    GtkWidget* Widget() const;
    void Attach(account::PhoneSending* phones);
    // The phones or the membership changed, or the session was locked or opened.
    void Refresh();
    // For a test: the phones as rimes-account names them.
    void Show(const std::vector<account::PhoneSending::Phone>& phones, bool can_send, const std::string& members_only);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace rimes::mailbox
