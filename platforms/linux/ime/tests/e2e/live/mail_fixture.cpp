// Writes a mailbox of invented letters as a finished refresh leaves it: no network.
// rimes-mail-fixture <user root>
#include "mail_store.hpp"
#include <filesystem>
#include <iostream>

namespace mail = rimes::mail;

int main(int argc, char** argv) try {
    if (argc != 2)
        return 2;
    mail::MailStore store(std::filesystem::path(argv[1]) / "mail");
    mail::Account account;
    account.id = "0A1B2C3D-4E5F-4A6B-8C7D-9E0F1A2B3C4D";
    account.address = "reader@example.com";
    account.provider_id = "qq";
    account.imap_host = "imap.example.com";
    account.smtp_host = "smtp.example.com";
    store.UpsertAccount(account);
    mail::MessageSummary letter;
    letter.account_id = account.id;
    letter.uid = 11;
    letter.subject = "季度报告";
    letter.from_name = "公开发件人";
    letter.from_address = "sender@example.com";
    letter.date = 1797300000;
    mail::InboxResult inbox;
    inbox.status.uid_validity = 3;
    inbox.messages = {letter};
    store.ApplyInbox(account.id, inbox, 1797300100);
    mail::MessageBody body;
    body.text = "邮件正文第一行。\n邮件第二行。";
    body.header = "From: sender@example.com\r\nTo: reader@example.com\r\nMessage-ID: <q3@example.com>\r\n";
    store.StoreBody(letter, body);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
