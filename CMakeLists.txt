cmake_minimum_required(VERSION 3.21)
project(streamhub LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network OpenGL Qml Quick QuickControls2 Svg DBus Test)
find_package(Qt6 QUIET COMPONENTS WebEngineQuick)
find_package(PkgConfig REQUIRED)
pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)
pkg_check_modules(SQLITE3 REQUIRED IMPORTED_TARGET sqlite3)
pkg_check_modules(OPENSSL REQUIRED IMPORTED_TARGET openssl)
pkg_check_modules(LIBSECRET QUIET IMPORTED_TARGET libsecret-1)
pkg_check_modules(WPEWEBKIT QUIET IMPORTED_TARGET wpe-webkit-2.0 wpe-platform-2.0)
pkg_check_modules(OPEN_DEPS REQUIRED IMPORTED_TARGET gio-2.0)
pkg_check_modules(GLIB REQUIRED IMPORTED_TARGET glib-2.0)

add_executable(streamhub-open bin/streamhub-open.cpp)
set_target_properties(streamhub-open PROPERTIES AUTOMOC OFF)
target_link_libraries(streamhub-open PRIVATE PkgConfig::OPEN_DEPS)
target_compile_options(streamhub-open PRIVATE -Wall -Wextra)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB streamhub_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM streamhub_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(streamhub_core STATIC ${streamhub_sources})
target_include_directories(streamhub_core PUBLIC src)
target_link_libraries(streamhub_core PRIVATE PkgConfig::GLIB)
target_link_libraries(streamhub_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::OpenGL Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::Svg Qt6::DBus
  PkgConfig::MPV PkgConfig::SQLITE3 PkgConfig::OPENSSL)
if(TARGET PkgConfig::LIBSECRET)
  target_link_libraries(streamhub_core PUBLIC PkgConfig::LIBSECRET)
  target_compile_definitions(streamhub_core PUBLIC OMARCHY_HAS_LIBSECRET=1)
endif()
if(TARGET Qt6::WebEngineQuick)
  # Only the hub's entry point uses WebEngine. Keeping Chromium off the
  # native player's link line also keeps it out of the image at startup.
  target_compile_definitions(streamhub_core PRIVATE OMARCHY_HAS_WEBENGINE=1)
endif()
target_compile_options(streamhub_core PUBLIC -Wall -Wextra)

# Bind the compositor's idle inhibitor to the actual playback surface. Older
# desktop Qt builds without the native window API retain the D-Bus fallback.
find_package(Qt6GuiPrivate QUIET)
pkg_check_modules(WAYLAND QUIET IMPORTED_TARGET wayland-client)
# The activation fence only needs the public display interface. A build
# without the private window headers or idle protocol can still use it.
if(TARGET PkgConfig::WAYLAND)
  include(CheckCXXSourceCompiles)
  include(CMakePushCheckState)
  cmake_push_check_state(RESET)
  set(CMAKE_REQUIRED_LIBRARIES Qt6::Gui PkgConfig::WAYLAND)
  check_cxx_source_compiles([=[
    #include <QGuiApplication>
    #include <QtGui/qguiapplication_platform.h>
    #include <wayland-client.h>
    int main() {
      auto *native = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
      return wl_display_flush(native->display());
    }
  ]=] STREAMHUB_HAS_WAYLAND_DISPLAY)
  cmake_pop_check_state()
  if(STREAMHUB_HAS_WAYLAND_DISPLAY)
    target_link_libraries(streamhub_core PRIVATE PkgConfig::WAYLAND)
    set_source_files_properties(src/waylandidle.cpp PROPERTIES COMPILE_DEFINITIONS STREAMHUB_WAYLAND_DISPLAY=1)
  endif()
