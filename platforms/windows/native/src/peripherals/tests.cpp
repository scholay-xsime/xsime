// MailCore before <windows.h>: its SendMessage macro would rename
// rimes::mail::SendMessage.
#include "mail_platform.hpp"
#include "mail_service.hpp"
#include "mail_store.hpp"

#include <windows.h>
#include <windowsx.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <commctrl.h>
#include <richedit.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <thread>
#include <tuple>

#include "capture.hpp"
#include "messages.hpp"
#include "recorder.hpp"
#include "reference_window.hpp"
#include "store.hpp"
#include "terminal.hpp"
#include "text_recognition.hpp"
#include "totp.hpp"
#include "window.hpp"
#include "interaction.hpp"
#include "mail_view.hpp"
#include "../workbench/official_features.hpp"

using namespace rimes::windows;
using namespace rimes::windows::peripherals;
namespace {
struct Canvas {
  HDC dc = CreateCompatibleDC(nullptr);
  HBITMAP bitmap = nullptr;
  HGDIOBJ old = nullptr;
  void* pixels = nullptr;
  int width, height;
  Canvas(int w, int h) : width(w), height(h) {
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
    bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    old = SelectObject(dc, bitmap);
  }
  ~Canvas() {
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
  }
  std::vector<std::uint32_t> Pixels() const {
    GdiFlush();
    const auto* first = static_cast<const std::uint32_t*>(pixels);
    return {first, first + width * height};
  }
  void Save(const std::filesystem::path& path, IWICImagingFactory* factory) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICBitmap> source;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    auto require = [](HRESULT h) {
      if (FAILED(h)) throw std::runtime_error("snapshot export failed");
    };
    require(factory->CreateBitmapFromHBITMAP(bitmap, nullptr,
                                             WICBitmapIgnoreAlpha, &source));
    require(factory->CreateStream(&stream));
    require(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE));
    require(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder));
    require(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache));
    require(encoder->CreateNewFrame(&frame, nullptr));
    require(frame->Initialize(nullptr));
    require(frame->SetSize(width, height));
    auto format = GUID_WICPixelFormat24bppBGR;
    require(frame->SetPixelFormat(&format));
    require(frame->WriteSource(source.Get(), nullptr));
    require(frame->Commit());
    require(encoder->Commit());
  }
};
void Check(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
}
template <class F>
void Reject(F action, const char* message) {
  bool failed = false;
  try {
    action();
  } catch (...) {
    failed = true;
  }
  Check(failed, message);
}
void Chords(RevealGate& gate, const std::vector<std::string>& groups) {
  for (const auto& s : groups) {
    for (auto c : s) gate.Key(c, true);
    for (auto c : s) gate.Key(c, false);
  }
}
void FixtureImage(Store& store) {
  constexpr int width = 240, height = 150, bytes = width * height * 4;
  BITMAPFILEHEADER file{0x4d42, 54 + bytes, 0, 0, 54};
  BITMAPINFOHEADER bitmap{
      sizeof(BITMAPINFOHEADER), width, height, 1, 32, BI_RGB, bytes};
  std::string picture(reinterpret_cast<const char*>(&file), sizeof(file));
  picture.append(reinterpret_cast<const char*>(&bitmap), sizeof(bitmap));
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      picture += static_cast<char>(90 + x / 3);
      picture += static_cast<char>(110 + y / 2);
      picture += static_cast<char>(55 + x / 5);
      picture += static_cast<char>(255);
    }
  store.ImportData(Module::Temporary, "本地图片示例", ".bmp", picture);
}
void Storage(const std::filesystem::path& root) {
  Store store(root);
  FixtureImage(store);
  auto note = store.Save({{"module", "notes"},
                          {"kind", "bullet"},
                          {"title", "测试笔记"},
                          {"body", "- 用户名：isaac\n- [ ] 待办"}});
  Check(store.List(Module::Notes, "isaac").size() == 1, "search body");
  auto next = note;
  next["body"] = "更新";
  next = store.Save(next, 1);
  Reject([&] { store.Save(note, 1); }, "stale edit must not overwrite");
  Reject([&] { store.Erase(note.at("id"), 1); }, "stale deletion must fail");
  Check(store.Get(note.at("id")).at("body") == "更新",
        "original preserved on stale save");
  store.Enable(Module::Notes, false);
  Check(store.List(Module::Notes).empty(), "disabled modules hidden");
  store.Enable(Module::Notes, true);
  Check(store.List(Module::Notes).size() == 1, "reenable keeps data");
  AtomicWrite(root / L"records" / L"damaged.json", "invalid");
  Check(store.List(Module::Notes).size() == 1,
        "damaged record does not hide valid notes");
  Reject([&] { store.Get("../../settings"); }, "path traversal rejected");
  auto secret = store.Save({{"module", "passwords"},
                            {"title", "密码测试"},
                            {"body", "SENSITIVE-FIXTURE"},
                            {"summary", "SENSITIVE-FIXTURE"}});
  Check(!secret.contains("body") && !secret.contains("summary"),
        "no secret plaintext metadata");
  Check(ReadFile(root / L"records" /
                 (workbench::Wide(secret.at("id")) + L".json"))
                .find("SENSITIVE-FIXTURE") == std::string::npos,
        "password encrypted on disk");
  Check(Unseal(secret.at("sealed")) == "SENSITIVE-FIXTURE", "DPAPI round trip");
  Reject(
      [&] {
        store.ImportData(Module::Passwords, "secret", ".txt",
                         "SENSITIVE-FIXTURE");
      },
      "password import must not create a plaintext asset");
  Check(store.List(Module::Passwords, "SENSITIVE").empty(),
        "password not searchable by body");
  RevealGate gate(root);
  Chords(gate, {"A", "B", "C", "D"});
  Check(!gate.Authorized(), "wrong chord never unlocks");
  Chords(gate, {"RH", "WO", "CVN", "QU"});
  Check(gate.Authorized(), "default physical chord validates");
  gate.Change({"AB", "CD", "EF", "GH"}, {"BA", "DC", "FE", "HG"});
  Check(!gate.Authorized(), "changing credential revokes reveal");
  Chords(gate, {"RH", "WO", "CVN", "QU"});
  Check(!gate.Authorized(), "custom credential rejects public default");
  Chords(gate, {"AB", "CD", "EF", "GH"});
  Check(gate.Authorized(), "custom salted credential works");
  gate.Reset();
  Check(!gate.Authorized(), "focus reset revokes gate");
  AtomicWrite(root / L"reveal-credential.json", "broken");
  Chords(gate, {"RH", "WO", "CVN", "QU"});
  Check(!gate.Authorized(), "damaged custom credential fails closed");
  auto attachment = root / L"fixture.txt";
  AtomicWrite(attachment, "manual terminal result");
  auto inbox = store.Import(Module::Inbox, attachment, "session-identity");
  std::filesystem::remove(attachment);
  Check(ReadFile(store.Asset(inbox)) == "manual terminal result",
        "inbox assets survive original deletion");
  Check(inbox.at("terminalSessionID") == "session-identity",
        "explicit terminal identity retained");
  inbox["archived"] = true;
  inbox = store.Save(inbox, 1);
  Check(store.List(Module::Inbox).empty() &&
            store.List(Module::Inbox, "", "archived").size() == 1,
        "archive filter persists");
  Reject([&] { store.Asset(Json{{"asset", "../settings.json"}}); },
         "asset traversal rejected");
  Reject(
      [&] {
        store.ImportData(Module::Inbox, "bad", ".txt",
                         std::string(300 * 1024, 'x'));
      },
      "oversized text import rejected");
  Check(store.CollectClipboard(), "clipboard history automatically records by default like macOS");
  store.SetCollectClipboard(false);
  Check(!Store(root).CollectClipboard(), "explicit pause survives restart");
  store.SetCollectClipboard(true);
  const std::string binary("\0binary\xff", 8);
  auto file =
      store.ImportData(Module::Temporary, "clipboard file", ".bin", binary);
  Check(file.at("kind") == "document" && ReadFile(store.Asset(file)) == binary,
        "file clipboard history preserves bytes instead of decoding as text");
}
void CapsulePreferences(const std::filesystem::path& root) {
  Store store(root);
  Check(store.CapsuleSelection() == Module::Temporary,
        "first Capsule invocation defaults to Recent clipboard history");
  store.Preferences({{"clipboard", false},
                     {"capsule_manager_client_size", Json::array({900, 600})}});
  store.RememberCapsuleSelection(Module::Notes);
  Check(Store(root).CapsuleSelection() == Module::Notes &&
            !store.CollectClipboard() &&
            store.Preferences().at("capsule_manager_client_size") ==
                Json::array({900, 600}),
        "Capsule selection survives restart without replacing other preferences");
  const auto before = ReadFile(root / L"preferences.json");
  store.RememberCapsuleSelection(Module::Chat);
  Check(ReadFile(root / L"preferences.json") == before,
        "Mailbox cannot replace the remembered Capsule module");
  for (const auto& invalid : {Json("missing"), Json("chat"), Json(4), Json(nullptr)}) {
    auto prefs = store.Preferences();
    prefs["capsule_last_module"] = invalid;
    store.Preferences(prefs);
    Check(store.CapsuleSelection() == Module::Temporary,
          "invalid or non-Capsule saved selections fall back to Recent");
  }
  store.RememberCapsuleSelection(Module::Notes);
  store.Enable(Module::Notes, false);
  Check(store.CapsuleSelection() == Module::Temporary,
        "a disabled remembered module falls back to Recent");
  store.Enable(Module::Temporary, false);
  Check(store.CapsuleSelection() == Module::Capture,
        "a disabled Recent module falls back to the first enabled module");
  for (unsigned i = 0; i < 5; ++i) store.Enable(static_cast<Module>(i), false);
  Check(!store.CapsuleSelection(), "all disabled Capsule modules stay disabled");
}
void HistoryOrdering(const std::filesystem::path& root) {
  Store store(root);
  const auto first = store.RecordClipboardText("First copied text");
  const auto second = store.RecordClipboardText("Second copied text");
  Check(store.List(Module::Temporary)[0]["id"] == second["id"], "new copies appear first");
  const auto repeated = Store(root).RecordClipboardText("First copied text");
  Check(repeated["id"] == first["id"] && repeated["updated"] == first["updated"] &&
      store.List(Module::Temporary).size() == 2 && store.List(Module::Temporary)[0]["id"] == first["id"],
      "A/B/A across restart promotes the same identity without changing capture time");
  Reject([&] { store.PromoteTemporary(first); }, "stale promotion cannot overwrite a changed card");
  FixtureImage(store);
  const auto image = store.List(Module::Temporary)[0];
  const auto image_count = std::distance(std::filesystem::directory_iterator(root / L"assets"),
                                        std::filesystem::directory_iterator{});
  store.RecordClipboardText("Between images");
  FixtureImage(store);
  Check(store.List(Module::Temporary)[0]["id"] == image["id"] &&
      std::distance(std::filesystem::directory_iterator(root / L"assets"),
                    std::filesystem::directory_iterator{}) == image_count,
      "repeated image promotes the original without creating another attachment");
  auto legacy = store.Get(image.at("id")); legacy.erase("fingerprint");
  AtomicWrite(root / L"records" / (workbench::Wide(legacy.at("id")) + L".json"), legacy.dump());
  FixtureImage(store);
  Check(Store(root).List(Module::Temporary)[0]["id"] == image["id"],
      "legacy history without digests deduplicates and persists ordering");
  const auto note_a = store.Save({{"module", "notes"}, {"title", "A"}, {"body", "one"}});
  auto note_b = store.Save({{"module", "notes"}, {"title", "B"}, {"body", "two"}});
  auto edited = note_a; edited["body"] = "edited";
  edited = store.Save(edited, edited.at("revision"));
  Check(store.List(Module::Notes)[0]["id"] == note_a["id"], "saved library uses edit time");
  note_b["updated"] = edited["updated"];
  AtomicWrite(root / L"records" / (workbench::Wide(note_b.at("id")) + L".json"), note_b.dump());
  const auto tied = Store(root).List(Module::Notes);
  Check(tied[0]["id"].get<std::string>() < tied[1]["id"].get<std::string>(),
      "equal timestamps have stable identifier ordering");
}
void ClipboardArchives(const std::filesystem::path& root) {
  const auto unicode = [](const std::wstring& text) {
    return std::string(reinterpret_cast<const char*>(text.c_str()), (text.size() + 1) * sizeof(wchar_t));
  };
  std::map<std::string, std::string> offered{
      {"CF_UNICODETEXT", unicode(L"原始格式 · rich text")},
      {"HTML Format", "Version:1.0\r\nStartHTML:0000000105\r\n<b>rich text</b>"},
      {"Rich Text Format", "{\\rtf1\\ansi rich \\b text\\b0}"},
      {"Untrusted.Private.Object", "not a self-contained supported format"}};
  ClipboardReadAccess access{
      [&](const std::string& name) { return offered.contains(name); },
      [&](const std::string& name, std::size_t limit) {
        const auto& bytes = offered.at(name);
        if (bytes.size() > limit) throw std::runtime_error("fixture oversize");
        return bytes;
      }};
  auto rich = ReadClipboardSnapshot(access);
  Check(rich.opened && rich.formats.size() == 3 && rich.text == workbench::Utf8(L"原始格式 · rich text"),
        "Unicode, HTML and RTF are captured together without replaying private objects");
  const auto rtf = offered.at("Rich Text Format");
  offered["Rich Text Format"].clear();
  const auto unavailable = ReadClipboardSnapshot(access);
  Check(!unavailable.opened && unavailable.formats.empty() && unavailable.text.empty(),
        "a delayed rich format retries the whole snapshot instead of recording partial text");
  offered["Rich Text Format"] = rtf;
  for (const auto* format : {"CanIncludeInClipboardHistory", "CanUploadToCloudClipboard", "CF_HDROP"}) {
    offered[format] = {};
    const auto delayed = ReadClipboardSnapshot(access);
    Check(!delayed.opened && delayed.formats.empty() && delayed.text.empty() && delayed.files.empty(),
          "unreadable privacy policy or file list retries without admitting an earlier text representation");
    offered.erase(format);
  }
  for (const auto* policy : {"ExcludeClipboardContentFromMonitorProcessing", "CanIncludeInClipboardHistory", "CanUploadToCloudClipboard"}) {
    offered[policy] = std::string(sizeof(DWORD), '\0');
    const auto excluded = ReadClipboardSnapshot(access);
    Check(excluded.formats.empty() && excluded.text.empty() && excluded.files.empty(),
          "all existing privacy exclusion formats suppress the entire rich snapshot");
    offered.erase(policy);
  }
  Store store(root / L"rich");
  auto item = store.RecordClipboard(rich);
  Check(ClipboardRequiresNativePaste(item), "rich text requires native paste rather than plain TSF insertion");
  const auto classification = [](std::initializer_list<const char*> names, bool files = false) {
    Json formats = Json::array();
    for (const auto* name : names) formats.push_back({{"name", name}});
    return Json{{"clipboard", {{"formats", formats}, {"files", files ? Json::array({"fixture"}) : Json::array()}}}};
  };
  Check(!ClipboardRequiresNativePaste(classification({"CF_UNICODETEXT"})) &&
        ClipboardRequiresNativePaste(classification({"HTML Format"})) &&
        ClipboardRequiresNativePaste(classification({"PNG"})) &&
        ClipboardRequiresNativePaste(classification({"CF_UNICODETEXT", "Rich Text Format"})) &&
        ClipboardRequiresNativePaste(classification({}, true)) &&
        !ClipboardRequiresNativePaste(Json{{"body", "Legacy text"}}),
        "plain text retains direct insertion while rich text, pictures and files are pasted");
  const auto original = item;
  unsigned publications = 0;
  DWORD clipboard_sequence = 123;
  const auto publish = [&](HWND, const std::vector<ClipboardFormat>& formats, DWORD expected) -> ClipboardWriteResult {
    if (expected != clipboard_sequence) return {};
    Check(formats.size() == 3, "copy restores the complete format set");
    for (const auto& format : formats)
      Check(offered.at(format.name) == format.bytes, "roundtrip retains the exact original representation bytes");
    ++publications; return {true, ++clipboard_sequence};
  };
  const auto sequence = [&] { return clipboard_sequence; };
  Check(CopyClipboardArchive(nullptr, store, Store(store.Root()).Get(item.at("id")), publish, sequence) && publications == 1,
        "rich clipboard archive survives restarting the store without using the system clipboard");
  Check(!CopyClipboardArchive(nullptr, store, item,
      [&](HWND owner, const auto& formats, DWORD expected) {
        ++clipboard_sequence;
        return publish(owner, formats, expected);
      }, sequence) && publications == 1,
      "a concurrent copy while restoring an archive preserves the newer clipboard contents");
  const auto raced = CopyClipboardArchive(nullptr, store, item,
      [&](HWND owner, const auto& formats, DWORD expected) {
        const auto written = publish(owner, formats, expected);
        ++clipboard_sequence;  // Another owner copies after publication releases its lock.
        return written;
      }, sequence);
  Check(raced.success && raced.sequence + 1 == clipboard_sequence,
        "archive restoration returns its own write sequence even if a new copy arrives before the caller resumes");
  const PasteTarget target{reinterpret_cast<HWND>(1), reinterpret_cast<HWND>(2), 123, 456};
  unsigned native_pastes = 0;
  PastePlatform paste{[&] { return target; }, sequence, [] { return true; }, [] { return true; },
      [&](UINT, INPUT*, int) { ++native_pastes; return UINT{4}; }};
  Check(PasteClipboardImage(target, raced.sequence, paste) == PasteResult::ClipboardChanged && native_pastes == 0,
        "a new copy after restoration cannot be pasted using the preceding archive's activation");
  item = Store(store.Root()).RecordClipboard(rich);
  Check(item.at("id") == original.at("id") && store.List(Module::Temporary).size() == 1,
        "a repeated rich copy promotes its existing identity");
  auto other = rich; other.formats[1].bytes += " changed formatting";
  Check(store.RecordClipboard(other).at("id") != item.at("id"),
        "matching visible text never collapses different rich representations");
  const auto legacy = store.RecordClipboardText(rich.text);
  Check(!legacy.contains("clipboard") && legacy.at("id") != item.at("id"),
        "legacy text records stay readable without accidentally inheriting rich payloads");
  item["body"] = "Edited text";
  item = store.Save(item, item.at("revision"));
  Check(!item.contains("clipboard"), "editing text detaches its stale original rich archive");
  Check(!ClipboardRequiresNativePaste(item), "an edited plain preview no longer routes through its removed rich archive");

  CaptureImage image{2, 2, {0xff00ff00, 0xff0000ff, 0xffff0000, 0xffffffff}};
  offered["PNG"] = EncodeCapture(image);
  BITMAPINFOHEADER header{sizeof(BITMAPINFOHEADER), 2, -2, 1, 32, BI_RGB};
  offered["CF_DIB"] = std::string(reinterpret_cast<const char*>(&header), sizeof(header)) +
      std::string(reinterpret_cast<const char*>(image.pixels.data()), image.pixels.size() * 4);
  auto mixed = ReadClipboardSnapshot(access);
  Check(mixed.formats.size() == 5 && mixed.extension == ".png" && !mixed.text.empty(),
        "image preview does not discard associated text, HTML, RTF or DIB representations");
  auto mixed_item = store.RecordClipboard(mixed);
  const auto restored = store.ClipboardFormats(mixed_item);
  Check(restored.size() == 5 && ReadFile(store.Asset(mixed_item)) == offered.at("PNG"),
        "PNG preview shares the exact archived PNG while the other formats remain restorable");
  for (const auto& format : restored)
    Check(format.bytes == offered.at(format.name), "mixed image/text bytes survive archive restoration");
  auto corrupted = mixed_item;
  const auto archive_asset = store.Asset(corrupted.at("clipboard").at("formats").at(0));
  AtomicWrite(archive_asset, "damaged");
  const auto before = publications;
  Reject([&] { CopyClipboardArchive(nullptr, store, corrupted, publish, sequence); },
         "corrupt archive rejects before emptying or publishing to the clipboard");
  Check(publications == before, "corrupt archive never reaches the clipboard publication boundary");
  Reject([&] { ValidateClipboardFormats({{"CF_BITMAP", "handle bytes"}}); },
         "handle-based and unrecognized formats cannot be replayed");
  Reject([&] { ValidateClipboardFormats({{"CF_UNICODETEXT", "bad"}}); },
         "malformed Unicode cannot reach clipboard consumers");
  Reject([&] { ValidateClipboardFormats({{"PNG", "one"}, {"PNG", "two"}}); },
         "a persisted archive cannot contain ambiguous duplicate formats");

  Store files(root / L"files");
  const auto a = root / L"source-a", b = root / L"source-b";
  std::filesystem::create_directories(a); std::filesystem::create_directories(b);
  const auto first = a / L"同名.txt", second = b / L"同名.txt";
  AtomicWrite(first, "first bytes"); AtomicWrite(second, "second bytes");
  ClipboardContent group; group.opened = true; group.files = {first, second};
  group.text = "file preview";
  group.formats = {{"CF_UNICODETEXT", unicode(L"file preview")},
      {"HTML Format", "<b>file preview</b>"}, {"Rich Text Format", "{\\rtf1 file preview}"}};
  auto grouped = files.RecordClipboard(group);
  Check(files.List(Module::Temporary).size() == 1 && grouped.at("clipboard").at("files").size() == 2,
        "one multiple-file copy stays one card with all ordered files");
  auto file_formats = files.ClipboardFormats(grouped);
  std::map<std::string, std::string> file_offered;
  for (const auto& format : file_formats) file_offered[format.name] = format.bytes;
  const auto decoded_files = ReadClipboardSnapshot({
      [&](const std::string& name) { return file_offered.contains(name); },
      [&](const std::string& name, std::size_t) { return file_offered.at(name); }});
  Check(decoded_files.files.size() == 2 && decoded_files.files[0].filename() == first.filename() &&
        decoded_files.files[1].filename() == second.filename() && decoded_files.files[0] != decoded_files.files[1] &&
        ReadFile(decoded_files.files[0]) == "first bytes" && ReadFile(decoded_files.files[1]) == "second bytes",
        "a restored HDROP retains file order, duplicate leaf names and private snapshot bytes");
  AtomicWrite(first, "changed source");
  Check(ReadFile(decoded_files.files[0]) == "first bytes", "later source edits never modify the clipboard history snapshot");
  Reject([&] { files.Asset({{"asset", "../source-a/同名.txt"}}); }, "archive paths cannot escape managed assets");
  const auto original_files = grouped.at("clipboard").at("files");
  const auto original_primary = grouped.at("asset");
  grouped["title"] = "renamed group"; grouped["summary"] = "new annotation"; grouped["kind"] = "text";
  grouped = files.Save(grouped, grouped.at("revision"));
  Check(grouped.at("kind") == "document" && grouped.at("clipboard").at("formats").size() == 3 &&
      grouped.at("clipboard").at("files") == original_files && grouped.at("asset") == original_primary,
      "file group title/summary editing preserves type, exact original representations and all attachments");
  grouped["body"] = "updated preview"; grouped["asset"] = "replacement.txt"; grouped["kind"] = "text";
  grouped = files.Save(grouped, grouped.at("revision"));
  Check(grouped.at("kind") == "document" && grouped.at("asset") == original_primary &&
      grouped.at("clipboard").at("files") == original_files && grouped.at("clipboard").at("formats").empty(),
      "changed file preview removes stale text formats without losing or replacing any original file");
  CleanupPolicy immediate; immediate.orphan_grace = 0;
  files.Cleanup({}, immediate);
  Check(files.ClipboardFormats(grouped).size() == 1 && ReadFile(decoded_files.files[0]) == "first bytes" &&
      ReadFile(decoded_files.files[1]) == "second bytes", "cleanup after file preview editing keeps the complete restorable group");
  auto shared = grouped; shared.erase("id"); shared.erase("revision"); shared["module"] = "notes";
  shared = files.Save(shared);
  CleanupPolicy zero; zero.recent_items = 0; zero.orphan_grace = 0;
  files.Cleanup({}, zero);
  Check(files.List(Module::Temporary).empty() && files.ClipboardFormats(shared).size() == 1,
        "cleanup retains every archived file still referenced by a saved card");
  files.Erase(shared.at("id"), shared.at("revision")); files.Cleanup({}, zero);
  Check(std::filesystem::is_empty(files.Root() / L"assets") && ReadFile(first) == "changed source" &&
        ReadFile(second) == "second bytes", "cleanup reclaims all managed archive files and containers without deleting source files");
  const auto oversized = root / L"oversized.bin";
  AtomicWrite(oversized, "x"); std::filesystem::resize_file(oversized, kClipboardArchiveLimit + 1);
  group.files = {second, oversized};
  Reject([&] { files.RecordClipboard(group); }, "an oversized file rejects the whole group, never only its trailing files");
  Check(files.List(Module::Temporary).empty() && std::filesystem::is_empty(files.Root() / L"assets"),
        "failed group admission leaves no partial card or unmanaged payload");
}
void ImagePasteGuards() {
  PasteTarget target{reinterpret_cast<HWND>(1), reinterpret_cast<HWND>(2), 123, 456};
  auto live = target;
  DWORD sequence = 10;
  bool interactive = true, released = true;
  unsigned sends = 0;
  UINT accepted = 4;
  std::vector<std::vector<INPUT>> batches;
  PastePlatform api{[&] { return live; }, [&] { return sequence; }, [&] { return interactive; },
      [&] { return released; }, [&](UINT count, INPUT* input, int size) {
        Check(size == sizeof(INPUT), "native input structure size");
        ++sends; batches.emplace_back(input, input + count); return accepted;
      }};
  Check(PasteClipboardImage(target, 10, api) == PasteResult::Sent && sends == 1 &&
      batches[0].size() == 4 && batches[0][0].ki.wVk == VK_CONTROL &&
      batches[0][1].ki.wVk == 'V' && batches[0][2].ki.dwFlags == KEYEVENTF_KEYUP &&
      batches[0][3].ki.dwFlags == KEYEVENTF_KEYUP,
      "rich image activation dispatches one balanced native paste batch");
  released = false;
  Check(PasteClipboardImage(target, 10, api) == PasteResult::Waiting && sends == 1,
      "held shortcut or mouse buttons delay paste without altering real key state");
  released = true; ++sequence;
  Check(PasteClipboardImage(target, 10, api) == PasteResult::ClipboardChanged && sends == 1,
      "new clipboard data never gets pasted by an old activation");
  sequence = 10; live.focus = reinterpret_cast<HWND>(3);
  Check(PasteClipboardImage(target, 10, api) == PasteResult::TargetChanged && sends == 1,
      "same-process native focus changes cancel paste");
  live = target; interactive = false;
  Check(PasteClipboardImage(target, 10, api) == PasteResult::Blocked && sends == 1,
      "locked desktop never receives input");
  interactive = true;
  api.keys_released = [&] { live.focus = reinterpret_cast<HWND>(3); return true; };
  Check(PasteClipboardImage(target, 10, api) == PasteResult::TargetChanged && sends == 1,
      "focus is rechecked immediately before sending");
  api.keys_released = [] { return true; }; live = target; accepted = 2;
  Check(PasteClipboardImage(target, 10, api) == PasteResult::Blocked && sends == 3 &&
      batches.back().size() == 2 && batches.back()[0].ki.dwFlags == KEYEVENTF_KEYUP &&
      batches.back()[1].ki.dwFlags == KEYEVENTF_KEYUP,
      "partial input dispatch releases synthetic keys and never retries the paste");
  accepted = 0;
  Check(PasteClipboardImage(target, 10, api) == PasteResult::Blocked && sends == 4,
      "integrity-blocked dispatch does not pretend insertion succeeded");
}
void HistoryCleanup(const std::filesystem::path& root) {
  Store store(root);
  const auto bytes = std::string("\0", 1) + std::string(64, 'x');
  auto a = store.ImportData(Module::Temporary, "first", ".bin", bytes);
  auto b = store.ImportData(Module::Temporary, "second", ".bin", bytes + "b");
  auto c = store.ImportData(Module::Temporary, "third", ".bin", bytes + "c");
  CleanupPolicy policy; policy.recent_items = 2;
  const auto first_cleanup = store.Cleanup({}, policy);
  Check(first_cleanup.records == 1 && first_cleanup.assets == 1 &&
      !std::filesystem::exists(store.Asset(a)) && std::filesystem::exists(store.Asset(b)),
      "history count trimming reclaims actual oldest attachment bytes");
  auto note = store.Save({{"module", "notes"}, {"title", "shared"},
                         {"captureDocument", {{"source", b.at("asset")}}}});
  store.Enable(Module::Notes, false);
  policy.recent_items = 0;
  store.Cleanup({c.at("id")}, policy);
  Check(store.List(Module::Temporary).size() == 1 && std::filesystem::exists(store.Asset(b)) &&
      std::filesystem::exists(store.Asset(c)), "active cards and disabled-module nested references survive cleanup");
  store.Cleanup({}, policy);
  Check(!std::filesystem::exists(store.Asset(c)) && std::filesystem::exists(store.Asset(b)),
      "releasing a card allows bounded cleanup without deleting a shared original");
  const auto orphan = root / L"assets" / (workbench::Wide(NewId()) + L".bin");
  AtomicWrite(orphan, bytes);
  store.Cleanup({}, policy);
  Check(std::filesystem::exists(orphan), "new uncommitted assets have a grace period");
  policy.orphan_grace = 0;
  store.Cleanup({}, policy, note["updated"].get<std::uint64_t>() + 1000000000ULL);
  Check(!std::filesystem::exists(orphan) && std::filesystem::exists(store.Asset(b)),
      "orphan collection frees stale files only after checking every record");
  Store capacity(root / L"capacity");
  auto large = capacity.ImportData(Module::Temporary, "large", ".bin", bytes);
  auto newest = capacity.RecordClipboardText("newest");
  policy.recent_items = 200; policy.recent_bytes = newest.dump(2).size() + 8;
  capacity.Cleanup({}, policy);
  Check(capacity.List(Module::Temporary).size() == 1 &&
      capacity.List(Module::Temporary)[0]["id"] == newest["id"] &&
      !std::filesystem::exists(capacity.Asset(large)), "byte budget applies independently of item count");
  Store captures(root / L"captures");
  const auto temporary = captures.ImportData(Module::Capture, "automatic", ".png", bytes, "", true);
  const auto saved = captures.ImportData(Module::Capture, "saved import", ".png", bytes);
  policy = {}; policy.capture_age = 100;
  const auto later = temporary["captured"].get<std::uint64_t>() + 1000;
  captures.Cleanup({temporary.at("id")}, policy, later);
  Check(captures.List(Module::Capture).size() == 2, "leased screenshot is retained past its expiry");
  captures.Cleanup({}, policy, later);
  Check(captures.List(Module::Capture).size() == 1 && captures.Get(saved.at("id")) == saved &&
      !std::filesystem::exists(captures.Asset(temporary)), "expired automatic capture is reclaimed; saved or legacy captures remain");
  const auto over_budget = captures.ImportData(Module::Capture, "automatic two", ".png", bytes, "", true);
  policy.capture_bytes = 0;
  captures.Cleanup({}, policy);
  Check(!std::filesystem::exists(captures.Asset(over_budget)) && std::filesystem::exists(captures.Asset(saved)),
      "temporary screenshot byte cap never consumes permanent imports");
  Store damaged(root / L"damaged");
  const auto keep = damaged.ImportData(Module::Temporary, "keep", ".bin", bytes);
  AtomicWrite(damaged.Root() / L"records" / (workbench::Wide(NewId()) + L".json"), "broken");
  policy.recent_items = 0;
  Reject([&] { damaged.Cleanup({}, policy); }, "unreadable references stop cleanup before deletion");
  Check(damaged.Get(keep.at("id")) == keep && std::filesystem::exists(damaged.Asset(keep)),
      "damaged metadata cannot orphan or erase valid records");
}
void MailboxPreferences(const std::filesystem::path& root) {
  Store store(root);
  Check(store.MailboxSelection() == Module::Chat,
        "first Mailbox invocation defaults to Chat");
  store.RememberCapsuleSelection(Module::Notes);
  store.SetCollectClipboard(false);
  for (const auto module : {Module::Terminal, Module::Inbox, Module::Chat}) {
    store.RememberMailboxSelection(module);
    Check(Store(root).MailboxSelection() == module &&
              store.CapsuleSelection() == Module::Notes && !store.CollectClipboard(),
          "each Mailbox selection survives restart independently of Capsule");
  }
  const auto before = ReadFile(root / L"preferences.json");
  store.RememberMailboxSelection(Module::Temporary);
  Check(ReadFile(root / L"preferences.json") == before,
        "Capsule cannot overwrite the remembered Mailbox module");
  for (const auto& invalid : {Json("missing"), Json("notes"), Json(6), Json(nullptr)}) {
    auto prefs = store.Preferences();
    prefs["mailbox_last_module"] = invalid;
    store.Preferences(prefs);
    Check(store.MailboxSelection() == Module::Chat,
          "invalid saved Mailbox selection falls back to Chat");
  }
  store.RememberMailboxSelection(Module::Inbox);
  store.Enable(Module::Inbox, false);
  Check(store.MailboxSelection() == Module::Chat,
        "disabled remembered workspace falls back to Chat");
  store.Enable(Module::Chat, false);
  Check(store.MailboxSelection() == Module::Terminal,
        "disabled Chat falls back to the first enabled Mailbox module");
  store.Enable(Module::Terminal, false);
  Check(store.MailboxSelection() == Module::Mail,
        "Mail is the last Mailbox fallback");
  store.Enable(Module::Mail, false);
  Check(!store.MailboxSelection(), "all disabled Mailbox modules stay disabled");
}
void MailWorkspace(const std::filesystem::path& root) {
  Check(std::string(kModuleIds[static_cast<unsigned>(Module::Mail)]) == "mail" &&
            std::wstring(kModuleNames[static_cast<unsigned>(Module::Mail)]) == L"邮箱" &&
            kModuleCount == 9 && kMailboxFirst == 5,
        "Mail is the fourth Mailbox module");
  {
    Store store(root / L"store");
    Reject([&] { store.Save({{"module", "mail"}, {"kind", "text"}, {"title", "m"}, {"body", "b"}}); },
           "mail never becomes a Capsule or Mailbox record");
    Reject([&] { store.ImportData(Module::Mail, "m", ".txt", "body"); },
           "Mail does not accept imported files");
    Check(store.List(Module::Mail).empty(), "Mail lists no Store records");
    store.RememberMailboxSelection(Module::Mail);
    Check(Store(root / L"store").MailboxSelection() == Module::Mail,
          "Mail is remembered like the other Mailbox modules");
  }

  const auto plain = mail::ParseProxy("127.0.0.1:7890");
  const auto socks = mail::ParseProxy("socks5h://user:secret@localhost:1080");
  const auto internet = mail::ParseProxy("http=a.example:1;https=b.example:2;socks=c.example:3");
  Check(plain && plain->kind == "http" && plain->host == "127.0.0.1" && plain->port == 7890 &&
            socks && socks->kind == "socks5" && socks->host == "localhost" && socks->port == 1080 &&
            internet && internet->kind == "http" && internet->host == "b.example" && internet->port == 2 &&
            !mail::ParseProxy("ftp://x.example:21") && !mail::ParseProxy("no-port") &&
            !mail::ParseProxy(""),
        "mail proxies parse environment and Internet Options forms");

  const auto mail_root = mail::MailRoot(root);
  Check(mail_root == root / L"mail", "mail data lives beside Capsule records");
  {
    rimes::mail::MailStore seed(mail_root);
    rimes::mail::Account account;
    account.id = "ACCOUNT-1";
    account.address = "reader@example.com";
    account.imap_host = "imap.example.com";
    account.smtp_host = "smtp.example.com";
    seed.UpsertAccount(account);
    rimes::mail::InboxResult inbox;
    inbox.status.uid_validity = 7;
    for (const auto& [uid, subject, date] :
         std::vector<std::tuple<std::uint32_t, std::string, std::int64_t>>{
             {11, "Quarterly plan", 1700000000}, {12, "Lunch", 1700000600}}) {
      rimes::mail::MessageSummary message;
      message.account_id = account.id;
      message.uid = uid;
      message.from_name = "Sender";
      message.from_address = "sender@example.com";
      message.subject = subject;
      message.date = date;
      inbox.messages.push_back(message);
    }
    seed.ApplyInbox(account.id, inbox, 1700001000);
    rimes::mail::MessageBody body;
    body.text = "Hello\nworld";
    body.header =
        "From: Sender <sender@example.com>\r\nTo: reader@example.com\r\n"
        "Subject: Quarterly plan\r\nMessage-ID: <m1@example.com>\r\n\r\n";
    seed.StoreBody(inbox.messages[0], body);
  }

  auto parent = CreateWindowExW(0, L"STATIC", L"mail", WS_OVERLAPPEDWINDOW, 0, 0, 900, 640,
                                nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
  Check(parent != nullptr, "mail test parent window");
  std::vector<std::string> staged;
  MailView::Options options;
  options.root = mail_root;
  options.offline = true;
  MailView::Callbacks callbacks;
  callbacks.stage = [&](const std::string& text) {
    staged.push_back(text);
    return true;
  };
  callbacks.copy = [](const std::string&) { return true; };
  {
    MailView view(parent, 239, options, callbacks);
    view.Theme(ui::ThemeId::kNight, 96, nullptr);
    SetWindowPos(view.Handle(), nullptr, 0, 0, 836, 640, SWP_NOZORDER | SWP_SHOWWINDOW);
    view.SetEnabled(true);
    view.Activate();
    auto state = view.Inspect();
    Check(state.at("page") == "empty" && state.at("rows").size() == 2 &&
              state.at("rows")[0].at("subject") == "Lunch" && state.at("unread") == 1 &&
              state.at("accounts") == 1 && view.UnreadCount() == 1,
          "Mail lists every cached message newest first with its unread count");
    view.Select("ACCOUNT-1/11");
    state = view.Inspect();
    Check(state.at("page") == "reader" && state.at("reader") == "Hello\nworld" && staged.empty(),
          "opening a message reads it without sending anything to Buffer");
    SendMessageW(view.Handle(), WM_COMMAND, MAKEWPARAM(1023, BN_CLICKED), 0);
    Check(staged.size() == 1 && staged[0] == "Hello\nworld" &&
              view.Inspect().at("feedback").get<std::string>().find("缓冲区") != std::string::npos,
          "加入 Buffer stages exactly the opened text on explicit action");
    view.ShowCompose(true, false);
    state = view.Inspect();
    const auto subject = state.at("composeSubject").get<std::string>();
    Check(state.at("page") == "compose" &&
              state.at("composeTo").get<std::string>().find("sender@example.com") != std::string::npos &&
              subject.rfind("Re", 0) == 0 && subject.find("Quarterly plan") != std::string::npos,
          "reply addresses the sender with a Re: subject");
    Check(view.Back() && view.Inspect().at("page") == "reader" && !view.Back(),
          "Escape leaves compose for the reader, then closes");
    view.Select("ACCOUNT-1/12");
    state = view.Inspect();
    Check(state.at("page") == "reader" && state.at("reader") == "正文尚未下载。" &&
              view.UnreadCount() == 1,
          "an offline unopened body stays unread and undownloaded");
    view.ShowSetup();
    Check(view.Inspect().at("page") == "setup", "account setup page");
    {
      rimes::mail::MailStore failing(mail_root);
      failing.Load();
      failing.RecordError("ACCOUNT-1", "登录失败");
    }
    view.Reload();
    view.ShowSetup();
    SendMessageW(view.Handle(), WM_COMMAND, MAKEWPARAM(1057, BN_CLICKED), 0);
    state = view.Inspect();
    Check(state.at("page") == "setup" && state.at("setupAddress") == "reader@example.com" &&
              state.at("setupImap") == "imap.example.com" &&
              state.at("setupFeedback").get<std::string>().find("重新生成授权码") !=
                  std::string::npos &&
              state.at("status").get<std::string>().find("登录失败") != std::string::npos &&
              state.at("accounts") == 1 && state.at("rows").size() == 2,
          "重新授权 refills the failed account and keeps its cached mail");
    view.Back();
    view.Select("ACCOUNT-1/11");
    view.Protect();
    state = view.Inspect();
    Check(state.at("page") == "empty" && state.at("reader") == "", "a locked session hides mail text");
    view.SetEnabled(false);
    SendMessageW(view.Handle(), WM_COMMAND, MAKEWPARAM(1023, BN_CLICKED), 0);
    Check(staged.size() == 1, "a disabled Mail module never stages text");
  }
  DestroyWindow(parent);
}
void AutomaticClipboard(const std::filesystem::path& root) {
  Store store(root);
  workbench::Runtime runtime;
  DWORD sequence = 1;
  unsigned reads = 0;
  bool interactive = true;
  ClipboardContent content;
  content.opened = true; content.text = "Copied while Capsule is closed.";
  ClipboardSource source{[&] { return sequence; }, [&] { return interactive; },
      [&](HWND owner) {
        Check(owner == nullptr, "background history does not require a Capsule window");
        ++reads; return content;
      }};
  peripherals::Windows windows(runtime, root, {}, std::move(source));
  windows.ClipboardChanged();
  Check(!windows.Handle(false) && store.List(Module::Temporary).size() == 1 &&
        store.List(Module::Temporary)[0]["body"] == content.text,
        "a clipboard change is saved without opening Capsule or pressing collect");
  windows.ClipboardChanged();
  Check(reads == 1, "duplicate clipboard notification does not reread the same sequence");
  ++sequence; windows.ClipboardChanged();
  Check(store.List(Module::Temporary).size() == 1, "repeated identical copies do not duplicate history");
  content.text = "Next copy."; ++sequence; windows.ClipboardChanged();
  Check(store.List(Module::Temporary).size() == 2, "successive copies automatically append history");
  store.SetCollectClipboard(false);
  const auto before_pause = reads;
  content.text = "Paused copy."; ++sequence; windows.ClipboardChanged();
  Check(reads == before_pause && store.List(Module::Temporary).size() == 2,
        "explicit pause prevents clipboard reads and retains existing history");
  store.SetCollectClipboard(true);
  content.text = "Resumed copy."; ++sequence; windows.ClipboardChanged();
  Check(store.List(Module::Temporary).size() == 3, "new copies are collected after resuming");
  const auto before_protection = reads;
  windows.Protect(); ++sequence; content.text = "Locked copy."; windows.ClipboardChanged();
  Check(reads == before_protection, "locked session never reads clipboard contents");
  windows.Resume(); windows.ClipboardChanged();
  Check(reads == before_protection, "unlock skips clipboard data copied while protected");
  interactive = false; ++sequence; windows.ClipboardChanged();
  Check(reads == before_protection, "noninteractive desktop cannot observe clipboard contents");
  interactive = true; windows.Resume();
  store.Enable(Module::Temporary, false); ++sequence; windows.ClipboardChanged();
  Check(reads == before_protection, "disabled history module never reads clipboard contents");
  store.Enable(Module::Temporary, true);
  content = {}; content.opened = true; ++sequence; windows.ClipboardChanged();
  Check(store.List(Module::Temporary).size() == 3,
        "excluded or unsupported clipboard data returned empty by the reader is not recorded");
  content.text = "Copy after contention."; content.opened = false;
  ++sequence; windows.ClipboardChanged();
  Check(store.List(Module::Temporary).size() == 3, "busy clipboard schedules retry without losing history");
  content.opened = true; Sleep(120); windows.Tick();
  Check(store.List(Module::Temporary).size() == 4, "clipboard contention is retried automatically without collect action");
  const auto file = root / L"copied-file.bin";
  const std::string bytes("\0synthetic-file", 15);
  AtomicWrite(file, bytes);
  content = {}; content.opened = true; content.files = {file};
  ++sequence; windows.ClipboardChanged();
  const auto records = store.List(Module::Temporary);
  Check(records.size() == 5 && std::any_of(records.begin(), records.end(), [&](const auto& item) {
      return item.contains("asset") && ReadFile(store.Asset(item)) == bytes;
    }), "file copies are captured in the background with their original bytes");
}
void Routes() {
  workbench::Settings settings;
  settings.connections = {{"first", "First", "openai-compatible",
                           "https://example.invalid/v1", "model-a", ""},
                          {"second", "Second", "openai-compatible",
                           "https://example.invalid/v2", "model-b", ""}};
  workbench::SelectConnection(&settings, "first");
  {
    // Where 犀术AI is asked may change under a conversation; the sign-in it needs may not.
    auto account = settings;
    workbench::SyncServiceAi(&account, "https://one.invalid/v1", false);
    Check(workbench::SelectConnection(&account, workbench::kServiceAiConnection), "犀术AI is offered");
    const auto kept = FreezeRoute(account);
    workbench::SyncServiceAi(&account, "https://two.invalid/v1", false);
    Check(ResolveRoute(kept, account).base_url == "https://two.invalid/v1", "conversation follows the service");
    workbench::SyncServiceAi(&account, std::nullopt, false);
    Reject([&] { ResolveRoute(kept, account); }, "signed out, it cannot go on");
  }
  auto route = FreezeRoute(settings);
  workbench::SelectConnection(&settings, "second");
  Check(ResolveRoute(route, settings).active_connection == "first",
        "conversation does not follow global provider selection");
  settings.connections[0].model = "changed";
  Reject([&] { ResolveRoute(route, settings); },
         "changed model cannot silently reroute");
}
void TerminalTest() {
  TerminalScreen screen(40, 8);
  screen.Feed("hello\r\nworld\x1b[1;1HHi");
  Check(screen.Text().starts_with(L"Hillo"), "VT cursor addressing");
  screen.Feed("\x1b[2J\x1b[H\xe4\xbd");
  screen.Feed("\xa0");
  Check(screen.Text().starts_with(L"你"), "fragmented UTF8 decoded");
  screen.Feed("好\xf0\x9f\x98\x80");
  Check(screen.Text().starts_with(L"你好\xd83d\xde00"),
        "CJK cells do not inject spaces or split emoji surrogate pairs");
  screen.Feed("\x1b]52;c;not-a-clipboard-write\x07");
  Check(screen.Text().find(L"clipboard") == std::wstring::npos,
        "OSC commands are inert");
  Check(screen.Feed("\x1b[6n").find("R") != std::string::npos,
        "terminal cursor report");
  wchar_t system[MAX_PATH]{};
  GetSystemDirectoryW(system, MAX_PATH);
  Terminal terminal;
  terminal.Start(std::wstring(system) + L"\\cmd.exe", L"/d /q", system);
  terminal.Input("echo XSIME_CONPTY_READY\r");
  const auto deadline = GetTickCount64() + 8000;
  while (GetTickCount64() < deadline &&
         terminal.Output().find(L"XSIME_CONPTY_READY") == std::wstring::npos)
    Sleep(25);
  Check(terminal.Output().find(L"XSIME_CONPTY_READY") != std::wstring::npos,
        "real ConPTY receives input and renders output");
  terminal.Resize(80, 20);
  Check(terminal.Running(), "resize retains process");
  terminal.End();
  Check(!terminal.Running(), "explicit end stops process");
}
void Staging() {
  workbench::Runtime runtime;
  auto target = runtime.Register(GetCurrentProcessId() + 1, 1, 1);
  runtime.Focus(target);
  runtime.Toggle(target.process);
  runtime.Paste("existing");
  Check(runtime.StageExternal(" accepted"), "reviewed peripheral text stages");
  Check(runtime.Snapshot().at("source") == "existing accepted",
        "staging appends without deleting existing draft");
  Check(!runtime.Capturing(target),
        "staging grants no previous focus authority");
  runtime.Send(true);
  Check(runtime.Snapshot().at("source") == "existing accepted",
        "detached staging cannot deliver");
  Check(!runtime.StageExternal(std::string(workbench::Model::kLimit, 'x')),
        "oversized staging atomic rejection");
  runtime.Stop();
}
void Pump(peripherals::Windows& windows) {
  MSG msg{};
  while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
    if (!windows.HandleMessage(&msg)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }
  windows.Tick();
}
void ClipboardCardActions(const std::filesystem::path& root) {
  Store store(root);
  FixtureImage(store);
  const auto image = store.List(Module::Temporary)[0];
  workbench::Runtime runtime;
  const auto peer = GetCurrentProcessId() + 200;
  const auto target = runtime.Register(peer, 801, 901), other = runtime.Register(peer, 802, 902);
  PasteTarget native{reinterpret_cast<HWND>(1), reinterpret_cast<HWND>(2), peer, 99};
  DWORD sequence = 1;
  ULONGLONG now = 100;
  unsigned reads = 0, writes = 0, pastes = 0;
  unsigned archive_writes = 0;
  bool writable = true;
  PasteResult outcome = PasteResult::Sent;
  std::string copied;
  ClipboardSource source{[&] { return sequence; }, [] { return true; }, [&](HWND) {
    ++reads; ClipboardContent result; result.opened = true; result.text = "Fixture clipboard"; return result;
  }};
  ClipboardActions actions;
  actions.text = [&](HWND, const std::string& text, bool) -> ClipboardWriteResult {
    if (!writable) return {};
    copied = text; ++writes; return {true, ++sequence};
  };
  actions.asset = [&](HWND, Store& source_store, const Json& item) -> ClipboardWriteResult {
    if (!writable) return {};
    Check(ReadFile(source_store.Asset(item)) == ReadFile(store.Asset(image)), "copy uses selected image bytes");
    ++writes; return {true, ++sequence};
  };
  actions.archive = [&](HWND, Store& source_store, const Json& item) -> ClipboardWriteResult {
    if (!writable) return {};
    const auto formats = source_store.ClipboardFormats(item);
    Check(formats.size() == 3, "rich card copy sends all captured formats to the clipboard writer");
    ++archive_writes; ++writes; return {true, ++sequence};
  };
  actions.target = [&] { return native; };
  actions.now = [&] { return now; };
  actions.paste = [&](PasteTarget selected_target, DWORD selected_sequence) {
    if (sequence != selected_sequence) return PasteResult::ClipboardChanged;
    if (selected_target != native) return PasteResult::TargetChanged;
    ++pastes; return outcome;
  };
  peripherals::Windows windows(runtime, root, workbench::GenerateText, source, actions);
  const auto open = [&] {
    runtime.Focus(target);
    windows.Open(Module::Temporary);
    Check(runtime.PeripheralPasteTarget().target == target,
          "opening the fixture borrows its already focused TSF target without activating a user app");
  };
  const auto activate = [&] {
    const auto pane = windows.Handle(false);
    const auto scale = GetDpiForWindow(pane);
    SendMessageW(GetDlgItem(pane, 227), WM_LBUTTONDBLCLK, MK_LBUTTON,
                 MAKELPARAM(MulDiv(60, scale, 96), MulDiv(60, scale, 96)));
  };
  open();
  SendMessageW(windows.Handle(false), WM_COMMAND, 203, 0);
  auto toast = FindWindowW(L"XSIME.Clipboard.Feedback", L"已复制图片");
  Check(writes == 1 && pastes == 0 && !IsWindowVisible(windows.Handle(false)) &&
      toast && IsWindowVisible(toast) && (GetWindowLongPtrW(toast, GWL_EXSTYLE) & WS_EX_NOACTIVATE) &&
      (GetWindowLongPtrW(toast, GWL_EXSTYLE) & WS_EX_TRANSPARENT),
      "copy closes Capsule and displays a nonactivating click-through toast without pasting");
  windows.ClipboardChanged();
  Check(reads == 0 && store.List(Module::Temporary).size() == 1,
      "own writes are baselined instead of being collected again");
  SendMessageW(toast, WM_TIMER, 1, 0);
  Check(!IsWindowVisible(toast), "copy hint dismisses itself");
  open();
  Check(!IsWindowVisible(toast), "reopening hides the previous copy hint");
  activate();
  Check(writes == 2 && !IsWindowVisible(windows.Handle(false)) && pastes == 0,
      "image double-click copies and closes before dispatch");
  now += 49; windows.Tick(); Check(pastes == 0, "paste waits for closing to settle");
  now += 2; windows.Tick(); windows.Tick();
  Check(pastes == 1 && FindWindowW(L"XSIME.Clipboard.Feedback", L"已发送粘贴"),
      "one image activation dispatches once after closing");
  open(); activate(); runtime.Focus(other); runtime.Focus(target);
  now += 60; windows.Tick();
  Check(pastes == 1, "same-process field switch cancels queued paste even if focus returns");
  open(); activate(); ++sequence; now += 60; windows.Tick();
  Check(pastes == 1 && FindWindowW(L"XSIME.Clipboard.Feedback", L"剪贴板已变化 · 未粘贴"),
      "changed clipboard cancels pending paste with accurate feedback");
  open(); activate(); now += 1000; windows.Tick();
  Check(pastes == 1, "expired closing delay never dispatches late input");
  open(); activate(); windows.Protect(); now += 60; windows.Tick();
  Check(pastes == 1 && !IsWindowVisible(toast), "locking cancels queued paste and hides feedback");
  windows.Resume(); open(); activate();
  // Reopen detached: this fixture's synthetic peer never owns the real desktop
  // foreground, so an actively borrowed rail would correctly cancel on Tick.
  const auto saved_native = native; native = {};
  windows.Open(Module::Temporary); native = saved_native;
  now += 60; windows.Tick();
  Check(pastes == 1 && IsWindowVisible(windows.Handle(false)), "reopening cancels the previous activation");
  runtime.ReleasePeripheral();
  const auto before_detached = writes; activate();
  Check(writes == before_detached + 1 && pastes == 1 && !IsWindowVisible(windows.Handle(false)),
      "detached image activation copies and closes without inventing focus authority");
  open(); writable = false;
  SendMessageW(windows.Handle(false), WM_COMMAND, 203, 0);
  Check(IsWindowVisible(windows.Handle(false)) && !IsWindowVisible(toast),
      "failed clipboard write keeps the card visible without a success hint");
  writable = true;
  const auto note = store.Save({{"module", "notes"}, {"title", "Saved note"}, {"body", "Exact note contents"}});
  windows.Open(Module::Notes);
  SendMessageW(windows.Handle(false), WM_COMMAND, 203, 0); windows.ClipboardChanged();
  Check(copied == "Exact note contents" && !IsWindowVisible(windows.Handle(false)) && reads == 0 &&
      store.Get(note.at("id")) == note && store.List(Module::Temporary).size() == 1,
      "saved card copy preserves exact content, saved ordering and separate Recent history");
  ClipboardContent rich; rich.opened = true; rich.text = "Rich card plain text";
  const auto wide = workbench::Wide(rich.text);
  rich.formats = {{"CF_UNICODETEXT", std::string(reinterpret_cast<const char*>(wide.c_str()), (wide.size() + 1) * sizeof(wchar_t))},
                  {"HTML Format", "<b>Rich card plain text</b>"}, {"Rich Text Format", "{\\rtf1 Rich card plain text}"}};
  store.RecordClipboard(rich);
  open(); SendMessageW(windows.Handle(false), WM_COMMAND, 203, 0);
  Check(archive_writes == 1 && !IsWindowVisible(windows.Handle(false)),
        "rich history card copy restores its archive and keeps copy-close behavior");
  open(); SendMessageW(windows.Handle(false), WM_COMMAND, 218, 0);
  Check(store.List(Module::Notes)[0].contains("clipboard") &&
        store.ClipboardFormats(store.List(Module::Notes)[0]).size() == 3,
        "saving a rich history card to Capsule keeps its full archive, not only the text preview");
  open(); const auto before_rich_insert = writes;
  const auto before_rich_paste = pastes;
  SendMessageW(windows.Handle(false), WM_COMMAND, 238, 0);
  Check(writes == before_rich_insert + 1 && archive_writes == 2 && !IsWindowVisible(windows.Handle(false)),
        "rich card activation restores every format and closes before native paste");
  now += 60; windows.Tick();
  Check(pastes == before_rich_paste + 1, "rich card activation preserves formatting through guarded native paste");
  const auto plain = store.RecordClipboardText("Ordinary plain text");
  open();
  // Reopening intentionally preserves the selected rich card. Select this
  // fixture's new record explicitly rather than depending on insertion order.
  const auto rows = store.List(Module::Temporary);
  std::size_t plain_index = 0;
  while (plain_index < rows.size() && rows[plain_index].at("id") != plain.at("id")) ++plain_index;
  Check(plain_index < rows.size(), "new plain-text card is present in the fixture's history");
  const auto pane = windows.Handle(false), list = GetDlgItem(pane, 102);
  Check(SendMessageW(list, LB_SETCURSEL, plain_index, 0) != LB_ERR,
        "fixture explicitly selects the plain-text card");
  SendMessageW(pane, WM_COMMAND, MAKEWPARAM(102, LBN_SELCHANGE), reinterpret_cast<LPARAM>(list));
  const auto before_text_insert = writes;
  SendMessageW(windows.Handle(false), WM_COMMAND, 238, 0);
  Check(writes == before_text_insert && !runtime.PeripheralPasteTarget(),
        "plain text activation reserves TSF delivery without replacing the system clipboard");
  auto delivery = runtime.Control({{"op", "wait"}, {"session", 801}}, peer);
  if (delivery.value("kind", "") == "capture")
    delivery = runtime.Control({{"op", "wait"}, {"session", 801}}, peer);
  Check(delivery.value("kind", "") == "deliver" && delivery.value("text", "") == "Ordinary plain text" &&
        delivery.value("context", 0ULL) == 901ULL,
        "plain card activation queues its exact text for the borrowed context");
  runtime.Stop();
}
void CapsuleCancellation(const std::filesystem::path& root) {
  Store store(root);
  store.RecordClipboardText("First"); store.RecordClipboardText("Second");
  workbench::Runtime runtime;
  const ClipboardSource source{[] { return DWORD{5}; }, [] { return true; },
                               [](HWND) { return ClipboardContent{}; }};
  peripherals::Windows windows(runtime, root, {}, source);
  windows.Open();
  const auto pane = windows.Handle(false), search = GetDlgItem(pane, 100);
  Check(GetFocus() == search, "first detached invocation immediately focuses Capsule search");
  SendMessageW(search, WM_CHAR, 'S', 0);
  Check(GetWindowTextLengthW(search) == 1 && SendMessageW(GetDlgItem(pane, 102), LB_GETCOUNT, 0, 0) == 2,
        "typing immediately updates Capsule search");
  SetWindowTextW(search, L"");
  MSG key{}; key.hwnd = search; key.message = WM_KEYDOWN; key.wParam = VK_RIGHT;
  Check(windows.HandleMessage(&key) && SendMessageW(GetDlgItem(pane, 102), LB_GETCURSEL, 0, 0) == 1,
        "navigation is ready on first invocation without clicking a card");
  const auto outside = CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", L"isolated outside fixture",
      WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
  MSG click{}; click.hwnd = search; click.message = WM_LBUTTONDOWN;
  windows.HandleMessage(&click);
  MSG dismiss{};
  Check(!PeekMessageW(&dismiss, pane, OutsideClick::kDismiss, OutsideClick::kDismiss, PM_REMOVE),
        "clicking inside Capsule does not schedule dismissal");
  const auto owned = CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", L"owned popup fixture",
      WS_POPUP, 0, 0, 10, 10, pane, nullptr, GetModuleHandleW(nullptr), nullptr);
  click.hwnd = owned; windows.HandleMessage(&click);
  Check(!PeekMessageW(&dismiss, pane, OutsideClick::kDismiss, OutsideClick::kDismiss, PM_REMOVE),
        "owned popup interaction belongs to Capsule and does not cancel it");
  DestroyWindow(owned);
  click.hwnd = outside;
  Check(!windows.HandleMessage(&click) &&
      PeekMessageW(&dismiss, pane, OutsideClick::kDismiss, OutsideClick::kDismiss, PM_REMOVE),
      "outside click schedules cancel while preserving the original mouse event");
  DispatchMessageW(&dismiss);
  Check(!IsWindowVisible(pane) && store.List(Module::Temporary).size() == 2,
        "outside click hides the rail without consuming or deleting content");
  windows.Open(); windows.HandleMessage(&click);
  Check(PeekMessageW(&dismiss, pane, OutsideClick::kDismiss, OutsideClick::kDismiss, PM_REMOVE) != FALSE,
        "second invocation has its own cancellation generation");
  SendMessageW(pane, WM_CLOSE, 0, 0); windows.Open(); DispatchMessageW(&dismiss);
  Check(IsWindowVisible(pane), "old queued outside click cannot cancel a new invocation");
  windows.SetCollectClipboard(false);
  Check(!Store(root).CollectClipboard(), "settings pause is persisted immediately");
  windows.SetCollectClipboard(true); windows.ClipboardChanged();
  Check(Store(root).CollectClipboard() && store.List(Module::Temporary).size() == 2,
        "settings resume baselines clipboard instead of importing paused content");
  SendMessageW(pane, WM_CLOSE, 0, 0);
  const auto peer = GetCurrentProcessId() + 300;
  const auto target = runtime.Register(peer, 991, 992); runtime.Focus(target);
  ClipboardActions actions;
  actions.target = [&] { return PasteTarget{outside, outside, peer, 1}; };
  peripherals::Windows bound(runtime, root, {}, source, actions);
  const auto foreground = GetForegroundWindow(); bound.Open();
  Check(runtime.Capturing(target) && GetForegroundWindow() == foreground &&
      (GetWindowLongPtrW(bound.Handle(false), GWL_EXSTYLE) & WS_EX_NOACTIVATE),
      "trusted target gives immediate borrowed input without activating Capsule");
  click.hwnd = outside; bound.HandleMessage(&click);
  Check(PeekMessageW(&dismiss, bound.Handle(false), OutsideClick::kDismiss, OutsideClick::kDismiss, PM_REMOVE),
        "clicking the original target also counts as cancellation");
  DispatchMessageW(&dismiss);
  Check(!runtime.Capturing(target) && !IsWindowVisible(bound.Handle(false)),
        "outside cancellation releases the exact TSF input lease");
  bound.Open(); runtime.ReleasePeripheral(); bound.Tick();
  Check(!IsWindowVisible(bound.Handle(false)), "losing the borrowed input lease dismisses the rail");
  DestroyWindow(outside); runtime.Stop();
}
void CapsuleNavigation(const std::filesystem::path& root, bool native_click = false) {
  struct NativeTrace {
    struct Event {
      const char* kind = "";
      ULONGLONG time = 0;
      UINT message = 0;
      WPARAM wp = 0;
      LPARAM lp = 0;
      POINT point{};
      ULONG_PTR marker = 0;
      HWND hit = nullptr, foreground = nullptr;
      DWORD process = 0;
      RECT bounds{};
      wchar_t name[128]{};
      BOOL visible = FALSE;
    };
    HWND pane = nullptr;
    HHOOK hook = nullptr;
    std::vector<Event>& events;
    static NativeTrace*& Active() { static thread_local NativeTrace* active = nullptr; return active; }
    NativeTrace(HWND window, std::vector<Event>& values) : pane(window), events(values) {
      Check(SetWindowSubclass(pane, Window, 79, reinterpret_cast<DWORD_PTR>(this)) != FALSE,
            "native fixture installs window tracing");
      Active() = this;
      hook = SetWindowsHookExW(WH_MOUSE_LL, Mouse, GetModuleHandleW(nullptr), 0);
      if (!hook) {
        Active() = nullptr;
        RemoveWindowSubclass(pane, Window, 79);
        throw std::runtime_error("native fixture installs independent mouse tracing");
      }
      Event event; event.kind = "start"; Hit(event, pane); Record(event);
    }
    ~NativeTrace() {
      if (hook) UnhookWindowsHookEx(hook);
      RemoveWindowSubclass(pane, Window, 79);
      Active() = nullptr;
    }
    static void Hit(Event& event, HWND window) {
      event.hit = window;
      GetClassNameW(window, event.name, 128);
      GetWindowThreadProcessId(window, &event.process);
      const auto previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
      GetWindowRect(window, &event.bounds);
      if (previous) SetThreadDpiAwarenessContext(previous);
    }
    void Record(Event event) {
      event.time = GetTickCount64();
      event.foreground = GetForegroundWindow();
      event.visible = IsWindowVisible(pane);
      // Preallocated storage avoids I/O or allocation inside the input hook.
      if (events.size() < events.capacity()) events.push_back(event);
    }
    void Inject(int id, POINT physical, HWND button) {
      Event event; event.kind = "inject"; event.message = static_cast<UINT>(id); event.point = physical;
      Hit(event, button); Record(event);
    }
    void Pointer(int id, POINT physical, HWND hit, bool moved, bool read) {
      Event event; event.kind = "pointer"; event.message = static_cast<UINT>(id); event.point = physical;
      event.wp = moved; event.lp = read; Hit(event, hit); Record(event);
    }
    static void Print(const std::vector<Event>& events) {
      for (const auto& event : events)
        std::cout << "TRACE " << event.kind << "=" << event.message << " time=" << event.time
                  << " wp=" << event.wp << " lp=" << event.lp
                  << " raw=" << event.point.x << "," << event.point.y << " marker=" << event.marker
                  << " hwnd=" << reinterpret_cast<std::uintptr_t>(event.hit)
                  << " class=" << workbench::Utf8(event.name) << " pid=" << event.process
                  << " bounds=" << event.bounds.left << "," << event.bounds.top << ","
                  << event.bounds.right << "," << event.bounds.bottom
                  << " foreground=" << reinterpret_cast<std::uintptr_t>(event.foreground)
                  << " visible=" << event.visible << '\n';
    }
    static LRESULT CALLBACK Mouse(int code, WPARAM message, LPARAM data) {
      if (code == HC_ACTION && Active() &&
          (message == WM_LBUTTONDOWN || message == WM_LBUTTONUP || message == WM_LBUTTONDBLCLK)) {
        const auto& input = *reinterpret_cast<const MSLLHOOKSTRUCT*>(data);
        Event event; event.kind = "mouse"; event.message = static_cast<UINT>(message);
        event.point = input.pt; event.marker = input.dwExtraInfo;
        Hit(event, OutsideClick::HitTest(input.pt));
        Active()->Record(event);
      }
      return CallNextHookEx(nullptr, code, message, data);
    }
    static LRESULT CALLBACK Window(HWND hwnd, UINT message, WPARAM wp, LPARAM lp,
                                   UINT_PTR, DWORD_PTR data) {
      if (message == WM_ACTIVATE || message == WM_SHOWWINDOW || message == OutsideClick::kDismiss) {
        Event event; event.kind = "window"; event.message = message; event.wp = wp; event.lp = lp;
        Hit(event, message == WM_ACTIVATE ? reinterpret_cast<HWND>(lp) : hwnd);
        reinterpret_cast<NativeTrace*>(data)->Record(event);
      }
      return DefSubclassProc(hwnd, message, wp, lp);
    }
  };
  std::vector<NativeTrace::Event> trace_events;
  trace_events.reserve(2048);
  struct TraceDump {
    std::vector<NativeTrace::Event>& events;
    ~TraceDump() { NativeTrace::Print(events); }
  } trace_dump{trace_events};
  struct MouseCycle {
    HWND target;
    ULONG_PTR marker;
    unsigned down = 0, up = 0;
    unsigned any_down = 0, any_up = 0;
    ULONG_PTR actual_marker = 0;
    UINT down_message = 0;
    POINT up_point{};
    bool outside = false;
    ~MouseCycle() { RemoveWindowSubclass(target, Observe, 78); }
    static LRESULT CALLBACK Observe(HWND hwnd, UINT message, WPARAM wp, LPARAM lp,
                                    UINT_PTR, DWORD_PTR data) {
      auto& cycle = *reinterpret_cast<MouseCycle*>(data);
      if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) ++cycle.any_down;
      if (message == WM_LBUTTONUP) ++cycle.any_up;
      if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK || message == WM_LBUTTONUP)
        cycle.actual_marker = static_cast<ULONG_PTR>(GetMessageExtraInfo());
      if (static_cast<ULONG_PTR>(GetMessageExtraInfo()) == cycle.marker) {
        if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
          ++cycle.down; cycle.down_message = message;
        }
        if (message == WM_LBUTTONUP) {
          ++cycle.up; cycle.up_point = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        }
      }
      if (cycle.outside && message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
      return DefSubclassProc(hwnd, message, wp, lp);
    }
  };
  struct PointerClip {
    RECT previous{};
    bool saved = false;
    explicit PointerClip(POINT point) {
      saved = GetClipCursor(&previous) != FALSE;
      RECT pixel{point.x, point.y, point.x + 1, point.y + 1};
      if (!saved || !ClipCursor(&pixel)) throw std::runtime_error("cannot confine fixture mouse input");
    }
    ~PointerClip() { if (saved) ClipCursor(&previous); }
  };
  ULONG_PTR input_marker = 0x58534900;
  const auto inject_click = [](POINT screen, ULONG_PTR marker) {
    const auto width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const auto height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    const auto normalized = [](LONG position, int origin, int span) {
      return static_cast<LONG>(((static_cast<std::int64_t>(position) - origin) * 2 + 1) * 65536 / (span * 2));
    };
    INPUT input[2]{};
    for (auto& event : input) {
      event.type = INPUT_MOUSE;
      event.mi.dx = normalized(screen.x, GetSystemMetrics(SM_XVIRTUALSCREEN), width);
      event.mi.dy = normalized(screen.y, GetSystemMetrics(SM_YVIRTUALSCREEN), height);
      event.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
      event.mi.dwExtraInfo = marker;
    }
    input[0].mi.dwFlags |= MOUSEEVENTF_LEFTDOWN;
    input[1].mi.dwFlags |= MOUSEEVENTF_LEFTUP;
    // Move and click in the same input batch; a later cursor move must not
    // redirect an already queued click to a different desktop window.
    return SendInput(2, input, sizeof(INPUT)) == 2;
  };
  struct PointerRestore {
    POINT saved{};
    bool enabled;
    explicit PointerRestore(bool value) : enabled(value) { GetCursorPos(&saved); }
    ~PointerRestore() { if (enabled) SetCursorPos(saved.x, saved.y); }
  } pointer_restore(native_click);
  // Exercise the real mouse route. WM_COMMAND alone skips HandleMessage's
  // dialog preprocessing and the button's focus/capture/default processing.
  const std::vector<std::vector<std::string>> kinds{
      {"text", "image", "other"}, {"image", "video"},
      {"bullet", "markdown", "text"},
      {"literature", "document", "project", "skill", "other"},
      {"login", "key", "other"}};
  for (const bool borrowed : {false, true}) {
    const auto scenario = borrowed ? "borrowed" : "detached";
    const auto directory = root / workbench::Wide(scenario);
    Store store(directory);
    for (unsigned module = 0; module < kinds.size(); ++module)
      for (const auto& kind : kinds[module])
        store.Save({{"module", kModuleIds[module]}, {"kind", kind},
                    {"title", std::string(kModuleIds[module]) + "-" + kind},
                    {"body", "isolated navigation fixture"}});
    workbench::Runtime runtime;
    const auto peer = GetCurrentProcessId() + 301;
    const auto target = runtime.Register(peer, 993, 994);
    const auto other = runtime.Register(peer, 995, 996);
    if (borrowed) runtime.Focus(target);
    const ClipboardSource source{[] { return DWORD{5}; }, [] { return true; },
                                 [](HWND) { return ClipboardContent{}; }};
    ClipboardActions actions;
    actions.target = [&] {
      return borrowed ? PasteTarget{reinterpret_cast<HWND>(1),
                                    reinterpret_cast<HWND>(2), peer, 1}
                      : PasteTarget{};
    };
    peripherals::Windows windows(runtime, directory, {}, source, actions);
    windows.Open(Module::Temporary);
    const auto pane = windows.Handle(false);
    auto trace = std::make_unique<NativeTrace>(pane, trace_events);
    const auto lease = runtime.PeripheralPasteTarget();
    const auto opening = runtime.Snapshot().at("opening_revision");
    const auto foreground = GetForegroundWindow();
    const auto require = [&](bool ok, const std::string& step) {
      if (!ok) throw std::runtime_error(std::string("Capsule navigation ") +
                                       scenario + ": " + step);
    };
    require(IsWindowVisible(pane) && static_cast<bool>(lease) == borrowed,
            "fixture opens with the expected input lease");
    require(!borrowed || lease.target == target,
            "fixture borrows the exact target");
    const auto check_lease = [&] {
      const auto current = runtime.PeripheralPasteTarget();
      require(current.target == lease.target &&
                  current.focus_revision == lease.focus_revision &&
                  runtime.Snapshot().at("opening_revision") == opening &&
                  runtime.Capturing(target) == borrowed &&
                  !runtime.Capturing(other),
              "internal navigation must not replace or release the target lease");
      require(!borrowed || GetForegroundWindow() == foreground,
              "borrowed navigation must not activate Capsule");
    };
    const auto drain = [&] {
      // Do not Tick a synthetic external process: BorrowedInput correctly
      // rejects a peer that does not own the desktop foreground. Dispatch
      // queued messages without that probe. Native input uses the production
      // thread-wide queue; per-HWND filtering would reorder cancellation and
      // input to the external fixture window.
      MSG queued{};
      unsigned count = 0;
      while (PeekMessageW(&queued, native_click ? nullptr : pane, 0, 0, PM_REMOVE)) {
        require(++count < 4096, "message queue settles");
        if (!windows.HandleMessage(&queued)) {
          TranslateMessage(&queued);
          DispatchMessageW(&queued);
        }
      }
    };
    if (!borrowed) {
      SendMessageW(pane, WM_ACTIVATE, WA_INACTIVE, 0);
      drain();
      require(IsWindowVisible(pane),
              "transient deactivation without a destination does not cancel the next internal click");
      check_lease();
    }
    const auto click = [&](int id) {
      const auto button = GetDlgItem(pane, id);
      require(button && IsWindowVisible(button) && IsWindowEnabled(button),
              "navigation control is visible and enabled: " + std::to_string(id));
      RECT rect{};
      GetClientRect(button, &rect);
      POINT point{(rect.right - rect.left) / 2, (rect.bottom - rect.top) / 2};
      POINT screen = point;
      ClientToScreen(button, &screen);
      const auto ui_dpi = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_UNAWARE);
      const auto hit = OutsideClick::HitTest(screen);
      const bool restored = AreDpiAwarenessContextsEqual(GetThreadDpiAwarenessContext(), DPI_AWARENESS_CONTEXT_UNAWARE);
      SetThreadDpiAwarenessContext(ui_dpi);
      if (hit != button || !restored) {
        wchar_t hit_class[128]{};
        DWORD hit_process = 0;
        GetClassNameW(hit, hit_class, 128);
        GetWindowThreadProcessId(hit, &hit_process);
        RECT expected_rect{}, actual_rect{};
        GetWindowRect(button, &expected_rect);
        GetWindowRect(hit, &actual_rect);
        const auto bounds = [](const RECT& value) {
          return std::to_string(value.left) + "," + std::to_string(value.top) + "," +
              std::to_string(value.right) + "," + std::to_string(value.bottom);
        };
        require(false, "physical tab hit testing survives the hook's unaware DPI context: " + std::to_string(id) +
            " (point=" + std::to_string(screen.x) + "," + std::to_string(screen.y) +
            ", expected=" + bounds(expected_rect) + ", hit=" + bounds(actual_rect) +
            ", class=" + workbench::Utf8(hit_class) + ", pid=" + std::to_string(hit_process) +
            ", fixturePid=" + std::to_string(GetCurrentProcessId()) +
            ", restored=" + std::to_string(restored) + ", dpi=" + std::to_string(GetDpiForWindow(pane)) + ")");
      }
      trace->Inject(id, screen, button);
      if (native_click) {
        PointerClip clip(screen);
        MouseCycle cycle{button, ++input_marker};
        require(SetWindowSubclass(button, MouseCycle::Observe, 78,
                                  reinterpret_cast<DWORD_PTR>(&cycle)) != FALSE,
                "fixture observes the complete native button click");
        POINT actual{};
        const bool moved = SetCursorPos(screen.x, screen.y) != FALSE;
        const bool read = GetPhysicalCursorPos(&actual) != FALSE;
        const auto pointer_hit = OutsideClick::HitTest(actual);
        trace->Pointer(id, actual, pointer_hit, moved, read);
        require(moved && read &&
                    actual.x == screen.x && actual.y == screen.y &&
                    pointer_hit == button,
                "native pointer targets only the fixture button: " + std::to_string(id));
        require(inject_click(screen, cycle.marker), "native fixture mouse input accepted");
        const auto until = GetTickCount64() + 1000;
        do {
          drain();
          if (cycle.up && GetCapture() == nullptr) break;
          Sleep(1);
        } while (GetTickCount64() < until);
        require(cycle.down == 1 && cycle.up == 1 && GetCapture() == nullptr,
                "native button completes down/up and releases capture: " + std::to_string(id) +
                    " (down=" + std::to_string(cycle.down) + ", up=" + std::to_string(cycle.up) +
                    ", capture=" + std::to_string(GetCapture() != nullptr) + ", downMessage=" +
                    std::to_string(cycle.down_message) + ", upAt=" + std::to_string(cycle.up_point.x) +
                    "," + std::to_string(cycle.up_point.y) + ", anyDown=" + std::to_string(cycle.any_down) +
                    ", anyUp=" + std::to_string(cycle.any_up) + ", marker=" + std::to_string(cycle.actual_marker) + ")");
        require(IsWindowVisible(pane), "native click must not close Capsule: " + std::to_string(id));
        check_lease();
        return;
      }
      for (const auto message : {WM_LBUTTONDOWN, WM_LBUTTONUP}) {
        MSG mouse{};
        mouse.hwnd = button;
        mouse.message = message;
        mouse.wParam = message == WM_LBUTTONDOWN ? MK_LBUTTON : 0;
        mouse.lParam = MAKELPARAM(point.x, point.y);
        mouse.pt = screen;
        mouse.time = GetTickCount();
        if (!windows.HandleMessage(&mouse)) DispatchMessageW(&mouse);
        drain();
        require(IsWindowVisible(pane),
                "internal mouse event must not close Capsule: " + std::to_string(id));
        check_lease();
      }
      require(GetCapture() != button, "button releases mouse capture after click");
    };
    const auto check_rows = [&](unsigned module, const std::string& kind) {
      require(Store(directory).CapsuleSelection() == static_cast<Module>(module),
              "navigation immediately persists the selected module");
      const auto list = GetDlgItem(pane, 102);
      std::vector<std::wstring> actual, expected;
      const auto count = SendMessageW(list, LB_GETCOUNT, 0, 0);
      require(count != LB_ERR, "visible card projection has a list model");
      for (LRESULT index = 0; index < count; ++index) {
        const auto length = SendMessageW(list, LB_GETTEXTLEN, index, 0);
        require(length >= 0 && length < 1024, "card title is bounded");
        std::wstring title(static_cast<std::size_t>(length) + 1, L'\0');
        SendMessageW(list, LB_GETTEXT, index, reinterpret_cast<LPARAM>(title.data()));
        title.resize(static_cast<std::size_t>(length));
        actual.push_back(std::move(title));
      }
      for (const auto& candidate : kinds[module])
        if (kind.empty() || candidate == kind)
          expected.push_back(workbench::Wide(std::string(kModuleIds[module]) + "-" + candidate));
      std::sort(actual.begin(), actual.end());
      std::sort(expected.begin(), expected.end());
      require(actual == expected,
              "card results match module/category: " + std::string(kModuleIds[module]) + "/" + kind);
    };
    for (unsigned module = 0; module < kinds.size(); ++module) {
      click(300 + static_cast<int>(module));
      check_rows(module, "");
      for (unsigned category = 0; category < kinds[module].size(); ++category) {
        click(241 + static_cast<int>(category));
        check_rows(module, kinds[module][category]);
      }
      click(240);
      check_rows(module, "");
    }
    // Also cross the last-to-first boundary through the horizontal tabs.
    click(300);
    check_rows(0, "");
    if (native_click) {
      RECT frame{}; GetWindowRect(pane, &frame);
      const auto outside = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
          L"STATIC", L"Capsule outside-click fixture", WS_POPUP | WS_VISIBLE | SS_NOTIFY,
          frame.left, frame.top - 50, 60, 40, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
      MouseCycle cycle{outside, ++input_marker}; cycle.outside = true;
      require(SetWindowSubclass(outside, MouseCycle::Observe, 78,
                                reinterpret_cast<DWORD_PTR>(&cycle)) != FALSE,
              "outside fixture observes mouse input");
      require(GetCapture() == nullptr, "previous button has released capture before the external click");
      const POINT point{frame.left + 20, frame.top - 30};
      PointerClip clip(point);
      POINT actual{};
      require(SetCursorPos(point.x, point.y) && GetPhysicalCursorPos(&actual) &&
                  actual.x == point.x && actual.y == point.y &&
                  OutsideClick::HitTest(actual) == outside,
              "external click targets only the fixture window");
      require(inject_click(point, cycle.marker), "outside fixture click accepted");
      // Wait for both cancellation and the complete marked click. SendInput
      // only queues events; do not move the pointer while a button holds capture.
      const auto until = GetTickCount64() + 1000;
      do {
        drain();
        if (!IsWindowVisible(pane) && cycle.up && !runtime.PeripheralPasteTarget()) break;
        Sleep(1);
      } while (GetTickCount64() < until);
      DestroyWindow(outside);
      require(!IsWindowVisible(pane) && cycle.down == 1 && cycle.up == 1 && !runtime.PeripheralPasteTarget(),
              "real outside click closes Capsule, releases the lease, and reaches its target" +
                  std::string(" (visible=") + std::to_string(IsWindowVisible(pane) != FALSE) +
                  ", down=" + std::to_string(cycle.down) + ", up=" + std::to_string(cycle.up) + ", lease=" +
                  std::to_string(static_cast<bool>(runtime.PeripheralPasteTarget())) + ")");
    }
    SendMessageW(pane, WM_CLOSE, 0, 0);
    require(!IsWindowVisible(pane) && !runtime.PeripheralPasteTarget(),
            "explicit close releases the fixture lease");
    runtime.Stop();
  }
}
void CaptureUI(HWND hwnd, const std::filesystem::path& path,
               IWICImagingFactory* imaging) {
  std::wcout << L"render " << path.filename().wstring() << L"\n";
  const auto dpi = GetDpiForWindow(hwnd);
  RECT client{};
  GetClientRect(hwnd, &client);
  struct Bounds {
    RECT client;
    bool valid = true;
  } bounds{client};
  std::vector<RECT> occupied;
  for (auto child = GetWindow(hwnd, GW_CHILD); child;
       child = GetWindow(child, GW_HWNDNEXT))
    if (IsWindowVisible(child)) {
      RECT r{};
      GetWindowRect(child, &r);
      MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&r), 2);
      wchar_t name[64]{};
      GetClassNameW(child, name, 64);
      if (std::wstring(name) == L"ComboBox")
        r.bottom = (std::min)(r.bottom, r.top + MulDiv(30, dpi, 96));
      for (const auto& previous : occupied) {
        RECT overlap{};
        if (!IsWindowVisible(GetDlgItem(hwnd, 228)) &&
            IntersectRect(&overlap, &r, &previous))
          std::wcerr << L"overlap control " << GetDlgCtrlID(child) << L" "
                     << r.left << L"," << r.top << L"," << r.right << L","
                     << r.bottom << L" with " << previous.left << L","
                     << previous.top << L"," << previous.right << L","
                     << previous.bottom << L"\n";
        Check(IsWindowVisible(GetDlgItem(hwnd, 228)) ||
                  !IntersectRect(&overlap, &r, &previous),
              "visible native controls never overlap");
      }
      occupied.push_back(r);
    }
  EnumChildWindows(
      hwnd,
      [](HWND child, LPARAM data) -> BOOL {
        auto& b = *reinterpret_cast<Bounds*>(data);
        if (!IsWindowVisible(child)) return TRUE;
        RECT r{};
        GetWindowRect(child, &r);
        MapWindowPoints(nullptr, GetParent(child), reinterpret_cast<POINT*>(&r),
                        2);
        wchar_t name[64]{};
        GetClassNameW(child, name, 64);
        // Message panels live in a clipped scroll document. Their children
        // must fit the panel; the panel itself may extend beyond the viewport.
        if (std::wstring(name) == L"RIMES.MessagePanel") return TRUE;
        RECT parent_client{};
        GetClientRect(GetParent(child), &parent_client);
        if (std::wstring(name) == L"ComboBox") r.bottom = r.top + 30;
        if (r.left < 0 || r.top < 0 || r.right > parent_client.right ||
            r.bottom > parent_client.bottom) {
          std::wcerr << L"outside control " << GetDlgCtrlID(child) << L" "
                     << name << L": " << r.left << L"," << r.top << L","
                     << r.right << L"," << r.bottom << L" client "
                     << b.client.right << L"," << b.client.bottom << L"\n";
          b.valid = false;
        }
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&bounds));
  Check(bounds.valid, "native control remains within resized client");
  Canvas canvas(client.right, client.bottom);
  SendMessageW(hwnd, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(canvas.dc),
               PRF_CLIENT | PRF_ERASEBKGND);
  std::vector<HWND> children;
  for (auto child = GetWindow(hwnd, GW_CHILD); child;
       child = GetWindow(child, GW_HWNDNEXT))
    children.push_back(child);
  for (auto it = children.rbegin(); it != children.rend(); ++it) {
    auto child = *it;
    if (IsWindowVisible(child)) {
      RECT r{};
      GetWindowRect(child, &r);
      MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&r), 2);
      auto saved = SaveDC(canvas.dc);
      SetViewportOrgEx(canvas.dc, r.left, r.top, nullptr);
      wchar_t kind[32]{};
      GetClassNameW(child, kind, 32);
      if (_wcsicmp(kind, L"BUTTON") == 0 &&
          (GetWindowLongPtrW(child, GWL_STYLE) & BS_TYPEMASK) == BS_OWNERDRAW) {
        // WM_PRINT can reuse a composited button's previous surface. Render
        // through its real owner-draw handler so this export sees live state.
        DRAWITEMSTRUCT draw{};
        draw.CtlType = ODT_BUTTON;
        draw.CtlID = static_cast<UINT>(GetDlgCtrlID(child));
        draw.itemAction = ODA_DRAWENTIRE;
        draw.itemState = IsWindowEnabled(child) ? 0 : ODS_DISABLED;
        draw.hwndItem = child;
        draw.hDC = canvas.dc;
        GetClientRect(child, &draw.rcItem);
        SendMessageW(hwnd, WM_DRAWITEM, draw.CtlID,
                     reinterpret_cast<LPARAM>(&draw));
      } else {
        SendMessageW(child, WM_PRINT, reinterpret_cast<WPARAM>(canvas.dc),
                     PRF_CLIENT | PRF_ERASEBKGND | PRF_CHILDREN);
      }
      RestoreDC(canvas.dc, saved);
    }
  }
  bool varied = false;
  const auto first = GetPixel(canvas.dc, 0, 0);
  for (int y = 0; y < client.bottom && !varied; y += 11)
    for (int x = 0; x < client.right; x += 11)
      if (GetPixel(canvas.dc, x, y) != first) {
        varied = true;
        break;
      }
  Check(varied, "export must contain actual native controls");
  canvas.Save(path, imaging);
}
void SizeClient(HWND hwnd, int width, int height) {
  const auto dpi = GetDpiForWindow(hwnd);
  RECT r{0, 0, MulDiv(width, dpi, 96), MulDiv(height, dpi, 96)};
  AdjustWindowRectExForDpi(
      &r, static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE)), FALSE,
      static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)), dpi);
  SetWindowPos(hwnd, nullptr, 50, 50, r.right - r.left, r.bottom - r.top,
               SWP_NOZORDER | SWP_NOACTIVATE);
}
COLORREF SurfacePixel(HWND window) {
  RECT r{};
  GetClientRect(window, &r);
  auto dc = GetDC(window);
  auto frame = CreateCompatibleDC(dc);
  auto bitmap = CreateCompatibleBitmap(dc, r.right, r.bottom);
  auto old = SelectObject(frame, bitmap);
  SendMessageW(window, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(frame),
               PRF_CLIENT);
  const auto pixel = GetPixel(frame, 2, 2);
  SelectObject(frame, old);
  DeleteObject(bitmap);
  DeleteDC(frame);
  ReleaseDC(window, dc);
  return pixel;
}
void CapsuleReopening(const std::filesystem::path& root) {
  Store store(root);
  store.Save({{"module", "temporary"}, {"kind", "text"},
              {"title", "Recent fixture"}, {"body", "clipboard history"}});
  store.Save({{"module", "notes"}, {"kind", "bullet"},
              {"title", "Notes fixture"}, {"body", "saved note"}});
  workbench::Runtime runtime;
  const ClipboardSource clipboard{[] { return DWORD{1}; }, [] { return true; },
                                  [](HWND) { return ClipboardContent{}; }};
  auto displayed = [](HWND pane, const wchar_t* title) {
    wchar_t text[128]{};
    SendMessageW(GetDlgItem(pane, 102), LB_GETTEXT, 0,
                 reinterpret_cast<LPARAM>(text));
    return IsWindowVisible(pane) && std::wstring(text) == title;
  };
  {
    peripherals::Windows windows(runtime, root, workbench::GenerateText, clipboard);
    windows.Toggle(false);
    Check(displayed(windows.Handle(false), L"Recent fixture") &&
              !IsWindowVisible(GetDlgItem(windows.Handle(false), 211)),
          "first generic toggle displays Recent without the recording switch");
    SendMessageW(windows.Handle(false), WM_COMMAND,
                 MAKEWPARAM(302, BN_CLICKED), 0);
    Check(displayed(windows.Handle(false), L"Notes fixture"),
          "manual navigation selects Notes");
    windows.Toggle(false);
    windows.Toggle(false);
    Check(displayed(windows.Handle(false), L"Notes fixture"),
          "hide and show restores the manually selected module");
    windows.Open(true);
    Check(store.CapsuleSelection() == Module::Notes,
          "opening Mailbox preserves Capsule selection");
    windows.Protect();
    windows.Open(Module::Temporary);
    Check(!IsWindowVisible(windows.Handle(false)) &&
              store.CapsuleSelection() == Module::Notes,
          "blocked opens cannot replace the last successful selection");
  }
  {
    peripherals::Windows windows(runtime, root, workbench::GenerateText, clipboard);
    windows.Open();
    Check(displayed(windows.Handle(false), L"Notes fixture"),
          "a new host restores persisted selection through generic open");
    windows.Manage();
    Check(displayed(windows.Handle(false), L"Notes fixture"),
          "manager entry retains the remembered module");
    windows.Toggle(false);
    std::string error;
    Check(windows.SetPluginEnabled("builtin.capsule.notes", false, &error),
          "disable the previously selected module");
    windows.Toggle(false);
    Check(displayed(windows.Handle(false), L"Recent fixture") &&
              !store.Enabled(Module::Notes) &&
              store.CapsuleSelection() == Module::Temporary,
          "disabled selection opens and remembers Recent without re-enabling Notes");
    windows.Toggle(false);
    for (unsigned i = 0; i < 5; ++i) store.Enable(static_cast<Module>(i), false);
    windows.Open();
    windows.Manage();
    windows.Toggle(false);
    Check(!IsWindowVisible(windows.Handle(false)),
          "generic entries stay closed when all Capsule modules are disabled");
  }
  runtime.Stop();
}
void MailboxReopening(const std::filesystem::path& root) {
  Store store(root);
  const auto chat = store.Save({{"module", "chat"}, {"title", "Chat fixture"},
                                {"messages", Json::array()}});
  store.Save({{"module", "inbox"}, {"title", "Inbox fixture"},
              {"messages", Json::array()}});
  workbench::Runtime runtime;
  const ClipboardSource clipboard{[] { return DWORD{1}; }, [] { return true; },
                                  [](HWND) { return ClipboardContent{}; }};
  auto displayed = [](HWND pane, const wchar_t* title) {
    wchar_t text[128]{};
    GetWindowTextW(GetDlgItem(pane, 230), text, 128);
    return IsWindowVisible(pane) && std::wstring(text) == title;
  };
  {
    peripherals::Windows windows(runtime, root, workbench::GenerateText, clipboard);
    windows.Toggle(true);
    const auto mail = windows.Handle(true);
    Check(displayed(mail, L"Chat fixture"), "first Mailbox toggle displays Chat");
    SetWindowTextW(GetDlgItem(mail, 106), L"Draft survives module switching");
    SendMessageW(mail, WM_COMMAND, MAKEWPARAM(307, BN_CLICKED), 0);
    Check(displayed(mail, L"Inbox fixture") &&
              store.Get(chat.at("id")).value("draft", "") ==
                  "Draft survives module switching",
          "manual switch remembers Inbox and saves the Chat draft");
    windows.Toggle(true);
    windows.Toggle(true);
    Check(displayed(mail, L"Inbox fixture"), "Mailbox close/reopen restores Inbox");
    windows.Open(Module::Notes);
    windows.Protect();
    windows.Open(Module::Chat);
    Check(store.MailboxSelection() == Module::Inbox &&
              store.CapsuleSelection() == Module::Notes,
          "Capsule and blocked opens cannot replace Mailbox selection");
  }
  {
    peripherals::Windows windows(runtime, root, workbench::GenerateText, clipboard);
    windows.Open(true);
    Check(displayed(windows.Handle(true), L"Inbox fixture"),
          "new Mailbox host restores Inbox through generic open");
    std::string error;
    Check(windows.SetPluginEnabled("builtin.mailbox.inbox", false, &error),
          "disable last Mailbox selection");
    windows.Toggle(true);
    Check(displayed(windows.Handle(true), L"Chat fixture") &&
              store.MailboxSelection() == Module::Chat && !store.Enabled(Module::Inbox),
          "disabled Mailbox selection falls back without re-enabling the module");
    SendMessageW(windows.Handle(true), WM_COMMAND, MAKEWPARAM(305, BN_CLICKED), 0);
    Check(store.MailboxSelection() == Module::Terminal,
          "manual terminal navigation is remembered");
  }
  {
    peripherals::Windows windows(runtime, root, workbench::GenerateText, clipboard);
    windows.Open(true);
    Check(IsWindowVisible(GetDlgItem(windows.Handle(true), 215)) &&
              SendMessageW(GetDlgItem(windows.Handle(true), 102), LB_GETCOUNT, 0, 0) == 0,
          "restoring Terminal displays its launcher without starting a process");
    windows.Toggle(true);
    for (unsigned i = 5; i < 8; ++i) store.Enable(static_cast<Module>(i), false);
    windows.Open(true);
    windows.Toggle(true);
    windows.Manage(true);
    Check(!IsWindowVisible(windows.Handle(true)),
          "all-disabled Mailbox stays closed through every generic entry");
  }
  runtime.Stop();
}
// Runs once from inside a question or a menu, on the same thread.
std::function<void()> while_open;
void CALLBACK WhileOpen(HWND, UINT, UINT_PTR timer, DWORD) {
  KillTimer(nullptr, timer);
  if (while_open) std::exchange(while_open, {})();
}
void WhenOpen(std::function<void()> action) {
  while_open = std::move(action);
  SetTimer(nullptr, 0, 250, WhileOpen);
}
// 胶囊 and 信箱 are of one family with 设置: the same rail in each. At every
// scale nothing lies over anything else and nothing leaves its window.
void HostWindows(const std::filesystem::path& root, const std::filesystem::path& output) {
  struct Rail {
    float height;
    int pages, group;
    bool footer;
    int bottom;
  };
  // 胶囊 and 信箱 at their smallest, 设置 at its smallest with and without an account, then larger.
  for (const auto& shape : {Rail{464, 5, -1, true, 8}, Rail{534, 5, -1, true, 8}, Rail{634, 13, 10, false, 18},
                            Rail{634, 12, 9, false, 18}, Rail{714, 13, 10, false, 18}, Rail{1600, 13, 10, false, 18}}) {
    ui::HostRailMetrics metrics;
    metrics.bottom_dip = shape.bottom;
    const auto rail = ui::LayoutHostRail(shape.height, shape.pages, shape.group, shape.footer, metrics);
    Check(static_cast<int>(rail.pages.size()) == shape.pages, "the rail has a row for every page");
    Check(rail.rail.top == ui::kHostBarHeight, "the rail begins under the top row of the hosts");
    auto boxes = rail.pages;
    if (shape.footer) boxes.push_back(rail.footer);
    if (shape.group >= 0) boxes.push_back(rail.group);
    for (std::size_t i = 0; i < boxes.size(); ++i) {
      const auto& one = boxes[i];
      Check(one.width() > 0 && one.height() > 0 && one.left >= 0 && one.top >= rail.rail.top &&
                one.right <= rail.rail.right && one.bottom <= shape.height,
            "everything on the rail is inside it");
      for (std::size_t j = 0; j < i; ++j) {
        const auto& other = boxes[j];
        Check(one.left >= other.right || other.left >= one.right || one.top >= other.bottom ||
                  other.top >= one.bottom,
              "nothing on the rail lies over anything else");
      }
    }
    for (const auto& page : rail.pages)
      Check(page.height() >= 30, "a page keeps room for its icon and its name");
  }
  for (const float width : {620.0f, 764.0f, 1600.0f}) {
    const auto row = ui::LayoutHostBar(width);
    for (int i = 0; i < ui::kHostCount; ++i) {
      const auto& one = row.hosts[static_cast<std::size_t>(i)];
      Check(one.left >= 0 && one.top >= 0 && one.right <= width && one.bottom <= row.bar.bottom && one.width() >= 40 &&
                (i == 0 || one.left >= row.hosts[static_cast<std::size_t>(i - 1)].right),
            "the four hosts stand in the top row, in their order, clear of one another");
    }
  }
  // 信箱 › 手机: what the page says in each state.
  {
    workbench::PhoneOffer offer;
    auto page = workbench::ShowPhonePage(offer);
    Check(page.rows.empty() && !page.note.empty() && !page.allowed && !workbench::CanSendToPhone(page, 0, L"text"),
          "nobody signed in: one line, and nothing to send to");
    offer.signed_in = true;
    const auto signed_out = page.note;
    page = workbench::ShowPhonePage(offer);
    Check(page.rows.empty() && page.note == L"还没有配对的手机。" && page.note != signed_out, "no paired phone is said in one line");
    offer.phones = {{"1", "我的 iPhone", "iPhone · 已配对"}, {"2", "Pixel", "Android · 已配对"}};
    page = workbench::ShowPhonePage(offer);
    Check(page.rows.size() == 2 && page.rows[0] == L"我的 iPhone · iPhone · 已配对" && !page.allowed && !page.note.empty() &&
              !workbench::CanSendToPhone(page, 0, L"text"),
          "without a membership the phones are listed and nothing is sent");
    offer.allowed = true;
    page = workbench::ShowPhonePage(offer);
    Check(page.allowed && page.note.empty() && workbench::CanSendToPhone(page, 1, L"text") &&
              !workbench::CanSendToPhone(page, 1, L"") && !workbench::CanSendToPhone(page, 1, L" \r\n\t") &&
              !workbench::CanSendToPhone(page, -1, L"text") && !workbench::CanSendToPhone(page, 2, L"text"),
          "a text with something in it goes to a phone of the list, and nothing else does");
  }

  Store store(root);
  FixtureImage(store);
  store.Save({{"module", "notes"}, {"kind", "bullet"}, {"title", "周末的小计划"},
              {"summary", "把重要的事情留在手边"}, {"body", "- 整理阅读笔记\r\n- 给项目补充示例"}});
  store.Save({{"module", "temporary"}, {"kind", "text"}, {"title", "复制的一句话"},
              {"body", "顶上选去哪，左边选用什么，右边是内容。"}});
  store.Save({{"module", "inbox"}, {"title", "设计评审记录"}, {"body", "对齐交互后，检查窄窗口、主题和焦点变化。"},
              {"format", "plain"}, {"kind", "text"}, {"source_name", "手机"}, {"unread", true}, {"review", "pending"}});
  workbench::Runtime runtime;
  peripherals::Windows windows(runtime, root, {},
                               ClipboardSource{[] { return DWORD{1}; }, [] { return false; },
                                               [](HWND) { return ClipboardContent{}; }});
  std::vector<ui::Host> asked;
  windows.SetHostNavigation([&](ui::Host chosen) { asked.push_back(chosen); });
  struct Sent { std::string text, title, phone; HWND from; };
  std::vector<Sent> sent;
  const auto phones = [&](bool signed_in, bool allowed, int count) {
    workbench::PhoneSending sending;
    sending.offer = [=](const std::string&) {
      workbench::PhoneOffer offer;
      offer.signed_in = signed_in;
      offer.allowed = allowed;
      if (count > 0) offer.phones.push_back({"1", "我的 iPhone", "iPhone · 已配对"});
      if (count > 1) offer.phones.push_back({"2", "Pixel", "Android · 已配对，目前没有登录这个账号"});
      return offer;
    };
    sending.send = [&](HWND from, std::string text, std::string title, const workbench::Phone& phone) {
      sent.push_back({std::move(text), std::move(title), phone.id, from});
    };
    windows.SetPhoneSending(std::move(sending));
  };
  phones(true, true, 2);
  Microsoft::WRL::ComPtr<IWICImagingFactory> imaging;
  Check(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&imaging))), "imaging");
  const auto pictures = output.empty() ? root / L"pictures" : output;
  std::filesystem::create_directories(pictures);
  const auto text = [](HWND control) {
    wchar_t value[256]{};
    GetWindowTextW(control, value, 256);
    return std::wstring(value);
  };
  const auto box = [](HWND window, int id) {
    RECT r{};
    GetWindowRect(GetDlgItem(window, id), &r);
    MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&r), 2);
    return r;
  };
  const auto shown = [](HWND window, int id) { return IsWindowVisible(GetDlgItem(window, id)) != FALSE; };
  const auto press = [](HWND window, int id) { SendMessageW(window, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), 0); };
  constexpr int kPage = 300, kHost = 320, kPlugins = 212, kPhones = 330, kPhoneList = 331, kPhoneText = 332,
                kPhoneTake = 333, kPhoneSend = 334, kPhoneNote = 335;
  for (const unsigned scale : {96U, 144U, 192U}) {
    windows.FixScale(scale);
    // CaptureUI also refuses controls that overlap or leave the window.
    const auto picture = [&](HWND window, int width, int height, const std::wstring& name) {
      SizeClient(window, MulDiv(width, scale, 96), MulDiv(height, scale, 96));
      Pump(windows);
      CaptureUI(window, pictures / (L"hosts-" + name + L"-" + std::to_wstring(scale) + L".png"), imaging.Get());
    };
    windows.Manage(false);
    const auto capsule = windows.Handle(false);
    Check(capsule && shown(capsule, kPlugins), "胶囊 opens as a window of its own");
    picture(capsule, 940, 660, L"capsule");
    picture(capsule, 620, 430 + ui::kHostBarHeight, L"capsule-smallest");
    windows.Open(Module::Inbox);
    const auto mailbox = windows.Handle(true);
    Check(mailbox != nullptr, "信箱 opens");
    picture(mailbox, 1000, 700, L"mailbox");
    picture(mailbox, 680, 500 + ui::kHostBarHeight, L"mailbox-smallest");
    // One rail: the hosts and the first page stand at the same place in both.
    for (int i = 0; i < ui::kHostCount; ++i) {
      const auto here = box(capsule, kHost + i), there = box(mailbox, kHost + i);
      Check(EqualRect(&here, &there) && shown(capsule, kHost + i) && shown(mailbox, kHost + i) &&
                text(GetDlgItem(mailbox, kHost + i)) == ui::kHostNames[i],
            "the same four hosts stand at the same place in 胶囊 and 信箱");
      const auto row = ui::LayoutHostBar(680);
      Check(here.left == MulDiv(static_cast<int>(row.hosts[static_cast<std::size_t>(i)].left), scale, 96) &&
                here.bottom <= MulDiv(ui::kHostBarHeight, scale, 96) &&
                (i == 0 || here.left >= box(capsule, kHost + i - 1).right),
            "in the top row, in their order, where 设置 has them too");
    }
    const auto notes = box(capsule, kPage + static_cast<int>(Module::Notes)),
               inbox = box(mailbox, kPage + static_cast<int>(Module::Inbox));
    Check(notes.left == inbox.left && notes.right == inbox.right && notes.bottom - notes.top == inbox.bottom - inbox.top &&
              notes.right <= MulDiv(64, scale, 96),
          "the pages of 胶囊 and 信箱 are rows of one rail");
    // 手机 is a page of the rail, after 收件 and before 邮箱.
    press(mailbox, kPhones);
    picture(mailbox, 1000, 700, L"mailbox-phones");
    picture(mailbox, 680, 500 + ui::kHostBarHeight, L"mailbox-phones-smallest");
    const auto phone_row = box(mailbox, kPhones);
    Check(shown(mailbox, kPhoneList) && shown(mailbox, kPhoneText) && shown(mailbox, kPhoneSend) &&
              phone_row.top > box(mailbox, kPage + static_cast<int>(Module::Inbox)).top &&
              phone_row.top < box(mailbox, kPage + static_cast<int>(Module::Mail)).top && phone_row.left == inbox.left,
          "手机 stands on the rail between 收件 and 邮箱 and shows its own page");
    windows.Open(Module::Chat);
    Check(!shown(mailbox, kPhoneList) && !shown(mailbox, kPhoneText), "another page takes the place of 手机");
    picture(mailbox, 1000, 700, L"mailbox-chat");
    windows.Open(Module::Mail);
    picture(mailbox, 1000, 700, L"mailbox-mail");
    windows.Open(Module::Temporary);
    picture(capsule, 940, 208, L"capsule-strip");
  }
  windows.PreviewTheme(ui::ThemeId::kDay);
  windows.FixScale(96);
  windows.Manage(false);
  const auto capsule = windows.Handle(false);
  SizeClient(capsule, 940, 660);
  Pump(windows);
  CaptureUI(capsule, pictures / L"hosts-capsule-day-96.png", imaging.Get());
  windows.Open(Module::Inbox);
  const auto mailbox = windows.Handle(true);
  SizeClient(mailbox, 1000, 700);
  Pump(windows);
  CaptureUI(mailbox, pictures / L"hosts-mailbox-day-96.png", imaging.Get());

  // 信箱 › 手机: the list, and a text to one of them.
  const auto phone_list = GetDlgItem(mailbox, kPhoneList), phone_text = GetDlgItem(mailbox, kPhoneText),
             phone_send = GetDlgItem(mailbox, kPhoneSend), phone_note = GetDlgItem(mailbox, kPhoneNote);
  const auto row = [&](int index) {
    wchar_t value[256]{};
    SendMessageW(phone_list, LB_GETTEXT, static_cast<WPARAM>(index), reinterpret_cast<LPARAM>(value));
    return std::wstring(value);
  };
  // As typing does: a multi-line field says nothing of a text that is set from outside.
  const auto write = [&](const wchar_t* value) {
    SetWindowTextW(phone_text, value);
    SendMessageW(mailbox, WM_COMMAND, MAKEWPARAM(kPhoneText, EN_CHANGE), reinterpret_cast<LPARAM>(phone_text));
  };
  press(mailbox, kPhones);
  Check(SendMessageW(phone_list, LB_GETCOUNT, 0, 0) == 2 && row(0) == L"我的 iPhone · iPhone · 已配对" &&
            row(1).starts_with(L"Pixel · Android") && SendMessageW(phone_list, LB_GETCURSEL, 0, 0) == 0,
        "the phones of the account are listed with what they are and how they stand");
  Check(!IsWindowEnabled(phone_send), "nothing is sent while nothing is written");
  press(mailbox, kPhoneSend);
  Check(sent.empty(), "and pressing it sends nothing");
  press(mailbox, kPhoneTake);
  Check(!text(phone_note).empty() && text(phone_text).empty() && !IsWindowEnabled(phone_send),
        "an empty 缓冲区 gives nothing, and says so in one line");
  write(L"  \r\n ");
  Check(!IsWindowEnabled(phone_send), "blanks are nothing either");
  write(L"带给手机的一句话");
  Check(IsWindowEnabled(phone_send), "a text can be sent");
  SendMessageW(phone_list, LB_SETCURSEL, 1, 0);
  SendMessageW(mailbox, WM_COMMAND, MAKEWPARAM(kPhoneList, LBN_SELCHANGE), reinterpret_cast<LPARAM>(phone_list));
  press(mailbox, kPhoneSend);
  Check(sent.size() == 1 && sent[0].phone == "2" && sent[0].text == "带给手机的一句话" && sent[0].title.empty() &&
            sent[0].from == mailbox && !text(phone_note).empty(),
        "sending hands the text once to the route every text to a phone takes, for the chosen phone");
  windows.PhoneNote(mailbox, L"已发送到“Pixel”");
  Check(text(phone_note) == L"已发送到“Pixel”", "how it fared is said in the one line of the page");
  windows.PhoneNote(capsule, L"别处的事");
  Check(text(phone_note) == L"已发送到“Pixel”", "what was sent from elsewhere is not said here");
  phones(true, true, 2);
  Check(SendMessageW(phone_list, LB_GETCURSEL, 0, 0) == 1 && text(phone_note) == L"已发送到“Pixel”",
        "news of the phones keeps the chosen one and what was said");
  phones(true, false, 2);
  Check(!IsWindowEnabled(phone_send) && !IsWindowEnabled(GetDlgItem(mailbox, kPhoneTake)) && !text(phone_note).empty() &&
            SendMessageW(phone_list, LB_GETCOUNT, 0, 0) == 2,
        "without a membership the phones stay listed and nothing can be sent");
  SizeClient(mailbox, 1000, 700);
  Pump(windows);
  CaptureUI(mailbox, pictures / L"hosts-mailbox-phones-members-day-96.png", imaging.Get());
  phones(true, true, 0);
  Check(SendMessageW(phone_list, LB_GETCOUNT, 0, 0) == 0 && text(phone_note) == L"还没有配对的手机。" && !IsWindowEnabled(phone_send),
        "no paired phone");
  phones(false, false, 0);
  Check(!text(phone_note).empty() && text(phone_note) != L"还没有配对的手机。" && !IsWindowEnabled(phone_send), "not signed in");
  CaptureUI(mailbox, pictures / L"hosts-mailbox-phones-signed-out-day-96.png", imaging.Get());
  phones(true, true, 1);
  Check(SendMessageW(phone_list, LB_GETCOUNT, 0, 0) == 1 && text(phone_note).empty() && IsWindowEnabled(phone_send),
        "a phone that appears can be sent to at once");
  press(mailbox, kPhoneSend);
  Check(sent.size() == 2 && sent[1].phone == "1", "the only phone is the chosen one");
  windows.Open(Module::Inbox);

  // The names, and where each host of the top row leads.
  Check(text(capsule).ends_with(L"胶囊") && text(mailbox).ends_with(L"信箱"), "the windows carry the names of their hosts");
  Check(text(GetDlgItem(capsule, kPage + static_cast<int>(Module::Temporary))) == L"剪贴板" &&
            text(GetDlgItem(mailbox, kPage + static_cast<int>(Module::Inbox))) == L"收件",
        "the pages are named 剪贴板 and 收件");
  press(mailbox, kHost + static_cast<int>(ui::Host::kMailbox));
  press(capsule, kHost + static_cast<int>(ui::Host::kCapsule));
  Check(asked.empty() && IsWindowVisible(mailbox) && IsWindowVisible(capsule), "the host a window is of leads nowhere");
  press(mailbox, kHost + static_cast<int>(ui::Host::kSettings));
  press(capsule, kHost + static_cast<int>(ui::Host::kBuffer));
  Check(asked == std::vector{ui::Host::kSettings, ui::Host::kBuffer}, "设置 and 缓冲区 are asked of the program around the windows");
  SendMessageW(capsule, WM_CLOSE, 0, 0);
  SendMessageW(mailbox, WM_CLOSE, 0, 0);
  Check(!IsWindowVisible(capsule) && !IsWindowVisible(mailbox), "both windows close");
  windows.OpenHost(ui::Host::kMailbox);
  Check(IsWindowVisible(mailbox) && !IsWindowVisible(capsule), "信箱 opens alone from another host");
  press(mailbox, kHost + static_cast<int>(ui::Host::kCapsule));
  Check(IsWindowVisible(capsule) && shown(capsule, kPlugins) && IsWindowVisible(mailbox),
        "胶囊 opens from 信箱 as a window of its own, and 信箱 stays");
  SendMessageW(mailbox, WM_CLOSE, 0, 0);
  press(capsule, kHost + static_cast<int>(ui::Host::kMailbox));
  Check(IsWindowVisible(mailbox), "信箱 opens from 胶囊");
  windows.FixScale(0);
  runtime.Stop();
}
// What is on the screen is what every button is about, whatever arrives.
void Selection(const std::filesystem::path& root) {
  workbench::Runtime runtime;
  DWORD sequence = 1;
  ClipboardContent content;
  const ClipboardSource clipboard{[&] { return sequence; }, [] { return true; },
                                  [&](HWND) { return content; }};
  Store store(root);
  peripherals::Windows windows(runtime, root, workbench::GenerateText, clipboard);
  const auto arrive = [&](const char* title) {
    const auto record = store.Save({{"module", "inbox"}, {"title", title}, {"body", std::string("The text of ") + title},
        {"format", "plain"}, {"kind", "text"}, {"source_name", "Phone"}, {"unread", true}, {"review", "pending"}});
    windows.InboxChanged();
    return record.at("id").get<std::string>();
  };
  const auto there = [&](const std::string& id) { try { (void)store.Get(id); return true; } catch (...) { return false; } };
  const auto text = [](HWND control) {
    wchar_t value[256]{};
    GetWindowTextW(control, value, 256);
    return std::wstring(value);
  };
  windows.Open(Module::Inbox);
  const auto mail = windows.Handle(true);
  const auto press = [&](int id) { SendMessageW(mail, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), 0); };
  const auto message = [&](MessageAction action) {
    const int id = 100 + static_cast<int>(action);
    for (HWND panel = GetWindow(GetDlgItem(mail, 237), GW_CHILD); panel; panel = GetWindow(panel, GW_HWNDNEXT))
      if (GetDlgItem(panel, id)) { SendMessageW(panel, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), 0); return; }
    Check(false, "the message has this button");
  };
  const auto shown = [&] { return text(GetDlgItem(mail, 230)); };
  const auto note = [&](const char* value) {
    SetWindowTextW(GetDlgItem(mail, 106), workbench::Wide(value).c_str());
    press(207);
  };
  const auto notes = [&](const std::string& id) { return store.Get(id).value("messages", Json::array()).size(); };

  // Into an empty Mailbox: nothing is on the screen, so nothing is chosen and nothing is read.
  const auto first = arrive("First");
  Check(shown() == L"收件箱" && store.Get(first).value("unread", false), "what arrives is not opened by itself");
  WhenOpen([] {
    if (const auto question = FindWindowW(L"#32770", L"胶囊")) EndDialog(question, IDYES);
  });
  press(202);
  if (while_open) std::exchange(while_open, {});
  Check(there(first), "a button does nothing to a text nobody has seen");

  const auto open = [&](const char* title) {
    const auto list = GetDlgItem(mail, 102);
    const auto index = SendMessageW(list, LB_FINDSTRING, static_cast<WPARAM>(-1),
        reinterpret_cast<LPARAM>(workbench::Wide(std::string("● ") + title).c_str()));
    Check(index != LB_ERR, "it is in the list, unread");
    SendMessageW(list, LB_SETCURSEL, index, 0);
    SendMessageW(mail, WM_COMMAND, MAKEWPARAM(102, LBN_SELCHANGE), 0);
    Check(shown() == workbench::Wide(title), "the chosen text is on the screen");
  };
  press(241);  // 未读
  open("First");
  const auto second = arrive("Second");
  Check(shown() == L"First" && store.Get(second).value("unread", false), "the text on the screen stays, the new one stays unread");
  note("About the first");
  Check(notes(first) == 1 && notes(second) == 0, "a note goes to the text on the screen");
  message(MessageAction::Ignore);
  Check(store.Get(first).value("review", "") == "ignored" && store.Get(second).value("review", "") == "pending",
        "so does ignoring it");
  Check(shown() == L"First" && store.Get(second).value("unread", false), "and it still stays");

  // The same with a search, and with the user's own change of the filter.
  press(240);
  SetWindowTextW(GetDlgItem(mail, 100), L"Second");
  Check(shown() == L"First", "a search changes the list only");
  note("Still about the first");
  Check(notes(first) == 2 && notes(second) == 0, "a note while searching");
  SetWindowTextW(GetDlgItem(mail, 100), L"");

  // Something arrives while a question is open.
  std::string third;
  press(241);
  WhenOpen([&] {
    third = arrive("Third");
    if (const auto question = FindWindowW(L"#32770", L"胶囊")) EndDialog(question, IDYES);
  });
  press(202);
  Check(!there(first) && there(second) && !third.empty() && there(third), "what was asked about is deleted, and nothing else");

  // What the menu for several phones sends is what was on the screen when it opened.
  {
    const std::string body(6000, 'x');
    const auto long_one = store.Save({{"module", "inbox"}, {"title", "Long"}, {"body", body}, {"format", "plain"},
        {"kind", "text"}, {"unread", true}, {"review", "pending"}});
    windows.InboxChanged();
    std::string sent, sent_title, sent_to;
    workbench::PhoneSending phones;
    phones.offer = [](const std::string&) { workbench::PhoneOffer offer; offer.phones = {{"1", "One"}, {"2", "Two"}}; offer.title = L"发到手机"; offer.allowed = true; return offer; };
    phones.send = [&](HWND, std::string value, std::string title, const workbench::Phone& phone) { sent = value; sent_title = title; sent_to = phone.name; };
    windows.SetPhoneSending(phones);
    open("Long");
    WhenOpen([&] {
      auto other = phones;
      other.offer = [](const std::string&) { workbench::PhoneOffer offer; offer.phones = {{"3", "Three"}}; offer.title = L"发到别的手机"; offer.allowed = true; return offer; };
      windows.SetPhoneSending(other);
      // Another text opens as well, and what the first one was kept in is used for something else.
      open("Second");
      const std::vector<std::string> elsewhere(256, std::string(body.size(), 'y'));
      PostMessageW(mail, WM_KEYDOWN, VK_DOWN, 0);
      PostMessageW(mail, WM_KEYDOWN, VK_DOWN, 0);
      PostMessageW(mail, WM_KEYDOWN, VK_RETURN, 0);
    });
    message(MessageAction::Phone);
    Check(shown() == L"Second", "another text was opened behind the menu");
    Check(sent == body && sent_title == "Long" && sent_to == "Two", "the chosen phone gets the whole text");
  }

  // Deleted elsewhere, it is not on the screen either.
  store.Erase(second, store.Get(second).at("revision"));
  windows.InboxChanged();
  Check(shown() == L"收件箱", "what is gone is not shown");
  note("To nobody");
  Check(notes(third) == 0, "and nothing takes its place");

  // In the Capsule the marked card and its text belong together.
  store.Save({{"module", "notes"}, {"kind", "bullet"}, {"title", "Apples"}, {"body", "red"}});
  store.Save({{"module", "notes"}, {"kind", "bullet"}, {"title", "Pears"}, {"body", "green"}});
  windows.Open(Module::Notes);
  const auto capsule = windows.Handle(false);
  const auto body = GetDlgItem(capsule, 105);
  for (const auto& [query, value] : {std::pair{L"Apples", L"red"}, std::pair{L"Pears", L"green"}}) {
    SetWindowTextW(GetDlgItem(capsule, 100), query);
    Check(text(body) == value, "the text follows the card a search has marked");
  }
  SetWindowTextW(GetDlgItem(capsule, 100), L"");
  // A new entry is being written when something is copied elsewhere.
  windows.Open(Module::Temporary);
  SendMessageW(capsule, WM_COMMAND, MAKEWPARAM(200, BN_CLICKED), 0);
  SetWindowTextW(body, L"Being written");
  content.opened = true;
  content.text = "Copied elsewhere";
  ++sequence;
  windows.ClipboardChanged();
  SendMessageW(capsule, WM_COMMAND, MAKEWPARAM(201, BN_CLICKED), 0);
  std::set<std::string> bodies;
  for (const auto& record : store.List(Module::Temporary)) bodies.insert(record.value("body", ""));
  Check(bodies == std::set<std::string>{"Being written", "Copied elsewhere"}, "neither replaces the other");
  runtime.Stop();
}
void CardHover(const std::filesystem::path& root,
               const std::filesystem::path& output) {
  Store store(root);
  for (int i = 0; i < 3; ++i)
    store.Save({{"module", "notes"}, {"kind", "bullet"},
                {"title", "Hover fixture " + std::to_string(i)},
                {"body", "Stable card text\nSecond line"}});
  workbench::Runtime runtime;
  peripherals::Windows windows(runtime, root, workbench::GenerateText,
      ClipboardSource{[] { return DWORD{1}; }, [] { return false; },
                      [](HWND) { return ClipboardContent{}; }});
  windows.Open(Module::Notes);
  const auto pane = windows.Handle(false), cards = GetDlgItem(pane, 227);
  const auto foreground = GetForegroundWindow();
  const auto dpi = GetDpiForWindow(cards);
  auto point = [dpi](int x, int y) { return MAKELPARAM(MulDiv(x, dpi, 96), MulDiv(y, dpi, 96)); };
  RECT bounds{};
  GetClientRect(cards, &bounds);
  Canvas canvas(bounds.right, bounds.bottom);
  auto render = [&] {
    DRAWITEMSTRUCT draw{};
    draw.CtlType = ODT_STATIC; draw.CtlID = 227; draw.hwndItem = cards;
    draw.hDC = canvas.dc; draw.rcItem = bounds; draw.itemAction = ODA_DRAWENTIRE;
    SendMessageW(pane, WM_DRAWITEM, 227, reinterpret_cast<LPARAM>(&draw));
    return canvas.Pixels();
  };
  Microsoft::WRL::ComPtr<IWICImagingFactory> imaging;
  Check(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
      CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&imaging))), "hover snapshot factory");
  for (auto theme : {ui::ThemeId::kDay, ui::ThemeId::kNight,
                     ui::ThemeId::kQuiet, ui::ThemeId::kRasta}) {
    windows.PreviewTheme(theme);
    SendMessageW(cards, WM_MOUSELEAVE, 0, 0);
    const auto normal = render();
    ValidateRect(cards, nullptr);
    SendMessageW(cards, WM_MOUSEMOVE, 0, point(20, 60));
    RECT damage{};
    Check(GetUpdateRect(cards, &damage, FALSE) && damage.left == MulDiv(174, dpi, 96) &&
              damage.top == MulDiv(98, dpi, 96) && damage.right <= MulDiv(200, dpi, 96),
          "entering a card invalidates only its action glyph, never the thumbnail or text");
    const auto hover = render();
    Check(hover != normal, "hover presents the Fluent copy affordance");
    for (int y = 0; y < bounds.bottom; ++y) for (int x = 0; x < bounds.right; ++x) {
      if (x >= MulDiv(174, dpi, 96) && x < MulDiv(200, dpi, 96) &&
          y >= MulDiv(98, dpi, 96) && y < MulDiv(124, dpi, 96)) continue;
      Check(normal[y * bounds.right + x] == hover[y * bounds.right + x],
          "hover never changes pixels outside the copy action");
    }
    canvas.Save(output / workbench::Wide(std::string(ui::ThemeIdString(theme)) +
                                         "-card-hover.png"), imaging.Get());
    ValidateRect(cards, nullptr);
    for (int x = 21; x < 180; ++x)
      SendMessageW(cards, WM_MOUSEMOVE, 0, point(x, 60));
    Check(!GetUpdateRect(cards, nullptr, FALSE) && render() == hover,
          "movement within one card keeps a stable frame without repaint requests");
    SendMessageW(GetDlgItem(pane, 200), WM_MOUSELEAVE, 0, 0);
    Check(render() == hover, "late leave from another control cannot clear card hover");
    SendMessageW(cards, WM_MOUSEMOVE, 0, point(208, 60));
    Check(render() == normal, "card gaps have no copy affordance");
    ValidateRect(cards, nullptr);
    SendMessageW(cards, WM_MOUSEMOVE, 0, point(230, 60));
    Check(GetUpdateRect(cards, &damage, FALSE) && damage.left >= MulDiv(214, dpi, 96) &&
              damage.right <= MulDiv(420, dpi, 96),
          "entering the second card leaves the first and unrelated cards untouched");
    SendMessageW(cards, WM_MOUSELEAVE, 0, 0);
    Check(render() == normal, "leaving restores the exact card frame");
    ValidateRect(cards, nullptr);
    SendMessageW(cards, WM_MOUSEMOVE, 0, point(700, 60));
    Check(!GetUpdateRect(cards, nullptr, FALSE), "empty space does not repaint cards");
    const auto stable = render();
    Check(SendMessageW(cards, WM_ERASEBKGND, reinterpret_cast<WPARAM>(canvas.dc), 0) &&
              canvas.Pixels() == stable,
          "background erase never exposes a blank intermediate card frame");
  }
  Check(GetForegroundWindow() == foreground, "card hover never takes foreground focus");
  runtime.Stop();
}
void UI(const std::filesystem::path& root,
        const std::filesystem::path& output) {
  // This isolated Mailbox fixture explicitly chooses ChatGPT. Fresh production
  // profiles keep it disabled until the user opts in.
  workbench::OfficialPluginStore fixture_plugins;
  Check(fixture_plugins.Install(official::kCodex, nullptr) &&
        fixture_plugins.Enable(official::kCodex, true, nullptr),
        "Mailbox fixture explicitly installs and enables its ChatGPT connector");
  Store store(root);
  FixtureImage(store);
  store.Save({{"module", "notes"},
              {"kind", "bullet"},
              {"title", "周末的小计划"},
              {"summary", "把重要的事情留在手边"},
              {"body",
               "## 今天\r\n- [ ] 整理阅读笔记\r\n- [ ] "
               "给项目补充示例\r\n\r\n## 灵感\r\n让输入与内容管理保持轻快。"}});
  store.Save({{"module", "inbox"},
              {"kind", "text"},
              {"title", "设计评审记录"},
              {"body", "对齐交互后，检查窄窗口、主题和焦点变化。"},
              {"messages", Json::array()},
              {"unread", true}});
  workbench::Runtime runtime;
  auto initial = runtime.Configuration();
  workbench::SelectConnection(&initial, "codex");
  std::string configure_error;
  Check(runtime.Configure(initial, L"", false, &configure_error),
        "fixture chooses bundled connector");
  std::atomic_bool hold = false;
  std::atomic_int requests = 0;
  peripherals::Windows windows(
      runtime, root,
      [&](const workbench::Settings& settings,
          const workbench::Generation& generation, const auto& chunk,
          const auto& cancelled, std::string*) {
        ++requests;
        Check(settings.active_connection == "codex",
              "chat generation uses frozen route");
        Check(!generation.source.empty(), "chat carries conversation");
        while (hold.load() && !cancelled()) Sleep(5);
        return !cancelled() && chunk("这是一条隔离测试回复。");
      }, ClipboardSource{[] { return DWORD{1}; }, [] { return false; },
                          [](HWND) { return ClipboardContent{}; }});
  POINT opening_pointer{};
  GetCursorPos(&opening_pointer);
  MONITORINFO opening_monitor{sizeof(opening_monitor)};
  GetMonitorInfoW(MonitorFromPoint(opening_pointer, MONITOR_DEFAULTTOPRIMARY),
                  &opening_monitor);
  windows.Open(Module::Notes);
  const auto first_capsule = windows.Handle(false);
  RECT first_frame{};
  GetWindowRect(first_capsule, &first_frame);
  Check(
      std::abs(first_frame.left + first_frame.right -
               opening_monitor.rcWork.left - opening_monitor.rcWork.right) <= 1,
      "first Capsule rail is horizontally centred on the current monitor");
  Check(
      first_frame.bottom == opening_monitor.rcWork.bottom -
                                MulDiv(24, GetDpiForWindow(first_capsule), 96),
      "first Capsule rail sits above the work-area bottom like macOS");
  SetWindowPos(first_capsule, nullptr, first_frame.left + 8,
               first_frame.top - 8, 0, 0,
               SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
  SendMessageW(first_capsule, WM_CLOSE, 0, 0);
  windows.Open(Module::Notes);
  RECT reopened{};
  GetWindowRect(first_capsule, &reopened);
  Check(reopened.left == first_frame.left + 8 &&
            reopened.top == first_frame.top - 8,
        "reopening Capsule retains the user's moved position");
  SendMessageW(first_capsule, WM_CLOSE, 0, 0);
  windows.Open(Module::Chat);
  const auto chat = windows.Handle(true);
  SendMessageW(chat, WM_COMMAND, MAKEWPARAM(200, BN_CLICKED), 0);
  Check(IsWindowEnabled(GetDlgItem(chat, 109)) != FALSE,
        "new conversation can choose a connector before its first turn");
  SetWindowTextW(GetDlgItem(chat, 103), L"与助手一起整理思路");
  SendMessageW(chat, WM_COMMAND, MAKEWPARAM(201, BN_CLICKED), 0);
  auto changed = runtime.Configuration();
  workbench::SelectConnection(&changed, "legacy-api");
  Check(runtime.Configure(changed, L"", false, &configure_error),
        "global route changed for isolation test");
  SetWindowTextW(GetDlgItem(chat, 106), L"请帮我整理一个小计划。");
  MSG enter{};
  enter.hwnd = GetDlgItem(chat, 106);
  enter.message = WM_KEYDOWN;
  enter.wParam = VK_RETURN;
  SendMessageW(enter.hwnd, WM_IME_STARTCOMPOSITION, 0, 0);
  Check(!windows.HandleMessage(&enter),
        "Enter remains owned by the active IME composition");
  Check(requests == 0,
        "confirming a Chinese composition does not send a message");
  SendMessageW(enter.hwnd, WM_IME_ENDCOMPOSITION, 0, 0);
  Check(windows.HandleMessage(&enter), "Enter sends a completed message");
  auto deadline = GetTickCount64() + 10000;
  while (GetTickCount64() < deadline) {
    Pump(windows);
    const auto conversations = store.List(Module::Chat);
    if (!conversations.empty() &&
        conversations[0].value("messages", Json::array()).size() == 2)
      break;
    Sleep(5);
  }
  auto conversations = store.List(Module::Chat);
  if (requests != 1 || conversations.empty() ||
      conversations[0].value("messages", Json::array()).size() != 2) {
    wchar_t status[2048]{};
    GetWindowTextW(GetDlgItem(chat, 108), status, 2048);
    std::wcerr << L"chat status: " << status << L"\n";
    std::cerr << "requests=" << requests.load()
              << " fixture=" << conversations.dump() << "\n";
  }
  Check(requests == 1 && conversations.size() == 1 &&
            conversations[0].at("messages").size() == 2,
        "streamed chat persists only final reply");
  Check(conversations[0].at("title") == "与助手一起整理思路",
        "rename persists");
  wchar_t heading[100]{};
  GetWindowTextW(GetDlgItem(chat, 230), heading, 100);
  Check(std::wstring(heading) == L"与助手一起整理思路",
        "rename updates the visible heading");
  CHARRANGE selected_text{1, 4};
  auto first_body = GetDlgItem(GetDlgItem(GetDlgItem(chat, 237), 1000), 1);
  Check(first_body != nullptr, "each message owns a selectable native body");
  SendMessageW(first_body, EM_EXSETSEL, 0,
               reinterpret_cast<LPARAM>(&selected_text));
  windows.Open(Module::Chat);
  CHARRANGE restored{};
  SendMessageW(first_body, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&restored));
  Check(restored.cpMin == 1 && restored.cpMax == 4,
        "transcript refresh preserves native text selection");
  const auto assistant = GetDlgItem(GetDlgItem(chat, 237), 1001);
  Check(GetDlgItem(assistant, 101) && GetDlgItem(assistant, 102),
        "inbound messages expose separate Buffer and Capsule actions");
  RECT message_body{};
  GetClientRect(GetDlgItem(assistant, 1), &message_body);
  Check(message_body.bottom <= MulDiv(60, GetDpiForWindow(chat), 96),
        "single-line message has no expanding blank body");
  SendMessageW(assistant, WM_COMMAND, MAKEWPARAM(101, BN_CLICKED), 0);
  Check(runtime.Snapshot()["source"] == "这是一条隔离测试回复。" &&
            !runtime.Snapshot()["capture"].get<bool>(),
        "per-message staging uses exactly that body with no host authority");
  selected_text = {0, 0};
  SendMessageW(first_body, EM_EXSETSEL, 0,
               reinterpret_cast<LPARAM>(&selected_text));
  SetWindowTextW(GetDlgItem(chat, 106), L"保留为草稿");
  SendMessageW(chat, WM_CLOSE, 0, 0);
  Check(store.List(Module::Chat)[0].at("draft") == "保留为草稿",
        "close preserves conversation draft");
  windows.Open(Module::Chat);
  hold = true;
  SetWindowTextW(GetDlgItem(chat, 106), L"取消这次生成");
  SendMessageW(chat, WM_COMMAND, MAKEWPARAM(207, BN_CLICKED), 0);
  store.Enable(Module::Chat, false);
  Pump(windows);
  hold = false;
  for (int i = 0; i < 30; ++i) {
    Pump(windows);
    Sleep(5);
  }
  store.Enable(Module::Chat, true);
  Check(store.List(Module::Chat)[0].at("messages").size() == 3,
        "disabled module cannot publish delayed reply");
  std::filesystem::create_directories(output);
  Microsoft::WRL::ComPtr<IWICImagingFactory> imaging;
  CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                   IID_PPV_ARGS(&imaging));
  {
    Store empty_history(root / L"clipboard-empty");
    ClipboardSource empty_source{[] { return DWORD{1}; }, [] { return false; },
                                 [](HWND) { return ClipboardContent{}; }};
    peripherals::Windows history(runtime, empty_history.Root(), {}, std::move(empty_source));
    for (const bool enabled : {true, false}) {
      empty_history.SetCollectClipboard(enabled);
      history.Open(Module::Temporary); Pump(history);
      const auto hwnd = history.Handle(false);
      Check(!IsWindowVisible(GetDlgItem(hwnd, 211)) && history.CollectClipboard() == enabled,
            "recording preference stays in settings, never on the rail");
      RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
      CaptureUI(hwnd, output / (enabled ? L"clipboard-auto-on.png" : L"clipboard-auto-paused.png"), imaging.Get());
      SendMessageW(hwnd, WM_CLOSE, 0, 0);
    }
  }
  for (const auto theme : {"night", "day"}) {
    auto config = runtime.Configuration();
    config.theme = theme;
    config.follow_system_theme = false;
    std::string error;
    Check(runtime.Configure(config, L"", false, &error), "fixture theme saved");
    for (auto module :
         {Module::Temporary, Module::Notes, Module::Passwords, Module::Capture,
          Module::Resources, Module::Chat, Module::Inbox, Module::Terminal})
      for (int width : {1000, 680}) {
        windows.Open(module);
        const auto hwnd = windows.Handle(static_cast<unsigned>(module) >= 5);
        if (static_cast<unsigned>(module) < 5)
          SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(223, BN_CLICKED), 0);
        if (module == Module::Terminal)
          Check(
              IsWindowEnabled(GetDlgItem(hwnd, 109)) != FALSE,
              "terminal launcher remains selectable after a frozen chat route");
        SizeClient(hwnd, width, width == 680 ? 500 : 700);
        Pump(windows);
        if (module == Module::Notes || module == Module::Inbox ||
            module == Module::Temporary) {
          SendMessageW(GetDlgItem(hwnd, 102), LB_SETCURSEL, 0, 0);
          SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(102, LBN_SELCHANGE),
                       reinterpret_cast<LPARAM>(GetDlgItem(hwnd, 102)));
        }
        Pump(windows);
        CaptureUI(hwnd,
                  output / (workbench::Wide(
                                std::string(theme) + "-" +
                                kModuleIds[static_cast<unsigned>(module)] +
                                "-" + std::to_string(width)) +
                            L".png"),
                  imaging.Get());
        SendMessageW(hwnd, WM_CLOSE, 0, 0);
      }
  }
  for (const auto theme : {"day", "night"}) {
    auto config = runtime.Configuration();
    config.theme = theme;
    config.follow_system_theme = false;
    std::string error;
    Check(runtime.Configure(config, L"", false, &error),
          "interaction fixture theme");
    windows.Open(Module::Notes);
    auto capsule = windows.Handle(false);
    Check(GetFocus() == GetDlgItem(capsule, 100) &&
              (GetWindowLongPtrW(capsule, GWL_EXSTYLE) &
               (WS_EX_NOACTIVATE | WS_EX_TOPMOST)) ==
                  WS_EX_TOPMOST,
          "detached Capsule is floating and immediately ready for local search");
    const auto host_plugins = windows.Plugins();
    Check(host_plugins.size() == 9 && host_plugins[8].id == "builtin.mailbox.mail" &&
              host_plugins[2].id == "builtin.capsule.notes" &&
              host_plugins[2].kind == "capsule" &&
              host_plugins[6].kind == "mailbox",
          "peer hosts expose their modules under distinct plugin kinds");
    Check(windows.SetPluginEnabled("builtin.capsule.notes", false, &error) &&
              !store.Enabled(Module::Notes) && !IsWindowVisible(capsule),
          "settings plugin disable immediately retires the matching host "
          "surface");
    Check(windows.SetPluginEnabled("builtin.capsule.notes", true, &error) &&
              store.Enabled(Module::Notes),
          "settings and the host module menu share persisted enablement");
    windows.Open(Module::Notes);
    Pump(windows);
    RECT rail{};
    GetClientRect(capsule, &rail);
    Check(MulDiv(rail.bottom, 96, GetDpiForWindow(capsule)) == 208,
          "Capsule opens as the 208pt rail");
    CaptureUI(
        capsule,
        output / workbench::Wide(std::string(theme) + "-capsule-rail.png"),
        imaging.Get());
    const auto cards = GetDlgItem(capsule, 227);
    SendMessageW(cards, WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM(60, 60));
    Pump(windows);
    RECT detail{};
    GetClientRect(capsule, &detail);
    Check(EqualRect(&rail, &detail),
          "card detail stays in place without resizing the rail");
    Check(GetWindowLongPtrW(capsule, GWL_EXSTYLE) & WS_EX_TOPMOST,
          "inline card detail retains the floating rail role");
    CaptureUI(
        capsule,
        output / workbench::Wide(std::string(theme) + "-capsule-detail.png"),
        imaging.Get());
    MSG escape{};
    escape.hwnd = cards;
    escape.message = WM_KEYDOWN;
    escape.wParam = VK_ESCAPE;
    Check(windows.HandleMessage(&escape) && IsWindowVisible(capsule),
          "Escape leaves detail before closing Capsule");
    SendMessageW(capsule, WM_COMMAND, MAKEWPARAM(232, BN_CLICKED), 0);
    Pump(windows);
    RECT editor{};
    GetClientRect(capsule, &editor);
    Check(MulDiv(editor.right, 96, GetDpiForWindow(capsule)) == 460 &&
              MulDiv(editor.bottom, 96, GetDpiForWindow(capsule)) == 400,
          "Capsule compact editor uses macOS content dimensions");
    Check((GetWindowLongPtrW(capsule, GWL_EXSTYLE) &
           (WS_EX_TOPMOST | WS_EX_NOACTIVATE)) == 0,
          "Capsule editor is an ordinary activatable window");
    CaptureUI(
        capsule,
        output / workbench::Wide(std::string(theme) + "-capsule-editor.png"),
        imaging.Get());
    windows.HandleMessage(&escape);
    Pump(windows);
    Check((GetWindowLongPtrW(capsule, GWL_EXSTYLE) &
           (WS_EX_TOPMOST | WS_EX_NOACTIVATE)) ==
              WS_EX_TOPMOST,
          "returning from the editor restores the floating interactive rail");
    SendMessageW(GetDlgItem(capsule, 100), WM_LBUTTONDOWN, MK_LBUTTON, 0);
    Check(GetWindowLongPtrW(capsule, GWL_EXSTYLE) & WS_EX_TOPMOST,
          "standalone search keeps Capsule in the topmost band");
    SendMessageW(capsule, WM_CLOSE, 0, 0);
    windows.Open(Module::Chat);
    auto mail = windows.Handle(true);
    Check((GetWindowLongPtrW(mail, GWL_EXSTYLE) &
           (WS_EX_TOPMOST | WS_EX_NOACTIVATE)) == 0,
          "Mailbox is an ordinary activatable peer host");
    SizeClient(mail, 680, 500);
    Pump(windows);
    RECT before{}, after{};
    GetWindowRect(GetDlgItem(mail, 237), &before);
    SendMessageW(mail, WM_COMMAND, MAKEWPARAM(213, BN_CLICKED), 0);
    Pump(windows);
    GetWindowRect(GetDlgItem(mail, 237), &after);
    Check(EqualRect(&before, &after) && IsWindowVisible(GetDlgItem(mail, 237)),
          "sidebar drawer overlays a stable live transcript");
    CaptureUI(
        mail,
        output / workbench::Wide(std::string(theme) + "-mailbox-drawer.png"),
        imaging.Get());
    SendMessageW(mail, WM_COMMAND, MAKEWPARAM(228, BN_CLICKED), 0);
    Pump(windows);
    Check(!IsWindowVisible(GetDlgItem(mail, 228)),
          "clicking the scrim dismisses its drawer");
    SizeClient(mail, 1000, 700);
    Pump(windows);
    Check(IsWindowVisible(GetDlgItem(mail, 102)),
          "widening restores the sidebar");
    SendMessageW(mail, WM_COMMAND, MAKEWPARAM(213, BN_CLICKED), 0);
    Pump(windows);
    Check(!IsWindowVisible(GetDlgItem(mail, 102)),
          "wide sidebar can be manually hidden");
    SendMessageW(mail, WM_COMMAND, MAKEWPARAM(213, BN_CLICKED), 0);
    windows.Open(Module::Terminal);
    SizeClient(mail, 680, 500);
    Pump(windows);
    GetWindowRect(GetDlgItem(mail, 105), &before);
    SendMessageW(mail, WM_COMMAND, MAKEWPARAM(233, BN_CLICKED), 0);
    Pump(windows);
    GetWindowRect(GetDlgItem(mail, 105), &after);
    Check(EqualRect(&before, &after),
          "terminal inspector overlay does not resize the terminal canvas");
    CaptureUI(mail,
              output / workbench::Wide(std::string(theme) +
                                       "-terminal-inspector.png"),
              imaging.Get());
    SendMessageW(mail, WM_COMMAND, MAKEWPARAM(228, BN_CLICKED), 0);
    SendMessageW(mail, WM_CLOSE, 0, 0);
  }
  auto rich = store.List(Module::Chat)[0];
  auto light = runtime.Configuration();
  light.theme = "day";
  Check(runtime.Configure(light, L"", false, &configure_error),
        "rich message light theme");
  rich["messages"] = Json::array(
      {{{"id", "prompt"}, {"role", "user"}, {"body", "检查消息样式与交互"}},
       {{"id", "markdown"},
        {"role", "assistant"},
        {"format", "markdown"},
        {"body",
         "# 格式与排版\n**重点**、*强调* 与 `inline code`\n> 引用文字\n- [x] "
         "完成一项\n- [ ] 继续检查\n\n| 项目 | 状态 |\n| --- | --- |\n| "
         "Capsule | 完成 |\n| Mailbox | 验证中 |\n\n```cpp\nconst auto message "
         "= \"hello\";\n```\n[打开项目网站](https://example.com)"}}});
  store.Save(rich, rich.at("revision"));
  windows.Open(Module::Chat);
  SizeClient(chat, 1000, 820);
  Pump(windows);
  CaptureUI(chat, output / L"day-message-formatting.png", imaging.Get());
  auto image_record = store.List(Module::Temporary)[0];
  auto inbox_image = store.Import(Module::Inbox, store.Asset(image_record));
  windows.Open(Module::Inbox);
  SetWindowTextW(GetDlgItem(chat, 100),
                 workbench::Wide(inbox_image.value("title", "")).c_str());
  SendMessageW(GetDlgItem(chat, 102), LB_SETCURSEL, 0, 0);
  SendMessageW(chat, WM_COMMAND, MAKEWPARAM(102, LBN_SELCHANGE), 0);
  Pump(windows);
  CaptureUI(chat, output / L"day-message-image.png", imaging.Get());
  windows.Open(Module::Notes);
  windows.Open(Module::Chat);
  SetWindowTextW(GetDlgItem(chat, 106), L"皮肤切换保留的草稿");
  for (const auto id : {ui::ThemeId::kNight, ui::ThemeId::kDay,
                        ui::ThemeId::kQuiet, ui::ThemeId::kRasta}) {
    windows.PreviewTheme(id);
    Pump(windows);
    Check(SurfacePixel(windows.Handle(false)) ==
              ui::ToColorRef(appearance::Palette(id, false).background),
          "visible Capsule immediately follows the selected theme");
    Check(SurfacePixel(chat) ==
              ui::ToColorRef(appearance::Palette(id, true).sidebar),
          "visible Mailbox immediately follows all four theme palettes");
    wchar_t draft[64]{};
    GetWindowTextW(GetDlgItem(chat, 106), draft, 64);
    Check(std::wstring(draft) == L"皮肤切换保留的草稿",
          "theme preview preserves the Mailbox draft");
    CaptureUI(chat,
              output / (workbench::Wide(ui::ThemeIdString(id)) +
                        L"-mailbox-theme.png"),
              imaging.Get());
    CaptureUI(windows.Handle(false),
              output / (workbench::Wide(ui::ThemeIdString(id)) +
                        L"-capsule-theme.png"),
              imaging.Get());
  }
  windows.PreviewTheme(std::nullopt);
  Check(
      SurfacePixel(chat) ==
          ui::ToColorRef(appearance::Palette(ui::ThemeId::kDay, true).sidebar),
      "discarding theme preview restores the saved skin");
  // A hidden manager must be resized before becoming a rail again.
  windows.Manage(false);
  SendMessageW(windows.Handle(false), WM_CLOSE, 0, 0);
  windows.Toggle(false);
  RECT rail{};
  GetClientRect(windows.Handle(false), &rail);
  Check(MulDiv(rail.bottom, 96, GetDpiForWindow(windows.Handle(false))) ==
            appearance::kRailHeight,
        "summoning a closed manager shows the final rail dimensions");
  for (const bool mailbox : {false, true}) {
    const auto pane = windows.Handle(mailbox);
    if (pane && IsWindowVisible(pane)) SendMessageW(pane, WM_CLOSE, 0, 0);
    windows.Toggle(mailbox);
    Check(IsWindowVisible(windows.Handle(mailbox)),
          "first host toggle opens component");
    windows.Toggle(mailbox);
    Check(!IsWindowVisible(windows.Handle(mailbox)),
          "second host toggle closes component");
  }
  runtime.Stop();
}
}  // namespace

