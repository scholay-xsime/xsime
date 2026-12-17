#pragma once
#include "transport.hpp"
#include <set>
#include <string>
#include <vector>

namespace rimes::mail {

struct SmtpReply {
    int code = 0;
    std::vector<std::string> lines;  // text after the code, one per reply line
    std::string Text() const;
};

/// SMTP submission over implicit TLS (port 465): EHLO, AUTH PLAIN/LOGIN,
/// MAIL/RCPT/DATA with dot-stuffing, QUIT.
class SmtpSession {
  public:
    explicit SmtpSession(Transport& transport) : transport_(transport), connection_(transport) {}

    void Connect(const std::string& host, std::uint16_t port, std::chrono::milliseconds timeout);
    void Ehlo(const std::string& client_name = "localhost");
    /// PLAIN when advertised (or nothing is advertised), else LOGIN.
    void Authenticate(const std::string& user, const std::string& password);
    /// `message` is the RFC 5322 text; it is dot-stuffed here.
    void Send(const std::string& from, const std::vector<std::string>& recipients, std::string_view message);
    void Quit();

    const std::set<std::string>& AuthMechanisms() const { return auth_mechanisms_; }
    const std::set<std::string>& Extensions() const { return extensions_; }
    static SmtpReply ParseReply(const std::vector<std::string>& lines);

  private:
    SmtpReply Read();
    SmtpReply Exchange(const std::string& line, const std::string& redacted = "");
    void Expect(const SmtpReply& reply, int first_digit, const std::string& step, ErrorKind kind = ErrorKind::Server);

    Transport& transport_;
    Connection connection_;
    std::set<std::string> auth_mechanisms_;
    std::set<std::string> extensions_;
};

} // namespace rimes::mail
