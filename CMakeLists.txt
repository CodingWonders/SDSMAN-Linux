cmake_minimum_required(VERSION 3.20)
project(SDSMAN-Linux LANGUAGES CXX)

# Each client can also be configured on its own, from its folder.
foreach(client GTK QT MOTIF)
    string(TOLOWER ${client} folder)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/clients/${folder}/CMakeLists.txt")
        option(SDSMAN_BUILD_${client} "Build the ${client} client" ON)
        if(SDSMAN_BUILD_${client})
            add_subdirectory(clients/${folder})
        endif()
    endif()
endforeach()
