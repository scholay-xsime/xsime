// Copyright 2026 scholay
// SPDX-License-Identifier: Apache-2.0
#include "codec.hpp"
#include "text.hpp"

#include <algorithm>
#include <cmath>
#include <set>

namespace rimes::capsule_sync {
namespace {
constexpr const char* kLinuxAsset = "capsule_linux_asset";

bool Starts(std::string_view text, std::string_view prefix) { return text.substr(0, prefix.size()) == prefix; }
bool Ends(std::string_view text, std::string_view suffix) {
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}
std::string_view WithoutBom(std::string_view text) { return Starts(text, "\xEF\xBB\xBF") ? text.substr(3) : text; }

// A key ends at the first colon followed by a space or the line end.
std::optional<std::pair<std::string, std::string>> SplitKey(std::string_view line) {
    if (line.empty()) return {};
    if (line[0] == '"' || line[0] == '\'') {
        const auto close = line.find(line[0], 1);
        if (close == line.npos || close + 1 >= line.size() || line[close + 1] != ':') return {};
        return std::make_pair(std::string(line.substr(1, close - 1)), text::TrimSpaces(line.substr(close + 2)));
    }
    for (std::size_t at = 0; at < line.size(); ++at)
        if (line[at] == ':' && (at + 1 == line.size() || line[at + 1] == ' ' || line[at + 1] == '\t'))
            return std::make_pair(text::TrimSpaces(line.substr(0, at)), text::TrimSpaces(line.substr(at + 1)));
    return {};
}
std::optional<std::string> DecodeScalar(const std::string& raw) {
    if (raw.empty()) return raw;
    if (raw[0] == '"') return text::DecodeJson(raw);
    if (raw[0] == '\'') {
        if (raw.size() < 2 || raw.back() != '\'') return {};
        std::string result;
        for (std::size_t at = 1; at + 1 < raw.size(); ++at) {
            result += raw[at];
            if (raw[at] == '\'' && at + 2 < raw.size() && raw[at + 1] == '\'') ++at;
        }
        return result;
    }
    if (std::string_view("[{|>&*!%@`").find(raw[0]) != std::string_view::npos) return {};
    const auto comment = raw.find(" #");
    return comment == raw.npos ? raw : text::TrimSpaces(raw.substr(0, comment));
}
// The looser key test used where single header lines are replaced.
std::string LineKey(std::string_view line) {
    const auto colon = line.find(':');
    return colon == line.npos ? std::string() : text::TrimSpaces(line.substr(0, colon));
}
// Index of the closing "---"; 0 when the text has no header.
std::size_t HeaderEnd(const std::vector<std::string>& lines) {
    if (lines.empty() || lines[0] != "---") return 0;
    const auto found = std::find(lines.begin() + 1, lines.end(), "---");
    return found == lines.end() ? 0 : static_cast<std::size_t>(found - lines.begin());
}

struct Parsed {
    std::vector<std::string> header_lines;
    Header header;
    std::string kind, id, title, content;
};
std::optional<Parsed> Parse(std::string_view data, const Hooks& hooks) {
    if (data.empty() || data.size() > kMaximumDocumentBytes || !text::ValidUtf8(data) ||
        data.find('\0') != data.npos) return {};
    auto lines = text::Lines(WithoutBom(data));
    const auto end = HeaderEnd(lines);
    if (lines.size() < 8 || !end) return {};
    auto header = ParseHeader({lines.begin() + 1, lines.begin() + static_cast<std::ptrdiff_t>(end)});
    if (!header) return {};
    Parsed result;
    result.header = std::move(*header);
    const auto kind = result.header.Scalar("capsule"), id = result.header.Scalar("id"),
               title = result.header.Scalar("title"), updated = result.header.Scalar("updated_at");
    if (kind) result.kind = *kind;
    const auto uuid = id ? text::ParseUuid(*id) : std::nullopt;
    if (result.header.Scalar("version") != std::optional<std::string>("1") || !kind || !uuid || !title ||
        title->empty() || hooks.characters(*title) > kMaximumTitleCharacters || !updated ||
        !text::IsDate(*updated)) return {};
    result.id = *uuid;
    result.title = *title;
    auto body = end + 1;
    if (body < lines.size() && lines[body].empty()) ++body;
    result.content = text::Join({lines.begin() + static_cast<std::ptrdiff_t>(std::min(body, lines.size())), lines.end()}, "\n");
    if (result.content.empty() || (result.content.size() > kMaximumContentCharacters &&
                                   hooks.characters(result.content) > kMaximumContentCharacters)) return {};
    lines.resize(end + 1);
    result.header_lines = std::move(lines);
    return result;
}
std::optional<Type> SyncedType(std::string_view kind) {
    if (kind == "note") return Type::Note;
    if (kind == "image") return Type::Image;
    if (kind == "pdf") return Type::Pdf;
    return {};
}
bool ImageExtension(const std::string& extension) {
    static const std::set<std::string> allowed = {"png", "jpg", "jpeg", "heic", "webp", "tif", "tiff", "gif", "bmp"};
    return allowed.count(extension) != 0;
}
std::string Stem(const fs::path& path) { return text::Lower(text::Utf8(path.stem())); }
// Names become paths on every system that opens the folder.
bool PlainName(std::string_view name) {
    return !name.empty() && std::none_of(name.begin(), name.end(), [](char ch) {
        return ch == '/' || ch == '\\' || ch == ':' || (static_cast<unsigned char>(ch) < 0x20);
    });
}
} // namespace

const char* TypeName(Type type) { return type == Type::Note ? "note" : type == Type::Image ? "image" : "pdf"; }

const HeaderEntry* Header::Find(std::string_view key) const {
    for (const auto& entry : entries) if (entry.key == key) return &entry;
    return nullptr;
}
std::optional<std::string> Header::Scalar(std::string_view key) const {
    const auto* entry = Find(key);
    return entry ? entry->scalar : std::nullopt;
}
std::optional<Header> ParseHeader(const std::vector<std::string>& lines) {
    Header result;
    std::set<std::string> seen;
    bool open = false;
    for (const auto& line : lines) {
        if (!line.empty() && (line[0] == ' ' || line[0] == '\t' || Starts(line, "- ") || line == "-")) {
            if (!open) return {};
            result.entries.back().lines.push_back(line);
            result.entries.back().scalar.reset();
            continue;
        }
        open = false;
        const auto trimmed = text::TrimSpaces(line);
        if (trimmed.empty() || trimmed[0] == '#') {
            result.entries.push_back({"", {line}, {}});
            continue;
        }
        const auto pair = SplitKey(line);
        if (!pair || pair->first.empty() || !seen.insert(pair->first).second) return {};
        result.entries.push_back({pair->first, {line}, DecodeScalar(pair->second)});
        open = true;
    }
    return result;
}

CloudDocument ParseCloudDocument(std::string data, const fs::path& path, const Hooks& hooks) {
    const Failure malformed(Error::MalformedDocument, text::Utf8(path));
    auto parsed = Parse(data, hooks);
    const auto type = parsed ? SyncedType(parsed->kind) : std::nullopt;
    if (!type || Stem(path) != parsed->id) throw malformed;
    CloudDocument result;
    result.type = *type;
    if (IsMedia(*type)) {
        result.asset = parsed->header.Scalar("sync_asset").value_or("");
        if (!ValidAssetName(result.asset, *type)) throw malformed;
    }
    if (const auto* project = parsed->header.Find("sync_project")) {
        if (!project->scalar || !ValidProjectName(*project->scalar)) throw malformed;
        result.project = *project->scalar;
    }
    if (const auto lineage = parsed->header.Scalar("sync_lineage")) {
        result.lineage.emplace();
        for (std::size_t at = 0; at <= lineage->size();) {
            const auto comma = std::min(lineage->find(',', at), lineage->size());
            if (comma > at) result.lineage->push_back(lineage->substr(at, comma - at));
            at = comma + 1;
        }
    }
    result.id = std::move(parsed->id);
    result.title = std::move(parsed->title);
    result.content = std::move(parsed->content);
    result.header_lines = std::move(parsed->header_lines);
    result.revision = hooks.sha256(data);
    result.data = std::move(data);
    return result;
}

LocalStatus ParseLocalDocument(std::string data, const fs::path& path, const Hooks& hooks, LocalDocument* out) {
    static const std::set<std::string> local_only = {"skill", "resource", "video", "password", "prompt", "memory", "url"};
    auto parsed = Parse(data, hooks);
    if (!parsed) {
        // A retired or local-only kind may lack what a current document needs.
        if (!text::ValidUtf8(data)) return LocalStatus::Unreadable;
        const auto lines = text::Lines(WithoutBom(data));
        const auto end = HeaderEnd(lines);
        for (std::size_t i = 1; i < end; ++i)
            if (LineKey(lines[i]) == "capsule")
                if (const auto pair = SplitKey(lines[i]))
                    if (const auto kind = DecodeScalar(pair->second); kind && local_only.count(*kind))
                        return LocalStatus::LocalOnly;
        return LocalStatus::Unreadable;
    }
    if (local_only.count(parsed->kind)) return LocalStatus::LocalOnly;
    const auto type = SyncedType(parsed->kind);
    parsed->title = text::TrimSpacesAndNewlines(parsed->title);
    if (!type || parsed->title.empty() || parsed->title.find('\0') != std::string::npos ||
        text::Utf8(path.stem()) != parsed->id) return LocalStatus::Unreadable;
    if (IsMedia(*type)) {
        const auto file = text::Path(parsed->content);
        const auto extension = text::Extension(file);
        if (!file.is_absolute() || parsed->content.find_first_of("\r\n") != std::string::npos ||
            (*type == Type::Image ? !ImageExtension(extension) : extension != "pdf")) return LocalStatus::Unreadable;
    } else if (parsed->header.Scalar("capsule_note_format") == std::optional<std::string>("rich-text")) {
        const auto encoded = parsed->header.Scalar("capsule_rich_asset");
        const auto rich = encoded ? text::Base64Decode(*encoded) : std::nullopt;
        if (parsed->header.Scalar("capsule_rich_version") != std::optional<std::string>("1") || !rich ||
            rich->empty() || rich->size() > kMaximumDocumentBytes / 2 ||
            parsed->header.Scalar("capsule_rich_hash") != std::optional<std::string>(hooks.sha256(*rich)))
            return LocalStatus::Unreadable;
    }
    LocalDocument result;
    result.type = *type;
    if (IsMedia(*type)) {
        const auto asset = parsed->header.Scalar(kLinuxAsset).value_or("");
        if (!asset.empty() && AssetHash(asset + ".") != asset) return LocalStatus::Unreadable;
        result.linux_asset = asset;
    }
    result.id = std::move(parsed->id);
    result.title = std::move(parsed->title);
    result.content = std::move(parsed->content);
    result.revision = hooks.sha256(data);
    result.data = std::move(data);
    *out = std::move(result);
    return LocalStatus::Ok;
}

std::string DefaultDocument(std::int64_t now_ms) {
    auto date = text::IsoSeconds(now_ms);
    const auto fraction = std::to_string(1000 + (now_ms % 1000 + 1000) % 1000).substr(1);
    date.insert(date.size() - 1, "." + fraction);
    return "---\ncapsule: note\nversion: 1\nid: " + text::EncodeJson(kDefaultEntryId) + "\ntitle: " +
        text::EncodeJson(kDefaultEntryTitle) + "\nupdated_at: " + text::EncodeJson(date) + "\n---\n\n" +
        kDefaultEntryContent;
}
bool IsUntouchedDefault(const LocalDocument& local) {
    if (local.id != kDefaultEntryId) return false;
    const auto lines = text::Lines(local.data);
    if (lines.size() < 6) return false;
    // updated_at: "2026-09-01T00:00:00.000Z"
    const std::string_view shape = "updated_at: \"0000-00-00T00:00:00.000Z\"";
    const auto& date = lines[5];
    if (date.size() != shape.size()) return false;
    for (std::size_t i = 0; i < shape.size(); ++i)
        if (shape[i] == '0' ? date[i] < '0' || date[i] > '9' : date[i] != shape[i]) return false;
    const auto expected = text::Lines(DefaultDocument(0));
    auto mac = expected;
    mac[5] = date;
    auto linux_store = mac;
    linux_store.insert(linux_store.begin() + 6, "capsule_note_format: \"other\"");
    return lines == mac || lines == linux_store;
}

std::string CloudData(const LocalDocument& local, std::string_view asset, std::string_view project) {
    if (!IsMedia(local.type)) return local.data;
    auto lines = text::Lines(WithoutBom(local.data));
    const auto end = HeaderEnd(lines);
    if (!ValidAssetName(asset, local.type) || !end) throw Failure(Error::MalformedDocument, local.id + ".md");
    lines.resize(end);
    const auto asset_line = "sync_asset: " + text::EncodeJson(asset);
    bool has_asset = false, has_name = false;
    for (auto& line : lines) {
        const auto key = LineKey(line);
        if (key == "sync_asset") { line = asset_line; has_asset = true; }
        if (key == "sync_original_name") has_name = true;
    }
    if (!has_asset) lines.push_back(asset_line);
    if (!has_name)
        lines.push_back("sync_original_name: " + text::EncodeJson(text::Utf8(text::Path(local.content).filename())));
    lines.erase(std::remove_if(lines.begin(), lines.end(), [](const std::string& line) {
        const auto key = LineKey(line);
        return key == "sync_project" || key == kLinuxAsset;
    }), lines.end());
    if (!project.empty()) lines.push_back("sync_project: " + text::EncodeJson(project));
    lines.push_back("---");
    return text::Join(lines, "\n") + "\n\n![[../assets/" + std::string(asset) + "]]";
}
std::string LocalData(const CloudDocument& cloud, const std::string& materialized_path) {
    return text::Join(cloud.header_lines, "\n") + "\n\n" + materialized_path;
}
std::string WithLineage(std::string_view data, const std::vector<std::string>& lineage) {
    auto lines = text::Lines(WithoutBom(data));
    auto end = HeaderEnd(lines);
    if (!end) throw Failure(Error::MalformedDocument, "sync_lineage");
    for (auto index = end - 1; index > 0; --index)
        if (LineKey(lines[index]) == "sync_lineage") {
            lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(index));
            --end;
        }
    lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(end),
                 "sync_lineage: " + text::EncodeJson(text::Join(lineage, ",")));
    return text::Join(lines, "\n");
}
std::optional<std::string> Comparable(std::string_view data) {
    auto lines = text::Lines(WithoutBom(data));
    const auto end = HeaderEnd(lines);
    if (!end) return {};
    std::vector<std::string> kept;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (i > 0 && i < end) {
            const auto key = LineKey(lines[i]);
            if (key == "updated_at" || key == "sync_lineage") continue;
        }
        kept.push_back(std::move(lines[i]));
    }
    return text::Join(kept, "\n");
}

