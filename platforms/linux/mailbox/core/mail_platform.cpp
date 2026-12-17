#include "mail_platform.hpp"
#include "charset.hpp"
#include "private_files.hpp"
#include "text_util.hpp"
#include <arpa/nameser.h>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <libsecret/secret.h>
#include <mutex>
#include <netdb.h>
#include <netinet/in.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <poll.h>
#include <resolv.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace rimes::mailbox::mail {
namespace {
using rimes::mail::ErrorKind;
using rimes::mail::MailError;

struct Proxy {
    std::string kind;  // "socks5" or "http"
    std::string host;
    std::uint16_t port = 0;
};

std::optional<Proxy> ProxyFromEnvironment() {
    if (std::getenv("RIMES_MAIL_NO_PROXY")) return std::nullopt;
    for (const char* name : {"RIMES_MAIL_PROXY", "ALL_PROXY", "all_proxy", "HTTPS_PROXY", "https_proxy"}) {
        const char* raw = std::getenv(name);
        if (!raw || !*raw) continue;
        std::string url = raw;
        Proxy proxy;
        if (rimes::mail::StartsWith(url, "socks5h://") || rimes::mail::StartsWith(url, "socks5://")) {
            proxy.kind = "socks5";
            url = url.substr(url.find("://") + 3);
        } else if (rimes::mail::StartsWith(url, "http://")) {
            proxy.kind = "http";
            url = url.substr(7);
        } else {
            continue;
        }
        if (const auto at = url.rfind('@'); at != std::string::npos) url = url.substr(at + 1); // no proxy auth
        if (const auto slash = url.find('/'); slash != std::string::npos) url.resize(slash);
        const auto colon = url.rfind(':');
        if (colon == std::string::npos) continue;
        proxy.host = url.substr(0, colon);
        const long port = std::strtol(url.c_str() + colon + 1, nullptr, 10);
        if (proxy.host.empty() || port <= 0 || port > 65535) continue;
        proxy.port = static_cast<std::uint16_t>(port);
        return proxy;
    }
    return std::nullopt;
}

int ConnectTcp(const std::string& host, std::uint16_t port, int timeout_ms) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* results = nullptr;
    const int status = getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &results);
    if (status != 0) throw MailError(ErrorKind::Connection, "域名解析失败（" + std::string(gai_strerror(status)) + "）");
    std::string last = "无法连接";
    for (auto* entry = results; entry; entry = entry->ai_next) {
        const int fd = socket(entry->ai_family, entry->ai_socktype | SOCK_CLOEXEC, entry->ai_protocol);
        if (fd < 0) continue;
        const int flags = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int result = connect(fd, entry->ai_addr, entry->ai_addrlen);
        if (result < 0 && errno == EINPROGRESS) {
            pollfd waiting{fd, POLLOUT, 0};
            result = poll(&waiting, 1, timeout_ms);
            if (result == 0) {
                close(fd);
                freeaddrinfo(results);
                throw MailError(ErrorKind::Timeout, "连接");
            }
            int error = 0;
            socklen_t length = sizeof error;
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length);
            result = error == 0 ? 0 : -1;
            if (error) errno = error;
        }
        if (result == 0) {
            fcntl(fd, F_SETFL, flags);
            timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
            freeaddrinfo(results);
            return fd;
        }
        last = errno == ECONNREFUSED ? "端口拒绝连接" : std::strerror(errno);
        close(fd);
    }
    freeaddrinfo(results);
    throw MailError(ErrorKind::Connection, last);
}

void SendAll(int fd, const std::string& data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t count = send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (count <= 0) throw MailError(ErrorKind::Connection, "代理连接中断");
        sent += static_cast<std::size_t>(count);
    }
}

std::string ReceiveExactly(int fd, std::size_t size) {
    std::string data(size, '\0');
    std::size_t received = 0;
    while (received < size) {
        const ssize_t count = recv(fd, data.data() + received, size - received, 0);
        if (count <= 0) throw MailError(errno == EAGAIN ? ErrorKind::Timeout : ErrorKind::Connection, "代理握手");
        received += static_cast<std::size_t>(count);
    }
    return data;
}