void PumpCaptureUntil(CaptureWindows& ui, const std::function<bool()>& done) {
  const auto deadline = GetTickCount64() + 10000;
  while (!done() && GetTickCount64() < deadline) {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      if (!ui.HandleMessage(&message)) {
        TranslateMessage(&message); DispatchMessageW(&message);
      }
    }
    MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
  }
  Check(done(), "capture background preparation completes within its bounded deadline");
}

void CapturePerformance(const std::filesystem::path& root) {
  Store store(root);
  CaptureImage image{3840, 2160, {}};
  image.pixels.resize(3840 * 2160);
  for (std::size_t i = 0; i < image.pixels.size(); ++i)
    image.pixels[i] = 0xff000000U | static_cast<std::uint32_t>(i * 101);
  CaptureWindows ui(store, {}, [] { return "night"; },
      [&] { return std::make_pair(image, RECT{0, 0, 3840, 2160}); });
  ui.Start();
  const auto window = ui.SelectionWindow();
  Canvas frame(3840, 2160);
  const auto resources = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
  LARGE_INTEGER frequency{}, before{}, after{};
  QueryPerformanceFrequency(&frequency); QueryPerformanceCounter(&before);
  SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(100, 100));
  for (int i = 0; i < 60; ++i) {
    SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(2000 + i, 1500));
    SendMessageW(window, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(frame.dc), PRF_CLIENT);
  }
  GdiFlush(); QueryPerformanceCounter(&after);
  const auto pixels = frame.Pixels();
  Check(pixels[200 * 3840 + 200] == image.pixels[200 * 3840 + 200],
      "4K selection preview retains exact unscaled selected pixels");
  Check((pixels[50 * 3840 + 50] & 0xffffff) != (image.pixels[50 * 3840 + 50] & 0xffffff),
      "outside selection is dimmed from the frozen desktop");
  Check(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) <= resources + 4,
      "repeated 4K selection frames do not accumulate GDI resources");
  std::cout << "Capture 4K full-frame paint mean_ms="
      << (after.QuadPart - before.QuadPart) * 1000.0 / frequency.QuadPart / 60 << std::endl;
  QueryPerformanceCounter(&before);
  SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(3800, 2100));
  QueryPerformanceCounter(&after);
  Check(ui.Preparing() && !IsWindowVisible(window),
      "large capture encoding runs after selection releases the desktop");
  std::cout << "Capture 4K selection-release_ms="
      << (after.QuadPart - before.QuadPart) * 1000.0 / frequency.QuadPart << std::endl;
  ui.Protect();
  PumpCaptureUntil(ui, [&] { return !ui.Preparing(); });
  Check(store.List(Module::Capture).empty(), "shielded 4K worker cannot publish or reopen its capture");
}

