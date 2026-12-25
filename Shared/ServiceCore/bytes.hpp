#pragma once
#include "protocol_error.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>

namespace xsime::service {

/// Raw bytes. Comparing two orders them byte by byte, as unsigned numbers.
using Bytes = std::string;

/// Builds the fixed layouts of the device protocols: big-endian integers, and
/// strings with a two-byte length.
class ByteWriter {
  public:
    explicit ByteWriter(Bytes start = {}) : data_(std::move(start)) {}

    void Raw(std::string_view bytes) { data_.append(bytes); }

    template <typename T> void Integer(T value) {
        static_assert(std::is_unsigned_v<T>, "the layouts know unsigned numbers only");
        for (int shift = static_cast<int>(sizeof(T)) * 8 - 8; shift >= 0; shift -= 8)
            data_.push_back(static_cast<char>(static_cast<std::uint8_t>(static_cast<std::uint64_t>(value) >> shift)));
    }

    void String(std::string_view text) {
        if (text.size() > 0xFFFF) throw ProtocolError(Fault::Malformed);
        Integer(static_cast<std::uint16_t>(text.size()));
        Raw(text);
    }

    /// Adds zeros up to a multiple of `block`.
    void Fill(std::size_t block) { data_.append((block - data_.size() % block) % block, '\0'); }

    const Bytes& data() const { return data_; }

  private:
    Bytes data_;
};

/// Reads the same layouts strictly: a short read, invalid UTF-8 or a byte left
/// over is an error.
class ByteReader {
  public:
    explicit ByteReader(Bytes data) : data_(std::move(data)) {}

    std::size_t remaining() const { return data_.size() - offset_; }

    Bytes Raw(std::size_t count) {
        if (count > remaining()) throw ProtocolError(Fault::Malformed);
        Bytes result = data_.substr(offset_, count);
        offset_ += count;
        return result;
    }

    template <typename T> T Integer() {
        static_assert(std::is_unsigned_v<T>, "the layouts know unsigned numbers only");
        std::uint64_t value = 0;
        for (const char byte : Raw(sizeof(T))) value = value << 8 | static_cast<std::uint8_t>(byte);
        return static_cast<T>(value);
    }

    std::string String() { return Text(Raw(Integer<std::uint16_t>())); }

    void Finish() const {
        if (remaining() != 0) throw ProtocolError(Fault::Malformed);
    }

    /// What is left has to be the zeros `ByteWriter::Fill` adds: no more of them
    /// than needed.
    void FinishFilled(std::size_t block) const {
        if (remaining() >= block || data_.find_first_not_of('\0', offset_) != Bytes::npos) throw ProtocolError(Fault::Malformed);
    }

    /// The bytes as text, if they are valid UTF-8.
    static std::string Text(Bytes bytes);

  private:
    Bytes data_;
    std::size_t offset_ = 0;
};

/// Base64url without padding, in exactly one spelling per value.
std::string Base64Encode(std::string_view bytes);
std::optional<Bytes> Base64Decode(std::string_view text);

} // namespace xsime::service
