cmake_minimum_required(VERSION 3.20)
project(sdsman-motif VERSION 1.0.0 LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

include(GNUInstallDirs)
find_package(Motif REQUIRED)
find_package(X11 REQUIRED COMPONENTS Xt Xft)
find_package(Fontconfig REQUIRED)
find_package(LibXml2 REQUIRED)
find_package(PNG REQUIRED)
find_package(CURL REQUIRED)      # the one that uses OpenSSL
find_package(OpenSSL REQUIRED)
find_package(Threads REQUIRED)

add_executable(sdsman-motif
    src/main.cpp src/pages.cpp src/parts.cpp src/picture.cpp src/iris.cpp src/sysfont.cpp src/ui.cpp src/chooser.cpp src/util.cpp src/json.cpp src/api.cpp
    src/dialogs_images.cpp src/dialogs_drivers.cpp src/dialogs_clients.cpp src/driverpack.cpp src/migration.cpp)
target_compile_features(sdsman-motif PRIVATE cxx_std_20)
set_target_properties(sdsman-motif PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(sdsman-motif PRIVATE -Wall -Wextra
    $<$<CXX_COMPILER_ID:GNU>:-Wno-maybe-uninitialized>) # false alarms about std::variant in coroutines
target_compile_definitions(sdsman-motif PRIVATE
    SDSMAN_VERSION="${PROJECT_VERSION}"
    SDSMAN_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    SDSMAN_DATA_DIR="${CMAKE_INSTALL_FULL_DATADIR}/sdsman-motif")
target_include_directories(sdsman-motif PRIVATE ${MOTIF_INCLUDE_DIR})
target_link_libraries(sdsman-motif PRIVATE ${MOTIF_LIBRARIES} X11::Xt X11::Xft X11::X11 Fontconfig::Fontconfig
    LibXml2::LibXml2 PNG::PNG CURL::libcurl OpenSSL::SSL OpenSSL::Crypto Threads::Threads ${CMAKE_DL_LIBS})

# The drop pocket of MaXXvue, for the MaXX desktop. The client works without it.
set(MAXX_HOME "$ENV{MAXX_HOME}" CACHE PATH "Where the MaXX desktop is")
if(NOT MAXX_HOME)
    set(MAXX_HOME /opt/MaXX)
endif()
find_library(MAXXVUE_GFX mvue-gfx PATHS "${MAXX_HOME}/lib64" NO_DEFAULT_PATH)
find_library(MAXXVUE_UI mvue-ui PATHS "${MAXX_HOME}/lib64" NO_DEFAULT_PATH)
find_library(MAXXVUE_CORE mvue-core PATHS "${MAXX_HOME}/lib64" NO_DEFAULT_PATH)
if(EXISTS "${MAXX_HOME}/include/Vue/Grafix/UI/Sg/SgDropPocket.h" AND MAXXVUE_GFX AND MAXXVUE_UI AND MAXXVUE_CORE)
    set(maxxvue ON)
else()
    set(maxxvue OFF)
endif()
option(SDSMAN_MAXXVUE "Use the controls of MaXXvue on the MaXX desktop" ${maxxvue})
set(module_dir "${CMAKE_INSTALL_FULL_LIBDIR}/sdsman-motif")
if(SDSMAN_MAXXVUE)
    add_library(sdsman-maxx MODULE maxx/pocket.cpp)
    target_compile_features(sdsman-maxx PRIVATE cxx_std_23)
    target_compile_options(sdsman-maxx PRIVATE "SHELL:-idirafter ${MAXX_HOME}/include") # the Motif headers are the ones of the system
    target_link_libraries(sdsman-maxx PRIVATE ${MAXXVUE_GFX} ${MAXXVUE_UI} ${MAXXVUE_CORE})
    target_link_options(sdsman-maxx PRIVATE -Wl,--allow-shlib-undefined)
    set_target_properties(sdsman-maxx PROPERTIES PREFIX "" INSTALL_RPATH "${MAXX_HOME}/lib64")
    target_compile_definitions(sdsman-motif PRIVATE SDSMAN_MODULE_BUILD="$<TARGET_FILE:sdsman-maxx>")
    install(TARGETS sdsman-maxx LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/sdsman-motif)
else()
    target_compile_definitions(sdsman-motif PRIVATE SDSMAN_MODULE_BUILD="")
endif()
target_compile_definitions(sdsman-motif PRIVATE SDSMAN_MODULE_DIR="${module_dir}")
message(STATUS "MaXXvue controls: ${SDSMAN_MAXXVUE}")

install(TARGETS sdsman-motif RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY language DESTINATION ${CMAKE_INSTALL_DATADIR}/sdsman-motif)
install(FILES sdsman-motif.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
