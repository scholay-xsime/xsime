# The account: signing in, 犀术AI and, later, the user's devices. Only rimes-account opens the
# keyring and talks to the service; everything else takes RimesAccountClient.
include(GNUInstallDirs)
add_library(RimesAccountClient STATIC account_line.cpp account_client.cpp)
target_compile_features(RimesAccountClient PUBLIC cxx_std_17)
target_include_directories(RimesAccountClient PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(RimesAccountClient SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../../windows/native/third_party")
target_link_libraries(RimesAccountClient PUBLIC RimesRuntimeStorage Threads::Threads)
target_compile_definitions(RimesAccountClient PRIVATE
    RIMES_INSTALLED_ACCOUNT="${CMAKE_INSTALL_FULL_LIBEXECDIR}/rimes/rimes-account"
    RIMES_BUILD_ACCOUNT="$<TARGET_FILE:rimes-account>")
target_compile_options(RimesAccountClient PRIVATE -Wall -Wextra -Wpedantic -Werror)
set_target_properties(RimesAccountClient PROPERTIES POSITION_INDEPENDENT_CODE ON)

block()
    set(BUILD_TESTING OFF) # its own workflow runs its tests
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../../Shared/ServiceCore" "service-core" EXCLUDE_FROM_ALL)
endblock()
pkg_check_modules(AccountGio REQUIRED IMPORTED_TARGET gio-2.0)
add_library(RimesAccountServer STATIC account_server.cpp)
target_link_libraries(RimesAccountServer PUBLIC RimesAccountClient XsimeServicePlatform PRIVATE RimesPluginCore RimesCodex PkgConfig::AccountGio)
target_compile_options(RimesAccountServer PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(rimes-account account_main.cpp)
target_link_libraries(rimes-account PRIVATE RimesAccountServer PkgConfig::AccountGio)
target_compile_options(rimes-account PRIVATE -Wall -Wextra -Wpedantic -Werror)
install(TARGETS rimes-account DESTINATION "${CMAKE_INSTALL_LIBEXECDIR}/rimes")

if(RIMES_BUILD_TESTS)
    add_executable(rimes-account-probe tests/account_probe.cpp)
    target_link_libraries(rimes-account-probe PRIVATE RimesAIPlugins RimesAccountClient)
    target_compile_options(rimes-account-probe PRIVATE -Wall -Wextra -Wpedantic -Werror)
    add_dependencies(rimes-account-probe rimes-account)
    find_program(RIMES_GNOME_KEYRING gnome-keyring-daemon)
    if(RIMES_GNOME_KEYRING)
        foreach(group SignedOut SignedIn BuiltInAI Keyring NoKeyring)
            add_test(NAME account-${group} COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/account_test.py"
                $<TARGET_FILE:rimes-account> $<TARGET_FILE:rimes-account-probe> ${group})
            set_tests_properties(account-${group} PROPERTIES TIMEOUT 120)
        endforeach()
        find_program(RIMES_XVFB_RUN xvfb-run)
        find_program(RIMES_XFWM4 xfwm4)
        find_program(RIMES_XDOTOOL xdotool)
        if(RIMES_XVFB_RUN AND RIMES_XFWM4 AND RIMES_XDOTOOL)
            # /usr/bin/python3 is the one with the distribution's PyGObject.
            add_test(NAME account-window COMMAND dbus-run-session "--config-file=${CMAKE_CURRENT_SOURCE_DIR}/../ime/tests/portal_fixture_bus.conf" -- "${RIMES_XVFB_RUN}" -a -s "-screen 0 1280x900x24"
                /usr/bin/python3 "${CMAKE_CURRENT_SOURCE_DIR}/tests/account_window_test.py" "${CMAKE_BINARY_DIR}")
            set_tests_properties(account-window PROPERTIES TIMEOUT 120)
        endif()
    endif()
endif()
