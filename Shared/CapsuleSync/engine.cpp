// Copyright 2026 scholay
// SPDX-License-Identifier: Apache-2.0
#include "library.hpp"
#include "text.hpp"

#include <algorithm>
#include <chrono>
#include <new>

namespace rimes::capsule_sync {
namespace {
using Json = nlohmann::json;
using Text = std::optional<std::string>;

std::string Message(Error code, std::string_view detail) {
    const std::string value(detail);
    switch (code) {
    case Error::InvalidRoot: return "云端同步文件夹无效：" + value;
    case Error::NotCloudManaged: return value;
    case Error::Unavailable: return "云端文件夹不可用：" + value;
    case Error::MediaUnavailable: return "媒体文件暂不可用：" + value;
    case Error::UnsafeItem: return "云端同步发现不安全文件：" + value;
    case Error::MalformedDocument: return "云端 Capsule 文档格式无效：" + value;
    case Error::Conflict: return "云端同步期间内容又发生变化：" + value;
    case Error::FileOperation: break;
    }
    return "云端同步文件操作失败：" + value;
}

// Nothing but Failure leaves the library.
template <typename Body> auto Guarded(Body body) -> decltype(body()) {
    try {
        return body();
    } catch (const Failure&) {
        throw;
    } catch (const std::bad_alloc&) {
        throw Failure(Error::FileOperation, "内存不足");
    } catch (const std::exception& error) {
        throw Failure(Error::FileOperation, error.what());
    }
}

Hooks WithDefaults(Hooks hooks) {
    if (!hooks.now_ms)
        hooks.now_ms = [] {
            return static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
        };
    if (!hooks.new_uuid) hooks.new_uuid = text::RandomUuid;
    if (!hooks.sha256) hooks.sha256 = text::Sha256;
    if (!hooks.characters) hooks.characters = text::Characters;
    return hooks;
}

struct Layout {
    fs::path root, marker_directory, marker, version, entries, assets, tombstones, conflicts;
    explicit Layout(const fs::path& folder)
        : root(folder.lexically_normal()), marker_directory(root / ".rimes-capsule-sync"),
          marker(marker_directory / "library.json"), version(root / "v1"), entries(version / "entries"),
          assets(version / "assets"), tombstones(version / "tombstones"), conflicts(version / "conflicts") {}
};

void RequireRoot(const Layout& layout, Files& files) {
    const auto kind = files.Inspect(layout.root).kind;
    if (kind == ItemKind::Missing) throw Failure(Error::Unavailable, "已设置的文件夹目前不在本机");
    if (kind != ItemKind::Directory) throw Failure(Error::UnsafeItem, text::Utf8(layout.root));
}

const Json* Field(const Json& object, const char* key) {
    if (!object.is_object()) return nullptr;
    const auto found = object.find(key);
    return found == object.end() || found->is_null() ? nullptr : &*found;
}
Text StringField(const Json& object, const char* key) {
    const auto* value = Field(object, key);
    return value && value->is_string() ? Text(value->get<std::string>()) : Text();
}
Text UuidField(const Json& object, const char* key) {
    const auto value = StringField(object, key);
    return value ? text::ParseUuid(*value) : Text();
}
bool IsVersion(const Json& object, int version) {
    const auto* value = Field(object, "version");
    return value && *value == version;
}

struct EntryState {
    Text local, cloud, tombstone, asset_fingerprint, asset_path, stamp;
};
struct State {
    std::string local_library_id, device_id;
    std::map<std::string, EntryState> entries;
};
struct StateField {
    const char* name;
    Text EntryState::* member;
};
constexpr StateField kStateFields[] = {
    {"localRevision", &EntryState::local}, {"cloudRevision", &EntryState::cloud},
    {"tombstoneRevision", &EntryState::tombstone}, {"localAssetFingerprint", &EntryState::asset_fingerprint},
    {"localAssetPathHash", &EntryState::asset_path}, {"cloudStamp", &EntryState::stamp}};

struct Tombstone {
    std::string revision;
};
struct Observation {
    std::string path_hash;
    Text fingerprint; // empty while the file is not available
};
using Cloud = CloudDocument;
using Local = LocalDocument;

std::string OpenLibrary(const Layout& layout, Files& files, const Hooks& hooks, std::string id, bool create);

class Pass {
public:
    Pass(const Options& options, Files& files, const Hooks& hooks)
        : options_(options), layout_(options.cloud_root), files_(files), hooks_(hooks),
          library_(options.local_root, files, hooks) {}
    Result Run();

private:
    // State
    std::optional<State> ReadState();
    void WriteState();
    // Cloud folder
    std::map<std::string, fs::path> Scan(const fs::path& directory, const char* extension, std::set<std::string>* pending);
    // Empty when the file is there but cannot be read; it is then reported.
    Text ReadListed(const fs::path& path, std::uint64_t maximum);
    void Damaged(const fs::path& path);
    void LoadCloud();
    void Publish(const fs::path& path, const std::string& bytes, const Text& expected);
    void RemoveCloud(const fs::path& path, const std::string& expected);
    void Archive(const std::string& data, const std::string& id, const std::string& origin, const char* extension);
    std::string ArchiveName(const std::string& origin, const char* extension);
    void Report(const std::string& detail);
    void RetainToolCopy(const fs::path& path, const std::string& id, const char* extension);
    int RetainedConflicts();
    void CreateTombstone(const std::string& id);
    bool StoredAsStandIn(const fs::path& path);
    std::string StoreAsset(const std::string& bytes, const std::string& extension, std::uint64_t maximum);
    // Media
    fs::path Source(const Local& local) const;
    static fs::path ProjectBeside(const fs::path& media);
    bool ExpectsProject(const Local& local);
    std::optional<Observation> Observe(const Local& local);
    std::string Materialize(const Cloud& cloud);
    void RequireMedia(const Cloud& cloud);
    bool NeedsRestoration(const Local& local, const Cloud& cloud, const std::optional<Observation>& seen);
    // Documents
    std::string ReadMedia(const fs::path& path, std::uint64_t maximum);
    std::string Payload(const Local& local);
    bool Equal(const Local& local, const Cloud& cloud, const std::optional<Observation>& seen);
    void Upload(const Local& local, const Cloud* cloud, const std::optional<Observation>& seen);
    void Download(const Cloud& cloud, const Local* local);
    void ArchiveLocal(const Local& local, const std::string& origin, const std::optional<Observation>& seen);
    // Decisions
    void Entry(const std::string& id);
    void Bury(const std::string& id, const Local* local, const Cloud* cloud, const EntryState* baseline,
              const std::optional<Observation>& seen);
    bool Defer(const std::string& id);
    bool DeletionWaits();
    // Applies the cloud version unless its media is still on the way.
    bool Accept(const Cloud& cloud, const Local* local, const char* archive_origin, bool deletion);

