// Calling Java from the library: HTTP and the place for secrets.
#include "java.hpp"

namespace xsime::service::android {

Methods methods;

namespace {
JavaVM* machine = nullptr;
} // namespace

/// The way into Java for whatever thread this is. One that began here is let go when it ends.
JNIEnv* Environment() {
    struct Attached {
        bool is_attached = false;
        ~Attached() {
            if (is_attached) machine->DetachCurrentThread();
        }
    };
    thread_local Attached attached;
    JNIEnv* environment = nullptr;
    if (machine->GetEnv(reinterpret_cast<void**>(&environment), JNI_VERSION_1_6) == JNI_OK) return environment;
    JavaVMAttachArgs arguments{JNI_VERSION_1_6, const_cast<char*>("xsime-service"), nullptr};
#ifdef __ANDROID__
    const jint result = machine->AttachCurrentThreadAsDaemon(&environment, &arguments);
#else
    const jint result = machine->AttachCurrentThreadAsDaemon(reinterpret_cast<void**>(&environment), &arguments);
#endif
    if (result != JNI_OK) throw SystemError("AttachCurrentThread", result);
    attached.is_attached = true;
    return environment;
}

namespace {

class JavaSecrets final : public ServiceSecretStore {
  public:
    explicit JavaSecrets(std::shared_ptr<Kept> store) : store_(std::move(store)) {}
    std::optional<Bytes> Read(const std::string& key) override {
        const Visit visit;
        const jobject found = visit.java->CallStaticObjectMethod(methods.core, methods.read, store_->get(), visit.Give(key));
        visit.ThrowIfFailed("reading a secret");
        return found == nullptr ? std::nullopt : std::optional(visit.Take(found));
    }
    void Write(const std::string& key, const Bytes& data) override {
        const Visit visit;
        visit.java->CallStaticVoidMethod(methods.core, methods.write, store_->get(), visit.Give(key), visit.Give(data));
        visit.ThrowIfFailed("writing a secret");
    }
    void Delete(const std::string& key) override {
        const Visit visit;
        visit.java->CallStaticVoidMethod(methods.core, methods.remove, store_->get(), visit.Give(key));
        visit.ThrowIfFailed("deleting a secret");
    }

