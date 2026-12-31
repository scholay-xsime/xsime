#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <nlohmann/json.hpp>

// Capsule cloud-folder sync: what the helper reports, what the windows show
// and where the choice is kept. Nothing here opens the cloud folder.
namespace rimes::capsule::cloud {
using Json = nlohmann::json;

enum class Phase { Unconfigured, Unavailable, Idle, Syncing, Synced, Failed };

struct SyncStatus {
    Phase phase = Phase::Unconfigured;
    bool configured = false;
    std::string folder;  // name only; the full path stays in the private file
    std::string message;
    std::int64_t synced_at = 0; // Unix seconds, 0 before the first pass
    int conflicts = 0, deferred = 0;
    // The last folder choice that was answered, and why it was refused.
    std::uint64_t request = 0;
    std::string error;
    bool choosing = false; // a folder choice waits for its answer

    bool Busy() const { return phase == Phase::Syncing || choosing; }
    bool CanSync() const { return configured && !Busy(); }
    bool operator==(const SyncStatus& other) const;
    bool operator!=(const SyncStatus& other) const { return !(*this == other); }
};
Json Encode(const SyncStatus& status);
std::optional<SyncStatus> DecodeStatus(const Json& value);

std::string ToolbarText(const SyncStatus& status); // Capsule window
std::string ToolbarTip(const SyncStatus& status);
std::string BadgeText(const SyncStatus& status); // settings
std::string DetailText(const SyncStatus& status);
std::string Providers(); // programs that exist for Linux, one group per line
std::string ChooserMessage();

struct Choice {
    std::string library_id;
    std::filesystem::path folder;
};
// capsule-sync/ beside the Capsule folder. No file means sync is off.
class ChoiceStore {
public:
    explicit ChoiceStore(const std::filesystem::path& library);
    const std::filesystem::path& Directory() const { return directory_; }
    bool Exists() const;
    std::optional<Choice> Load() const; // throws when the file cannot be used
    void Save(const Choice& choice) const;
    void Remove() const;

private:
    std::filesystem::path directory_;
};
} // namespace rimes::capsule::cloud