std::string AssetHash(std::string_view name) {
    const auto dot = name.find('.');
    if (dot != 64) return {};
    const auto hash = name.substr(0, dot);
    return std::all_of(hash.begin(), hash.end(), [](char ch) {
        return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
    }) ? std::string(hash) : std::string();
}
bool ValidAssetName(std::string_view name, Type type) {
    if (!PlainName(name) || AssetHash(name).empty()) return false;
    const auto extension = text::Lower(std::string(name.substr(name.rfind('.') + 1)));
    return type == Type::Image ? ImageExtension(extension) : type == Type::Pdf && extension == "pdf";
}
bool ValidProjectName(std::string_view name) {
    return PlainName(name) && !AssetHash(name).empty() && Ends(name, ".rimesproject");
}

namespace {
double Number(const nlohmann::json& value) {
    if (!value.is_number()) throw std::invalid_argument("number");
    return value.get<double>();
}
bool Finite(const nlohmann::json& value, std::size_t count) {
    if (!value.is_array() || value.size() < count) return false;
    for (std::size_t i = 0; i < count; ++i) if (!std::isfinite(Number(value[i]))) return false;
    return true;
}
bool Between(double value, double low, double high) { return std::isfinite(value) && value >= low && value <= high; }
bool WholeOrAbsent(const nlohmann::json& object, const char* key) {
    const auto found = object.find(key);
    return found == object.end() || found->is_null() || found->is_number_integer();
}
bool ProjectIsComplete(const nlohmann::json& archive) {
    static const std::set<std::string> tools = {"select", "crop", "arrow", "curve", "line", "rectangle",
        "filledRectangle", "ellipse", "text", "counter", "pen", "highlight", "spotlight", "blur", "pixelate", "redact"};
    const auto& document = archive.at("document");
    const auto& files = archive.at("files");
    const auto& size = document.at("size");
    const auto& layers = document.at("layers");
    const auto& annotations = document.at("annotations");
    const auto& background = document.at("background");
    if (archive.at("version") != 1 || document.at("version") != 1 || !files.is_object() || !Finite(size, 2) ||
        !layers.is_array() || layers.empty() || layers.size() > 32 || !annotations.is_array() ||
        annotations.size() > 5000 || !document.at("turns").is_number_integer() || !document.at("flip").is_boolean() ||
        !WholeOrAbsent(document, "outputWidth") || !background.at("enabled").is_boolean() ||
        !background.at("color").is_string() || !background.at("alignment").is_number_integer()) return false;
    const auto width = Number(size[0]), height = Number(size[1]);
    if (width <= 0 || height <= 0 || width > 32768 || height > 32768 || width * height > 128000000 ||
        !Between(Number(background.at("padding")), 0, 2000) || !Between(Number(background.at("corner")), 0, 1000) ||
        !Between(Number(background.at("shadow")), 0, 200)) return false;
    const auto material = [&](const nlohmann::json& value) {
        const auto name = value.get<std::string>();
        const auto found = files.find(name);
        return PlainName(name) && name.find("..") == name.npos && found != files.end();
    };
    for (const auto& layer : layers) {
        const auto& frame = layer.at("frame");
        if (!material(layer.at("file")) || !frame.is_array() || frame.size() < 2 || !Finite(frame[0], 2) ||
            !Finite(frame[1], 2)) return false;
    }
    if (const auto image = background.find("imageFile"); image != background.end() && !image->is_null() &&
        !material(*image)) return false;
    for (const auto& node : annotations) {
        const auto& points = node.at("points");
        if (!text::ParseUuid(node.at("id").get<std::string>()) || !tools.count(node.at("tool").get<std::string>()) ||
            !node.at("color").is_string() || !node.at("text").is_string() ||
            !Between(Number(node.at("width")), 0, 512) || !points.is_array() || points.size() > 100000) return false;
        for (const auto& point : points) if (!Finite(point, 2)) return false;
    }
    for (const auto& file : files)
        if (!text::Base64Decode(file.get_ref<const std::string&>())) return false;
    return true;
}
} // namespace
void ValidateProject(std::string_view bytes, std::string_view name) {
    bool complete = false;
    try {
        if (bytes.size() <= kMaximumAssetBytes)
            complete = ProjectIsComplete(nlohmann::json::parse(bytes.begin(), bytes.end()));
    } catch (const std::bad_alloc&) {
        throw;
    } catch (const std::exception&) {
    }
    if (!complete) throw Failure(Error::UnsafeItem, name);
}

