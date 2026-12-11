cmake_minimum_required(VERSION 3.21)
project(omarchy-streaming LANGUAGES CXX)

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

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB omarchy-streaming_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM omarchy-streaming_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(omarchy-streaming_core STATIC ${omarchy-streaming_sources})
target_include_directories(omarchy-streaming_core PUBLIC src)
target_link_libraries(omarchy-streaming_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::OpenGL Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::Svg Qt6::DBus
  PkgConfig::MPV PkgConfig::SQLITE3 PkgConfig::OPENSSL)
if(TARGET PkgConfig::LIBSECRET)
  target_link_libraries(omarchy-streaming_core PUBLIC PkgConfig::LIBSECRET)
  target_compile_definitions(omarchy-streaming_core PUBLIC OMARCHY_HAS_LIBSECRET=1)
endif()
if(TARGET Qt6::WebEngineQuick)
  target_link_libraries(omarchy-streaming_core PUBLIC Qt6::WebEngineQuick)
  target_compile_definitions(omarchy-streaming_core PUBLIC OMARCHY_HAS_WEBENGINE=1)
endif()
target_compile_options(omarchy-streaming_core PUBLIC -Wall -Wextra)

add_executable(omarchy-streaming src/main.cpp src/resources.qrc)
target_link_libraries(omarchy-streaming PRIVATE omarchy-streaming_core)

add_executable(omarchy-siri-remote remote/siri_remote_daemon.cpp)
target_compile_options(omarchy-siri-remote PRIVATE -Wall -Wextra)

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(omarchy-streaming_tests tests/omarchy-streaming_tests.cpp src/resources.qrc)
target_link_libraries(omarchy-streaming_tests PRIVATE omarchy-streaming_core Qt6::Test)
add_test(NAME omarchy-streaming_tests COMMAND omarchy-streaming_tests)
set_tests_properties(omarchy-streaming_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS omarchy-streaming omarchy-siri-remote RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/omarchy-streaming.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/omarchy-streaming.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/omarchy-streaming)
