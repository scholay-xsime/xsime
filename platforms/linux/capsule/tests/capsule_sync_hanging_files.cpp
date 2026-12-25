// Linked into a second build of rimes-capsule-sync. While the file named by
// XSIME_TEST_HANG exists, asking about anything below the path written in it
// never returns, as on a network drive whose server went away.
#include <cstdlib>
#include <dlfcn.h>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

extern "C" int lstat(const char* path, struct stat* out) __THROW {
    using Call = int (*)(const char*, struct stat*);
    static const auto real = reinterpret_cast<Call>(dlsym(RTLD_NEXT, "lstat"));
    const char* flag = std::getenv("XSIME_TEST_HANG");
    while (flag && std::string(path) != flag) {
        std::string below;
        if (!(std::ifstream(flag) >> below) || below.empty() || std::string(path).rfind(below, 0) != 0) break;
        usleep(20000);
    }
    return real(path, out);
}
