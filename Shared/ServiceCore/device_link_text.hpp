#pragma once
// What the pages for the user's devices say, word for word as in the Apple apps
// (`DeviceLinkText` in RimesCore). None of it promises more than docs/protocols/envelope.md does.
#include "device_link.hpp"
#include <string>

namespace xsime::service::device_link_text {

/// For everything a membership is needed for. It says no more than this: nobody can buy one.
std::string MembersOnly(bool chinese);
std::string SignInFirst(bool chinese);

// Devices

std::string Status(const LinkedDevice& device, bool chinese);
std::string PlatformName(Platform platform);
/// Shown before a device is removed.
std::string Removal(const std::string& name, bool chinese);

// Pairing

std::string PairingSteps(bool chinese);
/// Asked on the computer once a phone has scanned the code.
std::string PairingQuestion(const std::string& name, Platform platform, bool chinese);
/// What allowing means. The name above is the phone's own claim, so it proves nothing.
std::string PairingConsequences(bool chinese);
std::string Pairing(const DevicePairingFailure& failure, bool chinese);

// Text

std::string Transfer(const DeviceTransfer& transfer, bool chinese);
std::string Sending(DeviceSendError::Kind error, bool chinese);
/// How texts are protected, and what that does not cover.
std::string Protection(bool chinese);

// The computer's clipboard

/// The switch on a computer. It stands alone: no note goes with it.
std::string ClipboardSwitch(bool chinese);
/// The short notice on the computer after a phone was given texts.
std::string ClipboardTaken(const std::string& phone_name, bool chinese);
/// On the phone: the computer answered, and has no text to give.
std::string ClipboardEmpty(bool chinese);
/// On the phone: why there are no texts.
std::string Clipboard(const DeviceClipboardError& failure, bool chinese);

// Settings sync

/// Beside the switch while it is off. The rest is in `SyncExplanation`.
std::string SyncNote(bool chinese);
std::string SyncExplanation(bool chinese);
/// `has_devices`: whether this device is paired with any.
std::string Sync(const SettingsSyncState& state, bool has_devices, bool chinese);
/// Asked before sync is reset.
std::string ResetConsequences(bool chinese);
/// Asked before what the service holds is deleted.
std::string ClearConsequences(bool chinese);

// Problems

std::string Problem(const DeviceLinkProblem& problem, bool chinese);
/// `retries` is false where nothing happens unless the user tries again.
std::string Service(const CloudError& error, bool chinese, bool retries = true);

} // namespace xsime::service::device_link_text
