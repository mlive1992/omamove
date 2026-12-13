cmake_minimum_required(VERSION 3.21)
project(omamove LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Test)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBARCHIVE REQUIRED IMPORTED_TARGET libarchive)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB omamove_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM omamove_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(omamove_core STATIC ${omamove_sources})
target_include_directories(omamove_core PUBLIC src)
target_link_libraries(omamove_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus
  PkgConfig::LIBARCHIVE)
target_compile_options(omamove_core PUBLIC -Wall -Wextra)

add_executable(omamove src/main.cpp src/resources.qrc)
target_link_libraries(omamove PRIVATE omamove_core)

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(omamove_tests tests/omamove_tests.cpp src/resources.qrc)
target_link_libraries(omamove_tests PRIVATE omamove_core Qt6::Test)
add_test(NAME omamove_tests COMMAND omamove_tests)
set_tests_properties(omamove_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS omamove RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/omamove.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
# Where Omarchy has already linked its theme-colored drawing of the icon (an install into
# ~/.local, see the README), copying over it would write through the link, so it's left alone.
install(CODE "
  set(icon \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps/omamove.svg\")
  if(IS_SYMLINK \"\${icon}\")
    message(STATUS \"Kept: \${icon} (Omarchy's themed icon)\")
  else()
    file(INSTALL \"${CMAKE_CURRENT_SOURCE_DIR}/share/omamove.svg\"
         DESTINATION \"\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps\")
  endif()
")
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/omamove)
