#pragma once
#include "mail_error.hpp"
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <functional>
#include <string>
#include <string_view>

namespace rimes::mail {

/// The only way MailCore touches the network. Platforms implement it with
/// OpenSSL (Linux) or SChannel (Windows); tests script it. `Connect` opens an
/// implicit-TLS stream (IMAPS 993, SMTPS 465). Every call is bounded by the
/// timeout and throws MailError (Connection / Timeout) instead of hanging.
class Transport {
  public:
    virtual ~Transport() = default;
    virtual void Connect(const std::string& host, std::uint16_t port, std::chrono::milliseconds timeout) = 0;
    /// Reads at least one byte, at most `size`. Throws when closed or timed out.
    virtual std::size_t Read(char* data, std::size_t size) = 0;
    virtual void Write(std::string_view data) = 0;
    virtual void Close() = 0;
};

using TransportFactory = std::function<std::unique_ptr<Transport>()>;

/// Line and literal reads over a Transport.
class Connection {
  public:
    static constexpr std::size_t kMaximumBuffered = 64u * 1048576u;
    explicit Connection(Transport& transport) : transport_(transport) {}

    /// Reads through the next LF and returns the line including its CRLF.
    std::string ReadLine(std::size_t limit = 1048576) {
        for (;;) {
            const auto newline = buffer_.find('\n', offset_);
            if (newline != std::string::npos) {
                std::string line = buffer_.substr(offset_, newline + 1 - offset_);
                offset_ = newline + 1;
                Compact();
                return line;
            }
            if (buffer_.size() - offset_ > limit) throw MailError(ErrorKind::Protocol, "单行响应过长");
            Fill();
        }
    }

    std::string ReadBytes(std::size_t count) {
        if (count > kMaximumBuffered) throw MailError(ErrorKind::Protocol, "响应过大");
        while (buffer_.size() - offset_ < count) Fill();
        std::string result = buffer_.substr(offset_, count);
        offset_ += count;
        Compact();
        return result;
    }

    void Write(std::string_view data) { transport_.Write(data); }

  private:
    void Fill() {
        char chunk[16384];
        const std::size_t received = transport_.Read(chunk, sizeof chunk);
        if (received == 0) throw MailError(ErrorKind::Connection, "服务器关闭了连接");
        buffer_.append(chunk, received);
    }
    void Compact() {
        if (offset_ > 65536 && offset_ * 2 > buffer_.size()) {
            buffer_.erase(0, offset_);
            offset_ = 0;
        }
    }

    Transport& transport_;
    std::string buffer_;
    std::size_t offset_ = 0;
};

} // namespace rimes::mail
