#pragma once
#include <memory>

#include "../ui/theme.hpp"
#include "../workbench/phone_sending.hpp"
#include "../workbench/runtime.hpp"
#include "store.hpp"
#include "media.hpp"
#include "clipboard_actions.hpp"
#include "cloud_sync.hpp"

namespace rimes::windows::peripherals {
class MailView;
class Windows {
 public:
  explicit Windows(
      workbench::Runtime&, std::filesystem::path root = DefaultRoot(),
      workbench::Runtime::APIGenerator generate = workbench::GenerateText,
      ClipboardSource clipboard = {}, ClipboardActions actions = {});
  ~Windows();
  void Open(Module);
  void Open(bool mailbox = false);
  void Toggle(bool mailbox);
  void Manage(bool mailbox = false);
  void Tick();
  void Protect();
  void Resume();
  void PreviewTheme(std::optional<ui::ThemeId>);
  void ClipboardChanged();
  // Where a text can be sent to one of the user's phones. Again whenever that changes.
  void SetPhoneSending(workbench::PhoneSending);
  void InboxChanged();  // something has arrived
  bool CollectClipboard() const;
  void SetCollectClipboard(bool);
  void CaptureArea();
  CloudSync::State CloudState() const;
  // Both ask first where something is to be decided.
  void ChooseCloudFolder(HWND owner);
  void StopCloudSync(HWND owner);
  void SyncCloudNow();
  bool HandleMessage(MSG*);
  HWND Handle(bool mailbox) const;
  // The Mailbox 「邮箱」 workspace, once the Mailbox window exists.
  MailView* MailWorkspace() const;
  std::vector<workbench::PluginView> Plugins() const;
  bool SetPluginEnabled(const std::string& id, bool enabled,
                        std::string* error);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
}  // namespace rimes::windows::peripherals
