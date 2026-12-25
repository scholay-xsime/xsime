#include <cstdio>
#include <cstdlib>

// Stands in for stock fcitx5-rime, whose librime and glog enter the global
// scope of the Fcitx5 process while XSIME still prepares its dictionaries.
// XSIME must not take anything from there.
#define FOREIGN extern "C" __attribute__((visibility("default")))
FOREIGN void* rime_get_api() {
    std::fputs("FAILED: XSIME asked the other input method's engine\n", stderr);
    std::abort();
}
namespace google {
__attribute__((visibility("default"))) void InitGoogleLogging(const char*) {
    std::fputs("FAILED: XSIME started the other input method's glog\n", stderr);
    std::abort();
}
} // namespace google
