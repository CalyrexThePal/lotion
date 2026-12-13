cmake_minimum_required(VERSION 3.20)

project(lotion
    VERSION 1.0.0
    DESCRIPTION "Ultrafast, lightweight cross-platform C++20 text editor with Tokyo Night UI"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(LOTION_BUILD_TESTS "Build Lotion core unit tests" ON)
option(LOTION_TUI_ONLY "Build only the terminal mode (lotion-tui): no GUI, no X11/Cairo/Cocoa/Direct2D" OFF)

if(LOTION_TUI_ONLY)
    message(STATUS "Lotion: LOTION_TUI_ONLY=ON, building lotion-tui only (no GUI)")
endif()

if(APPLE AND NOT LOTION_TUI_ONLY)
    enable_language(OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 20)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
endif()

# ---------------------------------------------------------------------------
# Pure C++20 Core Library (zero OS/GUI dependencies)
# ---------------------------------------------------------------------------
add_library(lotion_core STATIC
    src/core/piece_table.cpp
    src/core/document.cpp
    src/core/syntax.cpp
    src/core/search.cpp
    src/core/encoding.cpp
)

target_include_directories(lotion_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

if(MSVC)
    target_compile_options(lotion_core PRIVATE /W4 /utf-8 /permissive-)
else()
    target_compile_options(lotion_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# UI & Tokyo Night Theme Library
# ---------------------------------------------------------------------------
# In TUI-only builds just the theme tables are compiled: the terminal mode
# needs nothing else from this library.
if(LOTION_TUI_ONLY)
    add_library(lotion_ui STATIC
        src/ui/theme.cpp
    )
else()
    add_library(lotion_ui STATIC
        src/ui/theme.cpp
        src/ui/components.cpp
        src/ui/editor_app.cpp
    )
endif()

target_link_libraries(lotion_ui PUBLIC lotion_core)

if(MSVC)
    target_compile_options(lotion_ui PRIVATE /W4 /utf-8 /permissive-)
else()
    target_compile_options(lotion_ui PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# Platform-Specific Native Application Target (skipped with LOTION_TUI_ONLY)
# ---------------------------------------------------------------------------
if(LOTION_TUI_ONLY)
    # No GUI target: lotion-tui below is the only program.
elseif(WIN32)
    enable_language(RC)
    set(LOTION_PLATFORM_SOURCES
        src/platform/windows/win32_renderer.cpp
        src/platform/windows/win32_platform.cpp
        src/platform/windows/lotion.rc
    )

    set_source_files_properties(src/platform/windows/lotion.rc
        PROPERTIES OBJECT_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/windows/lotion.ico;${CMAKE_CURRENT_SOURCE_DIR}/src/platform/windows/lotion.manifest"
    )

    add_executable(lotion WIN32
        src/main.cpp
        ${LOTION_PLATFORM_SOURCES}
    )

    target_include_directories(lotion PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/windows"
    )

    target_link_libraries(lotion PRIVATE
        lotion_ui
        d2d1
        dwrite
        dwmapi
        comdlg32
        ole32
        uuid
        shell32
        gdi32
        user32
    )

    if(MSVC)
        target_compile_options(lotion PRIVATE /W4 /utf-8 /permissive-)
        target_link_options(lotion PRIVATE /ENTRY:mainCRTStartup)
    else()
        target_compile_options(lotion PRIVATE -Wall -Wextra -ffunction-sections -fdata-sections)
        target_link_options(lotion PRIVATE
            -static
            -static-libgcc
            -static-libstdc++
            -Wl,--gc-sections
            $<$<CONFIG:Release>:-s>
        )
    endif()

elseif(APPLE)
    set(LOTION_PLATFORM_SOURCES
        src/platform/macos/macos_renderer.mm
        src/platform/macos/macos_platform.mm
    )
    set(LOTION_MACOS_ICON "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/macos/lotion.icns")

    add_executable(lotion MACOSX_BUNDLE
        src/main.cpp
        ${LOTION_PLATFORM_SOURCES}
        ${LOTION_MACOS_ICON}
    )

    set_source_files_properties(${LOTION_PLATFORM_SOURCES}
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc"
    )
    set_source_files_properties("${LOTION_MACOS_ICON}"
        PROPERTIES MACOSX_PACKAGE_LOCATION "Resources"
    )

    target_include_directories(lotion PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/macos"
    )

    target_link_libraries(lotion PRIVATE
        lotion_ui
        "-framework Cocoa"
        "-framework CoreGraphics"
        "-framework CoreText"
        "-framework CoreFoundation"
    )

    set_target_properties(lotion PROPERTIES
        OUTPUT_NAME "Lotion"
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/macos/Info.plist"
    )

    target_compile_options(lotion PRIVATE -Wall -Wextra)

elseif(UNIX)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LOTION_LINUX_DEPS REQUIRED IMPORTED_TARGET x11 cairo pangocairo)

    set(LOTION_PLATFORM_SOURCES
        src/platform/linux/linux_renderer.cpp
        src/platform/linux/linux_platform.cpp
    )

    add_executable(lotion
        src/main.cpp
        ${LOTION_PLATFORM_SOURCES}
    )

    target_include_directories(lotion PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/linux"
    )

    target_link_libraries(lotion PRIVATE
        lotion_ui
        PkgConfig::LOTION_LINUX_DEPS
    )

    target_compile_options(lotion PRIVATE -Wall -Wextra -ffunction-sections -fdata-sections)
    target_link_options(lotion PRIVATE -Wl,--gc-sections $<$<CONFIG:Release>:-s>)

    include(GNUInstallDirs)
    install(TARGETS lotion RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/linux/lotion.desktop")
        install(FILES src/platform/linux/lotion.desktop
                DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/lotion.svg")
        install(FILES assets/icons/lotion.svg
                DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps"
                RENAME lotion.svg)
    endif()
    foreach(_sz 16 24 32 48 64 128 256 512)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/lotion_${_sz}.png")
            install(FILES "assets/icons/lotion_${_sz}.png"
                    DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_sz}x${_sz}/apps"
                    RENAME lotion.png)
        endif()
    endforeach()
endif()

# ---------------------------------------------------------------------------
# Terminal mode: lotion-tui (every OS; a console program with no GUI deps)
# ---------------------------------------------------------------------------
add_library(lotion_tui_lib STATIC
    src/tui/input_parser.cpp
    src/tui/screen.cpp
    src/tui/tui_app.cpp
    src/tui/terminal_posix.cpp
    src/tui/terminal_win32.cpp
)

# lotion_ui is linked only for the theme tables (src/ui/theme.cpp); the
# linker pulls nothing else from it, so no windowing code ends up here.
target_link_libraries(lotion_tui_lib PUBLIC lotion_ui)
target_include_directories(lotion_tui_lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/tui")

add_executable(lotion-tui src/tui/main.cpp)
target_link_libraries(lotion-tui PRIVATE lotion_tui_lib)
if(WIN32)
    target_link_libraries(lotion-tui PRIVATE shell32 user32)
endif()

foreach(_tui_target lotion_tui_lib lotion-tui)
    if(MSVC)
        target_compile_options(${_tui_target} PRIVATE /W4 /utf-8 /permissive-)
    else()
        target_compile_options(${_tui_target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()

if(MINGW)
    target_link_options(lotion-tui PRIVATE -static -static-libgcc -static-libstdc++ $<$<CONFIG:Release>:-s>)
endif()

if(UNIX AND NOT APPLE)
    include(GNUInstallDirs)
    install(TARGETS lotion-tui RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()

# ---------------------------------------------------------------------------
# Unit Tests (Core Engine)
# ---------------------------------------------------------------------------
if(LOTION_BUILD_TESTS)
    enable_testing()
    add_executable(lotion_core_tests tests/core_tests.cpp)
    target_link_libraries(lotion_core_tests PRIVATE lotion_core)
    if(MSVC)
        target_compile_options(lotion_core_tests PRIVATE /W4 /utf-8 /permissive-)
    else()
        target_compile_options(lotion_core_tests PRIVATE -Wall -Wextra -Wpedantic)
        if(MINGW)
            target_link_options(lotion_core_tests PRIVATE -static -static-libgcc -static-libstdc++)
        endif()
    endif()
    add_test(NAME lotion_core_tests COMMAND lotion_core_tests)

    add_executable(lotion_tui_tests tests/tui_tests.cpp)
    target_link_libraries(lotion_tui_tests PRIVATE lotion_tui_lib)
    if(MSVC)
        target_compile_options(lotion_tui_tests PRIVATE /W4 /utf-8 /permissive-)
    else()
        target_compile_options(lotion_tui_tests PRIVATE -Wall -Wextra -Wpedantic)
        if(MINGW)
            target_link_options(lotion_tui_tests PRIVATE -static -static-libgcc -static-libstdc++)
        endif()
    endif()
    add_test(NAME lotion_tui_tests COMMAND lotion_tui_tests)
endif()
