cmake_minimum_required(VERSION 3.20)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(RimesCapsuleSync LANGUAGES CXX)
    include(CTest)
endif()

# Portable Capsule cloud-folder sync shared by the Linux and Windows modules.
# Windows supplies its own Files implementation; see README.md.
add_library(RimesCapsuleSync STATIC
    codec.cpp
    engine.cpp
    library.cpp
    text.cpp)
if(NOT WIN32)
    target_sources(RimesCapsuleSync PRIVATE posix_files.cpp)
endif()
target_compile_features(RimesCapsuleSync PUBLIC cxx_std_17)
target_include_directories(RimesCapsuleSync PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(RimesCapsuleSync SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../../platforms/windows/native/third_party")
set_target_properties(RimesCapsuleSync PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(RimesCapsuleSync PRIVATE /W4 /WX /permissive- /utf-8)
    target_compile_definitions(RimesCapsuleSync PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
else()
    target_compile_options(RimesCapsuleSync PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror)
endif()

# The tests drive two or three devices through PosixFiles.
if(BUILD_TESTING AND NOT WIN32)
    add_executable(rimes-capsule-sync-tests tests/capsule_sync_core_tests.cpp)
    target_link_libraries(rimes-capsule-sync-tests PRIVATE RimesCapsuleSync)
    target_compile_options(rimes-capsule-sync-tests PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror)
    add_test(NAME capsule-sync COMMAND rimes-capsule-sync-tests "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
endif()