void CapturePreview(const std::filesystem::path& root) {
  Store store(root);
  CaptureImage image{640, 400, {}};
  image.pixels.resize(640 * 400);
  for (int y = 0; y < 400; ++y) for (int x = 0; x < 640; ++x)
    image.pixels[y * 640 + x] = 0xff000000U | ((40 + x / 4) << 16) |
        ((50 + y / 3) << 8) | 110;
  CaptureWindows ui(store, {}, [] { return "night"; },
      [&] { return std::make_pair(image, RECT{0, 0, 640, 400}); },
      [](HWND, Store&, const Json&) { return ClipboardWriteResult{true, 1}; });
  for (int i = 0; i < 3; ++i) {
    ui.Start();
    auto select = ui.SelectionWindow();
    SendMessageW(select, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(5, 5));
    SendMessageW(select, WM_LBUTTONUP, 0, MAKELPARAM(635 - i * 150, 395));
    PumpCaptureUntil(ui, [&] { return !ui.Preparing(); });
    SetWindowTextW(ui.StackWindow(), (L"截图堆栈 · 测试 " + std::to_wstring(i + 1)).c_str());
  }
  std::cout << "READY: isolated capture preview; synthetic copy leaves the system clipboard untouched" << std::endl;
  const auto until = GetTickCount64() + 180000;
  while (!ui.ActiveRecords().empty() && GetTickCount64() < until) {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      if (!ui.HandleMessage(&message)) { TranslateMessage(&message); DispatchMessageW(&message); }
    }
    MsgWaitForMultipleObjects(0, nullptr, FALSE, 20, QS_ALLINPUT);
  }
  ui.Protect();
}

