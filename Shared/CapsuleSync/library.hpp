// Copyright 2026 scholay
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "codec.hpp"

#include <map>
#include <set>

// The local Capsule library as the engine needs it: the Mac's
// CapsuleContentStore on the same files, under the same .lock as the
// platform's own store. Internal to the library.
namespace rimes::capsule_sync {
class Library {
public:
    struct Snapshot {
        std::string library_id;
        std::map<std::string, LocalDocument> documents;
        // Files that exist but do not take part. Never read as "deleted".
        std::set<std::string> local_only, unreadable;
    };
    Library(fs::path root, Files& files, const Hooks& hooks);
    Snapshot Load();
    // expected_revision is empty when the entry must not exist yet.
    LocalDocument Apply(const std::string& data, const std::string& id, const std::string& expected_revision);
    void Remove(const std::string& id, const std::string& expected_revision);
    // Keeps bytes that must not reach the cloud (they name a local path).
    void Archive(const std::string& data, const std::string& id, const std::string& file_name);
    const fs::path& Root() const { return root_; }

private:
    std::unique_ptr<Files::Guard> Prepare();
    fs::path Entry(const std::string& id) const;
    void Expect(const std::string& id, const std::string& revision);
    std::string LibraryId();
    fs::path root_, entries_, conflicts_;
    Files& files_;
    const Hooks& hooks_;
};
} // namespace rimes::capsule_sync
