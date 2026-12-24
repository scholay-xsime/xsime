#include <cstdio>
#include <cstdlib>

// Stands in for the librime of stock fcitx5-rime, which sits in the global
// scope of the Fcitx5 process. Preloaded, it is found before anything else;
// XSIME must not take its engine from there.
// Only in this process: the deploy helper it starts uses its own engine.
__attribute__((constructor)) static void KeepFromChildren() { unsetenv("LD_PRELOAD"); }

extern "C" __attribute__((visibility("default"))) void* rime_get_api() {
    std::fputs("FAILED: XSIME asked the other input method's engine\n", stderr);
    std::abort();
}
