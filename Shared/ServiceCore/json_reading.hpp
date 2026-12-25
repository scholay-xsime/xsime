#pragma once
// Reading answers: what is not there, or is something else, is nothing.
#include <cmath>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>

namespace xsime::service::json {

using Json = nlohmann::json;

/// An object for whatever cannot be read or is no object.
inline Json Object(std::string_view text) {
    Json value = Json::parse(text.begin(), text.end(), nullptr, false);
    return value.is_object() ? value : Json::object();
}

inline const Json& At(const Json& value, const char* name) {
    static const Json nothing;
    if (!value.is_object()) return nothing;
    const auto found = value.find(name);
    return found == value.end() ? nothing : *found;
}

inline std::optional<std::string> Text(const Json& value) { return value.is_string() ? std::optional(value.get<std::string>()) : std::nullopt; }
inline std::optional<std::string> Text(const Json& value, const char* name) { return Text(At(value, name)); }

inline std::optional<bool> Flag(const Json& value, const char* name) {
    const Json& found = At(value, name);
    return found.is_boolean() ? std::optional(found.get<bool>()) : std::nullopt;
}

inline std::optional<double> Number(const Json& value, const char* name) {
    const Json& found = At(value, name);
    return found.is_number() ? std::optional(found.get<double>()) : std::nullopt;
}

/// A whole number, also one written as `3.0`.
inline std::optional<std::int64_t> Whole(const Json& value, const char* name) {
    const Json& found = At(value, name);
    if (found.is_number_unsigned() && found.get<std::uint64_t>() > INT64_MAX) return std::nullopt;
    if (found.is_number_integer()) return found.get<std::int64_t>();
    if (!found.is_number_float()) return std::nullopt;
    const double number = found.get<double>();
    if (std::trunc(number) != number || std::fabs(number) > 9e15) return std::nullopt;
    return static_cast<std::int64_t>(number);
}

/// Writes also what is no valid text, rather than failing: a name of the system's, say.
inline std::string Write(const Json& value) { return value.dump(-1, ' ', false, Json::error_handler_t::replace); }

} // namespace xsime::service::json
