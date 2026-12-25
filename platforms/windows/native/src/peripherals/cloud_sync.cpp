#include "cloud_sync.hpp"

#include <algorithm>
#include <map>

#include "../../../../../Shared/CapsuleSync/codec.hpp"
#include "../../../../../Shared/CapsuleSync/text.hpp"
#include "reference.hpp"

namespace rimes::windows::peripherals {
namespace sync = capsule_sync;
using workbench::Utf8;
using workbench::Wide;
namespace {
namespace fs = std::filesystem;
constexpr const char* kSyncedNotes[] = {"text", "markdown", "bullet"};

std::string LowerExtension(const fs::path& path) { return sync::text::Lower(Utf8(path.extension().wstring())); }
bool Picture(const std::string& extension) {
  static const std::set<std::string> known = {".png", ".jpg", ".jpeg", ".heic", ".webp", ".tif", ".tiff", ".gif", ".bmp"};
  return known.contains(extension);
}
std::string OneNewline(std::string text) {
  text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
  return text;
}
// The edit controls of Windows want both characters.
std::string TwoNewlines(const std::string& text) {
  std::string out;
  for (const char c : text) { if (c == '\n') out += '\r'; out += c; }
  return out;
}
std::string HashFile(CapsuleFiles& files, const fs::path& path) {
  return sync::text::Sha256(files.Read(path, sync::kMaximumAssetBytes, sync::Place::Media));
}

// What a record and a document of the Mac have in common.
struct Entry {
  sync::Type type = sync::Type::Note;
  std::string title, body;  // the text of a note, else the path of the file
  bool bullet = false;
  std::map<std::string, std::string> reference;
  bool operator==(const Entry&) const = default;
};
std::map<std::string, std::string> ReferenceOf(const Json& record) {
  std::map<std::string, std::string> out;
  if (!record.contains("reference")) return out;
  const auto fields = reference::Write(reference::Read(record));
  for (const auto& [key, value] : fields.items()) out[key] = value.get<std::string>();
  return out;
}
// Nothing for records that stay on this computer.
std::optional<Entry> FromRecord(const Store& store, const Json& record) {
  const auto module = record.value("module", ""), kind = record.value("kind", "");
  const bool notes = module == "notes";
  if (ClipboardHasFiles(record) || (!notes && module != "capture" && module != "resources")) return {};
  Entry entry;
  entry.title = record.value("title", "");
  if (notes && std::find(std::begin(kSyncedNotes), std::end(kSyncedNotes), kind) != std::end(kSyncedNotes)) {
    entry.body = OneNewline(record.value("body", ""));
    entry.bullet = kind == "bullet";
    if (entry.body.empty() || entry.body.find('\0') != std::string::npos) return {};
    return entry;
  }
  if (module == "capture" && record.value("temporaryCapture", false)) return {};
  const bool linked = module == "resources" && !record.contains("asset");
  if (!linked && record.value("asset", "").empty()) return {};
  const auto file = linked ? fs::path(Wide(record.value("body", ""))) : store.Asset(record);
  const auto extension = LowerExtension(file);
  if (!file.is_absolute()) return {};
  if (module != "resources" && kind == "image" && Picture(extension)) entry.type = sync::Type::Image;
  else if (module != "capture" && kind == "literature" && extension == ".pdf") entry.type = sync::Type::Pdf;
  else return {};
  entry.body = Utf8(file.wstring());
  entry.reference = ReferenceOf(record);
  return entry;
}
std::vector<std::string> HeaderLines(const std::string& data) {
  auto lines = sync::text::Lines(data);
  const auto end = lines.empty() ? lines.end() : std::find(lines.begin() + 1, lines.end(), "---");
  if (lines.empty() || end == lines.end()) return {};
  return {lines.begin() + 1, end};
}
sync::Header HeaderOf(const std::string& data) { return sync::ParseHeader(HeaderLines(data)).value_or(sync::Header{}); }
Entry FromDocument(const sync::LocalDocument& document) {
  Entry entry{document.type, document.title, sync::IsMedia(document.type) ? document.content : OneNewline(document.content), false, {}};
  const auto header = HeaderOf(document.data);
  entry.bullet = !sync::IsMedia(document.type) && header.Scalar("capsule_note_format") == std::optional<std::string>("bullet");
  if (sync::IsMedia(document.type)) {
    const auto take = [&](const std::string& key) {
      const auto value = header.Scalar("reference_" + key);
      if (value && !value->empty()) entry.reference[key] = *value;
    };
    take("type");
    for (const auto& field : reference::kFields) take(field.id);
  }
  return entry;
}
// Lines this version does not know are kept as they are.
std::string Compose(const Entry& entry, const std::string& id, std::uint64_t updated, const sync::LocalDocument* previous) {
  auto header = previous ? HeaderOf(previous->data) : sync::Header{};
  const auto remove = [&](const std::string& key) {
    std::erase_if(header.entries, [&](const auto& line) { return line.key == key; });
  };
  const auto raw = [&](const std::string& key, const std::string& value) {
    const auto line = key + ": " + value;
    for (auto& known : header.entries) if (known.key == key) { known.lines = {line}; return; }
    header.entries.push_back({key, {line}, {}});
  };
  const auto set = [&](const std::string& key, const std::string& value) { raw(key, sync::text::EncodeJson(value)); };
  raw("capsule", sync::TypeName(entry.type));
  raw("version", "1");
  set("id", id);
  set("title", entry.title);
  const auto milliseconds = static_cast<std::int64_t>(updated / 10000) - 11644473600000LL;
  auto date = sync::text::IsoSeconds(milliseconds);
  date.insert(date.size() - 1, "." + std::to_string(1000 + milliseconds % 1000).substr(1));
  set("updated_at", date);
  if (!sync::IsMedia(entry.type)) {
    const auto format = header.Scalar("capsule_note_format");
    const bool edited = previous && OneNewline(previous->content) != entry.body;
    if (entry.bullet) set("capsule_note_format", "bullet");
    // Plain text took the place of what the Mac had formatted.
    else if (!previous || format == std::optional<std::string>("bullet") || edited) set("capsule_note_format", "other");
    if (entry.bullet || edited)
      for (const auto* key : {"capsule_rich_version", "capsule_rich_hash", "capsule_rich_asset", "capsule_projection_hash"}) remove(key);
  } else {
    if (previous && previous->content != entry.body)
      for (const auto* key : {"sync_asset", "sync_original_name", "sync_project"}) remove(key);
    remove("reference_type");
    for (const auto& field : reference::kFields) remove(std::string("reference_") + field.id);
    const auto type = entry.reference.find("type");
    if (type != entry.reference.end()) set("reference_type", type->second);
    for (const auto& field : reference::kFields)
      if (const auto value = entry.reference.find(field.id); value != entry.reference.end()) set(std::string("reference_") + field.id, value->second);
  }
  std::vector<std::string> lines = {"---"};
  for (const auto& line : header.entries) lines.insert(lines.end(), line.lines.begin(), line.lines.end());
  lines.push_back("---");
  return sync::text::Join(lines, "\n") + "\n\n" + entry.body;
}

// The private copy, and which version of each record it stands for.
class Mirror {
 public:
  Mirror(Store& store, CapsuleFiles& files)
      : store_(store), files_(files), folder_(store.Root() / L"cloud-sync"), library_(folder_ / L"library"), entries_(library_ / L"entries") {
    hooks_.sha256 = sync::text::Sha256;
    hooks_.characters = sync::text::Characters;
    files_.EnsureDirectory(entries_, sync::Place::Library);
    // Without this the engine writes the Mac's first note into the library.
    if (files_.Inspect(library_ / L"content-seed-v1").kind == sync::ItemKind::Missing) files_.Write(library_ / L"content-seed-v1", "seeded\n", true);
    const auto links = folder_ / L"links.json";
    // Another copy than the one the links were written for: nothing that is
    // missing in it was deleted.
    if (files_.Inspect(library_ / L"content-library-v1.json").kind == sync::ItemKind::Missing) {
      files_.Write(library_ / L"content-library-v1.json",
          sync::text::PrettyJson({{"version", 1}, {"libraryID", sync::text::Upper(sync::text::RandomUuid())}}), true);
      return;
    }
    if (files_.Inspect(links).kind == sync::ItemKind::Missing) return;
    const auto saved = Json::parse(files_.Read(links, sync::kMaximumStateBytes, sync::Place::Library), nullptr, false);
    if (!saved.is_object() || saved.value("version", 0) != 1) return;
    for (const auto& [id, link] : saved.at("entries").items())
      links_[id] = {link.at("record").get<std::uint64_t>(), link.at("document").get<std::string>()};
  }
  fs::path Library() const { return library_; }
  bool Changed() const { return changed_; }
  int Skipped() const { return static_cast<int>(skipped_.size()); }

