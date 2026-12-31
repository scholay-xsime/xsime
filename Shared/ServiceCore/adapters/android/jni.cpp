// The service for Java: `ServiceCore.java` calls in here. See README.md.
#include "java.hpp"
#include "../../service_address.hpp"
#include "../../service_bridge.hpp"
#include "../platform.hpp"
#include <map>
#include <mutex>

namespace xsime::service {
using android::Kept, android::methods, android::Visit;

namespace {

class JavaInbox final : public DeviceTextInbox {
  public:
    explicit JavaInbox(std::shared_ptr<Kept> host) : host_(std::move(host)) {}
    DeviceInboxAnswer Receive(const ReceivedDeviceText& text) override {
        const Visit visit;
        const jint answer = visit.java->CallStaticIntMethod(methods.core, methods.receive, host_->get(), visit.Give(ServiceBridge::TextJson(text)));
        // Not stored for sure: it stays at the service and comes again.
        if (visit.HasFailed()) return DeviceInboxAnswer::Later;
        switch (answer) {
        case 0: return DeviceInboxAnswer::Accepted;
        case 1: return DeviceInboxAnswer::TooLarge;
        case 2: return DeviceInboxAnswer::Blocked;
        default: return DeviceInboxAnswer::Later;
        }
    }

  private:
    const std::shared_ptr<Kept> host_;
};

class JavaSettings final : public SyncedSettingsSource {
  public:
    explicit JavaSettings(std::shared_ptr<Kept> host) : host_(std::move(host)) {}
    SettingValues Values() override {
        const Visit visit;
        const jobject found = visit.java->CallStaticObjectMethod(methods.core, methods.settings, host_->get());
        visit.ThrowIfFailed("reading the settings");
        return ServiceBridge::SettingsFromJson(visit.Take(found));
    }
    void Apply(const SettingValues& values) override {
        const Visit visit;
        visit.java->CallStaticVoidMethod(methods.core, methods.apply, host_->get(), visit.Give(ServiceBridge::SettingsJson(values)));
        visit.ThrowIfFailed("changing the settings");
    }

  private:
    const std::shared_ptr<Kept> host_;
};

/// Calls that can be called off, by the numbers Java gave them.
class Cancellations {
  public:
    void Create(jlong id) {
        const std::lock_guard<std::mutex> lock(mutex_);
        all_[id] = std::make_shared<CancelSource>();
    }
    std::shared_ptr<CancelSource> Find(jlong id) {
        const std::lock_guard<std::mutex> lock(mutex_);
        const auto found = all_.find(id);
        return found == all_.end() ? nullptr : found->second;
    }
    void Destroy(jlong id) {
        const std::lock_guard<std::mutex> lock(mutex_);
        all_.erase(id);
    }