void Tunnel(int fd, const Proxy& proxy, const std::string& host, std::uint16_t port) {
    if (proxy.kind == "http") {
        SendAll(fd, "CONNECT " + host + ":" + std::to_string(port) + " HTTP/1.1\r\nHost: " + host + ":" +
                        std::to_string(port) + "\r\n\r\n");
        std::string reply;
        while (reply.find("\r\n\r\n") == std::string::npos) {
            if (reply.size() > 8192) throw MailError(ErrorKind::Connection, "代理响应过长");
            reply += ReceiveExactly(fd, 1);
        }
        if (reply.compare(0, 12, "HTTP/1.1 200") != 0 && reply.compare(0, 12, "HTTP/1.0 200") != 0)
            throw MailError(ErrorKind::Connection, "代理拒绝连接：" + reply.substr(0, reply.find("\r\n")));
        return;
    }
    if (host.size() > 255) throw MailError(ErrorKind::Connection, "主机名过长");
    SendAll(fd, std::string("\x05\x01\x00", 3));
    const std::string method = ReceiveExactly(fd, 2);
    if (method[0] != 5 || method[1] != 0) throw MailError(ErrorKind::Connection, "SOCKS5 代理需要认证");
    std::string request("\x05\x01\x00\x03", 4);
    request.push_back(static_cast<char>(host.size()));
    request += host;
    request.push_back(static_cast<char>(port >> 8));
    request.push_back(static_cast<char>(port & 0xFF));
    SendAll(fd, request);
    const std::string head = ReceiveExactly(fd, 4);
    if (head[1] != 0) throw MailError(ErrorKind::Connection, "SOCKS5 代理拒绝连接（" + std::to_string(head[1]) + "）");
    std::size_t rest = 2;
    if (head[3] == 1) rest += 4;
    else if (head[3] == 4) rest += 16;
    else if (head[3] == 3) rest += static_cast<unsigned char>(ReceiveExactly(fd, 1)[0]);
    ReceiveExactly(fd, rest);
}

std::string SslError() {
    const unsigned long code = ERR_get_error();
    if (!code) return "TLS 握手失败";
    char buffer[256];
    ERR_error_string_n(code, buffer, sizeof buffer);
    return std::string("TLS 握手失败（") + buffer + "）";
}

class OpenSslTransport final : public rimes::mail::Transport {
  public:
    ~OpenSslTransport() override { Close(); }

    void Connect(const std::string& host, std::uint16_t port, std::chrono::milliseconds timeout) override {
        Close();
        const int timeout_ms = static_cast<int>(timeout.count());
        const auto proxy = ProxyFromEnvironment();
        fd_ = proxy ? ConnectTcp(proxy->host, proxy->port, timeout_ms) : ConnectTcp(host, port, timeout_ms);
        if (proxy) Tunnel(fd_, *proxy, host, port);
        context_ = SSL_CTX_new(TLS_client_method());
        if (!context_) throw MailError(ErrorKind::Connection, SslError());
        SSL_CTX_set_min_proto_version(context_, TLS1_2_VERSION);
        SSL_CTX_set_default_verify_paths(context_);
        SSL_CTX_set_verify(context_, SSL_VERIFY_PEER, nullptr);
        ssl_ = SSL_new(context_);
        SSL_set_tlsext_host_name(ssl_, host.c_str());
        SSL_set1_host(ssl_, host.c_str());
        SSL_set_fd(ssl_, fd_);
        if (SSL_connect(ssl_) != 1) {
            const long verify = SSL_get_verify_result(ssl_);
            const std::string detail = verify != X509_V_OK
                                           ? std::string("TLS 证书无效（") + X509_verify_cert_error_string(verify) + "）"
                                           : (errno == EAGAIN ? std::string() : SslError());
            if (detail.empty()) throw MailError(ErrorKind::Timeout, "TLS 握手");
            throw MailError(ErrorKind::Connection, detail);
        }
    }

    std::size_t Read(char* data, std::size_t size) override {
        if (!ssl_) throw MailError(ErrorKind::Connection, "连接已关闭");
        const int count = SSL_read(ssl_, data, static_cast<int>(std::min<std::size_t>(size, 1 << 20)));
        if (count > 0) return static_cast<std::size_t>(count);
        const int error = SSL_get_error(ssl_, count);
        if (error == SSL_ERROR_ZERO_RETURN) throw MailError(ErrorKind::Connection, "服务器关闭了连接");
        if (error == SSL_ERROR_SYSCALL && (errno == EAGAIN || errno == EWOULDBLOCK)) throw MailError(ErrorKind::Timeout, "读取");
        if (error == SSL_ERROR_WANT_READ) throw MailError(ErrorKind::Timeout, "读取");
        throw MailError(ErrorKind::Connection, "服务器关闭了连接");
    }

