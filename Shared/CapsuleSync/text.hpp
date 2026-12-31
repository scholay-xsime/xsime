// Copyright 2026 scholay
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

// The parts of Foundation the file format depends on. Internal to the library.
namespace rimes::capsule_sync::text {
bool ValidUtf8(std::string_view text);
// Swift's String.count. Conjuncts of Indic scripts (Unicode GB9c) count per
// consonant; everything else follows the measured tables.
std::size_t Characters(std::string_view text);
std::string TrimSpaces(std::string_view text);
std::string TrimSpacesAndNewlines(std::string_view text);
// "\r\n" is one character in Swift, so only a bare "\n" ends a line.
std::vector<std::string> Lines(std::string_view text);
std::string Join(const std::vector<std::string>& parts, std::string_view separator);

std::string EncodeJson(std::string_view value); // JSONEncoder: "/" becomes "\/"
std::optional<std::string> DecodeJson(std::string_view literal);
// JSONEncoder with prettyPrinted and sortedKeys.
std::string PrettyJson(const nlohmann::json& value);

std::optional<std::string> Base64Decode(std::string_view text);
std::string Sha256(std::string_view bytes);
std::optional<std::string> ParseUuid(std::string_view text); // lowercase
std::string RandomUuid();
std::string Upper(std::string text);
std::string Lower(std::string text);

// Accepts what ISO8601DateFormatter accepts with withInternetDateTime, with
// and without fractional seconds; it is more lenient than the standard.
bool IsDate(std::string_view text);
std::string IsoSeconds(std::int64_t milliseconds);

std::string Utf8(const std::filesystem::path& path);
std::filesystem::path Path(std::string_view utf8);
std::string Extension(const std::filesystem::path& path); // lowercase, without the dot
} // namespace rimes::capsule_sync::text