  private:
    std::mutex mutex_;
    std::map<jlong, std::shared_ptr<CancelSource>> all_;
};
Cancellations& TheCancellations() {
    static Cancellations all;
    return all;
}

void Throw(JNIEnv* java, const char* what) {
    if (java->ExceptionCheck()) return;
    if (const jclass kind = java->FindClass("java/lang/IllegalStateException")) java->ThrowNew(kind, what);
}

// Called by ServiceCore

jlong Open(JNIEnv* java, jclass, jbyteArray folder, jbyteArray name, jbyteArray address, jobject http, jobject secrets, jobject host) {
    try {
        const auto app = std::make_shared<Kept>(java, host);
        const auto store = android::MakeJavaSecretStore(java, secrets);
        UserServiceParts parts;
        parts.transport = android::MakeJavaTransport(java, http);
        parts.secrets = store;
        parts.device_secrets = platform::MakeDeviceSecretStore(store);
        parts.folder = std::filesystem::u8path(Visit::Take(java, folder));
        parts.platform = Platform::Android;
        parts.device_name = Visit::Take(java, name);
        parts.inbox = std::make_shared<JavaInbox>(app);
        parts.settings = std::make_shared<JavaSettings>(app);
        // A practice service, for a debug build: it plays the official one.
        // Only that: the address the user has set is still read from the folder.
        if (address != nullptr) parts.official = Visit::Take(java, address);
        // The app sends no plain HTTP (usesCleartextTraffic is false, and Android cannot allow it for a
        // range of addresses), so an address the user types has to be https://.
        parts.plain_http = service_address::PlainHttp::kNever;
        const auto open_page = [app](const std::string& url) {
            const Visit visit;
            const jboolean is_open = visit.java->CallStaticBooleanMethod(methods.core, methods.open_page, app->get(), visit.Give(url));
            return !visit.HasFailed() && is_open == JNI_TRUE;
        };
        const auto changed = [app] {
            const Visit visit;
            visit.java->CallStaticVoidMethod(methods.core, methods.changed, app->get());
            visit.HasFailed();
        };
        return reinterpret_cast<jlong>(new ServiceBridge(std::move(parts), open_page, changed));
    } catch (const std::exception& error) {
        Throw(java, error.what());
        return 0;
    }
}

jbyteArray Call(JNIEnv* java, jclass, jlong handle, jbyteArray name, jbyteArray arguments, jobject progress, jlong cancellation) {
    try {
        const auto source = TheCancellations().Find(cancellation);
        AiProgress hear;
        if (progress != nullptr)
            hear = [java, progress](const std::string& answer, const std::string& thinking) {
                const Visit visit(java);
                visit.java->CallStaticVoidMethod(methods.core, methods.progress, progress, visit.Give(answer), visit.Give(thinking));
                visit.HasFailed();
            };
        const std::string answer =
            reinterpret_cast<ServiceBridge*>(handle)->Call(Visit::Take(java, name), Visit::Take(java, arguments), hear, source ? source->token() : CancelToken());
        const jbyteArray given = java->NewByteArray(static_cast<jsize>(answer.size()));
        if (given != nullptr) java->SetByteArrayRegion(given, 0, static_cast<jsize>(answer.size()), reinterpret_cast<const jbyte*>(answer.data()));
        return given;
    } catch (const std::exception& error) {
        Throw(java, error.what());
        return nullptr;
    }
}

void Shut(JNIEnv*, jclass, jlong handle) { reinterpret_cast<ServiceBridge*>(handle)->Close(); }
void Destroy(JNIEnv*, jclass, jlong handle) { delete reinterpret_cast<ServiceBridge*>(handle); }
void CreateCancellation(JNIEnv*, jclass, jlong id) { TheCancellations().Create(id); }
void CancelCancellation(JNIEnv*, jclass, jlong id) {
    if (const auto source = TheCancellations().Find(id)) source->Cancel();
}
void DestroyCancellation(JNIEnv*, jclass, jlong id) { TheCancellations().Destroy(id); }

#define XSIME_JAVA(name) "org/scholay/xsime/service/" name
#define XSIME_TYPE(name) "L" XSIME_JAVA(name) ";"

bool Load(JNIEnv* java) {
    if (!android::LoadJava(java)) return false;
    const auto native = [](const char* name, const char* type, auto* function) {
        return JNINativeMethod{const_cast<char*>(name), const_cast<char*>(type), reinterpret_cast<void*>(function)};
    };
    const JNINativeMethod core[] = {
        native("open", "([B[B[B" XSIME_TYPE("HttpClient") XSIME_TYPE("ServiceCore$Secrets") XSIME_TYPE("ServiceCore$Host") ")J", &Open),
        native("call", "(J[B[B" XSIME_TYPE("ServiceCore$Progress") "J)[B", &Call),
        native("shut", "(J)V", &Shut),
        native("destroy", "(J)V", &Destroy),
        native("createCancellation", "(J)V", &CreateCancellation),
        native("cancelCancellation", "(J)V", &CancelCancellation),
        native("destroyCancellation", "(J)V", &DestroyCancellation),
    };
    return java->RegisterNatives(methods.core, core, static_cast<jint>(std::size(core))) == JNI_OK;
}

} // namespace
} // namespace xsime::service

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* machine, void*) {
    JNIEnv* java = nullptr;
    if (machine->GetEnv(reinterpret_cast<void**>(&java), JNI_VERSION_1_6) != JNI_OK || !xsime::service::Load(java)) return JNI_ERR;
    return JNI_VERSION_1_6;
}
