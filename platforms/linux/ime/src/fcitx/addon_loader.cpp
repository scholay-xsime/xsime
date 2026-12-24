#include <dlfcn.h>
#include <fcitx/addonfactory.h>
#include <filesystem>
#include <iostream>
#include <system_error>

// What Fcitx5 loads. The input method itself is the file beside this one.
//
// Stock fcitx5-rime puts its librime, and with it glog, OpenCC, yaml-cpp and
// LevelDB, into the global scope of the Fcitx5 process. Once it is loaded, a
// plain lookup of rime_get_api finds that engine and not ours: XSIME would
// work with the other scheme's engine, or both would start glog, which ends
// Fcitx5. RTLD_DEEPBIND makes the input method and everything it brings along
// look at their own libraries first.
namespace {
fcitx::AddonFactory* Open() {
    Dl_info self{};
    if (!dladdr(reinterpret_cast<void*>(&Open), &self) || !self.dli_fname) return nullptr;
    std::error_code error;
    auto here = std::filesystem::canonical(self.dli_fname, error);
    if (error) here = self.dli_fname;
    int mode = RTLD_LAZY | RTLD_LOCAL | RTLD_NODELETE;
#ifndef __SANITIZE_ADDRESS__ // ASan has to see every allocation and refuses it
    mode |= RTLD_DEEPBIND;
#endif
    if (void* addon = dlopen((here.parent_path() / RIMES_ADDON_FILE).c_str(), mode))
        if (auto* factory = reinterpret_cast<fcitx::AddonFactory* (*)()>(dlsym(addon, "fcitx_addon_factory_instance"))) return factory();
    const auto* reason = dlerror();
    std::cerr << "XSIME input method unavailable: " << (reason ? reason : "unknown") << '\n';
    return nullptr;
}
} // namespace

extern "C" __attribute__((visibility("default"))) fcitx::AddonFactory* fcitx_addon_factory_instance() {
    static auto* factory = Open();
    return factory;
}
