cmake_minimum_required(VERSION 3.20)
project(SimpleSpeakerFeed LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Folder of the Windows Zoom Meeting SDK for your CPU, i.e. the one that
# contains h\zoom_sdk.h, lib\sdk.lib and bin\sdk.dll (usually ...\x64).
set(ZOOM_SDK_DIR "${CMAKE_SOURCE_DIR}/third_party/zoom-sdk" CACHE PATH "Zoom Meeting SDK (x64 folder)")

# Version in the exe's file properties. The release workflow passes the tag (v1.2.3 -> 1.2.3).
set(APP_VERSION "1.0.0" CACHE STRING "App version, X.Y.Z")
if(NOT APP_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)$")
    message(FATAL_ERROR "APP_VERSION must look like 1.2.3 (got '${APP_VERSION}').")
endif()
set(APP_VERSION_MAJOR ${CMAKE_MATCH_1})
set(APP_VERSION_MINOR ${CMAKE_MATCH_2})
set(APP_VERSION_PATCH ${CMAKE_MATCH_3})
# "Sign in with Zoom" service (service/worker.js) built into the exe. Empty: installs need their
# own Zoom app Client ID/Secret in .env (or SIGN_IN_SERVICE=https://... there).
set(SIGN_IN_SERVICE_URL "" CACHE STRING "Sign-in service URL, e.g. https://name.example.workers.dev")
if(SIGN_IN_SERVICE_URL AND NOT SIGN_IN_SERVICE_URL MATCHES "^https://[A-Za-z0-9.-]+/?$")
    message(FATAL_ERROR "SIGN_IN_SERVICE_URL must look like https://name.example.workers.dev (got '${SIGN_IN_SERVICE_URL}').")
endif()
configure_file(res/app_version.h.in "${CMAKE_BINARY_DIR}/generated/app_version.h" @ONLY)

# ---- Core logic (no Zoom / NDI), unit-tested on any OS -----------------------
add_library(speaker_core STATIC
    src/audio_levels.cpp
    src/chat_overlay.cpp
    src/config.cpp
    src/idle_frame.cpp
    src/jwt.cpp
    src/log.cpp
    src/settings_form.cpp
    src/speaker_card.cpp
    src/speaker_director.cpp
    src/test_pattern.cpp
    src/ui_model.cpp
    src/user_auth.cpp)
target_include_directories(speaker_core PUBLIC src)

if(MSVC)
    target_compile_options(speaker_core PUBLIC /W3 /utf-8 /EHsc)
    target_compile_definitions(speaker_core PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(speaker_core PRIVATE -Wall -Wextra)
endif()

enable_testing()
add_executable(unit_tests tests/unit_tests.cpp)
target_link_libraries(unit_tests PRIVATE speaker_core)
add_test(NAME unit_tests COMMAND unit_tests)

# ---- The app ------------------------------------------------------------------
add_executable(SimpleSpeakerFeed src/main.cpp src/ndi_sender.cpp src/chat_presenter.cpp src/settings_window.cpp)
target_include_directories(SimpleSpeakerFeed PRIVATE third_party/ndi "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(SimpleSpeakerFeed PRIVATE speaker_core)

if(WIN32)
    if(NOT EXISTS "${ZOOM_SDK_DIR}/h/zoom_sdk.h" OR NOT EXISTS "${ZOOM_SDK_DIR}/lib/sdk.lib")
        message(FATAL_ERROR
            "Zoom Meeting SDK not found at ${ZOOM_SDK_DIR}.\n"
            "Pass -DZOOM_SDK_DIR=C:/sdk/zoom-sdk/x64 (the folder with h\\, lib\\ and bin\\).")
    endif()
    # res/app.rc: the exe/window icon and the tray icons.
    target_sources(SimpleSpeakerFeed PRIVATE src/zoom_bot.cpp src/sign_in.cpp src/tray.cpp src/ui_gfx.cpp res/app.rc)
    target_include_directories(SimpleSpeakerFeed PRIVATE "${ZOOM_SDK_DIR}/h" res)
    target_compile_definitions(SimpleSpeakerFeed PRIVATE WIN32 UNICODE _UNICODE)
    target_link_libraries(SimpleSpeakerFeed PRIVATE "${ZOOM_SDK_DIR}/lib/sdk.lib"
        d2d1 dwrite dwmapi uxtheme comctl32 comdlg32 shell32 winhttp ws2_32 crypt32 bcrypt)

    # The SDK's DLLs (and its sub-folders) must sit next to the exe.
    add_custom_command(TARGET SimpleSpeakerFeed POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${ZOOM_SDK_DIR}/bin" "$<TARGET_FILE_DIR:SimpleSpeakerFeed>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/.env.example" "$<TARGET_FILE_DIR:SimpleSpeakerFeed>/.env.example"
        COMMENT "Copying Zoom SDK runtime next to SimpleSpeakerFeed.exe")
else()
    target_link_libraries(SimpleSpeakerFeed PRIVATE ${CMAKE_DL_LIBS})   # dlopen for NDI
endif()
