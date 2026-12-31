#include "audio_output.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <gst/app/gstappsrc.h>
#include <gst/gst.h>
#include <mutex>
#include <string_view>
#include <thread>

namespace rimes::audio {
namespace {
constexpr auto kOpenTimeout = std::chrono::seconds(8);
constexpr char kStop[] = "xsime-stop", kQuiet[] = "xsime-quiet";
constexpr char kNoComponent[] = "系统缺少播放声音的组件，请重新安装犀术IME";
constexpr char kNoDevice[] = "没有找到能用的声音输出，请检查耳机、音箱或系统声音设置";
constexpr char kLost[] = "声音输出断开了，请检查耳机、音箱或系统声音设置";
constexpr char kNoAnswer[] = "系统的声音服务没有响应，请稍后再试";

struct Unref {
    void operator()(GstElement* value) const { gst_object_unref(value); }
    void operator()(GstBus* value) const { gst_object_unref(value); }
    void operator()(GstMessage* value) const { gst_message_unref(value); }
};
template <class T> using Owned = std::unique_ptr<T, Unref>;

bool Prepare() {
    // The first call may scan the installed plug-ins; it runs on the worker.
    static const bool ready = gst_init_check(nullptr, nullptr, nullptr);
    return ready;
}
void Post(GstBus* bus, const char* name) {
    gst_bus_post(bus, gst_message_new_application(nullptr, gst_structure_new_empty(name)));
}
// Sound servers get 200 ms by default, too late for a key that is played.
void ShortBuffer(GstElement* element, std::chrono::microseconds buffer, std::chrono::microseconds block) {
    auto* type = G_OBJECT_GET_CLASS(element);
    if (g_object_class_find_property(type, "buffer-time") && g_object_class_find_property(type, "latency-time"))
        g_object_set(element, "buffer-time", static_cast<gint64>(buffer.count()), "latency-time",
                     static_cast<gint64>(block.count()), nullptr);
}
} // namespace

struct Output::Impl {
    enum class End { Closed, Failed };
    const Options options;
    const Render render;
    const Changed changed;
    const std::size_t block_frames;
    GMainContext* context;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true); // only on the thread of `context`

    std::mutex mutex;
    std::condition_variable wake;
    bool wanted = false, quit = false;
    GstBus* bus = nullptr; // while a pipeline exists

    std::atomic<bool> restart_idle{false};
    // Audio thread only, reset before each pipeline.
    guint64 position = 0, quiet = 0;
    bool quiet_sent = false;
    std::thread worker;

