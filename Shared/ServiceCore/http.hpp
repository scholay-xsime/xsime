#pragma once
// What the core asks of a platform's HTTP client.
#include "bytes.hpp"
#include "cancel.hpp"
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xsime::service {

/// The service could not be reached, or the connection broke: no network, no such host, no
/// answer in time, a certificate that is not good. The text is for a log, never for a screen.
struct NetworkError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct HttpRequest {
    std::string method = "GET";
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    Bytes body;
    /// The longest time without a single byte, in seconds.
    double idle_timeout = 20;
    /// The longest time in all. 0: no limit.
    double total_timeout = 0;
};

struct HttpResponse {
    int status = 0;
    Bytes body;
};

/// A platform's HTTP client. Every method may be called from any thread, several at once.
///
/// It never follows a redirect, so that no token goes to another host; it sends no cookies,
/// keeps nothing on disk, checks certificates, and adds no header that names the user.
class Transport {
  public:
    virtual ~Transport() = default;

    /// Sends the request and hands over the answer as it comes: first `status`, then each piece of
    /// the body. Either may return false to end the answer there; that is no failure. Neither
    /// throws. Throws `NetworkError`, or `CancelledError` soon after `cancel` was called off.
    virtual void Stream(const HttpRequest& request, const std::function<bool(int)>& status, const std::function<bool(std::string_view)>& data,
                        const CancelToken& cancel) = 0;

    /// The whole answer at once.
    HttpResponse Send(const HttpRequest& request, const CancelToken& cancel = {});

    /// No answer but a stream is longer than this.
    static constexpr std::size_t kMaximumAnswer = 16 * 1024 * 1024;
};

/// `Stream` for receivers that may throw: what they throw ends the answer and comes out here.
void StreamInto(Transport& transport, const HttpRequest& request, const std::function<bool(int)>& status, const std::function<bool(std::string_view)>& data,
                const CancelToken& cancel);

} // namespace xsime::service