void CaptureFeatures(const std::filesystem::path& root,
                     const std::filesystem::path& output) {
  Store store(root);
  CaptureImage base;
  base.width = 640;
  base.height = 400;
  for (int y = 0; y < base.height; ++y)
    for (int x = 0; x < base.width; ++x)
      base.pixels.push_back(0xff000000U | ((40 + x / 4) << 16) |
                            ((80 + y / 4) << 8) | 160);
  const auto rect = CaptureSelection({500, 300}, {100, 80}, 640, 400);
  auto crop = CropCapture(base, rect);
  Check(crop.width == 400 && crop.height == 220 &&
            crop.pixels[0] == base.pixels[80 * 640 + 100],
        "capture reverse drag retains exact source pixels");
  Reject([&] { CropCapture(base, {0, 0, 0, 3}); }, "empty crop is rejected");
  Json operations =
      Json::array({{{"tool", "redact"}, {"points", {{20, 20}, {90, 80}}}}});
  auto covered = RenderCapture(base, operations);
  Check(covered.pixels[40 * 640 + 40] == 0xff141414U &&
            covered.pixels[0] == base.pixels[0],
        "redaction changes exported opaque pixels only in selection");
  operations.push_back({{"tool", "crop"}, {"points", {{10, 10}, {300, 200}}}});
  auto edited = RenderCapture(base, operations);
  Check(edited.width == 290 && edited.height == 190 &&
            edited.pixels[30 * 290 + 30] == 0xff141414U,
        "crop preserves earlier marks");
  auto item = store.ImportData(Module::Capture, "截图测试", ".png",
                               EncodeCapture(edited));
  auto roundtrip = LoadCapture(store.Asset(item));
  Check(roundtrip.pixels == edited.pixels, "PNG lossless encode/decode");
  Reject(
      [&] {
        RenderCapture(
            base,
            Json::array({{{"tool", "pen"}, {"points", {{-1, 0}, {10, 10}}}}}));
      },
      "invalid project coordinates rejected");
  int notifications = 0;
  bool copy_available = false;
  std::string copied_id, capture_theme = "night";
  CaptureWindows ui(
      store, [&] { ++notifications; }, [&] { return capture_theme; },
      [&] { return std::make_pair(base, RECT{40, 40, 680, 440}); },
      [&](HWND, Store&, const Json& card) {
        copied_id = card.at("id"); return ClipboardWriteResult{copy_available, 1};
      });
  ui.Start();
  auto select = ui.SelectionWindow();
  Check(select && IsWindowVisible(select),
        "area capture opens an actual selection surface");
  SendMessageW(select, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 20));
  SendMessageW(select, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(600, 360));
  SendMessageW(select, WM_LBUTTONUP, 0, MAKELPARAM(600, 360));
  Check(!IsWindowVisible(select), "selection releases the desktop before PNG encoding completes");
  PumpCaptureUntil(ui, [&] { return notifications == 1; });
  Check(!IsWindowVisible(select) && IsWindowVisible(ui.StackWindow()) &&
            notifications == 1,
        "selection stores automatically and presents stack");
  auto entries = store.List(Module::Capture);
  Check(entries.size() == 2, "capture persists one record");
  auto captured = entries[0];
  auto captureImage = LoadCapture(store.Asset(captured));
  Check(captureImage.width == 580 && captureImage.height == 340,
        "selection is saved at physical resolution");
  const auto first_card = ui.StackWindow();
  RECT first_bounds{}; GetWindowRect(first_card, &first_bounds);
  const auto dpi = GetDpiForWindow(first_card);
  Check(first_bounds.right - first_bounds.left == MulDiv(208, dpi, 96) &&
      first_bounds.bottom - first_bounds.top == MulDiv(148, dpi, 96),
      "stack uses macOS 208 x 148 point thumbnail dimensions");
  Check(!IsWindowVisible(GetDlgItem(first_card, 200)) &&
      !GetDlgItem(first_card, 220) && IsWindowEnabled(GetDlgItem(first_card, 204)),
      "resting thumbnail has no permanent button row or pagination; it can be pinned");
  const auto prior_focus = GetForegroundWindow();
  SendMessageW(first_card, WM_MOUSEMOVE, 0, MAKELPARAM(40, 40));
  Check(IsWindowVisible(GetDlgItem(first_card, 200)) &&
      IsWindowVisible(GetDlgItem(first_card, 201)) &&
      SendMessageW(first_card, WM_MOUSEACTIVATE, 0, 0) == MA_NOACTIVATE &&
      GetForegroundWindow() == prior_focus,
      "hover reveals real controls without activating the input method");
  SendMessageW(first_card, WM_COMMAND, 200, 0);
  Check(IsWindow(first_card) && copied_id == captured.at("id").get<std::string>(),
      "clipboard failure preserves the exact original card for retry");
  ui.Start();
  SendMessageW(ui.SelectionWindow(), WM_KEYDOWN, VK_ESCAPE, 0);
  Check(store.List(Module::Capture).size() == 2 &&
            IsWindowVisible(ui.StackWindow()),
        "Escape cancels without a record and restores existing stack");
  ui.Edit(captured);
  auto editor = ui.EditorWindow();
  Check(editor && IsWindowVisible(editor), "stack image opens native editor");
  RECT client{};
  GetClientRect(editor, &client);
  SendMessageW(editor, WM_COMMAND, 103, 0);
  SendMessageW(editor, WM_LBUTTONDOWN, MK_LBUTTON,
               MAKELPARAM(client.right / 3, client.bottom / 3));
  SendMessageW(editor, WM_MOUSEMOVE, MK_LBUTTON,
               MAKELPARAM(client.right / 2, client.bottom / 2));
  SendMessageW(editor, WM_LBUTTONUP, 0,
               MAKELPARAM(client.right / 2, client.bottom / 2));
  Check(IsWindowEnabled(GetDlgItem(editor, 108)),
        "annotation creates an unsaved edit");
  SendMessageW(editor, WM_COMMAND, 106, 0);
  Check(IsWindowEnabled(GetDlgItem(editor, 107)), "undo enables redo");
  SendMessageW(editor, WM_COMMAND, 107, 0);
  SendMessageW(editor, WM_COMMAND, 108, 0);
  auto saved = store.Get(captured.at("id"));
  Check(saved.at("revision").get<int>() == 2 &&
            saved.at("captureDocument").at("source") == captured.at("asset") &&
            saved.at("captureDocument").at("operations").size() == 1,
        "saved edits retain original and a reopenable project");
  Check(std::filesystem::exists(store.Asset(captured)),
        "original asset survives save");
  SendMessageW(editor, WM_CLOSE, 0, 0);
  ui.Edit(saved);
  Check(IsWindowEnabled(GetDlgItem(editor, 106)) &&
            !IsWindowEnabled(GetDlgItem(editor, 108)),
        "reopened edit retains undo and starts clean");
  if (!output.empty()) {
    std::filesystem::create_directories(output);
    Microsoft::WRL::ComPtr<IWICImagingFactory> imaging;
    Check(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                     CLSCTX_INPROC_SERVER,
                                     IID_PPV_ARGS(&imaging))),
          "capture fixture imaging");
    CaptureUI(editor, output / L"capture-editor.png", imaging.Get());
    CaptureUI(ui.StackWindow(), output / L"capture-stack.png", imaging.Get());
    for (const auto& theme : {"night", "day", "rasta", "quiet"}) {
      capture_theme = theme;
      SendMessageW(first_card, WM_MOUSEMOVE, 0, MAKELPARAM(40, 40));
      CaptureUI(first_card, output / (workbench::Wide(theme) + L"-capture-stack-hover.png"), imaging.Get());
    }
  }
  SendMessageW(editor, WM_CLOSE, 0, 0);
  Check(ui.StackWindow() == first_card, "editing updates the same window and stack slot");
  for (int i = 0; i < 6; ++i) {
    ui.Start();
    SendMessageW(select, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 20));
    SendMessageW(select, WM_LBUTTONUP, 0, MAKELPARAM(180 + i, 150));
    const auto expected = notifications + 1;
    PumpCaptureUntil(ui, [&] { return notifications == expected; });
  }
  const auto newest_card = ui.StackWindow();
  RECT newest_bounds{}; GetWindowRect(newest_card, &newest_bounds);
  MONITORINFO info{sizeof(info)};
  GetMonitorInfoW(MonitorFromWindow(newest_card, MONITOR_DEFAULTTONEAREST), &info);
  Check(newest_bounds.bottom == info.rcWork.bottom - MulDiv(18, dpi, 96) &&
      ui.ActiveRecords().size() == 7,
      "newest capture is nearest bottom corner; overflow retains every live asset lease");
  RECT older_bounds{}; GetWindowRect(first_card, &older_bounds);
  Check(!IsWindowVisible(first_card) || older_bounds.bottom < newest_bounds.top,
      "older cards ascend without overlap; screen overflow is hidden");
  const auto history_count = store.List(Module::Capture).size();
  copy_available = true;
  SendMessageW(newest_card, WM_COMMAND, 200, 0);
  Check(!IsWindow(newest_card) && ui.ActiveRecords().size() == 6 &&
      store.List(Module::Capture).size() == history_count,
      "successful copy removes only its overlay, retaining capture history");
  while (ui.StackWindow() && ui.StackWindow() != first_card)
    SendMessageW(ui.StackWindow(), WM_COMMAND, 203, 0);
  RECT restored_bounds{}; GetWindowRect(first_card, &restored_bounds);
  Check(IsWindowVisible(first_card) && EqualRect(&first_bounds, &restored_bounds),
      "dismissal reveals overflow and restores the original card to the corner");
  ui.Start();
  SendMessageW(select, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 20));
  SendMessageW(select, WM_LBUTTONUP, 0, MAKELPARAM(600, 360));
  ui.Protect();
  // Pump the queued completion after shielding: it must never reopen a card
  // or publish the captured pixels into persistent history.
  PumpCaptureUntil(ui, [&] { return !ui.Preparing(); });
  Check(store.List(Module::Capture).size() == history_count && ui.ActiveRecords().empty(),
      "protection discards in-flight preparation and all overlay leases");
  Check(!IsWindowVisible(editor) && !IsWindowVisible(ui.StackWindow()),
        "lock hides all capture surfaces");
  store.Enable(Module::Capture, false);
  Reject([&] { ui.Start(); }, "disabled capture cannot be triggered");
}

