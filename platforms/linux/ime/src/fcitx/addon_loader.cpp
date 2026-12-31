#include <dlfcn.h>
#include <fcitx/addonfactory.h>
#include <filesystem>
#include <iostream>
#include <system_error>

// What Fcitx5 loads. The input method itself is the file beside this one.
//
// Stock fcitx5-rime puts its librime, and with it glog, OpenCC, yaml-cpp and
// LevelDB, into the global scope of the Fcitx5 process. A name of ours that is
// looked up after that is found over there: XSIME would work with the other
// scheme's engine, or both would start glog, which ends Fcitx5. Fcitx5 loads
// XSIME at the start and the other one on demand, so every name is looked up
// right here, before the other engine can be in the way. RTLD_DEEPBIND is no
// way out: Fcitx5 of Ubuntu 26.04 keeps copies of libstdc++ variables, and the
// input method would then see the empty originals.
namespace {
fcitx::AddonFactory* Unavailable(const char* reason) {
    std::cerr << "XSIME input method unavailable: " << (reason ? reason : "unknown") << '\n';
    return nullptr;
}
fcitx::AddonFactory* Open() {
    if (dlsym(RTLD_DEFAULT, "rime_get_api")) return Unavailable("another Rime engine was loaded first; restart Fcitx5");
    Dl_info self{};
    if (!dladdr(reinterpret_cast<void*>(&Open), &self) || !self.dli_fname) return Unavailable(nullptr);
    std::error_code error;
    auto here = std::filesystem::canonical(self.dli_fname, error);
    if (error) here = self.dli_fname;
    if (void* addon = dlopen((here.parent_path() / RIMES_ADDON_FILE).c_str(), RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE))
        if (auto* factory = reinterpret_cast<fcitx::AddonFactory* (*)()>(dlsym(addon, "fcitx_addon_factory_instance"))) return factory();
    return Unavailable(dlerror());
}
} // namespace

extern "C" __attribute__((visibility("default"))) fcitx::AddonFactory* fcitx_addon_factory_instance() {
    static auto* factory = Open();
    return factory;
}