endif()
find_program(WAYLAND_SCANNER wayland-scanner)
pkg_get_variable(PROTOCOLS wayland-protocols pkgdatadir)
set(IDLE_XML "${PROTOCOLS}/unstable/idle-inhibit/idle-inhibit-unstable-v1.xml")
if(TARGET PkgConfig::WAYLAND AND WAYLAND_SCANNER AND EXISTS "${IDLE_XML}")
  add_custom_command(OUTPUT streamhub-idle.h streamhub-idle.c
    COMMAND ${WAYLAND_SCANNER} client-header ${IDLE_XML} streamhub-idle.h
    COMMAND ${WAYLAND_SCANNER} private-code ${IDLE_XML} streamhub-idle.c
    DEPENDS ${IDLE_XML} VERBATIM)
  add_library(streamhub_idle STATIC streamhub-idle.c streamhub-idle.h)
  target_include_directories(streamhub_idle PUBLIC "${CMAKE_CURRENT_BINARY_DIR}")
  target_link_libraries(streamhub_idle PUBLIC PkgConfig::WAYLAND)
endif()
if(TARGET streamhub_idle AND STREAMHUB_HAS_WAYLAND_DISPLAY AND TARGET Qt6::GuiPrivate AND Qt6Gui_VERSION VERSION_GREATER_EQUAL "6.10")
  target_link_libraries(streamhub_core PRIVATE Qt6::GuiPrivate streamhub_idle)
  target_compile_definitions(streamhub_core PRIVATE STREAMHUB_WAYLAND_IDLE=1)
  set(XDG_SHELL_XML "${PROTOCOLS}/stable/xdg-shell/xdg-shell.xml")
  if(EXISTS "${XDG_SHELL_XML}" AND Qt6Gui_VERSION VERSION_GREATER_EQUAL "6.11")
    add_custom_command(OUTPUT streamhub-xdg.h
      COMMAND ${WAYLAND_SCANNER} client-header ${XDG_SHELL_XML} streamhub-xdg.h
      DEPENDS ${XDG_SHELL_XML} VERBATIM)
    target_sources(streamhub_core PRIVATE streamhub-xdg.h)
    target_compile_definitions(streamhub_core PRIVATE STREAMHUB_WAYLAND_IDENTITY=1)
  endif()
endif()

add_executable(streamhub src/main.cpp src/resources.qrc)
target_link_libraries(streamhub PRIVATE streamhub_core)
if(TARGET Qt6::WebEngineQuick)
  target_link_libraries(streamhub PRIVATE Qt6::WebEngineQuick)
  target_compile_definitions(streamhub PRIVATE OMARCHY_HAS_WEBENGINE=1)
endif()
add_executable(streamhub-youtube src/main.cpp src/resources.qrc)
target_compile_definitions(streamhub-youtube PRIVATE STREAMHUB_YOUTUBE=1)
target_link_libraries(streamhub-youtube PRIVATE streamhub_core)

pkg_check_modules(OPUS REQUIRED IMPORTED_TARGET opus)
add_executable(streamhub-siri-remote remote/siri_remote_daemon.cpp)
target_link_libraries(streamhub-siri-remote PRIVATE PkgConfig::OPUS)
target_compile_options(streamhub-siri-remote PRIVATE -Wall -Wextra)

