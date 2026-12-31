#include "phone_sending.hpp"

#include "../../../../../Shared/ServiceCore/device_link.hpp"
#include "../../../../../Shared/ServiceCore/device_link_text.hpp"
#include "provider.hpp"

namespace rimes::windows::workbench {
PhoneOffer OfferPhones(const xsime::service::DeviceLinkState& devices, const std::string& except) {
  PhoneOffer offer;
  for (const auto& phone : devices.Phones())
    if (phone.id.text() != except) offer.phones.push_back({phone.id.text(), phone.name});
  if (offer.phones.empty()) return offer;
  offer.allowed = devices.can_send;
  offer.title = offer.allowed ? L"发送到手机" : L"发送到手机（会员功能）";
  offer.help = !offer.allowed ? Wide(xsime::service::device_link_text::MembersOnly(true))
      : offer.phones.size() == 1 ? L"发送到“" + Wide(offer.phones[0].name) + L"”" : L"发送到手机";
  return offer;
}
std::string PhoneTitle(const std::string& title, bool by_ai) {
  if (!by_ai) return title;
  return title.empty() ? "AI 生成" : "AI 生成 · " + title;
}
}  // namespace rimes::windows::workbench
