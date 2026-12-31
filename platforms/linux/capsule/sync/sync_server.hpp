#pragma once
#include "cloud_status.hpp"
#include <chrono>
#include <filesystem>
#include <vector>

namespace rimes::capsule::cloud {
struct ServerOptions {
    std::filesystem::path library; // the Capsule folder of this device
    std::filesystem::path home;
    std::vector<std::filesystem::path> forbidden; // Desktop, Documents, … in the person's language
    bool paused = false;
    // Between two passes, and how long the cloud folder may stay silent.
    std::chrono::milliseconds every{60000}, quiet{30000};
};
// The body of rimes-capsule-sync. Lines of JSON:
//   in   {"op":"choose","path":…,"request":n} {"op":"now"} {"op":"off"}
//        {"op":"pause"} {"op":"resume"}
//   out  {"status":…,"changed":bool,"stuck":bool}
//        {"answer":n,"error":"…"}
// One thread runs the passes; the calling thread never touches the cloud
// folder, so it answers and ends even while a network drive hangs. Returns
// when sync is off or the input closes. The caller must then _exit().
int Serve(const ServerOptions& options, int input, int output);
} // namespace rimes::capsule::cloud
