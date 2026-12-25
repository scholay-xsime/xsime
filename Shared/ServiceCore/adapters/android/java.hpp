#pragma once
// Calling Java from the library: what `jni.cpp` stands on, and the tests of the Java adapters.
#include "../../clock.hpp"
#include "../../http.hpp"
#include "../../service_account.hpp"
#include <jni.h>
#include <memory>

namespace xsime::service::android {

/// The names of `ServiceCore` that are called from here. Looked up once, while the class loader
/// of the app is at hand: a thread that began here does not find the app's classes.
struct Methods {
    jclass core = nullptr, bytes = nullptr;
    jmethodID open_page, changed, receive, settings, apply, read, write, remove, progress, exchange, run, cancel;
};
extern Methods methods;

/// Before anything else here. False with an exception waiting in Java.
bool LoadJava(JNIEnv* java);

/// The way into Java for whatever thread this is. One that began here is let go when it ends.
JNIEnv* Environment();

/// One visit to Java. What it was given there is let go at the end, also on a thread that never
/// returns to Java by itself.
class Visit {
  public:
    explicit Visit(JNIEnv* environment = Environment()) : java(environment) {
        if (java->PushLocalFrame(16) != 0) {
            java->ExceptionClear();
            throw std::bad_alloc();
        }
    }
    ~Visit() { java->PopLocalFrame(nullptr); }
    Visit(const Visit&) = delete;
    Visit& operator=(const Visit&) = delete;
    JNIEnv* const java;

    jbyteArray Give(std::string_view text) const {
        const auto size = static_cast<jsize>(text.size());
        const jbyteArray array = java->NewByteArray(size);
        if (array == nullptr) {
            java->ExceptionClear();
            throw std::bad_alloc();
        }
        java->SetByteArrayRegion(array, 0, size, reinterpret_cast<const jbyte*>(text.data()));
        return array;
    }
    Bytes Take(jobject array) const { return Take(java, static_cast<jbyteArray>(array)); }
    static Bytes Take(JNIEnv* java, jbyteArray array) {
        Bytes text(static_cast<std::size_t>(java->GetArrayLength(array)), '\0');
        java->GetByteArrayRegion(array, 0, static_cast<jsize>(text.size()), reinterpret_cast<jbyte*>(text.data()));
        return text;
    }
    /// Whether the last call ended in an exception, which is over with this.
    bool HasFailed() const {
        if (!java->ExceptionCheck()) return false;
        java->ExceptionClear();
        return true;
    }
    void ThrowIfFailed(const char* where) const {
        if (HasFailed()) throw SystemError(where, 0);
    }
};

/// Something of Java's that is kept.
class Kept {
  public:
    Kept(JNIEnv* java, jobject object) : object_(java->NewGlobalRef(object)) {}
    ~Kept() { Environment()->DeleteGlobalRef(object_); }
    Kept(const Kept&) = delete;
    Kept& operator=(const Kept&) = delete;
    jobject get() const { return object_; }

  private:
    const jobject object_;
};

/// `http` is a `HttpClient`, and `secrets` a `ServiceCore.Secrets`. Both are kept.
std::shared_ptr<Transport> MakeJavaTransport(JNIEnv* java, jobject http);
std::shared_ptr<ServiceSecretStore> MakeJavaSecretStore(JNIEnv* java, jobject secrets);

} // namespace xsime::service::android
