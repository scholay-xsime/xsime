#include "sync_server.hpp"
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <glib.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
std::chrono::milliseconds Period(const char* name, std::chrono::milliseconds usual) {
    const char* text = std::getenv(name);
    char* end = nullptr;
    const auto value = text ? std::strtol(text, &end, 10) : 0;
    return text && end != text && value >= 50 && value <= 600000 ? std::chrono::milliseconds(value) : usual;
}
} // namespace

int main(int argc, char** argv) {
    using namespace rimes::capsule::cloud;
    if (argc < 3 || argc > 4 || std::strcmp(argv[1], "--library") != 0 ||
        (argc == 4 && std::strcmp(argv[3], "--paused") != 0)) {
        g_printerr("rimes-capsule-sync is started by the XSIME input method.\n");
        return 2;
    }
    std::signal(SIGPIPE, SIG_IGN);
    umask(077);
    setpriority(PRIO_PROCESS, 0, 10);
    int code = 1;
    try {
        ServerOptions options;
        options.library = argv[2];
        options.paused = argc == 4;
        options.home = g_get_home_dir();
        for (int kind = 0; kind < G_USER_N_DIRECTORIES; ++kind)
            if (const auto* path = g_get_user_special_dir(static_cast<GUserDirectory>(kind)))
                options.forbidden.emplace_back(path);
        options.every = Period("RIMES_CAPSULE_SYNC_EVERY_MS", options.every);
        options.quiet = Period("RIMES_CAPSULE_SYNC_QUIET_MS", options.quiet);
        if (options.library.is_absolute()) code = Serve(options, STDIN_FILENO, STDOUT_FILENO);
    } catch (const std::exception&) {
    }
    // A thread may wait for a dead network drive: no destructors, no join.
    _exit(code);
}