  // Records changed here go into the copy.
  void Export() {
    std::set<std::string> unreadable, present;
    const auto records = store_.Everything(&unreadable);
    for (const auto& record : records) {
      const auto id = record.at("id").get<std::string>();
      present.insert(id);
      const auto revision = record.at("revision").get<std::uint64_t>();
      const auto link = links_.find(id);
      if (link != links_.end() && link->second.record == revision) continue;
      // Older than what was passed on: someone put an old folder back. It must
      // not replace the newer text; the next step keeps both.
      if (link != links_.end() && revision < link->second.record) { links_.erase(link); continue; }
      std::optional<Entry> entry;
      try { entry = FromRecord(store_, record); } catch (const std::exception&) {}
      if (!entry) continue;
      const auto current = Document(id);
      if (current.exists && (!current.document || link == links_.end() || link->second.document != current.document->revision)) {
        skipped_.insert(id);  // something arrived that could not be taken in yet
        continue;
      }
      const auto data = Compose(*entry, id, record.at("updated").get<std::uint64_t>(), current.document ? &*current.document : nullptr);
      if (!current.document || sync::Comparable(data) != sync::Comparable(current.document->data)) {
        files_.Write(Path(id), data, !current.exists);
        links_[id] = {revision, sync::text::Sha256(data)};
      } else links_[id].record = revision;
    }
    // Only what someone deleted is deleted everywhere. A record that is missing
    // without a word was lost with its folder, or an older folder was put back:
    // its link goes, and the next step brings it back.
    for (auto link = links_.begin(); link != links_.end();) {
      if (present.contains(link->first) || unreadable.contains(link->first)) { ++link; continue; }
      if (fs::exists(DeletedMark(store_.Root(), link->first)) && files_.Inspect(Path(link->first)).kind == sync::ItemKind::File)
        files_.Remove(Path(link->first));
      link = links_.erase(link);
    }
    Save();
    std::error_code ignored;
    for (const auto& mark : fs::directory_iterator(DeletedMark(store_.Root(), {}), ignored)) {
      const auto id = Utf8(mark.path().filename().wstring());
      if (!links_.contains(id) && !present.contains(id)) fs::remove(mark.path(), ignored);
    }
  }
  // What the engine wrote into the copy goes into the records.
  void Import() {
    std::set<std::string> present, used;
    for (const auto& name : files_.List(entries_)) {
      const auto file = entries_ / Wide(name);
      const auto id = sync::text::ParseUuid(Utf8(file.stem().wstring()));
      if (!id || name[0] == '.' || LowerExtension(file) != ".md") continue;
      present.insert(*id);
      skipped_.erase(*id);
      const auto current = Document(*id);
      if (!current.document) { if (current.exists && !current.local_only) skipped_.insert(*id); continue; }
      const auto link = links_.find(*id);
      auto path = current.document->content;
      if (link == links_.end() || link->second.document != current.document->revision) {
        try {
          path = Take(*current.document);
        } catch (const sync::Failure& failure) {
          if (failure.code != sync::Error::UnsafeItem) throw;
          skipped_.insert(*id);  // its file is gone
        } catch (const std::exception&) {
          skipped_.insert(*id);  // too long for a record of Windows, for example
        }
      }
      if (sync::IsMedia(current.document->type)) {
        used.insert(path);
        if (Gone(Wide(path))) lost_.insert(*id);
      }
    }
    for (auto link = links_.begin(); link != links_.end();) {
      if (present.contains(link->first)) { ++link; continue; }
      try {
        Deleted(link->first, link->second.record);
      } catch (const std::exception&) {
        skipped_.insert(link->first);  // damaged or in use: it stays, and must not stop the others
        ++link;
        continue;
      }
      link = links_.erase(link);
    }
    Save();
    // Files the records have taken over are not needed twice.
    const auto assets = library_ / L"assets";
    if (files_.Inspect(assets).kind != sync::ItemKind::Directory) return;
    for (const auto& name : files_.List(assets)) {
      auto media = Utf8((assets / Wide(name)).wstring());
      constexpr std::string_view project = ".rimesproject";
      if (media.ends_with(project)) media.resize(media.size() - project.size());
      const auto file = assets / Wide(name);
      if (!used.contains(media) && files_.Inspect(file).kind == sync::ItemKind::File) files_.Remove(file);
    }
  }

