// Copyright 2026 scholay
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// Capsule cloud-folder sync, the same files and rules as the Mac's
// CapsuleCloudSync.swift. The caller supplies a Files implementation (see
// posix_files.hpp), the folder the person chose, and a worker thread: every
// call reads and writes files and may block. Texts are UTF-8.
namespace rimes::capsule_sync {
namespace fs = std::filesystem;

enum class Error {
    InvalidRoot,       // the chosen folder cannot be used
    NotCloudManaged,   // Files::IsCloudFolder said no; ask the person, then allow
    Unavailable,       // the folder is not there now (not mounted, moved away)
    MediaUnavailable,  // handled inside a pass, counted as deferred
    UnsafeItem,        // link, special file, wrong checksum, unknown file
    MalformedDocument, // handled inside a pass, counted as damaged
    Conflict,          // a file changed during the pass; run again after 1 s
    FileOperation,
};
struct Failure : std::runtime_error {
    Error code;
    std::string detail; // often the path
    // what() is a Chinese sentence for the person.
    Failure(Error value, std::string_view about);
};

enum class ItemKind { Missing, File, Directory, Link, Other };
struct Item {
    ItemKind kind = ItemKind::Missing;
    std::uint64_t size = 0;
    // Changes when the file is replaced or rewritten. Stays on this device.
    std::string fingerprint;
};
// Library: a file or folder of the local Capsule. Cloud: inside the chosen
// folder. Media: a picture or PDF the person keeps anywhere on this device.
enum class Place { Library, Cloud, Media };

class Files {
public:
    class Guard {
    public:
        virtual ~Guard() = default;
    };
    virtual ~Files() = default;
    // Describes the entry itself. Never follows a link; a Windows reparse
    // point other than a cloud program's placeholder is a Link.
    virtual Item Inspect(const fs::path& path) = 0;
    // UTF-8 names; U+FFFD stands for what is not valid in one. Leaves out
    // items the system marks as hidden (desktop.ini); names starting with a
    // dot may be included, the engine skips them.
    virtual std::vector<std::string> List(const fs::path& directory) = 0;
    // The whole ordinary file, 1..maximum bytes. UnsafeItem for anything else,
    // for links, and for hard links unless place is Media. Conflict when the
    // file changed while it was read.
    virtual std::string Read(const fs::path& path, std::uint64_t maximum, Place place) = 0;
    // Creates missing folders for this person only (0700). UnsafeItem for a
    // link, a non-folder or a folder that belongs to someone else.
    virtual void EnsureDirectory(const fs::path& path, Place place) = 0;
    // Atomic and durable: a private temporary file beside the target whose
    // name starts with a dot, flushed, then renamed. With create_only an
    // existing target is a Conflict; otherwise only an ordinary file may be
    // replaced.
    virtual void Write(const fs::path& path, std::string_view bytes, bool create_only) = 0;
    virtual void Remove(const fs::path& file) = 0;
    // Blocks until this process holds the file. Library root + "/.lock" is the
    // lock the Capsule store itself uses.
    virtual std::unique_ptr<Guard> Lock(const fs::path& path) = 0;
    virtual fs::path Resolve(const fs::path& path) = 0; // real path, links followed
    virtual bool Writable(const fs::path& directory) = 0;
    // True while the cloud program keeps only a stand-in here and reading
    // would fail or wait for the network. May ask the program to fetch it.
    virtual bool IsPlaceholder(const fs::path&) { return false; }
    // Systems that can tell a cloud folder from an ordinary one answer here.
    virtual bool IsCloudFolder(const fs::path&) { return true; }
};

// Everything has a portable default; empty members use it.
struct Hooks {
    std::function<std::int64_t()> now_ms;                    // Unix time in milliseconds
    std::function<std::string()> new_uuid;                   // random version 4
    std::function<std::string(std::string_view)> sha256;     // 64 lowercase hex digits
    // User-visible characters (grapheme clusters) of valid UTF-8, e.g. ICU.
    std::function<std::size_t(std::string_view)> characters;
};

struct RootRules {
    fs::path local_root;             // the Capsule library of this device
    fs::path home;
    std::vector<fs::path> forbidden; // localized Desktop/Documents/Downloads and the like
    bool allow_ordinary_folder = false; // the person confirmed after NotCloudManaged
};
// The real path of a usable folder, else Failure.
fs::path ValidateRoot(const fs::path& candidate, const RootRules& rules, Files& files);

struct Result {
    int uploaded = 0, downloaded = 0, deleted = 0;
    int conflicts = 0; // versions kept in the cloud folder's conflicts/, at least those of this pass
    int deferred = 0;  // waiting for a media file or a download
    int skipped = 0;   // local entries or media that cannot be read; left as they are
    int damaged = 0;   // cloud files that cannot be read; left as they are
    // A deletion on this device waits until every cloud entry can be read.
    bool deletions_wait = false;
    std::vector<std::string> skipped_files{}, damaged_files{}; // some names for the person
};
// "已同步", "已同步，保留 2 个冲突", … Names one file of each kind.
std::string CompletionMessage(const Result& result);

struct Options {
    fs::path local_root; // holds entries/, assets/, conflicts/
    fs::path cloud_root; // from ValidateRoot
    fs::path state_file; // StatePath(...), outside local_root and cloud_root
    std::string library_id;
};
fs::path StatePath(const fs::path& directory, std::string_view library_id);

class Engine {
public:
    Engine(Options options, Files& files, Hooks hooks = {});
    // Makes an empty folder a Capsule sync folder, or opens an existing one,
    // and returns its library ID. With preferred_id the folder must be that
    // library, or empty. Call it when the person chooses a folder.
    static std::string PrepareLibrary(const fs::path& cloud_root, Files& files, const Hooks& hooks = {},
                                      std::string_view preferred_id = {});
    // One pass in both directions. Unavailable when the folder is not a
    // library (any more): only PrepareLibrary makes one. A Failure leaves both
    // sides usable; the next pass continues from there.
    Result Synchronize();

private:
    Options options_;
    Files& files_;
    Hooks hooks_;
};
} // namespace rimes::capsule_sync
