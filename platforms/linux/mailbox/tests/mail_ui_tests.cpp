// 邮箱 workspace against a cached store: no network, no Secret Service.
#include "mail_store.hpp"
#include "mail_workspace.hpp"
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <unistd.h>

using namespace rimes::mailbox;
namespace mail = rimes::mail;
namespace {
void Check(bool value, const std::string& why) {
    if (!value)
        throw std::runtime_error(why);
}
void Pump() {
    while (gtk_events_pending())
        gtk_main_iteration();
}
mail::MessageSummary Message(const std::string& account, std::uint32_t uid, const std::string& subject,
                             const std::string& from, std::int64_t date, bool seen) {
    mail::MessageSummary message;
    message.account_id = account;
    message.uid = uid;
    message.subject = subject;
    message.from_name = from;
    message.from_address = "sender@example.com";
    message.date = date;
    message.seen = seen;
    return message;
}
} // namespace

int main(int argc, char** argv) {
    gtk_init(&argc, &argv);
    char pattern[] = "/tmp/xsime-mail-ui-XXXXXX";
    const auto* folder = mkdtemp(pattern);
    if (!folder)
        return 1;
    const std::filesystem::path root(folder);
    int status = 0;
    try {
        const std::string account_id = "0A1B2C3D-4E5F-4A6B-8C7D-9E0F1A2B3C4D";
        {
            mail::MailStore store(root);
            mail::Account account;
            account.id = account_id;
            account.address = "reader@example.com";
            account.provider_id = "qq";
            account.imap_host = "imap.qq.com";
            account.smtp_host = "smtp.qq.com";
            store.UpsertAccount(account);
            mail::InboxResult inbox;
            inbox.status.uid_validity = 3;
            inbox.messages = {Message(account_id, 11, "季度报告", "王小明", 1797300000, false),
                              Message(account_id, 10, "周末安排", "李华", 1797200000, false)};
            store.ApplyInbox(account_id, inbox, 1797300100);
            mail::MessageBody body;
            body.text = "附件是季度报告。\n请查收。";
            body.header = "From: =?UTF-8?B?546L5bCP5piO?= <sender@example.com>\r\n"
                          "To: reader@example.com, other@example.com\r\n"
                          "Subject: =?UTF-8?B?5a2j5bqm5oql5ZGK?=\r\n"
                          "Message-ID: <q3@example.com>\r\n"
                          "Date: Thu, 15 Dec 2026 09:00:00 +0800\r\n";
            body.attachments = {"报告.pdf"};
            store.StoreBody(inbox.messages.front(), body);
        }
        MailWorkspace::Options options;
        options.root = root;
        options.offline = true;
        int changes = 0;
        MailWorkspace workspace(nullptr, nlohmann::json::object(), [&] { ++changes; }, options);
        auto* window = gtk_offscreen_window_new();
        gtk_container_add(GTK_CONTAINER(window), workspace.Widget());
        gtk_widget_show_all(window);
        workspace.SetEnabled(true);
        Pump();

        auto state = workspace.Inspect();
        Check(state.at("rows").size() == 2 && state.at("unread") == 1, "cached inbox rows: " + state.dump());
        Check(state.at("rows").at(0).at("subject") == "季度报告", "newest first");

        // A stored body counts as read (the server marks it \Seen when fetched).
        workspace.Select(account_id + "/11");
        Pump();
        state = workspace.Inspect();
        Check(state.at("page") == "reader" && state.at("reader") == "附件是季度报告。\n请查收。",
              "reader shows cached text: " + state.dump());
        Check(state.at("heading") == "季度报告", "reader heading");

        // Reply all: Re: subject, original sender plus the other recipient, quoted text.
        workspace.ShowCompose(true, true);
        Pump();
        state = workspace.Inspect();
        Check(state.at("page") == "compose", "compose page");
        Check(state.at("composeSubject") == "Re: 季度报告", "reply subject: " + state.dump());
        Check(state.at("composeTo").get<std::string>().find("sender@example.com") != std::string::npos,
              "reply goes to the sender");
        Check(state.at("composeCc").get<std::string>().find("other@example.com") != std::string::npos &&
                  state.at("composeCc").get<std::string>().find("reader@example.com") == std::string::npos,
              "reply-all keeps others but not the own address: " + state.dump());
        Check(state.at("composeBody").get<std::string>().find("> 附件是季度报告。") != std::string::npos,
              "reply quotes the original");

        // An uncached message shows the pending text; locking hides message text.
        workspace.Select(account_id + "/10");
        Pump();
        Check(workspace.Inspect().at("reader") == "正文尚未下载。", "uncached body is not invented");
        workspace.Select(account_id + "/11");
        Pump();
        workspace.SetEnabled(false);
        Pump();
        state = workspace.Inspect();
        Check(state.at("reader") == "" && state.at("page") == "empty", "lock hides mail text: " + state.dump());
        workspace.SetEnabled(true);

        workspace.ShowSetup();
        Pump();
        Check(workspace.Inspect().at("page") == "setup", "setup page");
        gtk_widget_destroy(window);
        std::cout << "Mailbox mail workspace: cached list, reader, reply-all draft, lock and setup passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        status = 1;
    }
    std::filesystem::remove_all(root);
    return status;
}