  // The engine only fetches files into the private copy. A document whose own
  // file is gone gets the words of the cloud and a place there; the second of
  // two passes then brings the file. True when that is needed.
  bool Restore(const fs::path& cloud_entries) {
    bool again = false;
    for (const auto& id : lost_) {
      try {
        const auto document = Document(id).document;
        if (!document || !sync::IsMedia(document->type)) continue;
        const auto source = fs::path(Wide(document->content));
        if (!Own(source) || !Gone(source)) continue;
        if (const auto record = Record(id)) {
          // Someone's own file elsewhere may be on a disk that is not there now.
          const auto mine = FromRecord(store_, *record);
          const auto link = links_.find(id);
          if (!mine || mine->body != document->content || source.parent_path() != store_.Root() / L"assets" || link == links_.end() ||
              link->second.record != record->at("revision").get<std::uint64_t>() || link->second.document != document->revision) continue;
        }
        const auto file = cloud_entries / Wide(id + ".md");
        if (files_.Inspect(file).kind != sync::ItemKind::File || files_.IsPlaceholder(file)) continue;
        const auto cloud = sync::ParseCloudDocument(files_.Read(file, sync::kMaximumDocumentBytes, sync::Place::Cloud), file, hooks_);
        if (cloud.type != document->type || cloud.asset.empty()) continue;
        files_.Write(Path(id), sync::LocalData(cloud, Utf8((library_ / L"assets" / Wide(cloud.asset)).wstring())), false);
        again = true;
      } catch (const std::exception&) {
        skipped_.insert(id);  // unreadable here or there: the others go on
      }
    }
    lost_.clear();
    return again;
  }

