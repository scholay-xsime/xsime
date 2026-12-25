#pragma once
// A small test harness: named tests, checks that go on after a failure, and waiting
// for what another thread does.
#include "../bytes.hpp"
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

namespace xsime::service::testing {

struct Test {
    std::string suite, name;
    std::function<void()> body;
};

std::vector<Test>& Tests();
struct Registration {
    Registration(const char* suite, const char* name, std::function<void()> body) { Tests().push_back({suite, name, std::move(body)}); }
};

/// Notes how a check went. Any thread may.
void Note(bool is_good, const char* file, int line, const std::string& what);
/// Ends the test it is thrown in: nothing after it would make sense.
struct Abandoned {};
/// Ends the test without a failure, as where a service is needed and none is there.
struct Skipped {
    std::string why;
};

/// Runs the tests the arguments name, all of them without any. 0 when all is well.
int Run(int argc, char** argv);

/// An environment variable, or nothing at all.
std::string Environment(const char* name);
nlohmann::json Vectors(const std::string& name);
Bytes Hex(const nlohmann::json& value);
bool Eventually(const std::function<bool()>& condition, double seconds = 8);
void Sleep(double seconds);
/// A slow machine, or one that checks memory, is given this many times as long.
double Patience();

template <typename T, typename = void> struct IsPrintable : std::false_type {};
template <typename T> struct IsPrintable<T, std::void_t<decltype(std::declval<std::ostream&>() << std::declval<const T&>())>> : std::true_type {};

template <typename T> std::string Show(const T& value);
template <typename T> std::string Show(const std::optional<T>& value) { return value ? Show(*value) : "nothing"; }
template <typename T> std::string ShowAll(const T& values) {
    std::string out = "[";
    for (const auto& value : values) out += (out.size() > 1 ? ", " : "") + Show(value);
    return out + "]";
}
template <typename T> std::string Show(const std::vector<T>& values) { return ShowAll(values); }
template <typename T> std::string Show(const std::set<T>& values) { return ShowAll(values); }
template <typename T> std::string Show(const T& value) {
    if constexpr (std::is_same_v<T, bool>) {
        return value ? "true" : "false";
    } else if constexpr (std::is_enum_v<T>) {
        return "#" + std::to_string(static_cast<long long>(value));
    } else if constexpr (std::is_convertible_v<T, std::string_view>) {
        const std::string_view text = value;
        return nlohmann::json(std::string(text.substr(0, 300))).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + (text.size() > 300 ? "…" : "");
    } else if constexpr (IsPrintable<T>::value) {
        std::ostringstream out;
        out << value;
        return out.str();
    } else {
        return "(a value)";
    }
}

template <typename A, typename B> void NoteEqual(const A& actual, const B& expected, const char* file, int line, const std::string& what) {
    const bool is_good = actual == expected;
    Note(is_good, file, line, is_good ? what : what + "\n    is:        " + Show(actual) + "\n    should be: " + Show(expected));
}

/// The name of the refusal `work` ends with, or "accepted".
std::string RefusalOf(const std::function<void()>& work);

} // namespace xsime::service::testing

#define TEST(suite, name)                                                                                                                                       \
    static void Test_##suite##_##name();                                                                                                                        \
    static const ::xsime::service::testing::Registration registered_##suite##_##name(#suite, #name, Test_##suite##_##name);                                     \
    static void Test_##suite##_##name()
#define CHECK(condition) ::xsime::service::testing::Note(static_cast<bool>(condition), __FILE__, __LINE__, #condition)
#define CHECK_MSG(condition, message) ::xsime::service::testing::Note(static_cast<bool>(condition), __FILE__, __LINE__, std::string(#condition) + " — " + (message))
#define CHECK_EQ(actual, expected) ::xsime::service::testing::NoteEqual((actual), (expected), __FILE__, __LINE__, #actual)
#define CHECK_EQ_MSG(actual, expected, message) ::xsime::service::testing::NoteEqual((actual), (expected), __FILE__, __LINE__, std::string(#actual) + " — " + (message))
#define REQUIRE(condition)                                                                                                                                      \
    do {                                                                                                                                                        \
        const bool is_good_ = static_cast<bool>(condition);                                                                                                     \
        CHECK_MSG(is_good_, #condition);                                                                                                                        \
        if (!is_good_) throw ::xsime::service::testing::Abandoned{};                                                                                            \
    } while (false)
/// The refusal's name, as the test vectors have it.
#define REFUSAL(expression) ::xsime::service::testing::RefusalOf([&] { (void)(expression); })
#define CHECK_REFUSED(expression) CHECK_MSG(REFUSAL(expression) != "accepted", #expression)
#define EVENTUALLY(condition) REQUIRE(::xsime::service::testing::Eventually([&]() -> bool { return (condition); }))
#define EVENTUALLY_WITHIN(seconds, condition) REQUIRE(::xsime::service::testing::Eventually([&]() -> bool { return (condition); }, (seconds)))
