// HTTP on Windows, with WinHTTP. Its asynchronous form, because only that one can be called off
// safely: the system calls back, and the thread that asked waits.
#include "platform.hpp"
#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <vector>
#include <windows.h>
#include <winhttp.h>

namespace xsime::service::platform {
namespace {

[[noreturn]] void Fail(const char* where, DWORD error) { throw NetworkError(std::string(where) + " " + std::to_string(error)); }

struct Handle {
    HINTERNET value = nullptr;
    Handle() = default;
    explicit Handle(HINTERNET value) : value(value) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { Close(); }
    void Close() {
        if (value) WinHttpCloseHandle(value);
        value = nullptr;
    }
};

std::wstring Wide(std::string_view text) {
    if (text.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) throw NetworkError("not a text");
    std::wstring out(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), out.data(), length);
    return out;
}

/// What the system has reported of one request. It outlives the handle.
struct Report {
    std::mutex mutex;
    std::condition_variable changed;
    DWORD done = 0, value = 0, error = 0;
    bool is_cancelled = false, is_closed = false;
};

void CALLBACK Callback(HINTERNET, DWORD_PTR context, DWORD status, LPVOID information, DWORD length) {
    auto* const report = reinterpret_cast<Report*>(context);
    if (!report) return;
    const std::lock_guard<std::mutex> lock(report->mutex);
    switch (status) {
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE: report->done = status; break;
    case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE:
        report->done = status;
        report->value = *static_cast<DWORD*>(information);
        break;
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        report->done = status;
        report->value = length;
        break;
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR: report->error = static_cast<WINHTTP_ASYNC_RESULT*>(information)->dwError; break;
    case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING: report->is_closed = true; break;
    default: return;
    }
    // With the lock: once the handle is closed, whoever waits may be gone right after.
    report->changed.notify_all();
}

class WinHttpTransport final : public Transport {
  public:
    WinHttpTransport() : session_(WinHttpOpen(L"XSIME", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC)) {
        if (!session_.value) Fail("WinHttpOpen", GetLastError());
        // Windows 10 does not know the newer one everywhere.
        DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
        if (!WinHttpSetOption(session_.value, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols)) {
            protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
            WinHttpSetOption(session_.value, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols);
        }
    }

    void Stream(const HttpRequest& request, const std::function<bool(int)>& status, const std::function<bool(std::string_view)>& data, const CancelToken& cancel) override {
        cancel.ThrowIfCancelled();
        const std::wstring url = Wide(request.url);
        URL_COMPONENTS parts{};
        parts.dwStructSize = sizeof parts;
        parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = static_cast<DWORD>(-1);
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) Fail("WinHttpCrackUrl", GetLastError());
        const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
        std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
        path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
        const bool is_secure = parts.nScheme == INTERNET_SCHEME_HTTPS;

        const Handle connection(WinHttpConnect(session_.value, host.c_str(), parts.nPort, 0));
        if (!connection.value) Fail("WinHttpConnect", GetLastError());
        Exchange exchange(connection.value, Wide(request.method), path, is_secure, request, cancel);

        std::wstring headers;
        for (const auto& [name, value] : request.headers) headers += Wide(name) + L": " + Wide(value) + L"\r\n";
        // The body stays where it is until the request is over.
        void* const body = request.body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(request.body.data());
        const auto length = static_cast<DWORD>(request.body.size());
        exchange.Start("WinHttpSendRequest", WinHttpSendRequest(exchange.handle(), headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                                                               static_cast<DWORD>(headers.size()), body, length, length, exchange.context()));
        exchange.Wait(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE);
        exchange.Start("WinHttpReceiveResponse", WinHttpReceiveResponse(exchange.handle(), nullptr));
        exchange.Wait(WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE);
        DWORD code = 0, size = sizeof code;
        if (!WinHttpQueryHeaders(exchange.handle(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &size, WINHTTP_NO_HEADER_INDEX))
            Fail("WinHttpQueryHeaders", GetLastError());
        // The system takes a connection that breaks off for the end of the answer.
        std::uint64_t left = 0;
        size = sizeof left;
        const bool has_length = WinHttpQueryHeaders(exchange.handle(), WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER64, WINHTTP_HEADER_NAME_BY_INDEX, &left, &size,
                                                    WINHTTP_NO_HEADER_INDEX)
                                && request.method != "HEAD";
        const auto finish = [&] {
            if (has_length && left > 0) throw NetworkError("the answer is not whole");
        };
        if (!status(static_cast<int>(code))) return;
        for (;;) {
            exchange.Start("WinHttpQueryDataAvailable", WinHttpQueryDataAvailable(exchange.handle(), nullptr));
            const DWORD available = exchange.Wait(WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE);
            if (available == 0) return finish();
            const DWORD wanted = std::min<DWORD>(available, static_cast<DWORD>(exchange.buffer.size()));
            exchange.Start("WinHttpReadData", WinHttpReadData(exchange.handle(), exchange.buffer.data(), wanted, nullptr));
            const DWORD count = exchange.Wait(WINHTTP_CALLBACK_STATUS_READ_COMPLETE);
            if (count == 0) return finish();
            left -= std::min<std::uint64_t>(left, count);
            if (!data(std::string_view(exchange.buffer.data(), count))) return;
        }
    }

