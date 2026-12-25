#include "cloud_sync.hpp"

#include <Windows.h>

#include <fstream>
#include <iostream>

#include "../../../../../Shared/CapsuleSync/text.hpp"

namespace p = rimes::windows::peripherals;
namespace sync = rimes::capsule_sync;
namespace fs = std::filesystem;
using p::Json;
using rimes::windows::workbench::Utf8;
using rimes::windows::workbench::Wide;
namespace {
void Require(bool ok, const std::string& message) { if (!ok) throw std::runtime_error(message); }
template <class Action>
void Refuses(sync::Error code, Action action, const std::string& message) {
  try { action(); }
  catch (const sync::Failure& failure) { Require(failure.code == code, message + ": " + failure.what()); return; }
  throw std::runtime_error(message + ": nothing was refused");
}
std::string Slurp(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}
void Put(const fs::path& path, const std::string& bytes) {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary | std::ios::trunc) << bytes;
}
std::map<std::wstring, std::string> Tree(const fs::path& root) {
  std::map<std::wstring, std::string> result;
  for (const auto& file : fs::recursive_directory_iterator(root))
    if (file.is_regular_file()) result[fs::relative(file.path(), root).wstring()] = Slurp(file.path());
  return result;
}
std::string Counts(const sync::Result& r) {
  return Json{r.uploaded, r.downloaded, r.deleted, r.conflicts, r.deferred, r.skipped}.dump();
}
struct Folder {
  fs::path path = fs::temp_directory_path() / Wide("xsime-cloud-" + p::NewId());
  Folder() { fs::create_directories(path); path = fs::canonical(path); }
  ~Folder() { std::error_code ignored; fs::remove_all(path, ignored); }
};
struct Computer {
  p::Store store;
  p::CloudSync cloud;
  explicit Computer(const fs::path& root, bool automatic = true) : store(root), cloud(root, automatic) {}
  sync::Result Pass() { return cloud.Pass(); }
  Json Get(const std::string& id) { return store.Get(id); }
  bool Has(const std::string& id) { return fs::exists(store.Root() / L"records" / Wide(id + ".json")); }
  std::size_t Count() { return store.Everything(nullptr).size(); }
  void Join(const fs::path& folder) {
    sync::RootRules rules; rules.local_root = store.Root(); rules.allow_ordinary_folder = true;
    p::CapsuleFiles files;
    const auto root = sync::ValidateRoot(folder, rules, files);
    const auto library = sync::Engine::PrepareLibrary(root, files);
    Put(store.Root() / L"cloud-sync" / L"folder.json", Json{{"version", 1}, {"folder", Utf8(root.wstring())}, {"library", library}}.dump());
  }
};
std::unique_ptr<Computer> Joined(const fs::path& root, const fs::path& folder) {
  { Computer first(root, false); first.Join(folder); }
  return std::make_unique<Computer>(root, false);
}

