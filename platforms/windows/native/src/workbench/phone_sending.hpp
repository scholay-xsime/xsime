#pragma once
#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace xsime::service { struct DeviceLinkState; }

namespace rimes::windows::workbench {
struct Phone {
  std::string id, name;
  std::string detail = {};  // what it is and how it stands, for a list: "iPhone · 已配对"
  friend bool operator==(const Phone&, const Phone&) = default;
};
// What a place that has a text can offer. Nothing is shown where no phone is paired.
struct PhoneOffer {
  std::vector<Phone> phones;
  bool allowed = false;
  std::wstring title, help;
  bool signed_in = false;
  friend bool operator==(const PhoneOffer&, const PhoneOffer&) = default;
};
// Without the phone a text came from.
PhoneOffer OfferPhones(const xsime::service::DeviceLinkState& devices, const std::string& except = {});

struct PhoneSending {
  std::function<PhoneOffer(const std::string& except)> offer;
  std::function<void(HWND from, std::string text, std::string title, const Phone& phone)> send;
  PhoneOffer Offer(const std::string& except = {}) const { return offer ? offer(except) : PhoneOffer{}; }
};
// 信箱 › 手机: a row for each phone, and one short line where nothing can be sent.
struct PhonePage {
  std::vector<std::wstring> rows;
  std::wstring note;
  bool allowed = false;
};
PhonePage ShowPhonePage(const PhoneOffer& offer);
// Only a text with something in it, to a phone of the list.
bool CanSendToPhone(const PhonePage& page, int chosen, const std::wstring& text);
// The title of a text an AI wrote says so on the phone as well.
std::string PhoneTitle(const std::string& title, bool by_ai);
}  // namespace rimes::windows::workbench