if(TARGET PkgConfig::WPEWEBKIT)
  pkg_check_modules(WPE_JSON REQUIRED IMPORTED_TARGET json-c)
  target_link_libraries(streamhub-open PRIVATE PkgConfig::WPE_JSON)
  target_compile_definitions(streamhub-open PRIVATE STREAMHUB_CUSTOM_ACTIVATION=1)
  add_executable(streamhub-wpe wpe/streamhub_wpe.cpp)
  target_link_libraries(streamhub-wpe PRIVATE PkgConfig::WPEWEBKIT PkgConfig::WPE_JSON)
  target_compile_options(streamhub-wpe PRIVATE -Wall -Wextra)
  pkg_check_modules(WPE_GST QUIET IMPORTED_TARGET gstreamer-1.0)
  if(TARGET PkgConfig::WPE_GST)
    target_link_libraries(streamhub-wpe PRIVATE PkgConfig::WPE_GST)
    target_compile_definitions(streamhub-wpe PRIVATE STREAMHUB_GST_BUNDLE=1)
  endif()
  pkg_check_modules(WPE_WAYLAND QUIET IMPORTED_TARGET wpe-platform-wayland-2.0)
  if(TARGET streamhub_idle AND TARGET PkgConfig::WPE_WAYLAND)
    target_link_libraries(streamhub-wpe PRIVATE PkgConfig::WPE_WAYLAND streamhub_idle)
    target_compile_definitions(streamhub-wpe PRIVATE STREAMHUB_WPE_IDLE=1)
    set(ACTIVATION_XML "${PROTOCOLS}/staging/xdg-activation/xdg-activation-v1.xml")
    if(EXISTS "${ACTIVATION_XML}")
      add_custom_command(OUTPUT streamhub-activation.h streamhub-activation.c
        COMMAND ${WAYLAND_SCANNER} client-header ${ACTIVATION_XML} streamhub-activation.h
        COMMAND ${WAYLAND_SCANNER} private-code ${ACTIVATION_XML} streamhub-activation.c
        DEPENDS ${ACTIVATION_XML} VERBATIM)
      target_sources(streamhub-wpe PRIVATE streamhub-activation.c streamhub-activation.h)
      target_compile_definitions(streamhub-wpe PRIVATE STREAMHUB_WPE_ACTIVATION=1)
    endif()
  endif()
