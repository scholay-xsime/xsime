// Copyright 2026 scholay
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "capsule_sync.hpp"

#include <optional>

#include <nlohmann/json.hpp>

// Capsule Markdown documents as they lie in the library and in the cloud
// folder. Pure functions over bytes. Internal to the library.
namespace rimes::capsule_sync {
inline constexpr std::uint64_t kMaximumDocumentBytes = 8 * 1024 * 1024;
inline constexpr std::uint64_t kMaximumImageBytes = 128 * 1024 * 1024;
inline constexpr std::uint64_t kMaximumAssetBytes = 256 * 1024 * 1024; // PDF, capture project
inline constexpr std::uint64_t kMaximumMarkerBytes = 64 * 1024;
inline constexpr std::uint64_t kMaximumStateBytes = 8 * 1024 * 1024;
inline constexpr std::size_t kMaximumRecords = 20000;
inline constexpr std::size_t kMaximumTitleCharacters = 256;
inline constexpr std::size_t kMaximumContentCharacters = 256 * 1024;
inline constexpr std::size_t kLineageDepth = 16;
inline constexpr const char* kDefaultEntryId = "72696d65-7300-4000-8000-000000000001";
inline constexpr const char* kDefaultEntryTitle = "RIMES 默认词条";
inline constexpr const char* kDefaultEntryContent = "RIMES";

enum class Type { Note, Image, Pdf }; // the kinds that leave the device
const char* TypeName(Type type);
inline bool IsMedia(Type type) { return type != Type::Note; }
inline std::uint64_t MaximumBytes(Type type) { return type == Type::Image ? kMaximumImageBytes : kMaximumAssetBytes; }

struct HeaderEntry {
    std::string key; // empty for a blank or comment line
    std::vector<std::string> lines;
    std::optional<std::string> scalar; // only for a one-line value
};
struct Header {
    std::vector<HeaderEntry> entries;
    const HeaderEntry* Find(std::string_view key) const;
    std::optional<std::string> Scalar(std::string_view key) const;
};
std::optional<Header> ParseHeader(const std::vector<std::string>& lines);

struct CloudDocument {
    std::string id, title, content, data, revision;
    Type type = Type::Note;
    std::string asset;   // "<sha256>.<ext>" for media
    std::string project; // "<sha256>.rimesproject" or empty
    std::vector<std::string> header_lines; // with both "---"
    std::optional<std::vector<std::string>> lineage; // newest stamp first
};
struct LocalDocument {
    std::string id, title, content, data, revision;
    Type type = Type::Note;
    std::string linux_asset; // capsule_linux_asset: the bytes are assets/<hash>.asset
};
enum class LocalStatus {
    Ok,
    LocalOnly,  // a kind that never leaves the device
    Unreadable,
};

// hooks: characters and sha256 must be set.
CloudDocument ParseCloudDocument(std::string data, const fs::path& path, const Hooks& hooks);
LocalStatus ParseLocalDocument(std::string data, const fs::path& path, const Hooks& hooks, LocalDocument* out);
// The one-time preset, exactly as a store writes it and never edited.
bool IsUntouchedDefault(const LocalDocument& local);
std::string DefaultDocument(std::int64_t now_ms);

std::string CloudData(const LocalDocument& local, std::string_view asset, std::string_view project);
std::string LocalData(const CloudDocument& cloud, const std::string& materialized_path);
std::string WithLineage(std::string_view data, const std::vector<std::string>& lineage);
// The document without what every write changes. Empty when it has no header.
std::optional<std::string> Comparable(std::string_view data);

std::string AssetHash(std::string_view name); // empty when it is not one
bool ValidAssetName(std::string_view name, Type type);
bool ValidProjectName(std::string_view name);
// Throws Failure(UnsafeItem) unless the bytes are a complete capture project.
void ValidateProject(std::string_view bytes, std::string_view name);

// What a file name in entries/ (extension "md") or tombstones/ ("json") is.
struct CloudName {
    enum class Kind {
        Record,   // <id>.md
        ToolCopy, // the sync program's renamed copy, e.g. <id> (conflicted copy).md
        Arriving, // <id>.md.nextcloud, <id>.md.x1y2.partial: not here yet
        Unknown,
    } kind = Kind::Unknown;
    std::string id;
};
CloudName ClassifyCloudName(const std::string& name, std::string_view extension);
bool IsArrivingName(const std::string& name);
} // namespace rimes::capsule_sync