void Codes() {
  // RFC 6238, appendix B; the same vectors as on the Mac.
  const std::string seed = "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ";
  auto eight = totp::Parse("", "otpauth://totp/Test:me?secret=" + seed + "&digits=8&issuer=Test");
  Check(eight.has_value(), "an address is read");
  const std::pair<std::int64_t, const char*> vectors[] = {{59, "94287082"}, {1111111109, "07081804"},
      {1111111111, "14050471"}, {1234567890, "89005924"}, {2000000000, "69279037"}, {20000000000, "65353130"}};
  for (const auto& [seconds, code] : vectors) Check(totp::At(*eight, seconds).value == code, "published test codes");
  auto line = totp::ParseLine("动态码：" + seed);
  Check(line && totp::At(line->parameters, 59).value == "287082" && totp::At(line->parameters, 59).remaining == 1,
      "a labelled seed gives six digits and the time left");
  Check(totp::Display(*line, 60) == "动态码：359 152  · 30s", "the row is easy to read");
  Check(totp::ParseLine("2FA: gezd gnbv gy3t qojq") && totp::ParseLine("otpauth://totp/x?secret=" + seed), "usual ways to write a seed");
  for (const auto* text : {"密码：GEZDGNBVGY3TQOJQ", "动态码：", "动态码：不是密钥", "2FA: AAAA", "网址：https://example.com/totp",
           "otpauth://hotp/x?secret=GEZDGNBVGY3TQOJQ", "otpauth://totp/x?secret=GEZDGNBVGY3TQOJQ&algorithm=SHA256",
           "otpauth://totp/x?secret=GEZDGNBVGY3TQOJQ&digits=9"})
    Check(!totp::ParseLine(text), "ordinary lines and unsupported codes stay as they are");
}
void References(const std::filesystem::path& root, const std::filesystem::path& output) {
  Store store(root);
  auto item = store.Save({{"module", "resources"}, {"title", "输入法的历史"}, {"body", "C:\\book.pdf"}});
  std::string copied;
  Json saved;
  ReferenceWindow window(store, [&](const Json& value) { saved = value; },
      [&](HWND, const std::string& text) { copied = text; return ClipboardWriteResult{true, 1}; }, [] { return ui::ThemeId::kNight; });
  window.Open(item);
  const auto hwnd = window.Handle();
  Check(IsWindowVisible(hwnd) && !IsWindowEnabled(GetDlgItem(hwnd, 200)) && window.Preview().find(L"作者") != std::wstring::npos &&
      !Citation(store, item), "missing data is named instead of guessed");
  SetWindowTextW(GetDlgItem(hwnd, 110), L"王明; Li Hua");
  SetWindowTextW(GetDlgItem(hwnd, 111), L"2024");
  SetWindowTextW(GetDlgItem(hwnd, 113), L"示例出版社");
  Check(window.Preview() == L"王明, Li Hua. 输入法的历史[M]. 示例出版社, 2024." && IsWindowEnabled(GetDlgItem(hwnd, 200)),
      "GB/T 7714 appears while typing");
  SendMessageW(GetDlgItem(hwnd, 130), CB_SETCURSEL, 1, 0);
  SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(130, CBN_SELCHANGE), reinterpret_cast<LPARAM>(GetDlgItem(hwnd, 130)));
  SendMessageW(hwnd, WM_COMMAND, 200, 0);
  Check(copied == "王明, Li Hua. (2024). 输入法的历史. 示例出版社.", "the chosen style is copied");
  SendMessageW(hwnd, WM_COMMAND, 201, 0);
  const auto stored = store.Get(item.at("id"));
  Check(saved == stored && stored.at("reference").at("year") == "2024" && stored.at("body") == "C:\\book.pdf" &&
      Citation(store, stored) == copied, "data and style are kept with the resource");
  if (!output.empty()) {
    std::filesystem::create_directories(output);
    Microsoft::WRL::ComPtr<IWICImagingFactory> imaging;
    Check(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&imaging))), "imaging");
    CaptureUI(hwnd, output / L"reference.png", imaging.Get());
  }
  window.Protect();
  Check(!IsWindowVisible(hwnd), "locking hides it");
}
void FileNames(const std::filesystem::path& root) {
  Store store(root);
  const auto item = store.ImportData(Module::Resources, "年度 报告: 2026?.pdf", ".pdf", "%PDF-fixture");
  const auto named = store.NamedAsset(item);
  Check(named.filename() == L"年度 报告_ 2026_.pdf" && ReadFile(named, 100) == "%PDF-fixture", "a pasted file has a readable name");
  Check(store.NamedAsset(item) == named, "pasting twice works");
  store.Cleanup();
  Check(std::filesystem::exists(named), "a file just copied is still there to paste");
  store.Cleanup({}, {}, 0xffffffffffffULL * 100000);
  Check(!std::filesystem::exists(named) && ReadFile(store.Asset(item), 100) == "%PDF-fixture", "the second name goes, the file stays");
  const auto working = store.Working(".mp4");
  AtomicWrite(working, std::string(4096, 'v'));
  const auto video = store.Adopt({{"module", "capture"}, {"kind", "video"}, {"title", "录屏"}}, working, "poster");
  Check(!std::filesystem::exists(working) && std::filesystem::file_size(store.Asset(video)) == 4096 &&
      ReadFile(store.Asset({{"asset", video.at("poster")}}), 100) == "poster" &&
      !video.value("temporaryCapture", false), "a recording is moved in and never cleaned up by itself");
}
// Recordings that were still running when the program ended.
void LeftRecordings(const std::filesystem::path& root) {
  Store store(root);
  const auto number = [](std::uint32_t value) {
    std::string bytes;
    for (int shift = 24; shift >= 0; shift -= 8) bytes += static_cast<char>(value >> shift & 255);
    return bytes;
  };
  const auto box = [&](const char* type, const std::string& content) {
    return number(static_cast<std::uint32_t>(content.size() + 8)) + type + content;
  };
  const auto begin = box("ftyp", "mp42") + box("mdat", std::string(300, 'v'));
  const auto whole = begin + box("moov", box("mvhd", std::string(12, '\0') + number(1000) + number(12600) + std::string(80, '\0')));
  const auto finished = store.Working(".mp4");
  AtomicWrite(finished, whole);
  const auto broken = store.Working(".mp4"), open = store.Working(".mp4"), cut = store.Working(".mp4");
  AtomicWrite(broken, begin);
  AtomicWrite(open, box("ftyp", "mp42") + number(0) + "mdat" + std::string(300, 'v'));
  AtomicWrite(cut, whole.substr(0, whole.size() - 20));
  Check(VideoSeconds(finished) == 12.6 && !VideoSeconds(broken) && !VideoSeconds(open) && !VideoSeconds(cut) &&
      !VideoSeconds(root / L"none.mp4"), "only a video with its end counts");
  for (const auto& file : {finished, broken})
    std::filesystem::last_write_time(file, std::filesystem::file_time_type::clock::now() - std::chrono::hours(72));
  (void)store.Working(".mp4");
  Check(std::filesystem::exists(finished) && !std::filesystem::exists(broken), "an old whole recording is not thrown away");
  Check(store.RecoverRecordings() == 1 && store.RecoverRecordings() == 0, "it is taken over once");
  const auto items = store.List(Module::Capture);
  Check(items.size() == 1 && items[0].at("kind") == "video" && items[0].at("seconds") == 13 &&
      ReadFile(store.Asset(items[0]), 4096) == whole && !std::filesystem::exists(finished) && std::filesystem::exists(open),
      "and is a video in the Capsule");
  Check(RecordingEnd("磁盘空间不足", true) == "磁盘空间不足，已保存前面录下的内容。" &&
      RecordingEnd("磁盘空间不足", false) == "磁盘空间不足，这段录屏没有保存。", "only what was saved is called saved");
}
CaptureImage TextImage(const wchar_t* text, int width, int height, int size) {
  CaptureImage image{width, height, std::vector<std::uint32_t>(static_cast<std::size_t>(width) * height, 0xffffffffU)};
  const auto shapes = ui::AcquireSmoothShapes();
  Gdiplus::Bitmap bitmap(width, height, width * 4, PixelFormat32bppARGB, reinterpret_cast<BYTE*>(image.pixels.data()));
  Gdiplus::Graphics g(&bitmap);
  g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
  Gdiplus::Font font(L"Segoe UI", static_cast<float>(size), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
  Gdiplus::SolidBrush ink(Gdiplus::Color(255, 20, 20, 20));
  g.DrawString(text, -1, &font, Gdiplus::PointF(20, 20), &ink);
  return image;
}
void CaptureTools(const std::filesystem::path& root, const std::filesystem::path& output) {
  Store store(root);
  const auto page = TextImage(L"HELLO WINDOWS 2026\nThe quick brown fox", 900, 360, 48);
  Microsoft::WRL::ComPtr<IWICImagingFactory> imaging;
  Check(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&imaging))), "imaging");
  if (!output.empty()) std::filesystem::create_directories(output);
  const auto picture = [&](HWND hwnd, const wchar_t* name) { if (!output.empty()) CaptureUI(hwnd, output / name, imaging.Get()); };

  const auto mark = [](const char* tool, int x1, int y1, int x2, int y2) {
    return Json{{"tool", tool}, {"color", 0xff2787ffU}, {"width", 4}, {"points", {{x1, y1}, {x2, y2}}}};
  };
  const auto differs = [&](const CaptureImage& image, int x, int y) {
    return image.pixels[static_cast<std::size_t>(y) * image.width + x] != page.pixels[static_cast<std::size_t>(y) * page.width + x];
  };
  for (const auto* tool : {"line", "ellipse", "filled", "arrow", "rectangle"}) {
    const auto drawn = RenderCapture(page, Json::array({mark(tool, 700, 200, 800, 300)}));
    Check(drawn.pixels != page.pixels && !differs(drawn, 600, 100), "each shape draws in its own area");
  }
  for (const auto* tool : {"blur", "pixelate", "redact"}) {
    const auto drawn = RenderCapture(page, Json::array({mark(tool, 0, 0, 900, 90)}));
    unsigned dark = 0;
    for (int x = 0; x < 900 * 90; ++x) dark += (drawn.pixels[static_cast<std::size_t>(x)] & 255U) < 100;
    Check(std::string(tool) == "redact" ? dark == 900 * 90 : dark == 0, "covered text leaves no readable strokes");
    Check(std::equal(drawn.pixels.begin() + 900 * 91, drawn.pixels.end(), page.pixels.begin() + 900 * 91), "the rest is untouched");
  }
  auto spot = RenderCapture(page, Json::array({mark("spotlight", 300, 100, 600, 300)}));
  Check(!differs(spot, 450, 250) && differs(spot, 5, 5), "the spotlight darkens everything else");
  auto number = mark("counter", 700, 250, 700, 250);
  number["number"] = 12;
  auto words = mark("text", 600, 200, 600, 200);
  words["text"] = "标注文字";
  Check(differs(RenderCapture(page, Json::array({number})), 690, 250) &&
      RenderCapture(page, Json::array({words})).pixels != page.pixels, "numbers and words are drawn");
  const auto turned = RenderCapture(page, Json::array({{{"tool", "rotate"}}}));
  Check(turned.width == 360 && turned.height == 900 && RenderCapture(page, Json::array({{{"tool", "mirror"}}, {{"tool", "mirror"}}})).pixels == page.pixels,
      "turning and mirroring");
  Reject([&] { RenderCapture(page, Json::array({mark("future-tool", 1, 1, 2, 2)})); }, "marks of a newer version are not dropped silently");
  Reject([&] { RenderCapture(page, Json::array({{{"tool", "append"}, {"asset", "x.png"}}})); }, "a joined picture that is missing is an error");

  std::string copied, read_text = "你好 Windows";
  std::vector<std::wstring> notices;
  int notifications = 0;
  CaptureWindows ui(store, [&] { ++notifications; }, [] { return "night"; },
      [&] { return std::make_pair(page, RECT{40, 40, 940, 400}); },
      [](HWND, Store&, const Json&) { return ClipboardWriteResult{true, 1}; },
      {[&](HWND, const std::string& text) { copied = text; return ClipboardWriteResult{true, 1}; },
       [&](const std::wstring& text, HWND) { notices.push_back(text); },
       [&](const CaptureImage&) { return read_text; }, {}});
  const auto item = store.ImportData(Module::Capture, "工具测试", ".png", EncodeCapture(page));
  ui.Edit(item);
  const auto editor = ui.EditorWindow();
  RECT client{};
  GetClientRect(editor, &client);
  const auto drag = [&](int tool, int x1, int y1, int x2, int y2) {
    SendMessageW(editor, WM_COMMAND, tool, 0);
    const auto at = [&](int x, int y) { return MAKELPARAM(client.right * x / 100, client.bottom * y / 100); };
    SendMessageW(editor, WM_LBUTTONDOWN, MK_LBUTTON, at(x1, y1));
    SendMessageW(editor, WM_MOUSEMOVE, MK_LBUTTON, at(x2, y2));
    SendMessageW(editor, WM_LBUTTONUP, 0, at(x2, y2));
  };
  drag(119, 20, 40, 40, 48);
  drag(112, 50, 60, 70, 60);
  drag(117, 60, 70, 60, 70);
  drag(117, 66, 70, 66, 70);
  drag(118, 30, 70, 30, 70);
  const auto box = GetDlgItem(editor, 130);
  Check(box != nullptr, "the text tool opens a field in the picture");
  SetWindowTextW(box, L"这里要改");
  SendMessageW(editor, WM_COMMAND, MAKEWPARAM(130, EN_KILLFOCUS), reinterpret_cast<LPARAM>(box));
  const auto extra = root / L"extra.png";
  const auto below = TextImage(L"SECOND PICTURE", 700, 200, 48);
  AtomicWrite(extra, EncodeCapture(below));
  ui.Join({extra, extra});
  picture(editor, L"capture-editor-tools.png");
  SendMessageW(editor, WM_COMMAND, 108, 0);
  auto saved = store.Get(item.at("id"));
  const auto& marks = saved.at("captureDocument").at("operations");
  Check(marks.size() == 7 && marks[2].at("number") == 1 && marks[3].at("number") == 2 && marks[4].at("text") == "这里要改" &&
      marks[5].at("tool") == "append", "every mark is kept and can be edited again");
  const auto joined = LoadCapture(store.Asset(saved));
  Check(joined.width == 900 && joined.height == 760, "pictures are joined below one another");
  store.Cleanup({}, {}, 0xffffffffffffULL * 100000);
  Check(std::filesystem::exists(store.Asset({{"asset", marks[5].at("asset")}})), "joined pictures belong to the record");
  SendMessageW(editor, WM_CLOSE, 0, 0);
  ui.Edit(saved);
  SendMessageW(editor, WM_COMMAND, 106, 0);
  SendMessageW(editor, WM_COMMAND, 106, 0);
  SendMessageW(editor, WM_COMMAND, 108, 0);
  saved = store.Get(item.at("id"));
  Check(LoadCapture(store.Asset(saved)).height == 360, "a joined picture can be taken away later");

  // Text recognition: result kept with the record, found by search, copied.
  SendMessageW(editor, WM_COMMAND, 125, 0);
  Check(ui.Recognizing(), "recognition runs beside the window");
  PumpCaptureUntil(ui, [&] { return !ui.Recognizing(); });
  Check(copied == read_text && store.Get(item.at("id")).at("body") == read_text &&
      store.List(Module::Capture, "你好").size() == 1, "recognised text is copied, kept and searchable");
  drag(113, 40, 40, 60, 60);
  SendMessageW(editor, WM_COMMAND, 108, 0);
  Check(store.Get(item.at("id")).at("body") == read_text, "editing goes on after recognition");

  // Pinned picture.
  SendMessageW(editor, WM_COMMAND, 126, 0);
  const auto pin = ui.PinWindow(item.at("id"));
  RECT size{};
  GetWindowRect(pin, &size);
  Check(pin && IsWindowVisible(pin) && (GetWindowLongPtrW(pin, GWL_EXSTYLE) & WS_EX_TOPMOST) && ui.ActiveRecords().contains(item.at("id")),
      "a pinned picture stays on top and its record is protected");
  picture(pin, L"capture-pin.png");
  SendMessageW(pin, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), MAKELPARAM(size.left, size.top));
  RECT larger{};
  GetWindowRect(pin, &larger);
  Check(larger.right - larger.left > size.right - size.left && larger.left == size.left, "the wheel zooms around the pointer");
  SendMessageW(pin, WM_MOUSEWHEEL, MAKEWPARAM(MK_CONTROL, static_cast<WORD>(-WHEEL_DELTA * 5)), MAKELPARAM(size.left, size.top));
  BYTE alpha = 0;
  GetLayeredWindowAttributes(pin, nullptr, &alpha, nullptr);
  Check(alpha == 155, "with Ctrl it becomes transparent");
  SendMessageW(editor, WM_CLOSE, 0, 0);
  ui.Protect();
  Check(!IsWindowVisible(pin), "locking hides pinned pictures");
  ui.Resume();
  Check(IsWindowVisible(pin), "and they come back");
  SendMessageW(pin, WM_CLOSE, 0, 0);
  Check(!IsWindow(pin) && ui.ActiveRecords().empty(), "closing lets go of the record");
}
void RealRecognition() {
  const auto image = TextImage(L"HELLO WINDOWS 2026", 900, 140, 56);
  std::string text;
  if (!TextRecognitionAvailable()) {
    try { text = RecognizeText(image); } catch (const std::exception& e) { text = e.what(); }
    Check(text.find("光学字符识别") != std::string::npos, "without a recogniser the message says what to install");
    std::cout << "NOTE: this Windows has no text recogniser; only its message was checked" << std::endl;
    return;
  }
  std::thread([&] { text = RecognizeText(image); }).join();
  std::cout << "recognised: " << text << std::endl;
  Check(text.find("HELLO") != std::string::npos && text.find("2026") != std::string::npos, "the recogniser of Windows reads the picture");
}
struct DecodedVideo {
  unsigned frames = 0;
  std::uint32_t first = 0, last = 0;
  LONGLONG end = 0;
  static bool Near(std::uint32_t pixel, std::uint32_t wanted) {
    for (const int shift : {0, 8, 16})
      if (std::abs(static_cast<int>(pixel >> shift & 255) - static_cast<int>(wanted >> shift & 255)) >= 12) return false;
    return true;
  }
  bool Starts(std::uint32_t color) const { return Near(first, color); }
  bool Ends(std::uint32_t color) const { return Near(last, color); }
};
DecodedVideo DecodeVideo(const std::filesystem::path& file, int width, int height) {
  DecodedVideo result;
  Microsoft::WRL::ComPtr<IMFAttributes> attributes;
  Microsoft::WRL::ComPtr<IMFSourceReader> reader;
  Microsoft::WRL::ComPtr<IMFMediaType> type, native;
  constexpr auto stream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
  Check(SUCCEEDED(MFCreateAttributes(&attributes, 1)) && SUCCEEDED(attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE)) &&
      SUCCEEDED(MFCreateSourceReaderFromURL(file.c_str(), attributes.Get(), &reader)) && SUCCEEDED(MFCreateMediaType(&type)), "the video opens");
  UINT32 matrix = 0;
  if (SUCCEEDED(reader->GetNativeMediaType(stream, 0, &native))) native->GetUINT32(MF_MT_YUV_MATRIX, &matrix);
  type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
  Check(SUCCEEDED(reader->SetCurrentMediaType(stream, nullptr, type.Get())), "it can be decoded");
  for (;;) {
    DWORD flags = 0;
    LONGLONG time = 0;
    Microsoft::WRL::ComPtr<IMFSample> sample;
    Check(SUCCEEDED(reader->ReadSample(stream, 0, nullptr, &flags, &time, &sample)), "frames");
    if (sample) {
      Microsoft::WRL::ComPtr<IMFMediaBuffer> buffer;
      BYTE* data = nullptr;
      DWORD length = 0;
      Check(SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)) && SUCCEEDED(buffer->Lock(&data, nullptr, &length)) &&
          length >= static_cast<DWORD>(width * height * 4), "pixels");
      memcpy(&result.last, data + (height / 2 * width + width / 2) * 4, 4);
      if (!result.frames++) result.first = result.last;
      buffer->Unlock();
      result.end = time;
    }
    if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
  }
  std::cout << "video " << width << "x" << height << ": " << result.frames << " frames, " << result.end / 10000 << " ms, matrix " << matrix
            << ", " << std::hex << result.first << " to " << result.last << std::dec << std::endl;
  return result;
}
void ScreenRecording(const std::filesystem::path& root, const std::filesystem::path& output) {
  Check(RecordingSize(1921, 1081, 1080).cy == 1080 && RecordingSize(1920, 1080, 1080).cx == 1920 &&
      RecordingSize(3840, 2160, 1080).cx == 1920 && RecordingSize(101, 77, 1080).cx == 100 && RecordingSize(20, 20, 1080).cx == 48,
      "sizes the encoder accepts");
  Store store(root);
  CaptureImage desktop{640, 400, std::vector<std::uint32_t>(640 * 400, 0xff305070U)};
  std::atomic<int> frames = 0;
  int notifications = 0;
  CaptureWindows ui(store, [&] { ++notifications; }, [] { return "night"; },
      [&] { return std::make_pair(desktop, RECT{100, 100, 740, 500}); },
      [](HWND, Store&, const Json&) { return ClipboardWriteResult{true, 1}; },
      {{}, {}, {}, [&](std::vector<std::uint32_t>& pixels) {
        // Red first, then green: the middle of the file shows which came when.
        pixels.assign(400 * 300, ++frames < 20 ? 0xffe02020U : 0xff20c040U);
        return true;
      }});
  ui.Record();
  const auto select = ui.SelectionWindow();
  SendMessageW(select, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 20));
  SendMessageW(select, WM_LBUTTONUP, 0, MAKELPARAM(420, 320));
  const auto bar = ui.RecordingWindow();
  Check(bar && IsWindowVisible(bar) && !IsWindowVisible(select) && !ui.Recording(), "nothing is recorded before the start button");
  Microsoft::WRL::ComPtr<IWICImagingFactory> imaging;
  Check(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&imaging))), "imaging");
  if (!output.empty()) std::filesystem::create_directories(output);
  if (!output.empty()) CaptureUI(bar, output / L"recording-ready.png", imaging.Get());
  SendMessageW(bar, WM_COMMAND, 1, 0);
  const auto wait = [&](DWORD milliseconds) {
    const auto until = GetTickCount64() + milliseconds;
    PumpCaptureUntil(ui, [&] { return GetTickCount64() >= until; });
  };
  // A slow computer starts its encoder late, so pictures count, not time.
  PumpCaptureUntil(ui, [&] { return frames > 0; });
  auto from = GetTickCount64();
  PumpCaptureUntil(ui, [&] { return frames >= 30; });
  SendMessageW(bar, WM_COMMAND, 5, 0);
  auto recorded = GetTickCount64() - from;
  wait(100);
  const int paused = frames;
  if (!output.empty()) CaptureUI(bar, output / L"recording-paused.png", imaging.Get());
  wait(700);
  Check(frames == paused, "nothing is recorded during a pause");
  SendMessageW(bar, WM_COMMAND, 5, 0);
  from = GetTickCount64();
  wait(500);
  SendMessageW(bar, WM_COMMAND, 6, 0);
  recorded += GetTickCount64() - from;
  PumpCaptureUntil(ui, [&] { return !ui.Recording(); });
  Check(notifications == 1 && !IsWindowVisible(bar), "the video appears by itself after stopping");
  const auto item = store.List(Module::Capture).at(0);
  const auto file = store.Asset(item);
  const auto head = [&] { std::ifstream in(file, std::ios::binary); std::string bytes(12, '\0'); in.read(bytes.data(), 12); return bytes; }();
  Check(item.at("kind") == "video" && head.substr(4, 4) == "ftyp" && std::filesystem::file_size(file) > 2000, "it is an MP4 file");
  const auto poster = LoadCapture(store.Asset({{"asset", item.at("poster")}}));
  Check(poster.width == 400 && poster.height == 300 && (poster.pixels[1000] >> 16 & 255) > 200, "its first picture stands for it");

  // Read it back with the decoder of Windows.
  Check(SUCCEEDED(MFStartup(MF_VERSION)), "media platform");
  const auto little = DecodeVideo(file, 400, 300);
  Check(little.frames >= 10 && little.Starts(0xe02020U) && little.Ends(0x20c040U), "colours and order are right");
  Check(little.end > 9000000 && little.end < static_cast<LONGLONG>(recorded + 300) * 10000, "the pause is not part of the video");
  {
    // Large pictures are written, and read, with the other colour matrix.
    const auto large = root / L"large.mp4";
    Recorder recorder;
    std::atomic<int> count = 0;
    recorder.Start({0, 0, 1280, 720}, large, {}, [&](std::vector<std::uint32_t>& pixels) {
      pixels.assign(1280 * 720, ++count < 8 ? 0xffe02020U : 0xff20c040U);
      return true;
    });
    const auto limit = GetTickCount64() + 20000;
    while (count < 20 && !recorder.Finished() && GetTickCount64() < limit) Sleep(5);
    recorder.Stop();
    while (!recorder.Finished() && GetTickCount64() < limit) Sleep(5);
    Check(recorder.Finished() && recorder.Error().empty(), "a large recording ends");
    const auto video = DecodeVideo(large, 1280, 720);
    Check(video.frames >= 10 && video.Starts(0xe02020U) && video.Ends(0x20c040U), "large pictures keep their colours");
  }
  MFShutdown();
  if (!output.empty()) {
    SendMessageW(ui.StackWindow(), WM_MOUSEMOVE, 0, MAKELPARAM(40, 40));
    CaptureUI(ui.StackWindow(), output / L"recording-card.png", imaging.Get());
  }
  SendMessageW(ui.StackWindow(), WM_COMMAND, 203, 0);

  // The real screen, and locking while recording: what was recorded is kept.
  CaptureWindows real(store, [&] { ++notifications; }, [] { return "day"; },
      [&] { return std::make_pair(desktop, RECT{100, 100, 740, 500}); },
      [](HWND, Store&, const Json&) { return ClipboardWriteResult{true, 1}; });
  real.Record();
  SendMessageW(real.SelectionWindow(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 20));
  SendMessageW(real.SelectionWindow(), WM_LBUTTONUP, 0, MAKELPARAM(341, 221));
  SendMessageW(real.RecordingWindow(), WM_COMMAND, 1, 0);
  const auto until = GetTickCount64() + 2500;
  PumpCaptureUntil(real, [&] { return GetTickCount64() >= until; });
  real.Protect();
  PumpCaptureUntil(real, [&] { return !real.Recording(); });
  Check(notifications == 2 && store.List(Module::Capture).size() == 2 && !real.StackWindow(), "locking keeps the video and shows nothing");

  // The program ends in the middle of a recording; the next start finds it.
  {
    CaptureWindows leaving(store, [&] { ++notifications; }, [] { return "day"; },
        [&] { return std::make_pair(desktop, RECT{100, 100, 740, 500}); },
        [](HWND, Store&, const Json&) { return ClipboardWriteResult{true, 1}; });
    leaving.Record();
    SendMessageW(leaving.SelectionWindow(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 20));
    SendMessageW(leaving.SelectionWindow(), WM_LBUTTONUP, 0, MAKELPARAM(341, 221));
    SendMessageW(leaving.RecordingWindow(), WM_COMMAND, 1, 0);
    const auto enough = GetTickCount64() + 2500;
    PumpCaptureUntil(leaving, [&] { return GetTickCount64() >= enough; });
  }
  Check(store.List(Module::Capture).size() == 2 && store.RecoverRecordings() == 1 && store.List(Module::Capture).size() == 3,
      "a recording cut short by leaving is kept");
  for (const auto& video : store.List(Module::Capture)) {
    const auto seconds = VideoSeconds(store.Asset(video));
    Check(seconds && *seconds > 0.2 && *seconds < 10, "every recording has its length");
  }
}

