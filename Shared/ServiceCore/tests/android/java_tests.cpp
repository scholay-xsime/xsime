// The suites as a library that Java loads: `ServiceCoreTests.java` starts them.
#include "../../adapters/android/java.hpp"
#include "../../adapters/platform.hpp"
#include "../harness.hpp"
#include <cstdio>
#include <cstdlib>

namespace xsime::service {
namespace {
JavaVM* machine = nullptr;
jclass tests = nullptr;

/// Asks the class of the tests for something. The suites run on the thread that called.
jobject Ask(const char* name, const char* type, const std::string& argument) {
    JNIEnv* java = nullptr;
    if (machine->GetEnv(reinterpret_cast<void**>(&java), JNI_VERSION_1_6) != JNI_OK) throw std::runtime_error("not on the thread of the tests");
    const jobject made = java->CallStaticObjectMethod(tests, java->GetStaticMethodID(tests, name, type), java->NewStringUTF(argument.c_str()));
    if (java->ExceptionCheck()) throw std::runtime_error(name);
    return made;
}
JNIEnv* Java() {
    JNIEnv* java = nullptr;
    machine->GetEnv(reinterpret_cast<void**>(&java), JNI_VERSION_1_6);
    return java;
}
} // namespace

std::shared_ptr<Transport> platform::MakeTransport() {
    return android::MakeJavaTransport(Java(), Ask("http", "(Ljava/lang/String;)Lorg/scholay/xsime/service/HttpClient;", ""));
}
std::shared_ptr<ServiceSecretStore> platform::MakeSecretStore(const std::filesystem::path& folder) {
    return android::MakeJavaSecretStore(Java(), Ask("secrets", "(Ljava/lang/String;)Lorg/scholay/xsime/service/ServiceCore$Secrets;", folder.string()));
}
/// Java's secrets cannot be carried to another machine, so nothing asks which one this is.
Bytes platform::MachineId() { return {}; }

} // namespace xsime::service

/// Runs the suites named in `wanted`, or all. What they say goes to `output`, unless it is null.
extern "C" JNIEXPORT jint JNICALL Java_org_scholay_xsime_service_ServiceCoreTests_run(JNIEnv* java, jclass type, jobjectArray wanted, jstring output) {
    using namespace xsime::service;
    java->GetJavaVM(&machine);
    tests = type;
    if (!android::LoadJava(java)) return 1;
    const auto text = [java](jstring given) {
        const char* bytes = java->GetStringUTFChars(given, nullptr);
        std::string copy(bytes);
        java->ReleaseStringUTFChars(given, bytes);
        return copy;
    };
    if (output != nullptr) {
        const auto file = text(output);
        // Both add to the end, or one would write over what the other said.
        std::remove(file.c_str());
        if (std::freopen(file.c_str(), "a", stdout) == nullptr || std::freopen(file.c_str(), "a", stderr) == nullptr) return 1;
        std::setvbuf(stdout, nullptr, _IOLBF, 1 << 12);
    }
    std::vector<std::string> names{"tests"};
    for (jsize index = 0; index < java->GetArrayLength(wanted); ++index) names.push_back(text(static_cast<jstring>(java->GetObjectArrayElement(wanted, index))));
    std::vector<char*> arguments;
    for (auto& name : names) arguments.push_back(name.data());
    const int result = testing::Run(static_cast<int>(arguments.size()), arguments.data());
    std::fflush(stdout);
    return result;
}
