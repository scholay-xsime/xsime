#include "http.hpp"
#include <exception>

namespace xsime::service {

void StreamInto(Transport& transport, const HttpRequest& request, const std::function<bool(int)>& status, const std::function<bool(std::string_view)>& data,
                const CancelToken& cancel) {
    cancel.ThrowIfCancelled();
    std::exception_ptr failure;
    const auto guarded = [&](const auto& receive, const auto& value) {
        if (failure) return false;
        try {
            return receive(value);
        } catch (...) {
            failure = std::current_exception();
            return false;
        }
    };
    transport.Stream(request, [&](int value) { return guarded(status, value); }, [&](std::string_view value) { return guarded(data, value); }, cancel);
    if (failure) std::rethrow_exception(failure);
}

HttpResponse Transport::Send(const HttpRequest& request, const CancelToken& cancel) {
    HttpResponse response;
    StreamInto(
        *this, request,
        [&](int status) {
            response.status = status;
            return true;
        },
        [&](std::string_view data) {
            if (response.body.size() + data.size() > kMaximumAnswer) throw NetworkError("the answer is too long");
            response.body.append(data);
            return true;
        },
        cancel);
    return response;
}

} // namespace xsime::service
