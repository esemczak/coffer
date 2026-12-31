cmake_minimum_required(VERSION 3.21)
project(coffer LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Test)
find_package(PkgConfig REQUIRED)
pkg_check_modules(WaylandClient REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(WaylandServer REQUIRED IMPORTED_TARGET wayland-server) # the tests' fake compositor

pkg_check_modules(Crypto REQUIRED IMPORTED_TARGET libcrypto) # OpenSSL, for a draft kept over a lock

# The compositor's idle notification, generated from its description.
pkg_get_variable(wayland_protocols wayland-protocols pkgdatadir)
pkg_get_variable(wayland_scanner wayland-scanner wayland_scanner)
set(idle_xml ${wayland_protocols}/staging/ext-idle-notify/ext-idle-notify-v1.xml)
set(idle_files)
foreach(kind IN ITEMS client-header server-header private-code)
  if(kind MATCHES "(.*)-header")
    set(output ${CMAKE_BINARY_DIR}/wayland/ext-idle-notify-v1-${CMAKE_MATCH_1}-protocol.h)
  else()
    set(output ${CMAKE_BINARY_DIR}/wayland/ext-idle-notify-v1-protocol.c)
  endif()
  add_custom_command(OUTPUT ${output} DEPENDS ${idle_xml} VERBATIM
    COMMAND ${wayland_scanner} ${kind} ${idle_xml} ${output})
  list(APPEND idle_files ${output})
endforeach()
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/wayland)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB coffer_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM coffer_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(coffer_core STATIC ${coffer_sources} ${idle_files})
target_include_directories(coffer_core PUBLIC src ${CMAKE_BINARY_DIR}/wayland)
target_link_libraries(coffer_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus
  PkgConfig::WaylandClient PkgConfig::Crypto)
target_compile_options(coffer_core PUBLIC -Wall -Wextra)

add_executable(coffer src/main.cpp src/resources.qrc)
target_link_libraries(coffer PRIVATE coffer_core)

# One test binary per tests/tst_<name>.cpp. RESOURCES compiles the QML, the
# icon and the catalogs in too, for tests that load them.
enable_testing()
function(coffer_test name)
  cmake_parse_arguments(ARG "RESOURCES" "" "" ${ARGN})
  add_executable(tst_${name} tests/tst_${name}.cpp)
  if(ARG_RESOURCES)
    target_sources(tst_${name} PRIVATE src/resources.qrc)
  endif()
  target_link_libraries(tst_${name} PRIVATE coffer_core Qt6::Test)
  add_test(NAME tst_${name} COMMAND tst_${name})
  set_tests_properties(tst_${name} PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
endfunction()

coffer_test(app RESOURCES)
coffer_test(bwclient)
coffer_test(bwprocess)
coffer_test(clipboard)
coffer_test(httpframe)
coffer_test(locked RESOURCES)
coffer_test(locking RESOURCES)
coffer_test(locksignals)
target_link_libraries(tst_locksignals PRIVATE PkgConfig::WaylandServer)
coffer_test(browse RESOURCES)
coffer_test(changes RESOURCES)
coffer_test(editing RESOURCES)
coffer_test(form RESOURCES)
coffer_test(organising RESOURCES)
coffer_test(secrets RESOURCES)
coffer_test(saving RESOURCES)
coffer_test(restart RESOURCES)
coffer_test(sealeddraft)
coffer_test(session)
coffer_test(terminal RESOURCES)
coffer_test(window RESOURCES)
target_compile_definitions(tst_window PRIVATE COFFER_BINARY="$<TARGET_FILE:coffer>")
add_dependencies(tst_window coffer)
coffer_test(oneinstance)
coffer_test(program)
target_compile_definitions(tst_program PRIVATE COFFER_BINARY="$<TARGET_FILE:coffer>")
add_dependencies(tst_program coffer)
coffer_test(listkeys)
coffer_test(vault)
coffer_test(draft)
coffer_test(weblink)
coffer_test(vimfield)
coffer_test(vimtext)
target_compile_definitions(tst_vimtext PRIVATE VIM_TABLE="${CMAKE_SOURCE_DIR}/tests/vim_table.txt")

# Against the real `bw` and a server, only for tests/live/run-local: ctest and
# bin/test don't know them.
option(COFFER_LIVE_TESTS "Build the tests that tests/live/run-local runs" OFF)
if(COFFER_LIVE_TESTS)
  foreach(name IN ITEMS live livewindow)
    add_executable(tst_${name} tests/live/tst_${name}.cpp tests/live/elsewhere.h)
    target_include_directories(tst_${name} PRIVATE tests)
    target_link_libraries(tst_${name} PRIVATE coffer_core Qt6::Test)
  endforeach()
  target_sources(tst_livewindow PRIVATE src/resources.qrc)
endif()

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS coffer RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/coffer.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/coffer.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/coffer)
