#pragma once
// A server on this machine that answers as a test says, well or badly.
#include "harness.hpp"
#include <atomic>
#include <list>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace xsime::service::testing {

class LoopbackServer {
  public:
#ifdef _WIN32
    using Socket = SOCKET;
    static void CloseSocket(Socket socket) { closesocket(socket); }
    static constexpr int kBoth = SD_BOTH;
#else
    using Socket = int;
    static void CloseSocket(Socket socket) { close(socket); }
    static constexpr int kBoth = SHUT_RDWR;
#endif
    /// One client, for as long as the test keeps talking to it.
    class Client {
      public:
        explicit Client(Socket socket, std::atomic<bool>& ends) : socket_(socket), ends_(ends) {}
        /// The next request with its body, or nothing when the client has gone.
        std::string Request() {
            std::size_t end = 0;
            while ((end = pending_.find("\r\n\r\n")) == std::string::npos)
                if (!More()) return {};
            std::size_t length = 0;
            std::string head = pending_.substr(0, end + 2);
            for (char& letter : head) letter = letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter + 32) : letter;
            if (const auto at = head.find("\r\ncontent-length:"); at != std::string::npos) length = std::stoul(head.substr(at + 17));
            while (pending_.size() < end + 4 + length)
                if (!More()) return {};
            std::string request = pending_.substr(0, end + 4 + length);
            pending_.erase(0, end + 4 + length);
            return request;
        }
        /// False when the client has gone.
        bool Say(std::string_view text) {
            while (!text.empty()) {
#ifdef MSG_NOSIGNAL
                const auto count = send(socket_, text.data(), text.size(), MSG_NOSIGNAL);
#else
                const auto count = send(socket_, text.data(), static_cast<int>(text.size()), 0);
#endif
                if (count <= 0) return false;
                text.remove_prefix(static_cast<std::size_t>(count));
            }
            return true;
        }
        /// Waits until the client has gone, or the test is over.
        void AwaitEnd() {
            while (!ends_ && More()) {}
        }

      private:
        bool More() {
            char part[4'096];
            const auto count = recv(socket_, part, sizeof part, 0);
            if (count <= 0) return false;
            pending_.append(part, static_cast<std::size_t>(count));
            return true;
        }
        const Socket socket_;
        std::atomic<bool>& ends_;
        std::string pending_;
    };

    explicit LoopbackServer(std::function<void(Client&)> talk) : talk_(std::move(talk)) {
#ifdef _WIN32
        static const int started = [] {
            WSADATA data;
            return WSAStartup(MAKEWORD(2, 2), &data);
        }();
        REQUIRE(started == 0);
#endif
        listener_ = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t length = sizeof address;
        REQUIRE(bind(listener_, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0 && listen(listener_, 16) == 0);
        REQUIRE(getsockname(listener_, reinterpret_cast<sockaddr*>(&address), &length) == 0);
        port_ = ntohs(address.sin_port);
        accepting_ = std::thread([this] { Accept(); });
    }
    ~LoopbackServer() {
        ends_ = true;
        // One last client, because `accept` does not end by itself everywhere.
        const Socket last = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(port_);
        (void)connect(last, reinterpret_cast<sockaddr*>(&address), sizeof address);
        accepting_.join();
        CloseSocket(last);
        CloseSocket(listener_);
        for (const Socket socket : sockets_) shutdown(socket, kBoth);
        for (auto& thread : threads_) thread.join();
        for (const Socket socket : sockets_) CloseSocket(socket);
    }
    LoopbackServer(const LoopbackServer&) = delete;
    LoopbackServer& operator=(const LoopbackServer&) = delete;

    std::string Address(const std::string& path = "/") const { return "http://127.0.0.1:" + std::to_string(port_) + path; }
    int clients() const { return clients_; }

  private:
    void Accept() {
        for (;;) {
            const Socket socket = accept(listener_, nullptr, nullptr);
            if (ends_) return CloseSocket(socket);
            ++clients_;
            sockets_.push_back(socket);
            threads_.emplace_back([this, socket] {
                Client client(socket, ends_);
                talk_(client);
                shutdown(socket, kBoth);
            });
        }
    }

    const std::function<void(Client&)> talk_;
    std::atomic<bool> ends_{false};
    std::atomic<int> clients_{0};
    Socket listener_{};
    std::uint16_t port_ = 0;
    /// The thread that accepts has these to itself until it has ended.
    std::list<Socket> sockets_;
    std::list<std::thread> threads_;
    std::thread accepting_;
};

} // namespace xsime::service::testing