int wmain(int argc, wchar_t** argv) {
  try {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (argc == 2 && std::wstring(argv[1]) == L"--capsule-navigation-native")
      SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    else
      SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto root = std::filesystem::temp_directory_path() /
                (L"xsime-peripheral-test-" + workbench::Wide(NewId()));
    std::filesystem::create_directories(root);
    SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str());
    if (argc == 2 && std::wstring(argv[1]) == L"--capture-preview") {
      CapturePreview(root / L"capture-preview");
      std::filesystem::remove_all(root);
      CoUninitialize(); return 0;
    }
    if (argc >= 2 && std::wstring(argv[1]) == L"--capture-ui") {
      CaptureFeatures(root / L"capture", argc == 3 ? std::filesystem::path(argv[2]) : std::filesystem::path{});
      CapturePerformance(root / L"capture-performance");
      std::cout << "PASS: capture stack parity, hover, editing, overflow, copy and protection" << std::endl;
      std::filesystem::remove_all(root);
      CoUninitialize(); return 0;
    }
    if (argc >= 2 && std::wstring(argv[1]) == L"--capture-tools") {
      const auto output = argc == 3 ? std::filesystem::path(argv[2]) : std::filesystem::path{};
      Codes();
      References(root / L"references", output);
      FileNames(root / L"file-names");
      LeftRecordings(root / L"left-recordings");
      CaptureTools(root / L"capture-tools", output);
      std::cout << "PASS: codes, citations, file names, capture tools, joining, recognised text and pins" << std::endl;
      std::filesystem::remove_all(root);
      CoUninitialize();
      return 0;
    }
    if (argc >= 2 && std::wstring(argv[1]) == L"--recording") {
      RealRecognition();
      ScreenRecording(root / L"recording", argc == 3 ? std::filesystem::path(argv[2]) : std::filesystem::path{});
      std::cout << "PASS: text recognition and screen recording with the parts of Windows" << std::endl;
      std::filesystem::remove_all(root);
      CoUninitialize();
      return 0;
    }
    if (argc == 2 && (std::wstring(argv[1]) == L"--capsule-navigation" ||
                      std::wstring(argv[1]) == L"--capsule-navigation-native")) {
      CapsuleNavigation(root / L"capsule-navigation", std::wstring(argv[1]) == L"--capsule-navigation-native");
      std::cout << "PASS: Capsule mouse navigation in detached and borrowed modes" << std::endl;
      std::filesystem::remove_all(root);
      CoUninitialize();
      return 0;
    }
    if (argc >= 2 && std::wstring(argv[1]) == L"--hosts") {
      HostWindows(root / L"hosts", argc == 3 ? std::filesystem::path(argv[2]) : std::filesystem::path{});
      std::cout << "PASS: the host windows share one rail at 100%, 150% and 200%" << std::endl;
      std::filesystem::remove_all(root);
      CoUninitialize();
      return 0;
    }
    if (argc == 2 && std::wstring(argv[1]) == L"--selection") {
      Selection(root / L"selection");
      std::cout << "PASS: every button is about what is on the screen" << std::endl;
      std::filesystem::remove_all(root);
      CoUninitialize();
      return 0;
    }
    Storage(root / L"store");
    HistoryOrdering(root / L"history-ordering");
    ClipboardArchives(root / L"clipboard-archives");
    HistoryCleanup(root / L"history-cleanup");
    ImagePasteGuards();
    CapsulePreferences(root / L"capsule-preferences");
    MailboxPreferences(root / L"mailbox-preferences");
    MailWorkspace(root / L"mail-workspace");
    AutomaticClipboard(root / L"clipboard");
    CaptureFeatures(root / L"capture",
                    argc == 3 && std::wstring(argv[1]) == L"--ui"
                        ? std::filesystem::path(argv[2])
                        : std::filesystem::path{});
    Routes();
    TerminalTest();
    Staging();
    auto markdown = FormatMessage(
        "# Title\n**bold** and *italic* and "
        "`code`\n[site](https://example.com)\n> quote\n| A | B |\n|---|---|\n| "
        "one | two |\n",
        true);
    std::wstring display;
    bool bold = false, italic = false, code = false, link = false,
         quote = false;
    for (const auto& span : markdown) {
      display += span.text;
      bold |= span.bold;
      italic |= span.italic;
      code |= span.code;
      link |= span.link == L"https://example.com";
      quote |= span.quote;
    }
    Check(bold && italic && code && link && quote &&
              display.find(L'\t') != display.npos &&
              display.find(L"**") == display.npos &&
              display.find(L"---") == display.npos,
          "Markdown preserves semantic styles, safe links and selectable table "
          "columns");
    auto unsafe = FormatMessage("[bad](file:///C:/Windows/test.exe)", true);
    Check(
        std::all_of(unsafe.begin(), unsafe.end(),
                    [](const auto& s) { return s.link.empty(); }),
        "message formatting never turns local or executable URIs into actions");
    if (argc == 3 && std::wstring(argv[1]) == L"--ui") {
      CapsuleReopening(root / L"capsule-reopening");
      ClipboardCardActions(root / L"clipboard-actions");
      CapsuleCancellation(root / L"capsule-cancellation");
      CapsuleNavigation(root / L"capsule-navigation");
      MailboxReopening(root / L"mailbox-reopening");
      CardHover(root / L"card-hover", argv[2]);
      UI(root / L"ui", argv[2]);
    }
    std::cout
        << "PASS: Capsule persistence, conflicts, DPAPI, physical chords, "
           "Mailbox routing/assets, ConPTY, detached Buffer staging"
        << std::endl;
    std::filesystem::remove_all(root);
    CoUninitialize();
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << std::endl;
    return 1;
  }
}
