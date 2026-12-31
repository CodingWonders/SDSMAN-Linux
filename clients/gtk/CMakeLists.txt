# SDS Manager for GNOME. Configures on its own or through add_subdirectory().
cmake_minimum_required(VERSION 3.20)
project(sdsman-gtk VERSION 1.0.0 LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

include(GNUInstallDirs)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDSMAN_GTK REQUIRED IMPORTED_TARGET
    gtk4>=4.18 libadwaita-1>=1.7 libsoup-3.0>=3.4 json-glib-1.0 libsecret-1 krb5-gssapi)
find_program(SDSMAN_GRESOURCES glib-compile-resources REQUIRED)

set(app_id net.codingwonders.SdsManager)

# The language files and the icon are part of the program.
file(GLOB resource_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/language/*.ini" "${CMAKE_CURRENT_SOURCE_DIR}/data/*.css"
    "${CMAKE_CURRENT_SOURCE_DIR}/data/icons/*.png")
set(resource_c "${CMAKE_CURRENT_BINARY_DIR}/sdsman-gtk-resources.cpp")
add_custom_command(
    OUTPUT "${resource_c}"
    COMMAND "${SDSMAN_GRESOURCES}" --generate-source "--sourcedir=${CMAKE_CURRENT_SOURCE_DIR}" "--target=${resource_c}"
        "${CMAKE_CURRENT_SOURCE_DIR}/data/sdsman.gresource.xml"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/data/sdsman.gresource.xml" ${resource_files}
    VERBATIM)

file(GLOB sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp")
# Everything but main.cpp is a library, so that the test can use it as well.
list(FILTER sources EXCLUDE REGEX "/main\\.cpp$")
add_library(sdsman-gtk-core OBJECT ${sources} "${resource_c}")
target_include_directories(sdsman-gtk-core PUBLIC src)
add_executable(sdsman-gtk src/main.cpp)
target_link_libraries(sdsman-gtk PRIVATE sdsman-gtk-core)
set(targets sdsman-gtk-core sdsman-gtk)

# Drives the window against a mock server: see tests/run.sh.
option(SDSMAN_GTK_TESTS "Build the tests of the GTK client" OFF)
if(SDSMAN_GTK_TESTS)
    add_executable(sdsman-gtk-uitest tests/uitest.cpp)
    target_link_libraries(sdsman-gtk-uitest PRIVATE sdsman-gtk-core)
    list(APPEND targets sdsman-gtk-uitest)
endif()

target_link_libraries(sdsman-gtk-core PUBLIC PkgConfig::SDSMAN_GTK)
target_compile_definitions(sdsman-gtk-core PUBLIC SDS_VERSION="${PROJECT_VERSION}" G_LOG_DOMAIN="sdsman")
foreach(target ${targets})
    target_compile_options(${target} PRIVATE -Wall -Wextra)
    set_target_properties(${target} PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
endforeach()
# The generated file is not ours to clean of warnings.
set_source_files_properties("${resource_c}" PROPERTIES COMPILE_OPTIONS -w)

install(TARGETS sdsman-gtk RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES data/${app_id}.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/${app_id}.metainfo.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
install(FILES data/icons/${app_id}.png DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps)
