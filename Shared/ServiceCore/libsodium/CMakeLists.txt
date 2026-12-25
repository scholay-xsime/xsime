# libsodium as a static library, from the official release that libsodium.lock.json names. An
# archive with another checksum is refused. Nothing in its source is changed.
#
# libsodium has no CMake build. The settings below are the ones its own `configure` finds for the
# NDK at API 26 and for Ubuntu 24.04, and the ones of its Visual Studio project; the files choose
# at run time what the processor can do. Two things differ: the settings for assembler are left
# out, so x86_64 takes the C code instead, and those no source file asks for.
#
# Without a network, FETCHCONTENT_SOURCE_DIR_XSIME_LIBSODIUM names an unpacked archive.
project(XsimeLibsodium LANGUAGES C)
include(FetchContent)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/libsodium.lock.json" lock)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/libsodium.lock.json")
string(JSON url GET "${lock}" archive url)
string(JSON sha256 GET "${lock}" archive sha256)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(xsime_libsodium URL "${url}" URL_HASH "SHA256=${sha256}")
FetchContent_MakeAvailable(xsime_libsodium)

set(source "${xsime_libsodium_SOURCE_DIR}/src/libsodium")
# Its headers want to lie in one folder with version.h, which `configure` would write. The release
# has that file ready for Visual Studio.
set(headers "${CMAKE_CURRENT_BINARY_DIR}/include")
file(COPY "${source}/include/" DESTINATION "${headers}" FILES_MATCHING PATTERN "*.h")
file(COPY "${xsime_libsodium_SOURCE_DIR}/builds/msvc/version.h" DESTINATION "${headers}/sodium")
file(GLOB_RECURSE files "${source}/*.c")
list(LENGTH files count)
if(NOT count EQUAL 149)
    message(FATAL_ERROR "libsodium has ${count} source files instead of 149")
endif()

add_library(XsimeLibsodium STATIC ${files})
target_include_directories(XsimeLibsodium SYSTEM INTERFACE "${headers}")
target_include_directories(XsimeLibsodium PRIVATE "${headers}" "${headers}/sodium")
# With this its functions are not exported from the library or program they end up in.
target_compile_definitions(XsimeLibsodium PUBLIC SODIUM_STATIC=1 PRIVATE NATIVE_LITTLE_ENDIAN=1)
set_target_properties(XsimeLibsodium PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
if(WIN32)
    target_link_libraries(XsimeLibsodium PUBLIC advapi32)
endif()
if(MSVC)
    target_compile_definitions(XsimeLibsodium PRIVATE inline=__inline _CRT_SECURE_NO_WARNINGS)
    target_compile_options(XsimeLibsodium PRIVATE /wd4146 /wd4244)
    return()
endif()

target_compile_options(XsimeLibsodium PRIVATE
    -fno-strict-aliasing -fno-strict-overflow -fstack-protector -ffunction-sections -fdata-sections -Wno-deprecated-declarations -Wno-unknown-pragmas)
target_compile_definitions(XsimeLibsodium PRIVATE
    CONFIGURED=1 _GNU_SOURCE=1 HAVE_ATOMIC_OPS=1 HAVE_C11_MEMORY_FENCES=1 HAVE_GCC_MEMORY_FENCES=1
    HAVE_INLINE_ASM=1 HAVE_INTTYPES_H=1 HAVE_RAISE=1 HAVE_STDINT_H=1)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    target_compile_definitions(XsimeLibsodium PRIVATE HAVE_TI_MODE=1)
endif()
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
    target_compile_definitions(XsimeLibsodium PRIVATE HAVE_ARMCRYPTO=1)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
    target_compile_definitions(XsimeLibsodium PRIVATE
        HAVE_AVX2INTRIN_H=1 HAVE_AVX512FINTRIN_H=1 HAVE_AVXINTRIN_H=1 HAVE_CPUID=1 HAVE_EMMINTRIN_H=1 HAVE_MMINTRIN_H=1 HAVE_PMMINTRIN_H=1
        HAVE_RDRAND=1 HAVE_SHAINTRIN_H=1 HAVE_SMMINTRIN_H=1 HAVE_TMMINTRIN_H=1 HAVE_WMMINTRIN_H=1 HAVE_XGETBV_ASM=1)
endif()
if(NOT WIN32)
    target_compile_definitions(XsimeLibsodium PRIVATE
        ASM_HIDE_SYMBOL=.hidden TLS=_Thread_local HAVE_ALLOCA=1 HAVE_ALLOCA_H=1 HAVE_ARC4RANDOM=1 HAVE_ARC4RANDOM_BUF=1 HAVE_CLOCK_GETTIME=1
        HAVE_GETAUXVAL=1 HAVE_GETPID=1 HAVE_MADVISE=1 HAVE_MLOCK=1 HAVE_MMAP=1 HAVE_MPROTECT=1 HAVE_NANOSLEEP=1 HAVE_POSIX_MEMALIGN=1
        HAVE_PTHREAD=1 HAVE_PTHREAD_PRIO_INHERIT=1 HAVE_SYSCONF=1 HAVE_SYS_AUXV_H=1 HAVE_SYS_MMAN_H=1 HAVE_SYS_PARAM_H=1 HAVE_SYS_RANDOM_H=1
        HAVE_WEAK_SYMBOLS=1)
    if(NOT ANDROID)
        target_compile_definitions(XsimeLibsodium PRIVATE HAVE_EXPLICIT_BZERO=1 HAVE_GETENTROPY=1 HAVE_GETRANDOM=1)
    endif()
    find_package(Threads REQUIRED)
    target_link_libraries(XsimeLibsodium PUBLIC Threads::Threads)
endif()