 private:
  struct Link { std::uint64_t record = 0; std::string document; };
  struct Current { bool exists = false, local_only = false; std::optional<sync::LocalDocument> document; };
  fs::path Path(const std::string& id) const { return entries_ / Wide(id + ".md"); }
  Current Document(const std::string& id) {
    Current result;
    if (files_.Inspect(Path(id)).kind == sync::ItemKind::Missing) return result;
    result.exists = true;
    sync::LocalDocument document;
    std::string data;
    try { data = files_.Read(Path(id), sync::kMaximumDocumentBytes, sync::Place::Library); }
    catch (const sync::Failure& failure) {
      if (failure.code != sync::Error::UnsafeItem) throw;
      return result;  // empty or too large: it is there, and counted
    }
    const auto status = sync::ParseLocalDocument(std::move(data), Path(id), hooks_, &document);
    result.local_only = status == sync::LocalStatus::LocalOnly;
    if (status == sync::LocalStatus::Ok) result.document = std::move(document);
    return result;
  }
  std::optional<Json> Record(const std::string& id) const {
    if (!fs::exists(store_.Root() / L"records" / Wide(id + ".json"))) return {};
    return store_.Get(id);
  }
  // Returns the path the document names afterwards.
  std::string Take(const sync::LocalDocument& document) {
    auto entry = FromDocument(document);
    const auto existing = Record(document.id);
    const auto link = links_.find(document.id);
    const auto mine = existing ? FromRecord(store_, *existing) : std::nullopt;
    if (existing && !mine) return document.content;  // the record became something that stays here
    const bool media = sync::IsMedia(entry.type);
    // The same bytes need no second file.
    if (media && mine && mine->type == entry.type && mine->body != entry.body) {
      const auto own = files_.Inspect(Wide(mine->body));
      if (own.kind == sync::ItemKind::File && own.size && HashFile(files_, Wide(mine->body)) == HashFile(files_, Wide(entry.body))) entry.body = mine->body;
    }
    const auto revision = existing ? existing->at("revision").get<std::uint64_t>() : 0;
    if (mine && (link == links_.end() || link->second.record != revision)) {
      if (*mine == entry) return Linked(document, entry.body, revision);
      // Changed here during the pass, or before this copy existed: both stay.
      auto other = entry;
      other.title += "（另一台设备）";
      (void)Write(other, {}, std::nullopt);
      links_[document.id] = {0, document.revision};
      return document.content;
    }
    const auto saved = Write(entry, document.id, existing);
    return Linked(document, media ? FromRecord(store_, saved).value_or(entry).body : entry.body, saved.at("revision").get<std::uint64_t>());
  }
  std::string Linked(const sync::LocalDocument& document, const std::string& path, std::uint64_t revision) {
    auto data = document.data;
    if (sync::IsMedia(document.type) && path != document.content) {
      auto lines = HeaderLines(document.data);
      lines.insert(lines.begin(), "---");
      lines.push_back("---");
      data = sync::text::Join(lines, "\n") + "\n\n" + path;
      files_.Write(Path(document.id), data, false);
    }
    links_[document.id] = {revision, sync::text::Sha256(data)};
    return path;
  }
  Json Write(Entry entry, const std::string& id, const std::optional<Json>& existing) {
    auto record = existing.value_or(Json::object());
    const bool media = sync::IsMedia(entry.type);
    if (!existing) {
      if (!id.empty()) record["id"] = id;
      record["module"] = entry.type == sync::Type::Note ? "notes" : entry.type == sync::Type::Image ? "capture" : "resources";
    }
    record["title"] = entry.title;
    std::vector<fs::path> added;
    if (!media) {
      const auto kind = record.value("kind", "");
      record["kind"] = entry.bullet ? "bullet" : kind == "markdown" ? "markdown" : "text";
      if (OneNewline(record.value("body", "")) != entry.body) record["body"] = TwoNewlines(entry.body);
    } else {
      record["kind"] = entry.type == sync::Type::Image ? "image" : "literature";
      const auto source = fs::path(Wide(entry.body));
      if (!Own(source)) {
        const auto name = NewId() + LowerExtension(source);
        const auto target = store_.Root() / L"assets" / Wide(name);
        files_.Write(target, files_.Read(source, sync::kMaximumAssetBytes, sync::Place::Media), true);
        added.push_back(target);
        // Its marks belong to the picture before; the editor would open that one.
        record.erase("captureDocument");
        auto project = source, beside = target;
        project += L".rimesproject"; beside += L".rimesproject";
        record.erase("project");
        if (files_.Inspect(project).kind == sync::ItemKind::File) {
          files_.Write(beside, files_.Read(project, sync::kMaximumAssetBytes, sync::Place::Media), true);
          added.push_back(beside);
          record["project"] = name + ".rimesproject";  // cleaning up keeps what a record names
        }
        if (record.at("module") == "resources" && !record.contains("asset")) record["body"] = Utf8(target.wstring());
        else record["asset"] = name;
      } else if (!existing) {
        // The file never left: a record that got lost, or a second one for the same picture.
        if (files_.Inspect(source).kind != sync::ItemKind::File) throw sync::Failure(sync::Error::UnsafeItem, "附件不在了");
        const auto name = Utf8(source.filename().wstring());
        if (record.at("module") == "resources") record["body"] = entry.body;
        else if (source.parent_path() == store_.Root() / L"assets") {
          record["asset"] = name;
          if (files_.Inspect(Wide(entry.body + ".rimesproject")).kind == sync::ItemKind::File) record["project"] = name + ".rimesproject";
        } else throw sync::Failure(sync::Error::UnsafeItem, "附件不在胶囊里");
      }
      if (entry.reference.empty()) record.erase("reference");
      else record["reference"] = entry.reference;
    }
    try {
      if (!existing && !id.empty()) fs::remove(DeletedMark(store_.Root(), id));
      auto saved = store_.Save(record, existing ? existing->at("revision").get<std::uint64_t>() : 0);
      changed_ = true;
      return saved;
    } catch (...) {
      std::error_code ignored;
      for (const auto& file : added) fs::remove(file, ignored);
      throw;
    }
  }
  bool Gone(const fs::path& file) const {
    try { return files_.Inspect(file).kind == sync::ItemKind::Missing; } catch (const std::exception&) { return false; }
  }
  bool Own(const fs::path& file) const { return file.parent_path() != library_ / L"assets"; }
  void Deleted(const std::string& id, std::uint64_t revision) {
    const auto record = Record(id);
    if (!record) return;
    const auto current = record->at("revision").get<std::uint64_t>();
    if (current != revision) {
      // Edited while another computer deleted it. The number is used up, the
      // text goes on as a new note.
      auto copy = *record;
      copy.erase("id");
      copy = store_.Save(copy);
      try { store_.Erase(id, current); }
      catch (...) { store_.Erase(copy.at("id"), copy.at("revision")); throw; }  // or every pass would add one
    } else store_.Erase(id, current);
    changed_ = true;
  }
  void Save() {
    Json entries = Json::object();
    for (const auto& [id, link] : links_) entries[id] = {{"record", link.record}, {"document", link.document}};
    files_.Write(folder_ / L"links.json", Json{{"version", 1}, {"entries", std::move(entries)}}.dump(), false);
  }