endif()

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(innertube_tests tests/innertube_tests.cpp)
target_link_libraries(innertube_tests PRIVATE streamhub_core Qt6::Test)
add_test(NAME innertube_tests COMMAND innertube_tests)
add_executable(innertube_benchmark EXCLUDE_FROM_ALL tests/innertube_benchmark.cpp)
target_link_libraries(innertube_benchmark PRIVATE streamhub_core)
add_executable(innertube_media EXCLUDE_FROM_ALL tests/innertube_media.cpp)
target_link_libraries(innertube_media PRIVATE streamhub_core)
add_executable(streamhub_tests tests/streamhub_tests.cpp src/resources.qrc)
target_link_libraries(streamhub_tests PRIVATE streamhub_core Qt6::Test)
add_executable(dictation_tests tests/dictation.cpp)
target_link_libraries(dictation_tests PRIVATE PkgConfig::OPUS)
add_test(NAME dictation_tests COMMAND dictation_tests)
add_test(NAME streamhub_tests COMMAND streamhub_tests)
set_tests_properties(streamhub_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS streamhub streamhub-youtube streamhub-siri-remote streamhub-open RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(TARGET streamhub-wpe)
  install(TARGETS streamhub-wpe RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
# CMake can also install directly into the user's XDG data tree. Keep
# opt-outs and local artwork there. Normal DESTDIR packages get every file.
function(install_streamhub_entry name artwork)
  string(CONFIGURE [[
    set(data "@CMAKE_INSTALL_DATADIR@")
    if(NOT IS_ABSOLUTE "${data}")
      set(data "${CMAKE_INSTALL_PREFIX}/${data}")
    endif()
    set(user_install FALSE)
    if("$ENV{DESTDIR}" STREQUAL "" AND
       (data STREQUAL "$ENV{HOME}/.local/share" OR data STREQUAL "$ENV{XDG_DATA_HOME}"))
      set(user_install TRUE)
    endif()
    set(apps "${data}/applications")
    set(icons "${data}/icons/hicolor/scalable/apps")
    if(NOT user_install OR NOT (EXISTS "${apps}/@name@.desktop" OR IS_SYMLINK "${apps}/@name@.desktop"))
      if(NOT user_install OR NOT (EXISTS "${icons}/@name@.svg" OR IS_SYMLINK "${icons}/@name@.svg"))
        file(INSTALL DESTINATION "${icons}" TYPE FILE RENAME "@name@.svg"
             FILES "@CMAKE_CURRENT_SOURCE_DIR@/share/@artwork@.svg")
      endif()
      file(INSTALL DESTINATION "${apps}" TYPE FILE FILES "@CMAKE_CURRENT_SOURCE_DIR@/share/@name@.desktop")
    endif()
  ]] install_entry @ONLY)
  install(CODE "${install_entry}")
endfunction()
install_streamhub_entry(streamhub streamhub)
install_streamhub_entry(org.omarchy.streamhub-youtube icons/youtube)
if(TARGET streamhub-wpe)
  install_streamhub_entry(org.omarchy.streamhub-iplayer icons/iplayer)
endif()
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/streamhub)

add_executable(tv_ui tests/tv_ui.cpp src/resources.qrc)
target_link_libraries(tv_ui PRIVATE streamhub_core Qt6::Test)
add_test(NAME tv_ui COMMAND tv_ui)
set_tests_properties(tv_ui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software" TIMEOUT 60)

option(STREAMHUB_TEST_SMALL_ARM "Exercise the low-memory ARM mpv options during host tests" OFF)
if(STREAMHUB_TEST_SMALL_ARM)
  target_compile_definitions(streamhub_core PRIVATE STREAMHUB_TEST_SMALL_ARM=1)
endif()

add_executable(wpe_tests tests/wpe_tests.cpp src/resources.qrc)
target_link_libraries(wpe_tests PRIVATE streamhub_core Qt6::Test)
find_program(PYTHON_INTERPRETER python3)
if(PYTHON_INTERPRETER)
  add_test(NAME provider_report COMMAND "${PYTHON_INTERPRETER}" -IB
    "${CMAKE_SOURCE_DIR}/tests/test_provider_report.py")
endif()
if(TARGET streamhub-wpe)
  target_link_libraries(wpe_tests PRIVATE PkgConfig::WPEWEBKIT)
  target_compile_definitions(wpe_tests PRIVATE TEST_WPE_PLATFORM=1)
  add_dependencies(wpe_tests streamhub-wpe streamhub-open)
  if(PYTHON_INTERPRETER)
    add_test(NAME provider_manager COMMAND "${PYTHON_INTERPRETER}" -IB
      "${CMAKE_SOURCE_DIR}/tests/provider_manager.py" "$<TARGET_FILE_DIR:streamhub>")
    set_tests_properties(provider_manager PROPERTIES TIMEOUT 240)
  endif()
endif()
add_test(NAME wpe_tests COMMAND wpe_tests)
set_tests_properties(wpe_tests PROPERTIES TIMEOUT 45)

# Link the cache directly into each GUI target so its registration is kept.
# All of them use the same resources.qrc. Players still run as a single owner.
option(STREAMHUB_PRECOMPILE_QML "Embed Qt Quick bytecode for first launch" ON)
if(STREAMHUB_PRECOMPILE_QML AND TARGET Qt6::qmlcachegen AND TARGET Qt6::rcc)
  # Track the resource manifest, including aliased and nested QML files.
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/resources.qrc)
  get_target_property(ui_rcc Qt6::rcc LOCATION)
  execute_process(COMMAND "${ui_rcc}" --list src/resources.qrc
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE ui_list OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  string(REPLACE "\n" ";" ui_files "${ui_list}")
  set(ui_cache "${CMAKE_CURRENT_BINARY_DIR}/streamhub_ui.cpp")
  add_custom_command(OUTPUT "${ui_cache}"
    COMMAND bash bin/compile-qml "${ui_cache}" "$<TARGET_FILE:Qt6::rcc>" "$<TARGET_FILE:Qt6::qmlcachegen>"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    DEPENDS bin/compile-qml src/resources.qrc ${ui_files} Qt6::rcc Qt6::qmlcachegen VERBATIM)
  add_library(streamhub_ui OBJECT "${ui_cache}")
  set_target_properties(streamhub_ui PROPERTIES AUTOMOC OFF)
  target_link_libraries(streamhub_ui PRIVATE Qt6::Qml)
  foreach(app streamhub streamhub-youtube streamhub_tests tv_ui wpe_tests)
    target_link_libraries(${app} PRIVATE streamhub_ui)
  endforeach()
endif()
