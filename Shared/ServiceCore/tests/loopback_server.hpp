#pragma once
// A server on this machine that answers as a test says, well or badly.
#include "loopback_socket.hpp"
#include <atomic>
#include <list>

namespace xsime::service::testing {

class LoopbackServer {
  public:
    /// One client, for as long as the test keeps talking to it.
    class Client {
      public:
        explicit Client(LoopbackSocket& socket, std::atomic<bool>& ends) : socket_(socket), ends_(ends) {}
        /// The next request with its body, or nothing when the client has gone.
        std::string Request() {
            std::size_t end = 0;
            while ((end = pending_.find("\r\n\r\n")) == std::string::npos)
                if (!socket_.Read(pending_)) return {};
            std::size_t length = 0;
            std::string head = pending_.substr(0, end + 2);
            for (char& letter : head) letter = letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter + 32) : letter;
            if (const auto at = head.find("\r\ncontent-length:"); at != std::string::npos) length = std::stoul(head.substr(at + 17));
            while (pending_.size() < end + 4 + length)
                if (!socket_.Read(pending_)) return {};
            std::string request = pending_.substr(0, end + 4 + length);
            pending_.erase(0, end + 4 + length);
            return request;
        }
        /// False when the client has gone.
        bool Say(std::string_view text) { return socket_.Say(text); }
        /// Waits until the client has gone, or the test is over.
        void AwaitEnd() {
            while (!ends_ && socket_.Read(pending_)) {}
        }

      private:
        LoopbackSocket& socket_;
        std::atomic<bool>& ends_;
        std::string pending_;
    };

    explicit LoopbackServer(std::function<void(Client&)> talk) : talk_(std::move(talk)) {
        port_ = listener_.Listen();
        accepting_ = std::thread([this] { Accept(); });
    }
    ~LoopbackServer() {
        ends_ = true;
        // One last client, because waiting for one does not end by itself everywhere.
        { const LoopbackSocket last(port_); }
        accepting_.join();
        for (auto& socket : sockets_) socket.Shutdown();
        for (auto& thread : threads_) thread.join();
    }
    LoopbackServer(const LoopbackServer&) = delete;
    LoopbackServer& operator=(const LoopbackServer&) = delete;

    std::string Address(const std::string& path = "/") const { return "http://127.0.0.1:" + std::to_string(port_) + path; }
    int clients() const { return clients_; }

  private:
    void Accept() {
        for (;;) {
            LoopbackSocket next = listener_.Accept();
            if (ends_) return;
            ++clients_;
            auto& socket = sockets_.emplace_back(std::move(next));
            threads_.emplace_back([this, &socket] {
                Client client(socket, ends_);
                talk_(client);
                socket.Shutdown();
            });
        }
    }

    const std::function<void(Client&)> talk_;
    std::atomic<bool> ends_{false};
    std::atomic<int> clients_{0};
    LoopbackSocket listener_;
    std::uint16_t port_ = 0;
    /// The thread that accepts has these to itself until it has ended.
    std::list<LoopbackSocket> sockets_;
    std::list<std::thread> threads_;
    std::thread accepting_;
};

} // namespace xsime::service::testing