  private:
    const std::shared_ptr<Kept> store_;
};

struct Answer {
    const std::function<bool(int)>& status;
    const std::function<bool(std::string_view)>& data;
    bool is_answered = false, is_over = false;
};

class JavaTransport final : public Transport {
  public:
    explicit JavaTransport(std::shared_ptr<Kept> http) : http_(std::move(http)) {}
    void Stream(const HttpRequest& request, const std::function<bool(int)>& status, const std::function<bool(std::string_view)>& data, const CancelToken& cancel) override {
        cancel.ThrowIfCancelled();
        const Visit visit;
        const auto milliseconds = [](double seconds) { return static_cast<jint>(seconds * 1'000); };
        const auto count = static_cast<jsize>(request.headers.size() * 2);
        const jobjectArray headers = visit.java->NewObjectArray(count, methods.bytes, nullptr);
        visit.ThrowIfFailed("headers");
        jsize index = 0;
        for (const auto& [name, value] : request.headers) {
            for (const auto* text : {&name, &value}) {
                const jbyteArray one = visit.Give(*text);
                visit.java->SetObjectArrayElement(headers, index++, one);
                visit.java->DeleteLocalRef(one);
            }
        }
        const jobject made = visit.java->CallStaticObjectMethod(methods.core, methods.exchange, http_->get(), visit.Give(request.method), visit.Give(request.url), headers,
                                                                visit.Give(request.body), milliseconds(request.idle_timeout), milliseconds(request.total_timeout));
        if (visit.HasFailed() || made == nullptr) throw NetworkError("the request could not be made");
        const Kept exchange(visit.java, made);
        Answer answer{status, data};
        bool has_failed = false;
        {
            const auto registration = cancel.OnCancel([&exchange] {
                const Visit other;
                other.java->CallStaticVoidMethod(methods.core, methods.cancel, exchange.get());
                other.HasFailed();
            });
            visit.java->CallStaticVoidMethod(methods.core, methods.run, exchange.get(), reinterpret_cast<jlong>(&answer));
            has_failed = visit.HasFailed();
        }
        if (answer.is_over) return;
        cancel.ThrowIfCancelled();
        if (has_failed || !answer.is_answered) throw NetworkError("the connection broke");
    }

  private:
    const std::shared_ptr<Kept> http_;
};

// Called by HttpClient.Answer

jboolean AnswerStatus(JNIEnv*, jclass, jlong handle, jint status) {
    auto& answer = *reinterpret_cast<Answer*>(handle);
    answer.is_answered = true;
    answer.is_over = answer.is_over || !answer.status(status);
    return answer.is_over ? JNI_FALSE : JNI_TRUE;
}
jboolean AnswerData(JNIEnv* java, jclass, jlong handle, jbyteArray data, jint length) {
    auto& answer = *reinterpret_cast<Answer*>(handle);
    if (answer.is_over) return JNI_FALSE;
    Bytes part(static_cast<std::size_t>(length), '\0');
    java->GetByteArrayRegion(data, 0, length, reinterpret_cast<jbyte*>(part.data()));
    if (java->ExceptionCheck()) return JNI_FALSE;
    answer.is_over = !answer.data(part);
    return answer.is_over ? JNI_FALSE : JNI_TRUE;
}

#define XSIME_JAVA(name) "org/scholay/xsime/service/" name
#define XSIME_TYPE(name) "L" XSIME_JAVA(name) ";"

} // namespace

bool LoadJava(JNIEnv* java) {
    if (java->GetJavaVM(&machine) != JNI_OK) return false;
    const auto keep = [&](const char* name) {
        const jclass found = java->FindClass(name);
        return found == nullptr ? nullptr : static_cast<jclass>(java->NewGlobalRef(found));
    };
    methods.core = keep(XSIME_JAVA("ServiceCore"));
    methods.bytes = keep("[B");
    const jclass answer = java->FindClass(XSIME_JAVA("HttpClient$Answer"));
    if (methods.core == nullptr || methods.bytes == nullptr || answer == nullptr) return false;
    const struct {
        jmethodID& method;
        const char *name, *type;
    } wanted[] = {
        {methods.open_page, "openPage", "(" XSIME_TYPE("ServiceCore$Host") "[B)Z"},
        {methods.changed, "changed", "(" XSIME_TYPE("ServiceCore$Host") ")V"},
        {methods.receive, "receive", "(" XSIME_TYPE("ServiceCore$Host") "[B)I"},
        {methods.settings, "settings", "(" XSIME_TYPE("ServiceCore$Host") ")[B"},
        {methods.apply, "apply", "(" XSIME_TYPE("ServiceCore$Host") "[B)V"},
        {methods.read, "read", "(" XSIME_TYPE("ServiceCore$Secrets") "[B)[B"},
        {methods.write, "write", "(" XSIME_TYPE("ServiceCore$Secrets") "[B[B)V"},
        {methods.remove, "delete", "(" XSIME_TYPE("ServiceCore$Secrets") "[B)V"},
        {methods.progress, "progress", "(" XSIME_TYPE("ServiceCore$Progress") "[B[B)V"},
        {methods.exchange, "exchange", "(" XSIME_TYPE("HttpClient") "[B[B[[B[BII)" XSIME_TYPE("HttpClient$Exchange")},
        {methods.run, "run", "(" XSIME_TYPE("HttpClient$Exchange") "J)V"},
        {methods.cancel, "cancel", "(" XSIME_TYPE("HttpClient$Exchange") ")V"},
    };
    for (const auto& one : wanted)
        if ((one.method = java->GetStaticMethodID(methods.core, one.name, one.type)) == nullptr) return false;
    const JNINativeMethod answers[] = {{const_cast<char*>("status"), const_cast<char*>("(JI)Z"), reinterpret_cast<void*>(&AnswerStatus)},
                                       {const_cast<char*>("data"), const_cast<char*>("(J[BI)Z"), reinterpret_cast<void*>(&AnswerData)}};
    return java->RegisterNatives(answer, answers, static_cast<jint>(std::size(answers))) == JNI_OK;
}

std::shared_ptr<Transport> MakeJavaTransport(JNIEnv* java, jobject http) { return std::make_shared<JavaTransport>(std::make_shared<Kept>(java, http)); }
std::shared_ptr<ServiceSecretStore> MakeJavaSecretStore(JNIEnv* java, jobject secrets) { return std::make_shared<JavaSecrets>(std::make_shared<Kept>(java, secrets)); }

} // namespace xsime::service::android
