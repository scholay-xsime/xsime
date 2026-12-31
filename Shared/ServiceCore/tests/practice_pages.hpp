#pragma once
// What the user does on the site's pages, and what its owner does at the Center: for tests and
// for trying devices by hand against a practice service on this machine. Never for a real one.
#include "../crypto.hpp"
#include "../json_reading.hpp"
#include "../url.hpp"
#include "harness.hpp"
#include "loopback_socket.hpp"

namespace xsime::service::testing {

class PracticePages {
  public:
    using Json = nlohmann::json;
    /// `http://127.0.0.1:<port>`. Each has an account of its own, with an invented address.
    explicit PracticePages(std::string address) : address_(std::move(address)), email_("cpp-" + Name() + "@example.test"), password_("stand-in-only-" + Name()) {
        const auto url = Url::Parse(address_);
        REQUIRE(url && url->scheme == "http" && url->host == "127.0.0.1" && !url->port.empty());
        port_ = static_cast<std::uint16_t>(std::stoi(url->port));
    }
    const std::string& address() const { return address_; }
    const std::string& email() const { return email_; }
    const std::string& password() const { return password_; }

    /// Registers the first time, and agrees to the sign-in that `page` asks for.
    std::string Agree(const std::string& page) {
        const Json session = Call("/api/account/session");
        csrf_ = session.value("csrf", "");
        if (!session.contains("account") || !session.at("account").is_object()) {
            // Few may register from one address in an hour.
            ForgetCounts();
            Call(is_registered_ ? "/api/account/sign-in" : "/api/account/register", Json{{"email", email_}, {"password", password_}});
            is_registered_ = true;
        }
        std::map<std::string, std::string> query;
        for (const auto& [name, value] : Url::Parse(page)->QueryItems()) query[name] = value;
        const Json asked{{"clientId", query["client_id"]}, {"redirectUri", query["redirect_uri"]}, {"codeChallenge", query["code_challenge"]},
                         {"codeChallengeMethod", query["code_challenge_method"]}, {"state", query["state"]}};
        Call("/api/account/authorize/check", asked);
        return Call("/api/account/authorize", asked).at("callback").get<std::string>();
    }
    void SetMember(bool is_member) { Call("/local/membership", Json{{"email", email_}, {"until", is_member ? Json(FormatTime(Now() + 90 * 86'400)) : Json()}}); }
    void EndSignIns() { Call("/local/sign-out", Json{{"email", email_}}); }
    void ForgetCounts() { Call("/local/counts/clear", Json::object()); }

  private:
    static std::string Name() {
        std::string name;
        for (const char byte : TheCrypto().Random(12)) name += static_cast<char>('a' + (static_cast<unsigned char>(byte) % 26));
        return name;
    }
    Json Call(const std::string& path, const std::optional<Json>& body = std::nullopt) {
        std::string head = (body ? "POST " : "GET ") + path + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port_) + "\r\nConnection: close\r\n";
        const std::string text = body ? body->dump() : "";
        if (body) head += "Content-Type: application/json\r\nOrigin: " + address_ + "\r\nContent-Length: " + std::to_string(text.size()) + "\r\n";
        if (!csrf_.empty()) head += "X-RSSD-CSRF: " + csrf_ + "\r\n";
        std::string cookies;
        for (const auto& [name, value] : cookies_) cookies += (cookies.empty() ? "" : "; ") + name + "=" + value;
        if (!cookies.empty()) head += "Cookie: " + cookies + "\r\n";
        LoopbackSocket socket(port_);
        socket.Say(head + "\r\n" + text);
        std::string answer;
        while (socket.Read(answer)) {}
        const auto end = answer.find("\r\n\r\n");
        REQUIRE(end != std::string::npos && answer.size() > 12);
        for (std::size_t at = 0; (at = answer.find("\r\nSet-Cookie: ", at)) != std::string::npos && at < end; at += 14) {
            const auto cookie = answer.substr(at + 14, answer.find_first_of(";\r", at + 14) - at - 14);
            const auto sign = cookie.find('=');
            cookies_[cookie.substr(0, sign)] = cookie.substr(sign + 1);
        }
        const int status = std::stoi(answer.substr(9, 3));
        CHECK_MSG(status >= 200 && status < 300, path + " " + answer.substr(end + 4));
        REQUIRE(status >= 200 && status < 300);
        return Json::parse(answer.substr(end + 4));
    }

    const std::string address_, email_, password_;
    std::uint16_t port_ = 0;
    std::string csrf_;
    std::map<std::string, std::string> cookies_;
    bool is_registered_ = false;
};

} // namespace xsime::service::testing
