// Copyright 2026 scholay
// SPDX-License-Identifier: Apache-2.0
#include "library.hpp"
#include "text.hpp"

namespace rimes::capsule_sync {
Library::Library(fs::path root, Files& files, const Hooks& hooks)
    : root_(root.lexically_normal()), entries_(root_ / "entries"), conflicts_(root_ / "conflicts"), files_(files),
      hooks_(hooks) {}

fs::path Library::Entry(const std::string& id) const { return entries_ / (id + ".md"); }

std::unique_ptr<Files::Guard> Library::Prepare() {
    files_.EnsureDirectory(root_, Place::Library);
    auto guard = files_.Lock(root_ / ".lock");
    files_.EnsureDirectory(entries_, Place::Library);
    files_.EnsureDirectory(conflicts_, Place::Library);
    return guard;
}

std::string Library::LibraryId() {
    const auto path = root_ / "content-library-v1.json";
    if (files_.Inspect(path).kind != ItemKind::Missing) {
        const auto marker = nlohmann::json::parse(files_.Read(path, kMaximumMarkerBytes, Place::Library), nullptr, false);
        if (marker.is_object()) {
            const auto id = marker.find("libraryID"), version = marker.find("version");
            if (id != marker.end() && id->is_string() && version != marker.end() && *version == 1)
                if (const auto uuid = text::ParseUuid(id->get<std::string>())) return *uuid;
        }
        throw Failure(Error::FileOperation, "本机 Capsule 库标识损坏");
    }
    const auto id = hooks_.new_uuid();
    files_.Write(path, text::PrettyJson({{"version", 1}, {"libraryID", text::Upper(id)}}), true);
    return id;
}

Library::Snapshot Library::Load() {
    const auto guard = Prepare();
    Snapshot result;
    const auto names = files_.List(entries_);
    if (names.size() > kMaximumRecords) throw Failure(Error::UnsafeItem, text::Utf8(entries_));
    bool has_default = false;
    for (const auto& name : names) {
        const auto path = entries_ / text::Path(name);
        if (name.empty() || name[0] == '.' || text::Extension(path) != "md") continue;
        const auto id = text::ParseUuid(text::Utf8(path.stem()));
        if (!id) continue;
        LocalDocument document;
        std::string data;
        try {
            data = files_.Read(path, kMaximumDocumentBytes, Place::Library);
        } catch (const Failure& failure) {
            // Empty, too large, linked twice, no permission: it is there.
            if (failure.code == Error::Conflict || files_.Inspect(path).kind == ItemKind::Missing)
                throw Failure(Error::Conflict, name);
            result.unreadable.insert(*id);
            continue;
        }
        switch (ParseLocalDocument(std::move(data), path, hooks_, &document)) {
        case LocalStatus::Ok:
            has_default = has_default || document.title == kDefaultEntryTitle;
            result.documents[*id] = std::move(document);
            break;
        case LocalStatus::LocalOnly: result.local_only.insert(*id); break;
        case LocalStatus::Unreadable: result.unreadable.insert(*id); break;
        }
    }
    // The preset is written once per library; its marker survives deletion.
    const auto seed = root_ / "content-seed-v1";
    if (files_.Inspect(seed).kind == ItemKind::Missing) {
        if (!has_default && files_.Inspect(Entry(kDefaultEntryId)).kind == ItemKind::Missing) {
            const auto data = DefaultDocument(hooks_.now_ms());
            files_.Write(Entry(kDefaultEntryId), data, true);
            LocalDocument document;
            if (ParseLocalDocument(data, Entry(kDefaultEntryId), hooks_, &document) == LocalStatus::Ok)
                result.documents[document.id] = document;
        }
        files_.Write(seed, "seeded\n", true);
    }
    result.library_id = LibraryId();
    return result;
}

void Library::Expect(const std::string& id, const std::string& revision) {
    const auto path = Entry(id);
    const bool exists = files_.Inspect(path).kind != ItemKind::Missing;
    if (exists ? revision.empty() || hooks_.sha256(files_.Read(path, kMaximumDocumentBytes, Place::Library)) != revision
               : !revision.empty())
        throw Failure(Error::Conflict, id + ".md");
}

LocalDocument Library::Apply(const std::string& data, const std::string& id, const std::string& expected_revision) {
    const auto guard = Prepare();
    Expect(id, expected_revision);
    if (expected_revision.empty() && files_.List(entries_).size() >= kMaximumRecords)
        throw Failure(Error::FileOperation, "记录数量超过上限");
    LocalDocument document;
    if (ParseLocalDocument(data, Entry(id), hooks_, &document) != LocalStatus::Ok || document.id != id)
        throw Failure(Error::MalformedDocument, id + ".md");
    if (IsMedia(document.type) && files_.Inspect(text::Path(document.content)).kind != ItemKind::File)
        throw Failure(Error::UnsafeItem, document.content);
    files_.Write(Entry(id), data, expected_revision.empty());
    return document;
}

void Library::Remove(const std::string& id, const std::string& expected_revision) {
    const auto guard = Prepare();
    Expect(id, expected_revision);
    files_.Remove(Entry(id));
}

void Library::Archive(const std::string& data, const std::string& id, const std::string& file_name) {
    const auto guard = Prepare();
    const auto directory = conflicts_ / id;
    files_.EnsureDirectory(directory, Place::Library);
    if (files_.List(directory).size() >= 10000) throw Failure(Error::UnsafeItem, text::Utf8(directory));
    files_.Write(directory / text::Path(file_name), data, true);
}
} // namespace rimes::capsule_sync