void Files() {
  Folder folder; p::CapsuleFiles files;
  const auto root = folder.path;
  Require(files.Inspect(root / L"无").kind == sync::ItemKind::Missing && files.Inspect(root).kind == sync::ItemKind::Directory, "kinds");
  {
    // Half a character, as some old programs leave it in a name.
    Folder odd;
    Put(odd.path / L"好.md", "x");
    const std::wstring broken = {L'a', wchar_t{0xd800}, L'.', L'm', L'd'};
    const auto handle = CreateFileW((odd.path / broken).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
    Require(handle != INVALID_HANDLE_VALUE, "a broken name");
    CloseHandle(handle);
    auto names = files.List(odd.path);
    std::sort(names.begin(), names.end());
    Require(names == std::vector<std::string>{"a\xEF\xBF\xBD.md", "好.md"}, "a broken name is marked, the others are listed");
  }
  files.Write(root / L"笔记.md", "一", true);
  const auto first = files.Inspect(root / L"笔记.md");
  Refuses(sync::Error::Conflict, [&] { files.Write(root / L"笔记.md", "二", true); }, "create only");
  files.Write(root / L"笔记.md", "三三", false);
  Require(files.Read(root / L"笔记.md", 100, sync::Place::Cloud) == "三三" && files.Inspect(root / L"笔记.md").fingerprint != first.fingerprint, "replaced");
  Refuses(sync::Error::UnsafeItem, [&] { files.Read(root / L"笔记.md", 2, sync::Place::Cloud); }, "too large");
  Put(root / L"desktop.ini", "x"); SetFileAttributesW((root / L"desktop.ini").c_str(), FILE_ATTRIBUTE_HIDDEN);
  Require(files.List(root) == std::vector<std::string>{"笔记.md"}, "hidden and unfinished files are not listed");
  Require(CreateHardLinkW((root / L"b.md").c_str(), (root / L"笔记.md").c_str(), nullptr) != FALSE, "hard link");
  Refuses(sync::Error::UnsafeItem, [&] { files.Read(root / L"b.md", 100, sync::Place::Cloud); }, "hard link in the cloud");
  Require(files.Read(root / L"b.md", 100, sync::Place::Media) == "三三", "hard link of one's own picture");
  files.Remove(root / L"b.md");
  {
    const auto held = CreateFileW((root / L"笔记.md").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    Refuses(sync::Error::Conflict, [&] { files.Read(root / L"笔记.md", 100, sync::Place::Cloud); }, "a file in use is tried again");
    CloseHandle(held);
  }
  // Deeper than the 260 characters old programs are limited to.
  auto deep = root;
  for (int i = 0; i < 8; ++i) deep /= std::wstring(40, L'深');
  files.EnsureDirectory(deep, sync::Place::Cloud);
  files.Write(deep / L"a.md", "远", true);
  Require(files.Read(deep / L"a.md", 100, sync::Place::Cloud) == "远" && files.List(deep).size() == 1, "long paths");
  std::atomic<bool> entered{false};
  auto guard = files.Lock(root / L".lock");
  std::thread other([&] { p::CapsuleFiles second; const auto held = second.Lock(root / L".lock"); entered = true; });
  Sleep(200);
  const bool waited = !entered;
  guard.reset(); other.join();
  Require(waited && entered, "the lock keeps a second one waiting");
  Require(files.Writable(root) && !files.Writable(root / L"missing") && !files.IsPlaceholder(root / L"笔记.md") && !files.IsCloudFolder(root), "folder facts");
  // A junction needs no special rights and leads out of the folder.
  fs::create_directories(root / L"target");
  Put(root / L"target" / L"x.md", "x");
  const auto command = L"cmd.exe /d /c mklink /J \"" + (root / L"link").wstring() + L"\" \"" + (root / L"target").wstring() + L"\" >nul";
  Require(_wsystem(command.c_str()) == 0, "junction");
  Require(files.Inspect(root / L"link").kind == sync::ItemKind::Link, "a junction is a link");
  Refuses(sync::Error::UnsafeItem, [&] { files.List(root / L"link"); }, "a link is not followed");
  RemoveDirectoryW((root / L"link").c_str());
}

void TwoComputers() {
  Folder folder;
  const auto shared = folder.path / L"网盘" / L"犀术"; fs::create_directories(shared);
  auto a = Joined(folder.path / L"a", shared), b = Joined(folder.path / L"b", shared);
  const auto text = a->store.Save({{"module", "notes"}, {"kind", "text"}, {"title", "日程 \"一\""}, {"body", "第一行\r\n第二行"}});
  const auto list = a->store.Save({{"module", "notes"}, {"kind", "bullet"}, {"title", "清单"}, {"body", "- [ ] 一\r\n- [x] 二"}});
  const auto markdown = a->store.Save({{"module", "notes"}, {"kind", "markdown"}, {"title", "标记"}, {"body", "# 题"}});
  const auto picture = a->store.ImportData(p::Module::Capture, "图", ".png", "picture bytes");
  const auto paper = folder.path / L"paper.pdf"; Put(paper, "%PDF-1.4 paper");
  auto pdf = a->store.Import(p::Module::Resources, paper);
  pdf["reference"] = {{"type", "book"}, {"authors", "Ada Lovelace"}, {"year", "1843"}, {"publisher", "Example Press"}};
  pdf = a->store.Save(pdf, pdf.at("revision"));
  // These never leave the computer.
  const auto secret = a->store.Save({{"module", "passwords"}, {"kind", "text"}, {"title", "密码"}, {"body", "top secret"}});
  const auto temporary = a->store.Save({{"module", "temporary"}, {"kind", "text"}, {"title", "临时"}, {"body", "copied words"}});
  const auto shot = a->store.ImportData(p::Module::Capture, "临时截图", ".png", "just now", "", true);
  const auto project = a->store.Import(p::Module::Resources, folder.path);

  auto result = a->Pass();
  Require(result.uploaded == 5 && !result.skipped && !result.conflicts, "five kinds of entries go up: " + Counts(result));
  for (const auto& [name, bytes] : Tree(shared))
    for (const auto* word : {"top secret", "copied words", "just now", "密码", "临时"})
      Require(bytes.find(word) == std::string::npos, "private things stay here: " + Utf8(name));
  result = b->Pass();
  Require(result.downloaded == 5 && b->Count() == 5 && b->cloud.TakeChanges(), "the other computer has the five: " + Counts(result));
  const auto id = [](const Json& record) { return record.at("id").get<std::string>(); };
  auto got = b->Get(id(text));
  Require(got.at("module") == "notes" && got.at("kind") == "text" && got.at("title") == "日程 \"一\"" && got.at("body") == "第一行\r\n第二行", "a note with its lines");
  Require(b->Get(id(list)).at("kind") == "bullet" && b->Get(id(list)).at("body") == "- [ ] 一\r\n- [x] 二", "a list");
  got = b->Get(id(picture));
  Require(got.at("module") == "capture" && got.at("kind") == "image" && Slurp(b->store.Asset(got)) == "picture bytes", "a picture with its file");
  got = b->Get(id(pdf));
  Require(got.at("module") == "resources" && got.at("kind") == "literature" && got.at("reference") == pdf.at("reference") &&
      Slurp(Wide(got.at("body").get<std::string>())) == "%PDF-1.4 paper", "a PDF with its citation");
  Require(b->store.Cleanup().assets == 0 && Slurp(b->store.Asset(b->Get(id(picture)))) == "picture bytes", "cleaning up keeps them");
  const auto quiet = Tree(shared);
  Require(!a->Pass().uploaded && !b->Pass().uploaded && Tree(shared) == quiet, "then nothing moves any more");

  // An edit travels, and the kind Windows knows better stays.
  got = b->Get(id(text)); got["body"] = "第一行\r\n改过"; b->store.Save(got, got.at("revision"));
  got = b->Get(id(pdf)); got["reference"]["year"] = "1844"; b->store.Save(got, got.at("revision"));
  result = b->Pass();
  const auto taken = a->Pass();
  Require(result.uploaded == 2 && taken.downloaded == 2, "edits travel: " + Counts(result) + Counts(taken));
  Require(a->Get(id(text)).at("body") == "第一行\r\n改过" && a->Get(id(pdf)).at("reference").at("year") == "1844" &&
      a->Get(id(pdf)).at("body") == pdf.at("body") && a->Get(id(markdown)).at("kind") == "markdown", "and arrive where the entry already is");

  // Both change the same note: one is shown, the other is kept.
  got = a->Get(id(markdown)); got["body"] = "甲"; a->store.Save(got, got.at("revision"));
  got = b->Get(id(markdown)); got["body"] = "乙"; b->store.Save(got, got.at("revision"));
  a->Pass(); result = b->Pass(); a->Pass();
  Require(result.conflicts == 1 && a->Get(id(markdown)).at("body") == b->Get(id(markdown)).at("body"), "one version for both");
  std::string all; for (const auto& [name, bytes] : Tree(shared)) all += bytes;
  Require(all.find("甲") != std::string::npos && all.find("乙") != std::string::npos, "neither text is lost");

  // Deleting travels, and an edit wins over it.
  a->store.Erase(id(list), a->Get(id(list)).at("revision"));
  a->store.Erase(id(text), a->Get(id(text)).at("revision"));
  got = b->Get(id(text)); got["body"] = "还要用"; b->store.Save(got, got.at("revision"));
  Require(a->Pass().deleted == 2, "deleted for the others too");
  b->Pass(); a->Pass(); b->Pass();
  Require(!a->Has(id(list)) && !b->Has(id(list)), "the list is gone on both");
  std::string left; for (const auto& record : b->store.Everything(nullptr)) left += record.value("body", "") + "\n";
  for (const auto& [name, bytes] : Tree(shared)) left += bytes;
  Require(left.find("还要用") != std::string::npos, "the text edited meanwhile is not lost");
  Require(a->Has(id(secret)) && a->Has(id(temporary)) && a->Has(id(shot)) && a->Has(id(project)), "private things were left alone");

  // An emptied private folder is a new start, not a wish to delete.
  for (int i = 0; i < 3; ++i) a->store.Save({{"module", "notes"}, {"kind", "text"}, {"title", "又" + std::to_string(i)}, {"body", "一条"}});
  a->Pass(); b->Pass();
  a.reset();
  for (const auto& file : fs::directory_iterator(folder.path / L"a" / L"records")) fs::remove(file);
  const auto before = b->Count();
  a = std::make_unique<Computer>(folder.path / L"a", false);
  a->Pass(); b->Pass();
  Require(b->Count() == before && a->Count() == before, "an emptied folder is filled again: " + std::to_string(a->Count()) + " of " + std::to_string(before));
}

// What a computer loses is not what its user deleted.
void Losses() {
  Folder folder;
  const auto shared = folder.path / L"cloud"; fs::create_directories(shared);
  const auto root = folder.path / L"a";
  auto a = Joined(root, shared), b = Joined(folder.path / L"b", shared);
  const auto id = [](const Json& record) { return record.at("id").get<std::string>(); };
  const auto file = [&](const Json& record) { return root / L"records" / Wide(id(record) + ".json"); };
  const auto again = [&] { a.reset(); a = std::make_unique<Computer>(root, false); };
  const auto one = a->store.Save({{"module", "notes"}, {"kind", "text"}, {"title", "一"}, {"body", "第一条"}});
  const auto picture = a->store.ImportData(p::Module::Capture, "图", ".png", "picture bytes");
  a->Pass(); b->Pass();
  Require(b->Count() == 2, "two to begin with");
  fs::remove(file(one)); fs::remove(file(picture)); again();
  auto result = a->Pass(); b->Pass();
  Require(!result.deleted && b->Count() == 2 && a->Count() == 2, "two notes in an emptied folder come back: " + Counts(result));
  Require(a->Get(id(one)).at("body") == "第一条" && Slurp(a->store.Asset(a->Get(id(picture)))) == "picture bytes", "whole, with the picture");
  std::vector<Json> more;
  for (int i = 0; i < 6; ++i) more.push_back(a->store.Save({{"module", "notes"}, {"kind", "text"}, {"title", "多" + std::to_string(i)}, {"body", "一条"}}));
  a->Pass(); b->Pass();
  for (int i = 0; i < 4; ++i) fs::remove(file(more[i]));
  again(); a->store.Erase(id(more[5]), a->Get(id(more[5])).at("revision"));
  a->Pass(); b->Pass();
  Require(a->Count() == 7 && b->Count() == 7 && !a->Has(id(more[5])) && !b->Has(id(more[5])), "of a folder half put back only the deleted note goes");

  // An older version from a backup does not replace the newer one.
  const auto old = Slurp(file(one));
  for (const auto* body : {"第二稿", "第三稿"}) { auto now = a->Get(id(one)); now["body"] = body; a->store.Save(now, now.at("revision")); }
  a->Pass(); b->Pass();
  Put(file(one), old); again();
  a->Pass(); b->Pass(); a->Pass(); b->Pass();
  for (auto* computer : {a.get(), b.get()}) {
    std::string all; for (const auto& record : computer->store.Everything(nullptr)) all += record.value("body", "") + "\n";
    Require(all.find("第三稿") != std::string::npos && all.find("第一条") != std::string::npos, "the old and the new text are both there");
  }

  // The last ones can still be deleted, by hand.
  for (const auto& record : a->store.Everything(nullptr)) a->store.Erase(id(record), record.at("revision"));
  a->Pass(); b->Pass();
  Require(!a->Count() && !b->Count(), "deleting everything deletes everything");
  a->Pass();
  Require(fs::is_empty(root / L"cloud-sync" / L"deleted"), "nothing is left to remember");

}

// The files of pictures and PDFs, after their records or they themselves got lost.
void LostFiles() {
  Folder folder;
  const auto shared = folder.path / L"cloud"; fs::create_directories(shared);
  const auto root = folder.path / L"a";
  auto a = Joined(root, shared), b = Joined(folder.path / L"b", shared);
  const auto id = [](const Json& record) { return record.at("id").get<std::string>(); };
  const auto file = [&](const Json& record) { return root / L"records" / Wide(id(record) + ".json"); };
  const auto again = [&] { a.reset(); a = std::make_unique<Computer>(root, false); };
  constexpr std::uint64_t later = 0xffffffffffffULL * 100000;  // long after every grace
  const auto picture = a->store.ImportData(p::Module::Capture, "图", ".png", "picture bytes");
  const auto paper = folder.path / L"paper.pdf"; Put(paper, "%PDF-1.4 paper");
  const auto pdf = a->store.Import(p::Module::Resources, paper);
  const auto kept = b->store.ImportData(p::Module::Capture, "来的", ".png", "from the other one");
  a->Pass(); b->Pass(); a->Pass(); b->Pass();
  Require(a->Count() == 3 && b->Count() == 3, "three on both");
  const auto whole = [&](Computer& computer, const std::string& what) {
    Require(computer.Count() == 3 && Slurp(computer.store.Asset(computer.Get(id(picture)))) == "picture bytes" &&
        Slurp(computer.store.Asset(computer.Get(id(kept)))) == "from the other one" &&
        Slurp(Wide(computer.Get(id(pdf)).at("body").get<std::string>())) == "%PDF-1.4 paper", what);
  };

  // The start cleans up before the first pass.
  fs::remove(file(picture)); fs::remove(file(kept)); again();
  Require(a->store.Cleanup({}, {}, later).assets == 0, "files of lost records are not cleaned up");
  auto result = a->Pass();
  Require(!result.uploaded && !result.deleted && !result.skipped && !result.conflicts, "nothing to pass on: " + Counts(result));
  whole(*a, "the records are back with their own files");

  // Record and file are gone: the cloud still has them.
  for (const auto& record : {picture, kept}) { fs::remove(a->store.Asset(a->Get(id(record)))); fs::remove(file(record)); }
  fs::remove(file(pdf)); fs::remove(paper); again();
  result = a->Pass();
  Require(result.downloaded == 3 && !result.uploaded && !result.deleted && !result.skipped && !result.conflicts, "fetched again: " + Counts(result));
  whole(*a, "record and file are back");
  // Only the file is gone.
  fs::remove(a->store.Asset(a->Get(id(picture))));
  result = a->Pass();
  Require(result.downloaded == 1 && !result.conflicts, "one file fetched: " + Counts(result));
  whole(*a, "the file is back under its record");
  const auto before = Tree(shared);
  result = a->Pass(); b->Pass();
  Require(!result.uploaded && !result.downloaded && Tree(shared) == before, "then it is quiet: " + Counts(result));
  whole(*b, "and the other computer never noticed");

  // The cloud's file is not there yet either: wait, then take it.
  std::vector<std::pair<fs::path, std::string>> away;
  for (const auto& asset : fs::directory_iterator(shared / L"v1" / L"assets")) away.emplace_back(asset.path(), Slurp(asset.path()));
  for (const auto& [path, bytes] : away) fs::remove(path);
  fs::remove(a->store.Asset(a->Get(id(picture)))); fs::remove(file(picture)); again();
  for (int i = 0; i < 3; ++i) { result = a->Pass(); Require(!result.deleted && a->Count() == 2, "waiting: " + Counts(result)); }
  for (const auto& [path, bytes] : away) Put(path, bytes);
  a->Pass();
  whole(*a, "it arrives later");

  // What someone deletes is still cleaned up, at once and with sync stopped.
  const auto own = a->store.Asset(a->Get(id(picture)));
  a->store.Erase(id(picture), a->Get(id(picture)).at("revision"));
  (void)a->store.Cleanup({}, {}, later);
  Require(!fs::exists(own), "a deleted picture leaves no file");
  a->Pass(); b->Pass();
  Require(b->Count() == 2, "and goes everywhere");
}

void Marks() {
  Folder folder;
  const auto shared = folder.path / L"cloud"; fs::create_directories(shared);
  auto a = Joined(folder.path / L"a", shared), b = Joined(folder.path / L"b", shared);
  const auto marks = [&] {
    std::error_code none; std::size_t count = 0;
    for (const auto& mark : fs::directory_iterator(folder.path / L"a" / L"cloud-sync" / L"deleted", none)) { (void)mark; ++count; }
    return count;
  };
  const auto erase = [&](const Json& record) { a->store.Erase(record.at("id"), record.at("revision")); };
  const auto note = [&] { return a->store.Save({{"module", "notes"}, {"kind", "text"}, {"title", "记"}, {"body", "一条"}}); };
  const auto passed = note();
  a->Pass(); b->Pass();
  erase(a->store.RecordClipboardText("copied"));
  erase(a->store.Save({{"module", "passwords"}, {"kind", "text"}, {"title", "密码"}, {"body", "x"}}));
  erase(a->store.ImportData(p::Module::Capture, "临时截图", ".png", "just now", "", true));
  Require(marks() == 0, "what never syncs needs no mark");
  erase(note());
  Require(marks() == 1, "a new note may be on its way");
  a->Pass();
  Require(marks() == 0, "and is forgotten after the pass");
  a->cloud.Disable();
  for (int i = 0; i < 3; ++i) { erase(note()); erase(a->store.RecordClipboardText("copied")); }
  Require(marks() == 0, "nothing piles up after stopping");
  erase(a->Get(passed.at("id")));
  Require(marks() == 1, "only what the folder still has is remembered");
  a.reset(); a = Joined(folder.path / L"a", shared);
  a->Pass(); b->Pass();
  Require(!a->Count() && !b->Count() && marks() == 0, "and deleted there when sync starts again");
}

void Damaged() {
  Folder folder;
  const auto shared = folder.path / L"cloud"; fs::create_directories(shared);
  auto a = Joined(folder.path / L"a", shared), b = Joined(folder.path / L"b", shared);
  const auto bad = a->store.Save({{"module", "notes"}, {"kind", "text"}, {"title", "坏"}, {"body", "读不出来"}});
  a->Pass(); b->Pass();
  const auto id = bad.at("id").get<std::string>();
  const auto file = folder.path / L"a" / L"records" / Wide(id + ".json");
  const auto whole = Slurp(file);
  Put(file, "{ half a rec");
  b->store.Erase(id, b->Get(id).at("revision")); b->Pass();
  const auto fine = b->store.Save({{"module", "notes"}, {"kind", "text"}, {"title", "好"}, {"body", "后来的"}}); b->Pass();
  for (int i = 0; i < 2; ++i) Require(a->Pass().skipped == 1, "the damaged one is counted, the pass ends");
  Require(a->Has(fine.at("id")) && Slurp(file) == "{ half a rec", "the others arrive, the damaged file stays");
  Put(file, whole);
  Require(!a->Pass().skipped && !a->Has(id), "readable again, it follows the deletion");
}

// One bad file, there or here, holds back only itself.
void BadFiles() {
  Folder folder;
  const auto shared = folder.path / L"cloud"; fs::create_directories(shared);
  auto a = Joined(folder.path / L"a", shared), b = Joined(folder.path / L"b", shared);
  const auto note = [](Computer& computer, const char* body) {
    return computer.store.Save({{"module", "notes"}, {"kind", "text"}, {"title", "记"}, {"body", body}}).at("id").get<std::string>();
  };
  const auto entries = shared / L"v1" / L"entries";
  const auto one = note(*a, "一"), two = note(*a, "二");
  a->Pass(); b->Pass();
  const std::wstring broken = {L'a', wchar_t{0xd800}, L'.', L'm', L'd'};
  const auto handle = CreateFileW((entries / broken).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
  Require(handle != INVALID_HANDLE_VALUE, "a broken name in the cloud");
  CloseHandle(handle);
  const auto whole = Slurp(entries / Wide(one + ".md"));
  Put(entries / Wide(one + ".md"), "not a document");
  const auto three = note(*a, "三");
  a->store.Erase(two, a->Get(two).at("revision"));
  auto result = a->Pass();
  Require(result.damaged == 2 && result.uploaded == 1 && result.deletions_wait && !result.deleted, "the others go on, a deletion waits: " + Counts(result));
  b->Pass();
  Require(b->Has(three) && b->Has(two) && b->Get(one).at("body") == "一", "nothing is lost on the other computer");
  DeleteFileW((entries / broken).c_str());
  Put(entries / Wide(one + ".md"), whole);
  result = a->Pass(); b->Pass();
  Require(!result.damaged && result.deleted == 1 && !b->Has(two) && b->Has(one) && b->Has(three), "repaired, the deletion follows: " + Counts(result));

  // The same in the private copy.
  const auto mine = a->store.Root() / L"cloud-sync" / L"library" / L"entries" / Wide(one + ".md");
  Put(mine, "");
  const auto four = note(*b, "四"); b->Pass();
  result = a->Pass(); b->Pass();
  Require(result.skipped == 1 && a->Has(four) && a->Has(one) && b->Has(one), "an empty document here is only skipped: " + Counts(result));

  // A folder that lost its mark is not filled anew.
  fs::rename(shared / L"v1", folder.path / L"v1-away");
  fs::rename(shared / L".rimes-capsule-sync", folder.path / L"mark-away");
  Refuses(sync::Error::Unavailable, [&] { a->Pass(); }, "an emptied folder");
  Require(fs::is_empty(shared) && a->Has(one) && a->Has(four), "it stays empty, and the notes stay here");
}

void Annotations() {
  Folder folder;
  const auto shared = folder.path / L"cloud"; fs::create_directories(shared);
  auto a = Joined(folder.path / L"a", shared), b = Joined(folder.path / L"b", shared);
  const auto picture = a->store.ImportData(p::Module::Capture, "图", ".png", "with an arrow");
  const auto id = picture.at("id").get<std::string>();
  const auto source = p::NewId() + ".png";
  Put(a->store.Root() / L"assets" / Wide(source), "without");
  auto got = a->Get(id);
  got["captureDocument"] = {{"source", source}, {"operations", Json::array()}};
  a->store.Save(got, got.at("revision"));
  a->Pass(); b->Pass();
  got = b->Get(id); got["title"] = "新名字"; b->store.Save(got, got.at("revision"));
  b->Pass(); a->Pass();
  got = a->Get(id);
  Require(got.at("title") == "新名字" && got.at("captureDocument").at("source") == source, "a new name leaves the marks editable");
  const auto drawn = p::NewId() + ".png";
  Put(b->store.Root() / L"assets" / Wide(drawn), "drawn over elsewhere");
  got = b->Get(id); got["asset"] = drawn; b->store.Save(got, got.at("revision"));
  b->Pass(); a->Pass();
  got = a->Get(id);
  Require(Slurp(a->store.Asset(got)) == "drawn over elsewhere" && !got.contains("captureDocument"), "a new picture does not open the old one");
}

void MacLibrary(const fs::path& fixture) {
  Folder folder;
  const auto shared = folder.path / L"cloud";
  const auto library = Json::parse(Slurp(fixture));
  for (const auto& [path, value] : library.items()) {
    if (!path.starts_with("cloud/")) continue;
    Put(folder.path / Wide(path), value.is_string() ? value.get<std::string>() : sync::text::Base64Decode(value.at("base64").get<std::string>()).value());
  }
  const auto before = Tree(shared);
  auto pc = Joined(folder.path / L"pc", shared);
  auto result = pc->Pass();
  Require(result.downloaded == 6 && !result.uploaded && !result.skipped && !result.deferred && pc->Count() == 6, "the Mac's six entries: " + Counts(result) + std::to_string(pc->Count()));
  result = pc->Pass();
  Require(!result.uploaded && !result.deleted && Tree(shared) == before, "the Mac's files are not touched");
  std::map<std::string, Json> named;
  for (auto& record : pc->store.Everything(nullptr)) named[record.at("title").get<std::string>()] = record;
  Require(named.at("清单").at("kind") == "bullet" && named.at("富文本").at("body") == "可读的投影" && named.at("文献").at("reference").at("authors") == "Ada Lovelace" &&
      fs::file_size(pc->store.Asset(named.at("图片"))) == 11, "each in its own place");
  auto note = named.at("普通笔记 / A\"B\"");
  note["body"] = "在 Windows 上改过";
  pc->store.Save(note, note.at("revision"));
  auto rich = named.at("富文本"); rich["body"] = "改成普通文字"; pc->store.Save(rich, rich.at("revision"));
  Require(pc->Pass().uploaded == 2, "two edits go up");
  const auto data = Slurp(shared / L"v1" / L"entries" / Wide(note.at("id").get<std::string>() + ".md"));
  Require(data.find("\n\n在 Windows 上改过") != std::string::npos && data.find("tags:\n  - 工作\n") != std::string::npos && data.find("summary: \"一句话\"") != std::string::npos,
      "the lines only the Mac knows are kept: " + data);
  const auto plain = Slurp(shared / L"v1" / L"entries" / Wide(rich.at("id").get<std::string>() + ".md"));
  Require(plain.find("capsule_rich") == std::string::npos && plain.find("capsule_note_format: \"other\"") != std::string::npos, "no stale formatting beside new words: " + plain);
}

void Service() {
  Folder folder;
  const auto shared = folder.path / L"shared"; fs::create_directories(shared);
  const auto wait = [](auto ready, const std::string& what) {
    for (int i = 0; i < 300; ++i) { if (ready()) return; Sleep(50); }
    throw std::runtime_error(what);
  };
  using Phase = p::CloudSync::State::Phase;
  Computer a(folder.path / L"a");
  Require(a.cloud.Current().phase == Phase::kOff, "off until a folder is chosen");
  Refuses(sync::Error::NotCloudManaged, [&] { a.cloud.Choose(shared); }, "an ordinary folder is asked about");
  Require(a.cloud.Current().phase == Phase::kOff && fs::is_empty(shared), "asking changes nothing");
  Refuses(sync::Error::InvalidRoot, [&] { a.cloud.Choose(folder.path / L"a", true); }, "not into the library itself");
  a.cloud.Choose(shared, true);
  wait([&] { return a.cloud.Current().phase == Phase::kDone; }, "the first pass starts at once");
  Require(a.cloud.Current().folder == "shared", "the folder is named");
  const auto note = a.store.Save({{"module", "notes"}, {"kind", "text"}, {"title", "快"}, {"body", "马上过去"}});
  const auto file = shared / L"v1" / L"entries" / Wide(note.at("id").get<std::string>() + ".md");
  wait([&] { return fs::exists(file); }, "a change here goes up without waiting a minute");
  Computer b(folder.path / L"b");
  b.cloud.Choose(shared, true);
  wait([&] { return b.Has(note.at("id")); }, "a second computer gets it");
  auto edited = b.Get(note.at("id")); edited["body"] = "改好了"; b.store.Save(edited, edited.at("revision"));
  wait([&] { return a.Get(note.at("id")).at("body") == "改好了"; }, "a change there comes back by itself");
  a.cloud.Disable();
  Require(a.cloud.Current().phase == Phase::kOff && a.Has(note.at("id")) && fs::exists(file), "stopping deletes nothing");
  Computer again(folder.path / L"a");
  Require(again.cloud.Current().phase == Phase::kOff, "and stays off");
  // The folder's drive is gone: wait for it, change nothing.
  wait([&] { return b.cloud.Current().phase == Phase::kDone; }, "settled");
  bool moved = false;
  for (int i = 0; i < 100 && !moved; ++i) { moved = MoveFileW(shared.c_str(), (folder.path / L"away").c_str()) != FALSE; if (!moved) Sleep(50); }
  if (moved) {  // a watched folder cannot always be moved
    b.cloud.SyncNow();
    wait([&] { return b.cloud.Current().phase == Phase::kUnavailable; }, "a missing folder is reported");
    Require(b.Has(note.at("id")) && !fs::exists(shared), "nothing is deleted or made anew");
  }
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
  SetConsoleOutputCP(CP_UTF8);
  const std::pair<const char*, std::function<void()>> parts[] = {{"files", Files}, {"two computers", TwoComputers},
      {"losses", Losses}, {"lost files", LostFiles}, {"marks", Marks}, {"damaged record", Damaged}, {"bad files", BadFiles}, {"annotations", Annotations},
      {"Mac library", [&] { Require(argc > 1, "fixture path"); MacLibrary(argv[1]); }}, {"service", Service}};
  int failed = 0;
  for (const auto& [name, run] : parts) {
    try { run(); std::cout << name << " passed" << std::endl; }
    catch (const std::exception& error) { std::cerr << name << ": " << error.what() << std::endl; ++failed; }
  }
  return failed ? 1 : 0;
}
