cmake_minimum_required(VERSION 3.21)
project(omaplot LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Svg Test)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB omaplot_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM omaplot_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(omaplot_core STATIC ${omaplot_sources})
target_include_directories(omaplot_core PUBLIC src)
target_link_libraries(omaplot_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus Qt6::Svg)
target_compile_options(omaplot_core PUBLIC -Wall -Wextra)

add_executable(omaplot src/main.cpp src/resources.qrc)
target_link_libraries(omaplot PRIVATE omaplot_core)

# Every tests/*_tests.cpp is its own test binary, registered here, so a new
# test file needs no line in this file. Each carries the resources (the real
# Main.qml and the catalogs) and knows where the built app is, to drive its
# command line.
enable_testing()
file(GLOB omaplot_test_sources CONFIGURE_DEPENDS tests/*_tests.cpp)
foreach(test_source ${omaplot_test_sources})
  get_filename_component(test_name ${test_source} NAME_WE)
  add_executable(${test_name} ${test_source} tests/patience.cpp src/resources.qrc)
  target_link_libraries(${test_name} PRIVATE omaplot_core Qt6::Test)
  target_compile_definitions(${test_name} PRIVATE OMAPLOT_BINARY="$<TARGET_FILE:omaplot>")
  add_dependencies(${test_name} omaplot)
  add_test(NAME ${test_name} COMMAND ${test_name})
  set_tests_properties(${test_name} PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
endforeach()

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS omaplot RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/omaplot.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/omaplot.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/omaplot)