    Impl(Options value, Render source, Changed notice)
        : options(std::move(value)), render(std::move(source)), changed(std::move(notice)),
          block_frames(std::max<std::size_t>(1, options.rate * static_cast<std::size_t>(options.block.count()) / 1'000)),
          context(g_main_context_ref_thread_default()) {
        worker = std::thread([this] { Run(); });
    }
    ~Impl() {
        *alive = false;
        {
            const std::lock_guard lock(mutex);
            quit = true; wanted = false;
            if (bus) Post(bus, kStop);
        }
        wake.notify_all();
        worker.join();
        g_main_context_unref(context);
    }

    void Tell(State state, std::string message = {}) {
        if (!changed) return;
        auto* call = new std::function<void()>([life = alive, this, state, message = std::move(message)] {
            if (*life) changed(state, message);
        });
        auto* source = g_idle_source_new();
        g_source_set_priority(source, G_PRIORITY_DEFAULT);
        g_source_set_callback(source, +[](gpointer data) -> gboolean {
            (*static_cast<std::function<void()>*>(data))();
            return G_SOURCE_REMOVE;
        }, call, +[](gpointer data) { delete static_cast<std::function<void()>*>(data); });
        g_source_attach(source, context);
        g_source_unref(source);
    }

    void Run() {
        std::unique_lock lock(mutex);
        while (!quit) {
            if (!wanted) { wake.wait(lock, [this] { return wanted || quit; }); continue; }
            lock.unlock();
            Tell(State::Starting);
            std::string message;
            const auto end = PlayOnce(message);
            lock.lock();
            if (end == End::Failed && wanted) {
                // Sounds asked for while it was opening are lost with it. The
                // next one tries again, but not more often than `retry`.
                wanted = false;
                Tell(State::Failed, message);
                wake.wait_for(lock, options.retry, [this] { return quit; });
                continue;
            }
            if (!wanted) Tell(State::Idle);
        }
    }

    void Fill(GstAppSrc* source) {
        const auto channels = options.channels;
        const gsize bytes = block_frames * channels * sizeof(float);
        auto* buffer = gst_buffer_new_allocate(nullptr, bytes, nullptr);
        GstMapInfo map;
        if (!buffer || !gst_buffer_map(buffer, &map, GST_MAP_WRITE)) {
            if (buffer) gst_buffer_unref(buffer);
            return;
        }
        auto* samples = reinterpret_cast<float*>(map.data);
        std::fill_n(samples, block_frames * channels, 0.0F);
        render(samples, block_frames);
        bool heard = false;
        for (std::size_t i = 0; i < block_frames * channels; ++i) {
            if (!std::isfinite(samples[i])) samples[i] = 0;
            heard = heard || std::fabs(samples[i]) > kSilence;
        }
        gst_buffer_unmap(buffer, &map);
        GST_BUFFER_PTS(buffer) = gst_util_uint64_scale(position, GST_SECOND, options.rate);
        position += block_frames;
        GST_BUFFER_DURATION(buffer) = gst_util_uint64_scale(position, GST_SECOND, options.rate) - GST_BUFFER_PTS(buffer);
        gst_app_src_push_buffer(source, buffer);

        if (restart_idle.exchange(false) || heard) { quiet = 0; quiet_sent = false; return; }
        quiet += block_frames;
        if (quiet_sent || quiet * 1'000 / options.rate < static_cast<guint64>(options.idle.count())) return;
        quiet_sent = true;
        if (auto* target = gst_element_get_bus(GST_ELEMENT(source))) { Post(target, kQuiet); gst_object_unref(target); }
    }

    static std::string Words(const GError* error, bool playing) {
        if (error && g_error_matches(error, GST_CORE_ERROR, GST_CORE_ERROR_MISSING_PLUGIN)) return kNoComponent;
        return playing ? kLost : kNoDevice;
    }

    End PlayOnce(std::string& message) {
        if (!Prepare()) { message = kNoComponent; return End::Failed; }
        Owned<GstElement> pipeline(GST_ELEMENT(gst_object_ref_sink(gst_pipeline_new("xsime-audio"))));
        g_signal_connect_data(pipeline.get(), "deep-element-added",
            G_CALLBACK(+[](GstBin*, GstBin*, GstElement* element, gpointer data) {
                const auto* options = static_cast<const Options*>(data);
                ShortBuffer(element, options->buffer, options->block);
            }), const_cast<Options*>(&options), nullptr, GConnectFlags(0));
        auto* source = gst_element_factory_make("appsrc", nullptr);
        auto* convert = gst_element_factory_make("audioconvert", nullptr);
        auto* resample = gst_element_factory_make("audioresample", nullptr);
        GError* error = nullptr;
        auto* sink = gst_parse_bin_from_description(options.sink.c_str(), TRUE, &error);
        const bool understood = !error;
        g_clear_error(&error);
        if (!source || !convert || !resample || !sink || !understood) {
            for (auto* element : {source, convert, resample, sink})
                if (element) { gst_object_ref_sink(element); gst_object_unref(element); }
            message = kNoComponent; return End::Failed;
        }
        gst_bin_add_many(GST_BIN(pipeline.get()), source, convert, resample, sink, nullptr);
        auto* caps = gst_caps_new_simple("audio/x-raw", "format", G_TYPE_STRING, G_BYTE_ORDER == G_LITTLE_ENDIAN ? "F32LE" : "F32BE",
            "layout", G_TYPE_STRING, "interleaved", "rate", G_TYPE_INT, static_cast<int>(options.rate),
            "channels", G_TYPE_INT, static_cast<int>(options.channels), nullptr);
        g_object_set(source, "caps", caps, "format", GST_FORMAT_TIME, "max-bytes",
                     static_cast<guint64>(block_frames * options.channels * sizeof(float)), nullptr);
        gst_caps_unref(caps);
        position = quiet = 0; quiet_sent = false;
        GstAppSrcCallbacks callbacks{};
        callbacks.need_data = +[](GstAppSrc* self, guint, gpointer data) { static_cast<Impl*>(data)->Fill(self); };
        gst_app_src_set_callbacks(GST_APP_SRC(source), &callbacks, this, nullptr);
        if (!gst_element_link_many(source, convert, resample, sink, nullptr)) { message = kNoComponent; return End::Failed; }

        Owned<GstBus> messages(gst_element_get_bus(pipeline.get()));
        {
            const std::lock_guard lock(mutex);
            if (!wanted || quit) return End::Closed;
            bus = messages.get();
        }
        gst_element_set_state(pipeline.get(), GST_STATE_PLAYING);
        const auto end = Follow(messages.get(), pipeline.get(), message);
        {
            const std::lock_guard lock(mutex);
            bus = nullptr;
        }
        gst_element_set_state(pipeline.get(), GST_STATE_NULL);
        return end;
    }

    End Follow(GstBus* messages, GstElement* pipeline, std::string& message) {
        bool playing = false;
        const auto deadline = std::chrono::steady_clock::now() + kOpenTimeout;
        for (;;) {
            GstClockTime wait = GST_CLOCK_TIME_NONE;
            if (!playing) {
                const auto left = deadline - std::chrono::steady_clock::now();
                if (left <= left.zero()) { message = kNoAnswer; return End::Failed; }
                wait = static_cast<GstClockTime>(std::chrono::duration_cast<std::chrono::nanoseconds>(left).count());
            }
            Owned<GstMessage> next(gst_bus_timed_pop(messages, wait));
            if (!next) continue;
            switch (GST_MESSAGE_TYPE(next.get())) {
            case GST_MESSAGE_APPLICATION:
                if (gst_message_has_name(next.get(), kStop)) return End::Closed;
                {
                    const std::lock_guard lock(mutex);
                    // A sound that was asked for in this instant keeps the device open.
                    if (restart_idle.load()) break;
                    wanted = false;
                }
                return End::Closed;
            case GST_MESSAGE_STATE_CHANGED: {
                GstState now = GST_STATE_NULL;
                gst_message_parse_state_changed(next.get(), nullptr, &now, nullptr);
                if (GST_MESSAGE_SRC(next.get()) == GST_OBJECT(pipeline) && now == GST_STATE_PLAYING && !playing) {
                    playing = true; Tell(State::Playing);
                }
                break;
            }
            case GST_MESSAGE_WARNING: {
                // Without any device autoaudiosink plays into a fake one and only warns.
                const auto* from = GST_MESSAGE_SRC(next.get());
                if (from && std::string_view(G_OBJECT_TYPE_NAME(from)) == "GstAutoAudioSink") {
                    message = kNoDevice; return End::Failed;
                }
                break;
            }
            case GST_MESSAGE_ERROR: {
                GError* error = nullptr;
                gst_message_parse_error(next.get(), &error, nullptr);
                message = Words(error, playing);
                g_clear_error(&error);
                return End::Failed;
            }
            case GST_MESSAGE_EOS: message = kLost; return End::Failed;
            default: break;
            }
        }
    }
};

Output::Output(Options options, Render render, Changed changed)
    : impl_(std::make_unique<Impl>(std::move(options), std::move(render), std::move(changed))) {}
Output::~Output() = default;
void Output::Play() {
    {
        const std::lock_guard lock(impl_->mutex);
        if (impl_->quit) return;
        impl_->wanted = true;
        impl_->restart_idle.store(true);
    }
    impl_->wake.notify_all();
}
void Output::Stop() {
    const std::lock_guard lock(impl_->mutex);
    impl_->wanted = false;
    if (impl_->bus) Post(impl_->bus, kStop);
}
} // namespace rimes::audio
