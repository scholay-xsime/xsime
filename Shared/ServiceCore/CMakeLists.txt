cmake_minimum_required(VERSION 3.20)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(XsimeServiceCore LANGUAGES CXX)
    include(CTest)
    set(XSIME_SERVICE_CORE_IS_TOP ON)
endif()

# Signing in, 犀术AI, the user's own devices and settings sync for Android, Windows and
# Linux. Nothing in the core calls the operating system beyond files and threads:
# platforms supply HTTP and a place for secrets, or take the adapters here.
find_package(Threads REQUIRED)
add_library(XsimeServiceCore STATIC
    bytes.cpp
    cancel.cpp
    clock.cpp
    device_envelope.cpp
    device_identity.cpp
    device_link.cpp
    device_link_sync.cpp
    device_link_text.cpp
    device_pairing.cpp
    device_storage.cpp
    file_lock.cpp
    http.cpp
    machine_store.cpp
    memory_cloud.cpp
    private_file.cpp
    service_account.cpp
    service_account_model.cpp
    service_ai.cpp
    service_client.cpp
    service_text.cpp
    settings_sync.cpp
    site_cloud.cpp
    text.cpp
    url.cpp
    user_service.cpp)
target_link_libraries(XsimeServiceCore PUBLIC Threads::Threads)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(OpenSSL 3.0 REQUIRED COMPONENTS Crypto)
    target_sources(XsimeServiceCore PRIVATE adapters/crypto_openssl.cpp)
    target_link_libraries(XsimeServiceCore PUBLIC OpenSSL::Crypto)
endif()
target_compile_features(XsimeServiceCore PUBLIC cxx_std_17)
target_include_directories(XsimeServiceCore PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(XsimeServiceCore SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../../platforms/windows/native/third_party")
set_target_properties(XsimeServiceCore PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_EXTENSIONS OFF)

function(xsime_service_core_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8)
        target_compile_definitions(${target} PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
endfunction()
xsime_service_core_warnings(XsimeServiceCore)

# HTTP and the place for secrets of Linux and Windows. Android has its own, in Java.
if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_library(XsimeServicePlatform STATIC adapters/device_secrets.cpp)
    if(WIN32)
        target_sources(XsimeServicePlatform PRIVATE adapters/http_winhttp.cpp adapters/secrets_windows.cpp)
        target_link_libraries(XsimeServicePlatform PUBLIC winhttp crypt32 advapi32)
    else()
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(ServiceCurl REQUIRED IMPORTED_TARGET libcurl)
        pkg_check_modules(ServiceSecret REQUIRED IMPORTED_TARGET libsecret-1)
        target_sources(XsimeServicePlatform PRIVATE adapters/http_curl.cpp adapters/secrets_libsecret.cpp)
        target_link_libraries(XsimeServicePlatform PUBLIC PkgConfig::ServiceCurl PkgConfig::ServiceSecret)
    endif()
    target_link_libraries(XsimeServicePlatform PUBLIC XsimeServiceCore)
    set_target_properties(XsimeServicePlatform PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_EXTENSIONS OFF)
    xsime_service_core_warnings(XsimeServicePlatform)

    # One device on the command line, for trying two of them against a practice service.
    option(XSIME_SERVICE_DEVICE "Build xsime-service-device" "${XSIME_SERVICE_CORE_IS_TOP}")
    if(XSIME_SERVICE_DEVICE)
        add_executable(xsime-service-device tools/device.cpp)
        target_link_libraries(xsime-service-device PRIVATE XsimeServicePlatform)
        xsime_service_core_warnings(xsime-service-device)
    endif()
endif()

if(BUILD_TESTING)
    add_executable(xsime-service-core-tests
        tests/delivery_tests.cpp
        tests/harness.cpp
        tests/link_tests.cpp
        tests/protocol_tests.cpp
        tests/service_tests.cpp
        tests/site_cloud_tests.cpp
        tests/sync_tests.cpp
        tests/user_service_tests.cpp)
    target_link_libraries(xsime-service-core-tests PRIVATE XsimeServiceCore)
    if(TARGET XsimeServicePlatform)
        target_sources(xsime-service-core-tests PRIVATE tests/center_tests.cpp tests/platform_tests.cpp)
        target_link_libraries(xsime-service-core-tests PRIVATE XsimeServicePlatform $<$<BOOL:${WIN32}>:ws2_32>)
    endif()
    target_compile_definitions(xsime-service-core-tests PRIVATE SERVICE_CORE_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/../../docs/protocols/vectors")
    xsime_service_core_warnings(xsime-service-core-tests)
    foreach(suite account center crypto delivery link model platform protocol service site_cloud sync user_service)
        add_test(NAME service-core-${suite} COMMAND xsime-service-core-tests ${suite})
    endforeach()
endif()
