#include "harness.hpp"
#include "../protocol_error.hpp"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>

namespace xsime::service::testing {
namespace {
std::mutex guard;
int checks = 0, failures = 0;

} // namespace

std::string Environment(const char* name) {
#ifdef _MSC_VER
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) != 0 || value == nullptr) return {};
    std::string text(value);
    std::free(value);
    return text;
#else
    const char* value = std::getenv(name);
    return value == nullptr ? std::string() : std::string(value);
#endif
}

std::vector<Test>& Tests() {
    static std::vector<Test> tests;
    return tests;
}

void Note(bool is_good, const char* file, int line, const std::string& what) {
    const std::lock_guard<std::mutex> lock(guard);
    ++checks;
    if (is_good) return;
    ++failures;
    const std::string_view path(file);
    const auto slash = path.find_last_of("/\\");
    std::cerr << "  " << path.substr(slash == std::string_view::npos ? 0 : slash + 1) << ":" << line << ": " << what << std::endl;
}

nlohmann::json Vectors(const std::string& name) {
    std::string root = Environment("XSIME_VECTORS");
#ifdef SERVICE_CORE_VECTORS
    if (root.empty()) root = SERVICE_CORE_VECTORS;
#endif
    std::ifstream file(root + "/" + name + "-v1.json", std::ios::binary);
    if (!file) {
        Note(false, __FILE__, __LINE__, "no vectors at " + root);
        throw Abandoned{};
    }
    return nlohmann::json::parse(file);
}

Bytes Hex(const nlohmann::json& value) {
    const auto text = value.get<std::string>();
    Bytes out;
    for (std::size_t index = 0; index + 1 < text.size(); index += 2) out.push_back(static_cast<char>(std::stoi(text.substr(index, 2), nullptr, 16)));
    return out;
}

double Patience() {
    static const double times = [] {
        const std::string text = Environment("XSIME_TEST_PATIENCE");
        return text.empty() ? 1.0 : std::stod(text);
    }();
    return times;
}

void Sleep(double seconds) { std::this_thread::sleep_for(std::chrono::duration<double>(seconds)); }

bool Eventually(const std::function<bool()>& condition, double seconds) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds * Patience());
    while (std::chrono::steady_clock::now() < end) {
        if (condition()) return true;
        Sleep(0.01);
    }
    return condition();
}

std::string RefusalOf(const std::function<void()>& work) {
    try {
        work();
        return "accepted";
    } catch (const ProtocolError& error) {
        return error.what();
    }
}

int Run(int argc, char** argv) {
    // The arguments name suites, or single tests as suite/name.
    const std::vector<std::string> wanted(argv + 1, argv + argc);
    int run = 0, bad = 0, skipped = 0;
    for (const auto& test : Tests()) {
        const std::string name = test.suite + "/" + test.name;
        bool is_wanted = wanted.empty();
        for (const auto& one : wanted) is_wanted = is_wanted || one == test.suite || one == name;
        if (!is_wanted) continue;
        ++run;
        const int before = failures;
        const auto start = std::chrono::steady_clock::now();
        std::string note;
        try {
            test.body();
        } catch (const Abandoned&) {
        } catch (const Skipped& skip) {
            ++skipped;
            note = " — skipped: " + skip.why;
        } catch (const std::exception& error) {
            Note(false, name.c_str(), 0, std::string("ended by ") + error.what());
        }
        const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const bool is_good = failures == before;
        if (!is_good) ++bad;
        std::printf("%s %s (%.2f s)%s\n", is_good ? "ok  " : "FAIL", name.c_str(), took, note.c_str());
        std::fflush(stdout);
    }
    std::printf("%d tests, %d failed, %d skipped, %d checks\n", run, bad, skipped, checks);
    // A name that fits nothing must not look like success.
    return bad == 0 && run > 0 ? 0 : 1;
}

} // namespace xsime::service::testing

int main(int argc, char** argv) { return xsime::service::testing::Run(argc, argv); }
