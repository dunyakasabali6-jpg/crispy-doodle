cmake_minimum_required(VERSION 3.20)
project(PadreTerminal LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

# The native WebView2 application is Windows-only; pure logic tests are portable.
if(WIN32)
    enable_language(RC)
    set(WV2_DIR "${CMAKE_CURRENT_SOURCE_DIR}/deps/webview2/build/native")
    if(NOT EXISTS "${WV2_DIR}/include/WebView2.h")
        message(FATAL_ERROR "Missing WebView2 SDK at ${WV2_DIR}. Run build-windows.ps1 first.")
    endif()

    add_executable(PadreTerminal WIN32
        src/main.cpp
        src/cookie_import.h
        src/logic.h
        src/capture.h
        src/recorder.h
        src/report.h
        src/mask.h
        src/json.h
        src/resource.h
        src/app.rc
    )
    target_include_directories(PadreTerminal PRIVATE "${WV2_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(PadreTerminal PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    if(MSVC)
        target_compile_options(PadreTerminal PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/EHsc;/utf-8>")
    endif()
    target_link_libraries(PadreTerminal PRIVATE
        "${WV2_DIR}/x64/WebView2LoaderStatic.lib"
        version advapi32 ole32 oleaut32 shlwapi dwmapi shell32 user32 gdi32 psapi comctl32
    )
    add_custom_command(TARGET PadreTerminal POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/src/web/lite-main.js"
                "$<TARGET_FILE_DIR:PadreTerminal>/lite-main.js"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/src/web/panel.html"
                "$<TARGET_FILE_DIR:PadreTerminal>/panel.html"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/src/web/recorder.js"
                "$<TARGET_FILE_DIR:PadreTerminal>/recorder.js"
        COMMENT "Copying the page scripts and panel next to the exe")
endif()

# Windows-independent parser/URL/options tests (also run on CI before packaging).
enable_testing()
add_executable(logic_test tests/logic_test.cpp)
if(MSVC)
    target_compile_options(logic_test PRIVATE /W4 /EHsc /utf-8)
else()
    target_compile_options(logic_test PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_test(NAME logic_test COMMAND logic_test)

find_package(Threads REQUIRED)
add_executable(recorder_test tests/recorder_test.cpp)
target_link_libraries(recorder_test PRIVATE Threads::Threads)
if(MSVC)
    target_compile_options(recorder_test PRIVATE /W4 /EHsc /utf-8)
else()
    target_compile_options(recorder_test PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_test(NAME recorder_test COMMAND recorder_test)
