cmake_minimum_required(VERSION 3.20)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(RimesMailCore LANGUAGES CXX)
    include(CTest)
endif()

# Portable IMAP/SMTP/MIME core shared by the Linux and Windows 「邮箱」 modules.
# Platforms supply the Transport (TLS), the SecretStore and the MX resolver.
add_library(RimesMailCore STATIC
    charset.cpp
    compose.cpp
    imap.cpp
    mail_service.cpp
    mail_store.cpp
    mime.cpp
    providers.cpp
    smtp.cpp)
if(WIN32)
    target_sources(RimesMailCore PRIVATE adapters/charset_win32.cpp)
else()
    target_sources(RimesMailCore PRIVATE adapters/charset_iconv.cpp)
    find_package(Iconv REQUIRED)
    target_link_libraries(RimesMailCore PUBLIC Iconv::Iconv)
endif()
target_compile_features(RimesMailCore PUBLIC cxx_std_17)
target_include_directories(RimesMailCore PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(RimesMailCore SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../../platforms/windows/native/third_party")
set_target_properties(RimesMailCore PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(RimesMailCore PRIVATE /W4 /WX /permissive- /utf-8)
    target_compile_definitions(RimesMailCore PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
else()
    target_compile_options(RimesMailCore PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

if(BUILD_TESTING)
    add_executable(rimes-mail-core-tests tests/mail_core_tests.cpp)
    target_link_libraries(rimes-mail-core-tests PRIVATE RimesMailCore)
    if(MSVC)
        target_compile_options(rimes-mail-core-tests PRIVATE /W4 /WX /utf-8)
        target_compile_definitions(rimes-mail-core-tests PRIVATE NOMINMAX)
    endif()
    add_test(NAME mail-core COMMAND rimes-mail-core-tests "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/mail-samples.json")
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_FOUND)
        add_test(NAME mail-core-providers COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/sync-providers.py" --check)
    endif()
endif()
