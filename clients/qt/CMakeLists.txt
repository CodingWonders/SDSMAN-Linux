# SDS Manager for KDE Plasma. Configures on its own or through add_subdirectory().
cmake_minimum_required(VERSION 3.20)
project(sdsman-qt VERSION 1.0.0 LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

include(GNUInstallDirs)
find_package(Qt6 6.8 REQUIRED COMPONENTS Core DBus Gui Network Widgets)

# Optional: without Kerberos there is no sign-in with a ticket, and without the icons of Breeze
# the program needs an icon theme of the desktop.
option(SDSMAN_QT_KERBEROS "Sign in with Kerberos tickets" ON)
option(SDSMAN_QT_BREEZE_ICONS "Bring the Breeze icons for desktops without them" ON)
if(SDSMAN_QT_KERBEROS)
    find_package(PkgConfig)
    if(PkgConfig_FOUND)
        pkg_check_modules(SDSMAN_KRB5 IMPORTED_TARGET krb5-gssapi krb5)
    endif()
endif()
if(SDSMAN_QT_BREEZE_ICONS)
    find_package(KF6BreezeIcons QUIET)
endif()

# Everything but main.cpp is a library, so that the tests can use it as well.
file(GLOB SDSMAN_QT_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/*/*.h")
add_library(sdsman-qt-core OBJECT ${SDSMAN_QT_SOURCES})
target_include_directories(sdsman-qt-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(sdsman-qt-core PUBLIC APP_VERSION="${PROJECT_VERSION}" QT_NO_CAST_FROM_BYTEARRAY QT_NO_KEYWORDS)
target_link_libraries(sdsman-qt-core PUBLIC Qt6::Core Qt6::DBus Qt6::Gui Qt6::Network Qt6::Widgets)
if(TARGET PkgConfig::SDSMAN_KRB5)
    target_compile_definitions(sdsman-qt-core PUBLIC HAVE_GSSAPI)
    target_link_libraries(sdsman-qt-core PUBLIC PkgConfig::SDSMAN_KRB5)
else()
    message(STATUS "SDSMAN for Qt: built without Kerberos")
endif()
if(TARGET KF6::BreezeIcons)
    target_compile_definitions(sdsman-qt-core PUBLIC HAVE_BREEZE_ICONS)
    target_link_libraries(sdsman-qt-core PUBLIC KF6::BreezeIcons)
endif()

file(GLOB SDSMAN_QT_LANGUAGES CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/language/*.ini" "${CMAKE_CURRENT_SOURCE_DIR}/language/extra/*.ini")

function(sdsman_qt_program name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE sdsman-qt-core)
    qt_add_resources(${name} sdsman_resources PREFIX "/" BASE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${SDSMAN_QT_RESOURCES})
endfunction()
list(TRANSFORM SDSMAN_QT_LANGUAGES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/" OUTPUT_VARIABLE SDSMAN_QT_RESOURCES)
list(APPEND SDSMAN_QT_RESOURCES "${CMAKE_CURRENT_SOURCE_DIR}/data/sdsman-qt-256.png")

sdsman_qt_program(sdsman-qt src/main.cpp)
set(SDSMAN_QT_TARGETS sdsman-qt-core sdsman-qt)

option(SDSMAN_QT_TESTS "Build the tests of the Qt client" OFF)
if(SDSMAN_QT_TESTS)
    sdsman_qt_program(sdsman-qt-unittest tests/unittest.cpp)
    sdsman_qt_program(sdsman-qt-uitest tests/uitest.cpp)
    list(APPEND SDSMAN_QT_TARGETS sdsman-qt-unittest sdsman-qt-uitest)
    enable_testing()
    add_test(NAME sdsman-qt-unittest COMMAND sdsman-qt-unittest)
endif()

foreach(target ${SDSMAN_QT_TARGETS})
    set_target_properties(${target} PROPERTIES AUTOMOC ON CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(${target} PRIVATE -Wall -Wextra)
endforeach()

install(TARGETS sdsman-qt RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES sdsman-qt.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/sdsman-qt-256.png DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps RENAME sdsman-qt.png)