bool IsArrivingName(const std::string& name) {
    // Nextcloud and ownCloud stand-ins; rclone, OneDrive, browser and
    // Syncthing (Windows) downloads. Other programs use dot files.
    const auto lower = text::Lower(name);
    for (const auto* suffix : {".nextcloud", ".owncloud", ".partial", ".part", ".tmp", ".download", ".crdownload"})
        if (Ends(lower, suffix)) return true;
    return Starts(lower, "~syncthing~");
}
CloudName ClassifyCloudName(const std::string& name, std::string_view extension) {
    const auto dotted = "." + std::string(extension);
    const auto lower = text::Lower(name);
    CloudName result;
    if (IsArrivingName(name)) {
        const auto start = Starts(lower, "~syncthing~") ? std::size_t{11} : std::size_t{0};
        const auto id = text::ParseUuid(std::string_view(name).substr(std::min(start, name.size()), 36));
        // <id>.md.… belongs to that record; a copy still arriving waits too.
        if (id) { result.kind = CloudName::Kind::Arriving; result.id = *id; }
        return result;
    }
    if (!Ends(lower, dotted)) return result;
    if (const auto id = text::ParseUuid(std::string_view(name).substr(0, name.size() - dotted.size()))) {
        result.kind = CloudName::Kind::Record;
        result.id = *id;
    } else if (const auto prefix = text::ParseUuid(std::string_view(name).substr(0, 36)); prefix && name.size() > 36) {
        result.kind = CloudName::Kind::ToolCopy;
        result.id = *prefix;
    }
    return result;
}
} // namespace rimes::capsule_sync
