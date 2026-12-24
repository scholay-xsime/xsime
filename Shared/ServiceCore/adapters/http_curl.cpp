// HTTP on Linux, with libcurl.
#include "platform.hpp"
#include <chrono>
#include <curl/curl.h>
#include <mutex>
#include <vector>

namespace xsime::service::platform {
namespace {
using Clock = std::chrono::steady_clock;

struct CloseEasy {
    void operator()(CURL* easy) const { curl_easy_cleanup(easy); }
};
struct CloseMulti {
    void operator()(CURLM* multi) const { curl_multi_cleanup(multi); }
};
struct CloseList {
    void operator()(curl_slist* list) const { curl_slist_free_all(list); }
};

/// One request at a time. It keeps its connection for the next one.
struct Line {
    // In this order: the connections go after the handle that used them.
    std::unique_ptr<CURLM, CloseMulti> multi{curl_multi_init()};
    std::unique_ptr<CURL, CloseEasy> easy{curl_easy_init()};
};

struct Answer {
    CURL* easy;
    const std::function<bool(int)>& status;
    const std::function<bool(std::string_view)>& data;
    int answered = 0;
    /// The receiver has had enough. That is no failure.
    bool is_over = false;
    Clock::time_point heard = Clock::now();
    curl_off_t received = 0, sent = 0;
};

size_t Header(char* text, size_t size, size_t count, void* context) {
    auto& answer = *static_cast<Answer*>(context);
    const std::string_view line(text, size * count);
    if (answer.answered != 0 || (line != "\r\n" && line != "\n")) return line.size();
    long code = 0;
    curl_easy_getinfo(answer.easy, CURLINFO_RESPONSE_CODE, &code);
    // 1xx: the answer proper is still to come.
    if (code < 200) return line.size();
    answer.answered = static_cast<int>(code);
    answer.is_over = !answer.status(answer.answered);
    return answer.is_over ? 0 : line.size();
}

size_t Body(char* bytes, size_t size, size_t count, void* context) {
    auto& answer = *static_cast<Answer*>(context);
    answer.is_over = answer.is_over || !answer.data(std::string_view(bytes, size * count));
    return answer.is_over ? 0 : size * count;
}

int Progress(void* context, curl_off_t, curl_off_t received, curl_off_t, curl_off_t sent) {
    auto& answer = *static_cast<Answer*>(context);
    if (received != answer.received || sent != answer.sent) answer.heard = Clock::now();
    answer.received = received;
    answer.sent = sent;
    return 0;
}

void Check(CURLMcode code) {
    if (code != CURLM_OK) throw NetworkError(curl_multi_strerror(code));
}

class CurlTransport final : public Transport {
  public:
    CurlTransport() {
        static const CURLcode initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
        if (initialized != CURLE_OK) throw NetworkError(curl_easy_strerror(initialized));
    }

    void Stream(const HttpRequest& request, const std::function<bool(int)>& status, const std::function<bool(std::string_view)>& data, const CancelToken& cancel) override {
        cancel.ThrowIfCancelled();
        Line line = Take();
        Perform(line, request, status, data, cancel);
        // One that failed is not used again.
        const std::lock_guard<std::mutex> lock(mutex_);
        if (idle_.size() < 4) idle_.push_back(std::move(line));
    }

  private:
    Line Take() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (!idle_.empty()) {
                Line line = std::move(idle_.back());
                idle_.pop_back();
                return line;
            }
        }
        Line line;
        if (!line.easy || !line.multi) throw NetworkError("no memory");
        return line;
    }

    static void Perform(Line& line, const HttpRequest& request, const std::function<bool(int)>& status, const std::function<bool(std::string_view)>& data,
                        const CancelToken& cancel) {
        CURL* const easy = line.easy.get();
        CURLM* const multi = line.multi.get();
        curl_easy_reset(easy);
        std::unique_ptr<curl_slist, CloseList> headers;
        const auto add = [&](const std::string& header) {
            curl_slist* longer = curl_slist_append(headers.get(), header.c_str());
            if (!longer) throw NetworkError("no memory");
            (void)headers.release();
            headers.reset(longer);
        };
        for (const auto& [name, value] : request.headers) add(name + ": " + value);
        // Nothing here is worth asking first.
        add("Expect:");

        Answer answer{easy, status, data};
        curl_easy_setopt(easy, CURLOPT_URL, request.url.c_str());
        curl_easy_setopt(easy, CURLOPT_HTTPHEADER, headers.get());
        if (!request.body.empty() || request.method != "GET") {
            curl_easy_setopt(easy, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(request.body.size()));
            curl_easy_setopt(easy, CURLOPT_POSTFIELDS, request.body.data());
        }
        curl_easy_setopt(easy, CURLOPT_CUSTOMREQUEST, request.method.c_str());
        curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 0L);
#if LIBCURL_VERSION_NUM >= 0x075500
        curl_easy_setopt(easy, CURLOPT_PROTOCOLS_STR, "https,http");
#else
        curl_easy_setopt(easy, CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTPS | CURLPROTO_HTTP));
#endif
        curl_easy_setopt(easy, CURLOPT_SSLVERSION, static_cast<long>(CURL_SSLVERSION_TLSv1_2));
        curl_easy_setopt(easy, CURLOPT_SUPPRESS_CONNECT_HEADERS, 1L);
        curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
#if LIBCURL_VERSION_NUM >= 0x075700
        // Calling off does not wait for a name server.
        curl_easy_setopt(easy, CURLOPT_QUICK_EXIT, 1L);
#endif
        // The times are kept below, where bytes in either direction count.
        curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(request.idle_timeout * 1'000));
        curl_easy_setopt(easy, CURLOPT_HEADERFUNCTION, Header);
        curl_easy_setopt(easy, CURLOPT_HEADERDATA, &answer);
        curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, Body);
        curl_easy_setopt(easy, CURLOPT_WRITEDATA, &answer);
        curl_easy_setopt(easy, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(easy, CURLOPT_XFERINFOFUNCTION, Progress);
        curl_easy_setopt(easy, CURLOPT_XFERINFODATA, &answer);

        // Whatever happens, the handle leaves before what it points to does.
        struct Leave {
            CURLM* multi;
            CURL* easy;
            ~Leave() { curl_multi_remove_handle(multi, easy); }
        };
        Check(curl_multi_add_handle(multi, easy));
        const Leave leave{multi, easy};
        const auto wake = cancel.OnCancel([multi] { curl_multi_wakeup(multi); });
        const auto start = Clock::now();
        const auto passed = [](Clock::time_point since, double seconds) { return seconds > 0 && Clock::now() - since > std::chrono::duration<double>(seconds); };
        for (int running = 1;;) {
            Check(curl_multi_perform(multi, &running));
            cancel.ThrowIfCancelled();
            if (running == 0) break;
            if (passed(answer.heard, request.idle_timeout) || passed(start, request.total_timeout)) throw NetworkError("no answer in time");
            Check(curl_multi_poll(multi, nullptr, 0, 500, nullptr));
        }
        int left = 0;
        const CURLMsg* message = curl_multi_info_read(multi, &left);
        const CURLcode result = message ? message->data.result : CURLE_RECV_ERROR;
        if (answer.is_over) return;
        if (result != CURLE_OK) throw NetworkError(curl_easy_strerror(result));
        if (answer.answered == 0) throw NetworkError("no answer");
    }

    std::mutex mutex_;
    std::vector<Line> idle_;
};

} // namespace

std::shared_ptr<Transport> MakeTransport() { return std::make_shared<CurlTransport>(); }

} // namespace xsime::service::platform