  private:
    class Exchange {
      public:
        Exchange(HINTERNET connection, const std::wstring& method, const std::wstring& path, bool is_secure, const HttpRequest& request, const CancelToken& cancel)
            : idle_(request.idle_timeout), end_(std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(request.total_timeout))),
              has_end_(request.total_timeout > 0),
              request_(WinHttpOpenRequest(connection, method.c_str(), path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, is_secure ? WINHTTP_FLAG_SECURE : 0)) {
            if (!request_.value) Fail("WinHttpOpenRequest", GetLastError());
            // Set before anything can fail: from here on the end of the handle is reported.
            DWORD_PTR context = this->context();
            if (!WinHttpSetOption(request_.value, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof context)
                || WinHttpSetStatusCallback(request_.value, Callback, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0) == WINHTTP_INVALID_STATUS_CALLBACK)
                Fail("WinHttpSetStatusCallback", GetLastError());
            is_reported_ = true;
            Option(WINHTTP_OPTION_DISABLE_FEATURE, WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION);
            // The time without a byte is kept in `Wait`. The system's own limits are no shorter.
            const int idle = static_cast<int>(idle_ * 1'000) + 1'000;
            WinHttpSetTimeouts(request_.value, idle, idle, idle, idle);
            Option(WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT, static_cast<DWORD>(idle));
            wake_ = cancel.OnCancel([this] {
                const std::lock_guard<std::mutex> lock(report_.mutex);
                report_.is_cancelled = true;
                report_.changed.notify_all();
            });
        }
        /// Waits until the system has let go of the buffers.
        ~Exchange() {
            wake_.Reset();
            request_.Close();
            if (!is_reported_) return;
            std::unique_lock<std::mutex> lock(report_.mutex);
            report_.changed.wait(lock, [&] { return report_.is_closed; });
        }
        HINTERNET handle() const { return request_.value; }
        DWORD_PTR context() { return reinterpret_cast<DWORD_PTR>(&report_); }

        void Start(const char* where, BOOL is_started) {
            where_ = where;
            if (!is_started) Fail(where, GetLastError());
        }
        /// The number that came with it.
        DWORD Wait(DWORD status) {
            using Steady = std::chrono::steady_clock;
            auto limit = Steady::now() + std::chrono::duration_cast<Steady::duration>(std::chrono::duration<double>(idle_));
            if (has_end_) limit = std::min(limit, end_);
            std::unique_lock<std::mutex> lock(report_.mutex);
            const bool is_there = report_.changed.wait_until(lock, limit, [&] { return report_.done == status || report_.error != 0 || report_.is_cancelled; });
            if (report_.is_cancelled) throw CancelledError();
            if (report_.error != 0) Fail(where_, report_.error);
            if (!is_there) throw NetworkError("no answer in time");
            report_.done = 0;
            return report_.value;
        }

        std::vector<char> buffer = std::vector<char>(16 * 1024);

      private:
        void Option(DWORD option, DWORD value) { WinHttpSetOption(request_.value, option, &value, sizeof value); }

        Report report_;
        const double idle_;
        const std::chrono::steady_clock::time_point end_;
        const bool has_end_;
        const char* where_ = "";
        bool is_reported_ = false;
        Handle request_;
        CancelToken::Registration wake_;
    };

    const Handle session_;
};

} // namespace

std::shared_ptr<Transport> MakeTransport() { return std::make_shared<WinHttpTransport>(); }

} // namespace xsime::service::platform
