#pragma once
// The whole service through one call that takes and gives JSON, for a page written in another
// language. The JNI layer for Android is built on it; nothing here knows about Java.
//
// What is given back for the screen is worded already, in the same words as on the Apple apps.
#include "user_service.hpp"
#include <memory>
#include <string>

namespace xsime::service {

class ServiceBridge {
  public:
    /// `open_page` shows the sign-in page in the system's browser and says whether that could be
    /// done. `changed` is called after every change of the state, on a thread of its own.
    ServiceBridge(UserServiceParts parts, std::function<bool(const std::string& url)> open_page, std::function<void()> changed);
    ~ServiceBridge() { Close(); }

    /// Runs `name` with `arguments`, a JSON object, and gives back `{"result": …}` or
    /// `{"error": {"kind", "code", "message"}}`, where `message` is what to show. `chinese` among
    /// the arguments picks the language; without it, it is Chinese. Never throws. The names are
    /// listed in README.md. All but `state`, `words`, `answer`, `cancelSignIn`, `clearError`,
    /// `stop` and `settingsChanged` may block for as long as a network takes.
    std::string Call(const std::string& name, const std::string& arguments, const AiProgress& progress = {}, const CancelToken& cancel = {});

    /// Gives up whatever is under way and waits for it. Every other call ends with an error then.
    void Close();

    UserService& service() { return service_; }

    // What an app stores of the user's, as JSON.

    /// `{"id", "text", "title", "device", "deviceName", "platform", "sentAt"}`.
    static std::string TextJson(const ReceivedDeviceText& text);
    /// An object with `true`, `false` or a text for each setting, and `null` for one that has not
    /// been chosen.
    static std::string SettingsJson(const SettingValues& values);
    /// Throws `std::invalid_argument` for anything else. A name this version does not know is left out.
    static SettingValues SettingsFromJson(const std::string& json);

  private:
    SignInPage sign_in_page_;
    UserService service_;
};

} // namespace xsime::service