  Store& store_;
  CapsuleFiles& files_;
  fs::path folder_, library_, entries_;
  sync::Hooks hooks_;
  std::map<std::string, Link> links_;
  bool changed_ = false;
  std::set<std::string> lost_;     // their file is not where the document says
  std::set<std::string> skipped_;  // a pass looks twice, each note counts once
};
fs::path KnownFolder(const wchar_t* variable) {
  wchar_t path[32768]{};
  const auto size = GetEnvironmentVariableW(variable, path, 32768);
  return size && size < 32768 ? fs::path(path) : fs::path{};
}
}  // namespace

CloudSync::CloudSync(fs::path store_root, bool automatic) : root_(fs::absolute(std::move(store_root)).lexically_normal()), store_(root_), wake_(CreateEventW(nullptr, FALSE, FALSE, nullptr)), automatic_(automatic) {
  try {
    const auto path = root_ / L"cloud-sync" / L"folder.json";
    if (files_.Inspect(path).kind == sync::ItemKind::Missing) return;
    const auto saved = Json::parse(files_.Read(path, sync::kMaximumMarkerBytes, sync::Place::Library));
    if (saved.at("version") != 1) throw std::runtime_error("version");
    configuration_ = Configuration{Wide(saved.at("folder").get<std::string>()), saved.at("library").get<std::string>()};
    Report(State::Phase::kWaiting, "等待同步");
    Start();
  } catch (const std::exception&) {
    Report(State::Phase::kFailed, "同步设置无法读取，请重新选择文件夹。");
  }
}
CloudSync::~CloudSync() {
  stop_ = true;
  if (wake_) SetEvent(wake_);
  if (worker_.joinable()) {
    // A file that is still being downloaded must not keep the program open.
    const auto thread = reinterpret_cast<HANDLE>(worker_.native_handle());
    for (int i = 0; WaitForSingleObject(thread, i ? 100U : 2000U) == WAIT_TIMEOUT; ++i) CancelSynchronousIo(thread);
    worker_.join();
  }
  if (wake_) CloseHandle(wake_);
}
CloudSync::State CloudSync::Current() const {
  std::lock_guard lock(mutex_);
  auto state = state_;
  if (configuration_) state.folder = Utf8(configuration_->folder.filename().wstring());
  return state;
}
std::optional<CloudSync::Configuration> CloudSync::Configured() const {
  std::lock_guard lock(mutex_);
  return configuration_;
}
void CloudSync::Report(State::Phase phase, std::string message) {
  std::lock_guard lock(mutex_);
  state_.phase = phase;
  state_.message = std::move(message);
}
void CloudSync::Choose(const fs::path& folder, bool allow) {
  sync::RootRules rules;
  rules.local_root = root_;
  rules.home = KnownFolder(L"USERPROFILE");
  rules.allow_ordinary_folder = allow;
  // The top folders of the cloud programs themselves hold other files.
  for (const auto* name : {L"OneDrive", L"OneDriveConsumer", L"OneDriveCommercial"}) rules.forbidden.push_back(KnownFolder(name));
  for (const auto* name : {L"Desktop", L"Documents", L"Downloads"})
    if (const auto one = KnownFolder(L"OneDrive"); !one.empty()) rules.forbidden.push_back(one / name);
  Configuration chosen;
  chosen.folder = sync::ValidateRoot(folder, rules, files_);
  chosen.library = sync::Engine::PrepareLibrary(chosen.folder, files_);
  files_.EnsureDirectory(root_ / L"cloud-sync", sync::Place::Library);
  files_.Write(root_ / L"cloud-sync" / L"folder.json",
      Json{{"version", 1}, {"folder", Utf8(chosen.folder.wstring())}, {"library", chosen.library}}.dump(2), false);
  {
    std::lock_guard lock(mutex_);
    configuration_ = std::move(chosen);
  }
  Report(State::Phase::kWaiting, "等待同步");
  now_ = true;
  Start();
  SetEvent(wake_);
}
void CloudSync::Disable() {
  const auto path = root_ / L"cloud-sync" / L"folder.json";
  if (files_.Inspect(path).kind != sync::ItemKind::Missing) files_.Remove(path);
  {
    std::lock_guard lock(mutex_);
    configuration_.reset();
  }
  Report(State::Phase::kOff, "");
  SetEvent(wake_);
}
void CloudSync::SyncNow() {
  now_ = true;
  SetEvent(wake_);
}
sync::Result CloudSync::Pass() {
  std::lock_guard one(pass_);
  const auto configuration = Configured();
  if (!configuration) throw std::runtime_error("云端同步未设置");
  Mirror mirror(store_, files_);
  const auto finish = [&] { if (mirror.Changed()) changed_ = true; };
  sync::Result result;
  try {
    mirror.Import();  // what an interrupted pass left
    mirror.Export();
    const bool again = mirror.Restore(configuration->folder / L"v1" / L"entries");
    sync::Engine engine({mirror.Library(), configuration->folder,
        sync::StatePath(root_ / L"cloud-sync" / L"state", configuration->library), configuration->library}, files_);
    try {
      result = engine.Synchronize();
      if (again) {
        auto second = engine.Synchronize();
        second.uploaded += result.uploaded;
        second.downloaded += result.downloaded;
        second.deleted += result.deleted;
        result = std::move(second);
      }
    }
    catch (...) { mirror.Import(); throw; }
    mirror.Import();
  } catch (...) { finish(); throw; }
  finish();
  result.skipped = (std::max)(result.skipped, mirror.Skipped());
  return result;
}
void CloudSync::Start() {
  if (automatic_ && !worker_.joinable()) worker_ = std::thread([this] { Run(); });
}
void CloudSync::Run() {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
  struct Watch {
    HANDLE handle = INVALID_HANDLE_VALUE;
    fs::path folder;
    void Open(const fs::path& path) {
      if (handle != INVALID_HANDLE_VALUE && folder == path) return;
      Close();
      folder = path;
      handle = FindFirstChangeNotificationW(path.c_str(), TRUE,
          FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE);
    }
    void Close() { if (handle != INVALID_HANDLE_VALUE) FindCloseChangeNotification(handle); handle = INVALID_HANDLE_VALUE; }
    ~Watch() { Close(); }
  } records, cloud;
  // The Mac's rhythm: 20 s after the start, then every minute, and shortly
  // after a change on either side.
  auto due = GetTickCount64() + 20000;
  int conflicts = 0;
  while (!stop_) {
    const auto configuration = Configured();
    if (!configuration) {
      records.Close(); cloud.Close();
      WaitForSingleObject(wake_, INFINITE);
      due = GetTickCount64();
      continue;
    }
    if (now_.exchange(false)) due = 0;
    records.Open(root_ / L"records");
    cloud.Open(configuration->folder);
    const auto now = GetTickCount64();
    if (now >= due) {
      Report(State::Phase::kSyncing, "正在同步…");
      auto next = 60000ULL;
      State::Phase phase = State::Phase::kDone;
      std::string message;
      try {
        message = sync::CompletionMessage(Pass());
        conflicts = 0;
      } catch (const sync::Failure& failure) {
        phase = failure.code == sync::Error::Unavailable ? State::Phase::kUnavailable : State::Phase::kFailed;
        message = failure.what();
        // A file changed under our hands: that is ordinary, look again.
        if (failure.code == sync::Error::Conflict && ++conflicts <= 5) { next = 1000; phase = State::Phase::kWaiting; message = "等待同步"; }
      } catch (const std::exception& error) {
        phase = State::Phase::kFailed;
        message = error.what();
      }
      if (Configured()) Report(phase, message);
      due = GetTickCount64() + next;
      continue;
    }
    HANDLE handles[3] = {wake_};
    Watch* watches[3] = {};
    DWORD count = 1;
    for (auto* watch : {&records, &cloud})
      if (watch->handle != INVALID_HANDLE_VALUE) { watches[count] = watch; handles[count++] = watch->handle; }
    const auto signal = WaitForMultipleObjects(count, handles, FALSE, static_cast<DWORD>((std::min)(due - now, 60000ULL)));
    if (signal > WAIT_OBJECT_0 && signal < WAIT_OBJECT_0 + count) {
      auto* watch = watches[signal - WAIT_OBJECT_0];
      due = (std::min)(due, GetTickCount64() + (watch == &records ? 500ULL : 750ULL));
      // The folder went away with its drive: open it again next time.
      if (!FindNextChangeNotification(watch->handle)) watch->Close();
    }
  }
}
}  // namespace rimes::windows::peripherals
