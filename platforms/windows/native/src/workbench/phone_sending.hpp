#pragma once
#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace xsime::service { struct DeviceLinkState; }

namespace rimes::windows::workbench {
struct Phone {
  std::string id, name;
  friend bool operator==(const Phone&, const Phone&) = default;
};
// What a place that has a text can offer. Nothing is shown where no phone is paired.
struct PhoneOffer {
  std::vector<Phone> phones;
  bool allowed = false;
  std::wstring title, help;
  friend bool operator==(const PhoneOffer&, const PhoneOffer&) = default;
};
// Without the phone a text came from.
PhoneOffer OfferPhones(const xsime::service::DeviceLinkState& devices, const std::string& except = {});

struct PhoneSending {
  std::function<PhoneOffer(const std::string& except)> offer;
  std::function<void(HWND from, std::string text, std::string title, const Phone& phone)> send;
  PhoneOffer Offer(const std::string& except = {}) const { return offer ? offer(except) : PhoneOffer{}; }
};
// The title of a text an AI wrote says so on the phone as well.
std::string PhoneTitle(const std::string& title, bool by_ai);
}  // namespace rimes::windows::workbench