    void Write(std::string_view data) override {
        if (!ssl_) throw MailError(ErrorKind::Connection, "连接已关闭");
        std::size_t written = 0;
        while (written < data.size()) {
            const int count = SSL_write(ssl_, data.data() + written, static_cast<int>(std::min<std::size_t>(data.size() - written, 1 << 20)));
            if (count <= 0) {
                const int error = SSL_get_error(ssl_, count);
                if (error == SSL_ERROR_WANT_WRITE || (error == SSL_ERROR_SYSCALL && errno == EAGAIN))
                    throw MailError(ErrorKind::Timeout, "发送");
                throw MailError(ErrorKind::Connection, "发送失败");
            }
            written += static_cast<std::size_t>(count);
        }
    }

    void Close() override {
        if (ssl_) {
            SSL_shutdown(ssl_);
            SSL_free(ssl_);
            ssl_ = nullptr;
        }
        if (context_) {
            SSL_CTX_free(context_);
            context_ = nullptr;
        }
        if (fd_ >= 0) {
            close(fd_);
            fd_ = -1;
        }
    }

  private:
    int fd_ = -1;
    SSL_CTX* context_ = nullptr;
    SSL* ssl_ = nullptr;
};

const SecretSchema* Schema() {
    static const SecretSchema schema = {
        "org.scholay.rimes.mail", SECRET_SCHEMA_NONE,
        {{"account", SECRET_SCHEMA_ATTRIBUTE_STRING}, {"address", SECRET_SCHEMA_ATTRIBUTE_STRING}, {nullptr, SECRET_SCHEMA_ATTRIBUTE_STRING}},
        0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
    return &schema;
}

std::string TakeError(GError* error) {
    std::string message = error && error->message ? error->message : "未知错误";
    if (error) g_error_free(error);
    return message;
}
} // namespace

std::unique_ptr<rimes::mail::Transport> MakeTransport() { return std::make_unique<OpenSslTransport>(); }

rimes::mail::TransportFactory TransportFactory() { return [] { return MakeTransport(); }; }

void SecretServiceStore::Save(const std::string& account_id, const std::string& address, const std::string& secret) {
    GError* error = nullptr;
    const std::string label = "犀术IME 邮箱授权码（" + address + "）";
    if (!secret_password_store_sync(Schema(), SECRET_COLLECTION_DEFAULT, label.c_str(), secret.c_str(), nullptr, &error,
                                    "account", account_id.c_str(), "address", address.c_str(), nullptr))
        throw MailError(ErrorKind::Input, "无法写入系统密码库：" + TakeError(error) + "。请确认已运行 GNOME 密钥环或 KWallet。");
}

std::optional<std::string> SecretServiceStore::Load(const std::string& account_id) {
    GError* error = nullptr;
    gchar* value = secret_password_lookup_sync(Schema(), nullptr, &error, "account", account_id.c_str(), nullptr);
    if (error) g_error_free(error);
    if (!value) return std::nullopt;
    std::string secret = value;
    secret_password_free(value);
    return secret;
}

void SecretServiceStore::Remove(const std::string& account_id) {
    GError* error = nullptr;
    secret_password_clear_sync(Schema(), nullptr, &error, "account", account_id.c_str(), nullptr);
    if (error) g_error_free(error);
}

rimes::mail::MxResolver SystemMxResolver() {
    return [](const std::string& domain, std::chrono::milliseconds timeout) {
        std::vector<std::string> hosts;
        struct __res_state state {};
        if (res_ninit(&state) != 0) return hosts;
        state.retrans = std::max(1, static_cast<int>(timeout.count() / 2000));
        state.retry = 1;
        unsigned char answer[4096];
        const int length = res_nquery(&state, domain.c_str(), ns_c_in, ns_t_mx, answer, sizeof answer);
        if (length > 0) {
            ns_msg message;
            if (ns_initparse(answer, length, &message) == 0) {
                const int count = ns_msg_count(message, ns_s_an);
                for (int index = 0; index < count; ++index) {
                    ns_rr record;
                    if (ns_parserr(&message, ns_s_an, index, &record) != 0 || ns_rr_type(record) != ns_t_mx) continue;
                    char name[NS_MAXDNAME];
                    if (ns_rr_rdlen(record) > 2 &&
                        dn_expand(ns_msg_base(message), ns_msg_end(message), ns_rr_rdata(record) + 2, name, sizeof name) >= 0)
                        hosts.emplace_back(name);
                }
            }
        }
        res_nclose(&state);
        return hosts;
    };
}

void InitializeMailCore() {
    static std::once_flag once;
    std::call_once(once, [] { rimes::mail::SetCharsetConverter(rimes::mail::IconvCharsetConverter()); });
}

std::filesystem::path DefaultMailRoot() { return rimes::runtime::UserRoot() / "mail"; }

} // namespace rimes::mailbox::mail