    const Options& options_;
    Layout layout_;
    Files& files_;
    const Hooks& hooks_;
    Library library_;
    Library::Snapshot local_;
    State state_;
    std::map<std::string, Cloud> cloud_;
    std::map<std::string, Tombstone> tombstones_;
    std::map<std::string, std::optional<Observation>> seen_;
    std::set<std::string> pending_entries_, pending_tombstones_, deferred_;
    std::set<std::string> held_;   // a file of theirs cannot be read: nothing is decided
    bool listing_complete_ = true; // every cloud entry and tombstone was read
    Result result_;
};

std::optional<State> Pass::ReadState() {
    if (files_.Inspect(options_.state_file).kind == ItemKind::Missing) return {};
    // The state is only a comparison cache. A damaged one leads to a careful
    // merge, never to deletions.
    std::string data;
    try {
        data = files_.Read(options_.state_file, kMaximumStateBytes, Place::Library);
    } catch (const Failure& failure) {
        if (failure.code != Error::UnsafeItem) throw;
        return {};
    }
    const auto value = Json::parse(data, nullptr, false);
    const auto device = UuidField(value, "deviceID"), library = UuidField(value, "libraryID"),
               local = UuidField(value, "localLibraryID");
    const auto* entries = Field(value, "entries");
    if (!device || !library || !local || !entries || !entries->is_object()) return {};
    State state;
    state.device_id = *device;
    if (!IsVersion(value, 2) || *library != options_.library_id) return state;
    state.local_library_id = *local;
    for (auto item = entries->begin(); item != entries->end(); ++item) {
        if (!item->is_object()) return {};
        EntryState entry;
        for (const auto& field : kStateFields) {
            const auto* raw = Field(*item, field.name);
            if (raw && !raw->is_string()) return {};
            entry.*field.member = StringField(*item, field.name);
        }
        if (const auto id = text::ParseUuid(item.key())) state.entries[*id] = entry;
    }
    return state;
}

void Pass::WriteState() {
    auto entries = Json::object();
    for (const auto& [id, entry] : state_.entries) {
        auto value = Json::object();
        for (const auto& field : kStateFields)
            if (entry.*field.member) value[field.name] = *(entry.*field.member);
        entries[id] = std::move(value);
    }
    files_.Write(options_.state_file, text::PrettyJson({{"version", 2},
        {"libraryID", text::Upper(options_.library_id)}, {"localLibraryID", text::Upper(state_.local_library_id)},
        {"deviceID", text::Upper(state_.device_id)}, {"entries", std::move(entries)}}), false);
}

void Pass::Publish(const fs::path& path, const std::string& bytes, const Text& expected) {
    const bool exists = files_.Inspect(path).kind != ItemKind::Missing;
    if (exists ? !expected || hooks_.sha256(files_.Read(path, kMaximumAssetBytes, Place::Cloud)) != *expected
               : expected.has_value())
        throw Failure(Error::Conflict, text::Utf8(path.filename()));
    files_.Write(path, bytes, !exists);
}
void Pass::RemoveCloud(const fs::path& path, const std::string& expected) {
    if (hooks_.sha256(files_.Read(path, kMaximumAssetBytes, Place::Cloud)) != expected)
        throw Failure(Error::Conflict, text::Utf8(path.filename()));
    files_.Remove(path);
}
std::string Pass::ArchiveName(const std::string& origin, const char* extension) {
    return std::to_string(hooks_.now_ms()) + "-" + origin + "-" + text::Lower(hooks_.new_uuid()) + "." + extension;
}
void Pass::Archive(const std::string& data, const std::string& id, const std::string& origin, const char* extension) {
    const auto directory = layout_.conflicts / id;
    files_.EnsureDirectory(directory, Place::Cloud);
    files_.Write(directory / ArchiveName(origin, extension), data, true);
}
void Pass::RetainToolCopy(const fs::path& path, const std::string& id, const char* extension) {
    const auto data = ReadListed(path, kMaximumDocumentBytes);
    if (!data) return;
    Archive(*data, id, "sync-tool", extension);
    RemoveCloud(path, hooks_.sha256(*data));
}

void Pass::Report(const std::string& detail) {
    const auto path = text::Path(detail).lexically_normal();
    const auto below = [&](const fs::path& root) {
        const auto rest = path.lexically_relative(root);
        return rest.empty() || *rest.begin() == ".." ? std::string() : text::Utf8(rest);
    };
    const auto local = below(library_.Root()), cloud = below(layout_.root);
    // A file elsewhere is media the person keeps on this device.
    const bool here = !local.empty() || (cloud.empty() && path.is_absolute());
    ++(here ? result_.skipped : result_.damaged);
    auto& names = here ? result_.skipped_files : result_.damaged_files;
    if (names.size() < 20)
        names.push_back(!local.empty() ? local : !cloud.empty() ? cloud : text::Utf8(path.filename()));
}
void Pass::Damaged(const fs::path& path) {
    listing_complete_ = false;
    Report(text::Utf8(path));
}
Text Pass::ReadListed(const fs::path& path, std::uint64_t maximum) {
    try {
        return files_.Read(path, maximum, Place::Cloud);
    } catch (const Failure& failure) {
        if (failure.code == Error::Conflict || failure.code == Error::Unavailable) throw; // later
        if (files_.Inspect(path).kind == ItemKind::Missing) throw Failure(Error::Conflict, text::Utf8(path.filename()));
        Damaged(path);
        return {};
    }
}

std::map<std::string, fs::path> Pass::Scan(const fs::path& directory, const char* extension,
                                           std::set<std::string>* pending) {
    std::map<std::string, fs::path> records;
    std::size_t count = 0;
    auto names = files_.List(directory);
    std::sort(names.begin(), names.end());
    for (const auto& name : names) {
        if (name.empty() || name[0] == '.') continue;
        if (++count > kMaximumRecords) throw Failure(Error::UnsafeItem, text::Utf8(directory));
        const auto path = directory / text::Path(name);
        const auto what = name.find("\xEF\xBF\xBD") == name.npos ? ClassifyCloudName(name, extension) : CloudName();
        switch (what.kind) {
        case CloudName::Kind::Unknown: Damaged(path); break;
        case CloudName::Kind::Arriving: pending->insert(what.id); break;
        case CloudName::Kind::ToolCopy:
            if (!files_.IsPlaceholder(path)) RetainToolCopy(path, what.id, extension);
            break;
        case CloudName::Kind::Record:
            if (!records.emplace(what.id, path).second) { // the same ID in other letters
                held_.insert(what.id);
                Damaged(path);
            }
            break;
        }
    }
    // A record that is here wins over leftovers of an interrupted download.
    for (const auto& record : records) pending->erase(record.first);
    for (auto record = records.begin(); record != records.end();) {
        if (!files_.IsPlaceholder(record->second)) { ++record; continue; }
        pending->insert(record->first);
        record = records.erase(record);
    }
    return records;
}

void Pass::LoadCloud() {
    for (const auto& [id, path] : Scan(layout_.entries, "md", &pending_entries_)) {
        auto data = ReadListed(path, kMaximumDocumentBytes);
        if (!data) { held_.insert(id); continue; }
        try {
            cloud_[id] = ParseCloudDocument(std::move(*data), path, hooks_);
        } catch (const Failure&) {
            held_.insert(id);
            Damaged(path);
        }
    }
    for (const auto& [id, path] : Scan(layout_.tombstones, "json", &pending_tombstones_)) {
        const auto data = ReadListed(path, kMaximumMarkerBytes);
        if (!data) { held_.insert(id); continue; }
        const auto value = Json::parse(*data, nullptr, false);
        const auto revision = StringField(value, "revision"), date = StringField(value, "deletedAt");
        if (!IsVersion(value, 1) || UuidField(value, "id") != Text(id) || !UuidField(value, "deviceID") || !revision ||
            !date || !text::IsDate(*date)) {
            held_.insert(id);
            Damaged(path);
            continue;
        }
        tombstones_[id] = {*revision};
    }
}

void Pass::CreateTombstone(const std::string& id) {
    const auto now = hooks_.now_ms();
    const auto revision = std::to_string(now) + "-" + state_.device_id;
    Publish(layout_.tombstones / (id + ".json"), text::PrettyJson({{"version", 1}, {"id", text::Upper(id)},
        {"deletedAt", text::IsoSeconds(now)}, {"deviceID", text::Upper(state_.device_id)}, {"revision", revision}}), {});
    tombstones_[id] = {revision};
}

fs::path Pass::Source(const Local& local) const {
    return local.linux_asset.empty() ? text::Path(local.content).lexically_normal()
                                     : library_.Root() / "assets" / (local.linux_asset + ".asset");
}
fs::path Pass::ProjectBeside(const fs::path& media) {
    auto path = media;
    path += ".rimesproject";
    return path;
}
bool Pass::ExpectsProject(const Local& local) {
    if (local.data.find("sync_project:") != std::string::npos) return true;
    const auto path = text::Path(local.content);
    return text::Utf8(path.filename()).rfind("render-", 0) == 0 &&
        files_.Inspect(path.parent_path() / "record.json").kind != ItemKind::Missing;
}
std::optional<Observation> Pass::Observe(const Local& local) {
    if (!IsMedia(local.type)) return {};
    const auto path = Source(local);
    Observation result{hooks_.sha256(text::Utf8(path)), {}};
    try {
        const auto item = files_.Inspect(path);
        if (item.kind != ItemKind::File || item.size == 0 || item.size > MaximumBytes(local.type)) return result;
        auto fingerprint = item.fingerprint;
        const auto project = files_.Inspect(ProjectBeside(path));
        if (project.kind != ItemKind::Missing) {
            if (project.kind != ItemKind::File || project.size == 0 || project.size > kMaximumAssetBytes) return result;
            fingerprint += ":project:" + project.fingerprint;
        } else if (ExpectsProject(local)) return result;
        result.fingerprint = fingerprint;
    } catch (const Failure&) {
        // A folder without permission: not available, like an unplugged disk.
    }
    return result;
}

bool Pass::StoredAsStandIn(const fs::path& path) {
    for (const auto* suffix : {".nextcloud", ".owncloud"}) {
        auto stand_in = path;
        stand_in += suffix;
        if (files_.Inspect(stand_in).kind == ItemKind::File) return true;
    }
    return files_.IsPlaceholder(path);
}
std::string Pass::StoreAsset(const std::string& bytes, const std::string& extension, std::uint64_t maximum) {
    const auto hash = hooks_.sha256(bytes);
    const auto name = hash + "." + extension;
    const auto path = layout_.assets / text::Path(name);
    if (StoredAsStandIn(path)) return name; // the cloud has it; names are checksums
    if (files_.Inspect(path).kind == ItemKind::Missing) files_.Write(path, bytes, true);
    else if (hooks_.sha256(files_.Read(path, maximum, Place::Cloud)) != hash)
        throw Failure(Error::UnsafeItem, text::Utf8(path));
    return name;
}

std::string Pass::ReadMedia(const fs::path& path, std::uint64_t maximum) {
    try {
        return files_.Read(path, maximum, Place::Media);
    } catch (const Failure& failure) {
        if (failure.code != Error::FileOperation && failure.code != Error::UnsafeItem) throw;
        throw Failure(Error::UnsafeItem, text::Utf8(path)); // concerns this entry only
    }
}
std::string Pass::Payload(const Local& local) {
    std::string asset, project;
    if (IsMedia(local.type)) {
        const auto source = Source(local);
        const auto extension = text::Extension(text::Path(local.content));
        asset = StoreAsset(ReadMedia(source, MaximumBytes(local.type)), extension, MaximumBytes(local.type));
        if (local.type == Type::Image) {
            const auto beside = ProjectBeside(source);
            if (files_.Inspect(beside).kind != ItemKind::Missing) {
                const auto bytes = ReadMedia(beside, kMaximumAssetBytes);
                ValidateProject(bytes, text::Utf8(beside));
                project = StoreAsset(bytes, "rimesproject", kMaximumAssetBytes);
            } else if (ExpectsProject(local)) throw Failure(Error::MediaUnavailable, "可编辑工程依赖缺失");
        }
    }
    auto data = CloudData(local, asset, project);
    return ParseCloudDocument(std::move(data), layout_.entries / (local.id + ".md"), hooks_).data;
}

bool Pass::Equal(const Local& local, const Cloud& cloud, const std::optional<Observation>& seen) {
    if (local.type != cloud.type) return false;
    std::string payload;
    if (seen && !seen->fingerprint) {
        payload = CloudData(local, cloud.asset, cloud.project);
    } else {
        try {
            payload = Payload(local);
        } catch (const Failure&) {
            // The file went away after the snapshot: treat as different.
            const auto now = Observe(local);
            if (now && !now->fingerprint) return false;
            throw;
        }
    }
    const auto mine = Comparable(payload), theirs = Comparable(cloud.data);
    return mine && theirs && *mine == *theirs;
}

void Pass::Upload(const Local& local, const Cloud* cloud, const std::optional<Observation>& seen) {
    std::string payload;
    if (seen && !seen->fingerprint) {
        if (!cloud) throw Failure(Error::MediaUnavailable, local.title);
        payload = CloudData(local, cloud->asset, cloud->project);
    } else {
        try {
            payload = Payload(local);
        } catch (const Failure&) {
            const auto now = Observe(local);
            if (now && !now->fingerprint) throw Failure(Error::MediaUnavailable, local.title);
            throw;
        }
    }
    // The stamps say which cloud version this write descends from, so a device
    // whose version is missing from the chain knows it was overwritten unseen.
    auto stamp = text::Lower(hooks_.new_uuid());
    stamp.erase(std::remove(stamp.begin(), stamp.end(), '-'), stamp.end());
    std::vector<std::string> lineage = {stamp.substr(0, 16)};
    if (cloud && cloud->lineage) lineage.insert(lineage.end(), cloud->lineage->begin(), cloud->lineage->end());
    if (lineage.size() > kLineageDepth) lineage.resize(kLineageDepth);
    const auto path = layout_.entries / (local.id + ".md");
    auto document = ParseCloudDocument(WithLineage(payload, lineage), path, hooks_);
    Publish(path, document.data, cloud ? Text(cloud->revision) : Text());
    EntryState entry;
    entry.local = local.revision;
    entry.cloud = document.revision;
    state_.entries[local.id] = entry;
    cloud_[local.id] = std::move(document); // may replace *cloud
    ++result_.uploaded;
}

std::string Pass::Materialize(const Cloud& cloud) {
    const auto expected = AssetHash(cloud.asset);
    const auto maximum = MaximumBytes(cloud.type);
    const auto directory = library_.Root() / "assets";
    files_.EnsureDirectory(directory, Place::Library);
    const auto path = directory / text::Path(cloud.asset);
    if (files_.Inspect(path).kind != ItemKind::Missing) {
        if (hooks_.sha256(files_.Read(path, maximum, Place::Library)) != expected)
            throw Failure(Error::UnsafeItem, text::Utf8(path));
        return text::Utf8(path);
    }
    const auto source = layout_.assets / text::Path(cloud.asset);
    // An entry can arrive before its media file.
    if (files_.Inspect(source).kind == ItemKind::Missing || files_.IsPlaceholder(source))
        throw Failure(Error::MediaUnavailable, cloud.asset);
    const auto bytes = files_.Read(source, maximum, Place::Cloud);
    if (hooks_.sha256(bytes) != expected) throw Failure(Error::UnsafeItem, text::Utf8(source));
    files_.Write(path, bytes, true);
    return text::Utf8(path);
}
void Pass::RequireMedia(const Cloud& cloud) {
    if (!IsMedia(cloud.type)) return;
    const auto path = Materialize(cloud);
    if (cloud.project.empty()) return;
    const auto source = layout_.assets / text::Path(cloud.project);
    if (files_.Inspect(source).kind == ItemKind::Missing || files_.IsPlaceholder(source))
        throw Failure(Error::MediaUnavailable, cloud.project);
    const auto bytes = files_.Read(source, kMaximumAssetBytes, Place::Cloud);
    if (hooks_.sha256(bytes) != AssetHash(cloud.project)) throw Failure(Error::UnsafeItem, text::Utf8(source));
    ValidateProject(bytes, text::Utf8(source));
    files_.Write(ProjectBeside(text::Path(path)), bytes, false);
}
void Pass::Download(const Cloud& cloud, const Local* local) {
    const auto data = IsMedia(cloud.type) ? LocalData(cloud, Materialize(cloud)) : cloud.data;
    auto applied = library_.Apply(data, cloud.id, local ? local->revision : std::string());
    EntryState entry;
    entry.local = applied.revision;
    entry.cloud = cloud.revision;
    state_.entries[cloud.id] = entry;
    seen_[cloud.id] = Observe(applied);
    local_.documents[cloud.id] = std::move(applied); // may replace *local
    ++result_.downloaded;
}
bool Pass::NeedsRestoration(const Local& local, const Cloud& cloud, const std::optional<Observation>& seen) {
    if (!seen || seen->fingerprint || cloud.asset.empty()) return false;
    return local.linux_asset.empty() ? Source(local) == library_.Root() / "assets" / text::Path(cloud.asset)
                                     : local.linux_asset == AssetHash(cloud.asset);
}

void Pass::ArchiveLocal(const Local& local, const std::string& origin, const std::optional<Observation>& seen) {
    ++result_.conflicts;
    if (!seen) { Archive(local.data, local.id, origin, "md"); return; }
    auto unavailable = *seen;
    if (seen->fingerprint) {
        try {
            Archive(Payload(local), local.id, origin, "md");
            return;
        } catch (const Failure&) {
            const auto now = Observe(local);
            if (!now || now->fingerprint) throw;
            unavailable = *now;
        }
    }
    // A document whose file is away names a path of this device: it stays
    // here, and the cloud only gets a note that a version was set aside.
    library_.Archive(local.data, local.id, ArchiveName(origin, "md"));
    Archive(text::PrettyJson({{"version", 1}, {"kind", "local-media-unavailable-conflict"},
        {"id", text::Upper(local.id)}, {"type", TypeName(local.type)}, {"title", local.title},
        {"localRevision", local.revision}, {"localAssetPathHash", unavailable.path_hash},
        {"observedAt", text::IsoSeconds(hooks_.now_ms())}}), local.id, origin + "-media-unavailable", "json");
}

bool Pass::Defer(const std::string& id) {
    ++result_.deferred;
    deferred_.insert(id);
    return false;
}
// Whether a new deletion has to wait. What is missing now may be one of the
// files that could not be read.
bool Pass::DeletionWaits() {
    if (!listing_complete_) result_.deletions_wait = true;
    return !listing_complete_;
}
bool Pass::Accept(const Cloud& cloud, const Local* local, const char* archive_origin, bool deletion) {
    try {
        RequireMedia(cloud);
    } catch (const Failure& failure) {
        if (failure.code != Error::MediaUnavailable) throw;
        return Defer(cloud.id);
    }
    if (deletion) {
        Archive(text::PrettyJson({{"version", 1}, {"kind", "local-deletion-conflict"}, {"id", text::Upper(cloud.id)},
            {"deviceID", text::Upper(state_.device_id)}, {"observedCloudRevision", cloud.revision},
            {"observedAt", text::IsoSeconds(hooks_.now_ms())}}), cloud.id, "local-deletion", "json");
        ++result_.conflicts;
    }
    if (local && archive_origin) ArchiveLocal(*local, archive_origin, seen_[cloud.id]);
    Download(cloud, local);
    return true;
}

// A tombstone wins over everything; edited text is set aside first.
void Pass::Bury(const std::string& id, const Local* local, const Cloud* cloud, const EntryState* baseline,
                const std::optional<Observation>& seen) {
    if (local) {
        const bool changed = !(IsUntouchedDefault(*local) && !baseline) &&
            (!baseline || baseline->local != Text(local->revision) ||
             (seen && seen->fingerprint && baseline->asset_fingerprint != seen->fingerprint));
        if (changed) ArchiveLocal(*local, "local-before-delete", seen);
        library_.Remove(id, local->revision);
        local_.documents.erase(id);
        ++result_.deleted;
    }
    if (cloud) {
        Archive(cloud->data, id, "cloud-alongside-delete", "md");
        ++result_.conflicts;
        RemoveCloud(layout_.entries / (id + ".md"), cloud->revision);
        cloud_.erase(id);
    }
    EntryState entry;
    entry.tombstone = tombstones_[id].revision;
    state_.entries[id] = entry;
}

void Pass::Entry(const std::string& id) {
    const auto known = state_.entries.find(id);
    std::optional<EntryState> saved;
    if (known != state_.entries.end()) saved = known->second;
    const auto* baseline = saved ? &*saved : nullptr;
    const auto local_found = local_.documents.find(id);
    const auto cloud_found = cloud_.find(id);
    const Local* local = local_found == local_.documents.end() ? nullptr : &local_found->second;
    const Cloud* cloud = cloud_found == cloud_.end() ? nullptr : &cloud_found->second;
    const auto seen = seen_[id];

    if (held_.count(id)) return;
    if (pending_tombstones_.count(id)) { Defer(id); return; }
    // Tombstones are permanent. When the file is gone, a device that already
    // followed the deletion restores it before any stale copy spreads again.
    if (!tombstones_.count(id) && baseline && baseline->tombstone) {
        if (DeletionWaits()) return;
        CreateTombstone(id);
    }
    if (tombstones_.count(id)) { Bury(id, local, cloud, baseline, seen); return; }
    if (pending_entries_.count(id)) { Defer(id); return; }
    // The file is there, it just cannot be exchanged. That is no deletion.
    if (local_.local_only.count(id) || local_.unreadable.count(id)) return;

    const bool had_local = baseline && baseline->local;
    const bool cloud_changed = cloud && (!baseline || baseline->cloud != Text(cloud->revision));
    if (!local && !cloud) {
        if (!had_local && !(baseline && baseline->cloud)) return;
        if (DeletionWaits()) return;
        CreateTombstone(id);
        EntryState entry;
        entry.tombstone = tombstones_[id].revision;
        state_.entries[id] = entry;
        ++result_.deleted;
        return;
    }
    if (!local) {
        if (!had_local) { Accept(*cloud, nullptr, nullptr, false); return; }
        if (cloud_changed) { Accept(*cloud, nullptr, nullptr, true); return; }
        if (DeletionWaits()) return;
        CreateTombstone(id);
        RemoveCloud(layout_.entries / (id + ".md"), cloud->revision);
        cloud_.erase(id);
        EntryState entry;
        entry.tombstone = tombstones_[id].revision;
        state_.entries[id] = entry;
        ++result_.deleted;
        return;
    }
    const auto upload = [&] {
        try {
            Upload(*local, cloud, seen);
        } catch (const Failure& failure) {
            if (failure.code != Error::MediaUnavailable) throw;
            Defer(id);
        }
    };
    const bool available = !seen || seen->fingerprint;
    if (!cloud) {
        if (available) upload();
        else Defer(id);
        return;
    }
    const bool local_changed = !(IsUntouchedDefault(*local) && !baseline) &&
        (!had_local || baseline->local != Text(local->revision) ||
         (seen && seen->fingerprint && baseline->asset_fingerprint != seen->fingerprint));
    const auto agree = [&] {
        EntryState entry;
        entry.local = local->revision;
        entry.cloud = cloud->revision;
        state_.entries[id] = entry;
    };
    if (!local_changed && !cloud_changed) {
        if (!cloud->project.empty() &&
            files_.Inspect(layout_.assets / text::Path(cloud->project)).kind == ItemKind::Missing) Defer(id);
        else if (NeedsRestoration(*local, *cloud, seen)) Accept(*cloud, local, nullptr, false);
        else agree();
        return;
    }
    if (Equal(*local, *cloud, seen)) { agree(); return; }
    if (local_changed && cloud_changed) {
        // The version the cloud already accepted wins, whatever the clocks
        // say. The local one stays readable in conflicts/.
        Accept(*cloud, local, "local-concurrent", false);
    } else if (local_changed) {
        if (!available && baseline->asset_path != Text(seen->path_hash)) Defer(id);
        else upload();
    } else {
        const bool unseen = cloud->lineage && baseline && baseline->stamp &&
            std::find(cloud->lineage->begin(), cloud->lineage->end(), *baseline->stamp) == cloud->lineage->end();
        Accept(*cloud, local, unseen ? "local-overwritten-unseen" : nullptr, false);
    }
}

// Only for the number on screen: the pass is done and saved. What does not
// belong there is left alone.
int Pass::RetainedConflicts() {
    int count = 0;
    std::size_t folders = 0;
    try {
        for (const auto& name : files_.List(layout_.conflicts)) {
            if (name.empty() || name[0] == '.') continue;
            const auto directory = layout_.conflicts / text::Path(name);
            if (files_.Inspect(directory).kind != ItemKind::Directory) continue;
            if (++folders > kMaximumRecords) break;
            for (const auto& file : files_.List(directory)) {
                if (file.empty() || file[0] == '.') continue;
                const auto path = directory / text::Path(file);
                const auto extension = path.extension();
                if (IsArrivingName(file) || ((extension == ".md" || extension == ".json") &&
                                             files_.Inspect(path).kind == ItemKind::File)) ++count;
                if (count >= 100000) return count;
            }
        }
    } catch (const Failure&) {
    }
    return count;
}

Result Pass::Run() {
    const auto state_directory = options_.state_file.parent_path();
    files_.EnsureDirectory(state_directory, Place::Library);
    const auto guard = files_.Lock(state_directory / ".lock"); // one pass at a time on this device
    RequireRoot(layout_, files_);
    OpenLibrary(layout_, files_, hooks_, options_.library_id, false);
    auto saved = ReadState();

    local_ = library_.Load();
    for (const auto& id : local_.unreadable) Report(text::Utf8(library_.Root() / "entries" / (id + ".md")));
    for (const auto& [id, document] : local_.documents) seen_[id] = Observe(document);
    if (saved) state_ = std::move(*saved);
    else state_.device_id = text::Lower(hooks_.new_uuid());
    if (state_.local_library_id != local_.library_id) {
        // The library was rebuilt: what is missing here was not deleted.
        state_.entries.clear();
        state_.local_library_id = local_.library_id;
    }
    LoadCloud();

    std::set<std::string> ids = pending_entries_;
    ids.insert(pending_tombstones_.begin(), pending_tombstones_.end());
    for (const auto& item : local_.documents) ids.insert(item.first);
    for (const auto& item : cloud_) ids.insert(item.first);
    for (const auto& item : tombstones_) ids.insert(item.first);
    for (const auto& item : state_.entries) ids.insert(item.first);
    for (const auto& id : ids) {
        const auto conflicts = result_.conflicts;
        try {
            Entry(id);
        } catch (const Failure& failure) {
            // A wrong checksum, media without permission: the others go on.
            if (failure.code != Error::UnsafeItem && failure.code != Error::MalformedDocument) throw;
            result_.conflicts = conflicts;
            held_.insert(id);
            Report(failure.detail);
        }
    }

    for (const auto& [id, document] : local_.documents) {
        const auto entry = state_.entries.find(id);
        if (entry == state_.entries.end() || deferred_.count(id) || held_.count(id)) continue;
        const auto& seen = seen_[id];
        entry->second.asset_path = seen ? Text(seen->path_hash) : Text();
        if (!seen) entry->second.asset_fingerprint.reset();
        else if (seen->fingerprint) entry->second.asset_fingerprint = seen->fingerprint;
    }
    for (const auto& [id, cloud] : cloud_) {
        const auto entry = state_.entries.find(id);
        if (entry == state_.entries.end() || entry->second.cloud != Text(cloud.revision)) continue;
        entry->second.stamp = cloud.lineage && !cloud.lineage->empty() ? Text(cloud.lineage->front()) : Text();
    }
    WriteState();
    result_.conflicts = std::max(result_.conflicts, RetainedConflicts());
    return result_;
}

// With an empty id any library will do.
std::string OpenLibrary(const Layout& layout, Files& files, const Hooks& hooks, std::string id, bool create) {
    RequireRoot(layout, files);
    if (files.Inspect(layout.marker).kind != ItemKind::Missing) {
        files.EnsureDirectory(layout.marker_directory, Place::Cloud);
        if (files.IsPlaceholder(layout.marker)) throw Failure(Error::Unavailable, "云盘还没有下载完");
        const auto marker = Json::parse(files.Read(layout.marker, kMaximumMarkerBytes, Place::Cloud), nullptr, false);
        const auto format = StringField(marker, "format");
        const auto found = UuidField(marker, "libraryID");
        if (!format || !found || !Field(marker, "version")) throw Failure(Error::InvalidRoot, "已有的同步标记无法读取");
        if (*format != "rimes-capsule-sync" || !IsVersion(marker, 1) || (!id.empty() && *found != id))
            throw Failure(Error::InvalidRoot, "已有目录属于另一个或不兼容的 Capsule 镜像");
        id = *found;
    } else if (!create) {
        // Choosing the folder wrote the marker. An unmounted cloud drive leaves
        // an empty folder; filling it would hide the notes under the mount and
        // lose track of the real cloud versions.
        throw Failure(Error::Unavailable, "文件夹里没有原来的同步内容，可能云盘还没有挂载或没有下载完");
    } else {
        // Dot names belong to the sync program (.stfolder), not the person.
        for (const auto& name : files.List(layout.root))
            if (!name.empty() && name[0] != '.')
                throw Failure(Error::InvalidRoot, "请选择空文件夹，或选择已有的 Capsule 同步文件夹");
        if (id.empty()) id = text::Lower(hooks.new_uuid());
        files.EnsureDirectory(layout.marker_directory, Place::Cloud);
        files.Write(layout.marker, text::PrettyJson({{"format", "rimes-capsule-sync"}, {"version", 1},
            {"libraryID", text::Upper(id)}}), true);
    }
    for (const auto& path : {layout.version, layout.entries, layout.assets, layout.tombstones, layout.conflicts})
        files.EnsureDirectory(path, Place::Cloud);
    return id;
}
} // namespace

Failure::Failure(Error value, std::string_view about)
    : std::runtime_error(Message(value, about)), code(value), detail(about) {}

fs::path StatePath(const fs::path& directory, std::string_view library_id) {
    return directory / text::Path("state-" + text::Lower(std::string(library_id)) + ".json");
}

std::string CompletionMessage(const Result& result) {
    std::vector<std::string> details = {"已同步"};
    if (result.conflicts > 0) details.push_back("保留 " + std::to_string(result.conflicts) + " 个冲突");
    if (result.deferred > 0) details.push_back(std::to_string(result.deferred) + " 个媒体等待本机文件");
    const auto named = [](std::string text, const std::vector<std::string>& files) {
        return files.empty() ? text : text + "（" + files.front() + (files.size() > 1 ? " 等）" : "）");
    };
    if (result.skipped > 0)
        details.push_back(named(std::to_string(result.skipped) + " 条格式待整理，未同步", result.skipped_files));
    if (result.damaged > 0)
        details.push_back(named("云端 " + std::to_string(result.damaged) + " 个文件无法读取", result.damaged_files));
    if (result.deletions_wait) details.push_back("删除暂缓");
    return text::Join(details, "，");
}

fs::path ValidateRoot(const fs::path& candidate, const RootRules& rules, Files& files) {
    return Guarded([&] {
        if (!candidate.is_absolute()) throw Failure(Error::InvalidRoot, "必须选择本机文件夹");
        auto chosen = candidate.lexically_normal();
        if (!chosen.has_filename() && chosen.has_relative_path()) chosen = chosen.parent_path();
        if (files.Inspect(chosen).kind != ItemKind::Directory)
            throw Failure(Error::InvalidRoot, "所选项目必须是现存的普通目录，不能是符号链接");
        const auto root = files.Resolve(chosen);
        const auto same = [](const fs::path& left, const fs::path& right) {
            std::error_code error;
            return left == right || fs::equivalent(left, right, error);
        };
        const auto inside = [&](fs::path child, const fs::path& ancestor) {
            for (;;) {
                if (same(child, ancestor)) return true;
                const auto parent = child.parent_path();
                if (parent == child || parent.empty()) return false;
                child = parent;
            }
        };
        // The library may not exist yet; its nearest existing folder does.
        auto existing = rules.local_root.lexically_normal();
        fs::path rest;
        while (files.Inspect(existing).kind == ItemKind::Missing && existing.has_relative_path()) {
            rest = rest.empty() ? existing.filename() : existing.filename() / rest;
            existing = existing.parent_path();
        }
        const auto local = rest.empty() ? files.Resolve(existing) : files.Resolve(existing) / rest;
        if (inside(root, local) || inside(local, root))
            throw Failure(Error::InvalidRoot, "同步目录不能包含本机 Capsule，也不能位于其内部");
        auto forbidden = rules.forbidden;
        forbidden.push_back(root.root_path());
        forbidden.push_back(rules.home);
        for (const auto* name : {"Desktop", "Documents", "Downloads"}) forbidden.push_back(rules.home / name);
        for (const auto& path : forbidden)
            if (!path.empty() && same(root, path))
                throw Failure(Error::InvalidRoot, "请在云盘文件夹内新建一个专门用于 Capsule 的子文件夹");
        if (!files.Writable(root)) throw Failure(Error::InvalidRoot, "所选目录不可写");
        if (!rules.allow_ordinary_folder && !files.IsCloudFolder(root))
            throw Failure(Error::NotCloudManaged, "“" + text::Utf8(root.filename()) +
                "”不在已识别的云盘中。只有当它由 Syncthing、坚果云、Resilio Sync 等同步工具管理时，"
                "内容才会同步到其他设备；否则只保存在这台电脑上。");
        return root;
    });
}

Engine::Engine(Options options, Files& files, Hooks hooks)
    : options_(std::move(options)), files_(files), hooks_(WithDefaults(std::move(hooks))) {
    options_.library_id = text::Lower(options_.library_id);
}

std::string Engine::PrepareLibrary(const fs::path& cloud_root, Files& files, const Hooks& raw_hooks,
                                   std::string_view preferred_id) {
    return Guarded([&] {
        std::string id;
        if (!preferred_id.empty()) {
            const auto preferred = text::ParseUuid(preferred_id);
            if (!preferred) throw Failure(Error::InvalidRoot, "同步库标识不一致");
            id = *preferred;
        }
        return OpenLibrary(Layout(cloud_root), files, WithDefaults(raw_hooks), id, true);
    });
}

Result Engine::Synchronize() {
    return Guarded([&] {
        if (!text::ParseUuid(options_.library_id)) throw Failure(Error::InvalidRoot, "同步库标识不一致");
        return Pass(options_, files_, hooks_).Run();
    });
}
} // namespace rimes::capsule_sync
