#pragma once
// What the account screens say, word for word as in the Apple apps (`ServiceText` in
// RimesCore). Kept short on purpose: the user agrees once, on the sign-in page of xsime.com,
// and the details stand in its privacy notice, which the screens link to.
#include "clock.hpp"
#include "service_client.hpp"
#include <optional>
#include <string>
#include <utility>

namespace xsime::service::service_text {

/// Under the button to sign in.
std::string SignedOutNote(bool chinese);
/// The same for the service at `address`: a server of the user's own is named, and promises
/// nothing of an AI.
std::string SignedOutNote(bool chinese, const std::string& address);

// The service address
std::string ServerTitle(bool chinese);
/// What the row shows for the address in use.
std::string ServerValue(const std::string& address, bool chinese);
/// Under the field where the address is typed.
std::string ServerNote(bool chinese);
std::string ServerPlaceholder();
/// Said for an address that cannot be used.
std::string ServerInvalid(bool chinese);
/// Said for an address on the user's own network where the platform reaches it only by HTTPS.
std::string ServerNeedsHttps(bool chinese);
/// Asked before the address changes while someone is signed in.
std::string ServerChangeWarning(bool chinese);
std::string ServerSave(bool chinese);
std::string ServerReset(bool chinese);
/// What signing in gives on a server of the user's own, for the card that invites to sign in.
std::string OwnServerPitch(bool chinese);
/// What deleting the account does, shown before the user confirms.
std::string DeleteConsequences(bool chinese);
/// How an account without a password is deleted: there is nothing to type here, so the
/// service does it on its own page, shortly after a fresh sign-in with the platform.
std::string DeleteOnSiteSteps(bool chinese);
/// Shown when the service still knows the account after the user said it was deleted.
std::string StillThere(bool chinese);

/// How long a membership lasts, for the account screen. The day named is the last one it
/// covers: a membership that ends as a day begins is good until the day before.
std::string MembershipValidity(const ServiceMembership& membership, bool chinese, const TimeZone& zone = SystemZone);
/// What a membership adds at the service's AI, as a sentence for the account screen. Nothing
/// for an ordinary account and for a membership that adds nothing there.
std::optional<std::string> MembershipAiBenefit(const std::optional<ServiceMembership>& membership, bool chinese);

/// What a period's requests are counted over, as the name of a row.
std::string AllowanceTitle(ServiceAiPeriod period, bool chinese);
std::string AllowanceCount(std::int64_t limit, std::int64_t remaining, bool chinese);
/// When the whole number is back. A period other than the day begins with its first request, so
/// before that there is no time to name and this is nothing. It is nothing too once the time has
/// passed: what is shown is then older than the period, and the service has to be asked again.
std::optional<std::string> AllowanceReset(const ServiceAiWindow& window, WallTime now, bool chinese, const TimeZone& zone = SystemZone);
/// How the periods run, said once for all of them. Nothing when only days are counted.
std::optional<std::string> AllowanceNote(const ServiceAiAllowance& allowance, bool chinese);
/// Shown in place of the numbers when the service allows this account no requests.
std::string NoAllowance(bool is_member, bool chinese);
/// A time still to come, as short as it can be said: the hour alone for today, "明天" for
/// tomorrow, otherwise the date, with the year only when it is more than half a year away.
std::string Moment(WallTime time, WallTime now, bool chinese, const TimeZone& zone = SystemZone);

/// The switch that lets the service use conversations to improve the answers. It is on until
/// the account's owner turns it off.
std::string ImproveName(bool chinese);
/// Under the switch. New words take a new `built_in_ai::kImproveNotice`.
std::string ImproveNote(bool chinese);
/// The button for `ForgetConversations`, what it asks first, and what it says afterwards. Pairs
/// are a title and a text.
std::string DeleteConversations(bool chinese);
std::pair<std::string, std::string> DeleteConversationsQuestion(bool chinese);
std::pair<std::string, std::string> ConversationsDeleted(bool chinese);

/// The model behind the service's AI, on one line.
std::string ModelNotice(const ServiceAiModelNotice& notice, bool chinese);
/// The label that has to stay beside whatever an AI wrote.
std::string AiGenerated(bool chinese);

/// A message for the user. The service's own messages are not shown: they are in one language only.
std::string Message(const ServiceError& error, bool chinese);

} // namespace xsime::service::service_text
