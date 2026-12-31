#include "phone_sending.hpp"

#include "../../../../../Shared/ServiceCore/device_link.hpp"
#include "../../../../../Shared/ServiceCore/device_link_text.hpp"
#include "provider.hpp"

namespace rimes::windows::workbench {
PhoneOffer OfferPhones(const xsime::service::DeviceLinkState& devices, const std::string& except) {
  PhoneOffer offer;
  offer.signed_in = devices.is_signed_in;
  for (const auto& phone : devices.Phones())
    if (phone.id.text() != except)
      offer.phones.push_back({phone.id.text(), phone.name,
                              xsime::service::device_link_text::PlatformName(phone.platform) + " · " +
                                  xsime::service::device_link_text::Status(phone, true)});
  if (offer.phones.empty()) return offer;
  offer.allowed = devices.can_send;
  offer.title = offer.allowed ? L"发送到手机" : L"发送到手机（会员功能）";
  offer.help = !offer.allowed ? Wide(xsime::service::device_link_text::MembersOnly(true))
      : offer.phones.size() == 1 ? L"发送到“" + Wide(offer.phones[0].name) + L"”" : L"发送到手机";
  return offer;
}
PhonePage ShowPhonePage(const PhoneOffer& offer) {
  PhonePage page;
  for (const auto& phone : offer.phones)
    page.rows.push_back(Wide(phone.detail.empty() ? phone.name : phone.name + " · " + phone.detail));
  page.allowed = offer.allowed && !offer.phones.empty();
  if (!offer.signed_in && offer.phones.empty()) page.note = Wide(xsime::service::device_link_text::SignInFirst(true));
  else if (offer.phones.empty()) page.note = L"还没有配对的手机。";
  else if (!offer.allowed) page.note = Wide(xsime::service::device_link_text::MembersOnly(true));
  return page;
}
bool CanSendToPhone(const PhonePage& page, int chosen, const std::wstring& text) {
  return page.allowed && chosen >= 0 && static_cast<std::size_t>(chosen) < page.rows.size() &&
         text.find_first_not_of(L" \t\r\n\u3000") != std::wstring::npos;
}
std::string PhoneTitle(const std::string& title, bool by_ai) {
  if (!by_ai) return title;
  return title.empty() ? "AI 生成" : "AI 生成 · " + title;
}
}  // namespace rimes::windows::workbench
