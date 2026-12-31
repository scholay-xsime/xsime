#pragma once
#include <exception>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace xsime::service {

/// An error the service reported, or a response the client refuses to trust.
class ServiceError : public std::exception {
  public:
    int status = 0;
    std::string code;
    /// The service's own words, in one language only: never shown.
    std::string message;
    /// More about the same `code`, where the service gives it: why a sign-in ended, for one.
    std::optional<std::string> reason;

    ServiceError(int status, std::string code, std::string message = {}, std::optional<std::string> reason = std::nullopt);
    /// Reads the refusal in an answer. The account routes and both formats of the AI routes put
    /// the code and the message under `error`; an answer without them is known by its status.
    static ServiceError FromBody(int status, std::string_view body);

    static ServiceError InvalidAddress() { return {0, "invalid_address", "The service address must be an HTTPS address, or an address on this device or network."}; }
    /// An address the rule takes, on a platform that reaches it only by HTTPS.
    static ServiceError AddressNeedsHttps() { return {0, "address_needs_https", "On this device the service address must be an HTTPS address."}; }
    static ServiceError BadResponse() { return {0, "bad_response", "The service sent an unexpected response."}; }
    /// The user closed the sign-in page or chose not to agree.
    static ServiceError SignInCancelled() { return {0, "sign_in_cancelled", "Sign-in was cancelled."}; }
    /// The system would not show the sign-in page.
    static ServiceError SignInUnavailable() { return {0, "sign_in_unavailable", "The sign-in page could not be opened."}; }
    /// The page came back with something this sign-in did not ask for.
    static ServiceError SignInMismatch() { return {0, "sign_in_mismatch", "The sign-in answer does not belong to this request."}; }
    static ServiceError SignedOut() { return {401, "signed_out"}; }
    /// The tokens could not be traded just now: another process of the input method is at it, or
    /// this one is closing. The sign-in stands and the next request tries again. It counts as
    /// trouble at the service (5xx), so whoever waits and retries then does so here too.
    static ServiceError RefreshBusy() { return {503, "refresh_busy"}; }

    /// This device's store for secrets does not open now, so nobody knows whether there is a sign-in.
    /// `message` may say what the system calls it.
    static ServiceError StoreLocked() { return {0, "store_locked"}; }

    bool IsUnauthorized() const { return status == 401; }
    bool IsStoreLocked() const { return code == "store_locked"; }
    bool IsRefreshBusy() const { return code == "refresh_busy"; }
    /// This device was removed from the account, from here or from another device, and its
    /// sign-in ended with that.
    bool IsDeviceRemoved() const { return reason == "device_removed"; }
    /// The site's safety review did not let the question, or the answer, through. It can come when
    /// a part of the answer is on the screen: that part is removed. Sending the same text again
    /// changes nothing.
    bool IsContentRefused() const { return code == "ai_content_refused"; }
    /// The service did not take the request as it was written, so it may take it with a parameter
    /// spelled another way. Text the safety review refused is not sent a second time for that.
    bool MayBeSpelling() const { return (status == 400 || status == 422) && !IsContentRefused(); }
    /// The service no longer accepts this sign-in: the user has to sign in again.
    bool EndsSession() const { return status == 401 || code == "account_grant_invalid" || code == "account_client_unknown"; }

    const char* what() const noexcept override { return code.c_str(); }

    friend bool operator==(const ServiceError& a, const ServiceError& b) {
        return a.status == b.status && a.code == b.code && a.message == b.message && a.reason == b.reason;
    }
    friend bool operator!=(const ServiceError& a, const ServiceError& b) { return !(a == b); }
};

/// Trouble on this device: the store for secrets, or a file. `where` and `number` are the
/// system's, so that whoever is told the message can look it up.
class SystemError : public std::runtime_error {
  public:
    SystemError(const std::string& where, long long number) : std::runtime_error(where + " " + std::to_string(number)), number(number) {}
    long long number;
};

/// The store for secrets wants a password, and the user has not given it. Nothing is lost.
class StoreLockedError : public SystemError {
  public:
    using SystemError::SystemError;
};

/// The item is there, whole and made on this machine, and the system refuses to decrypt it. It may
/// never open again. Only for exactly that: an item that could not be read is a `SystemError`.
class SealedError : public SystemError {
  public:
    using SystemError::SystemError;
};

} // namespace xsime::service
