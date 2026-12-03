# The following five lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.16)

# Keep compiler and linker arguments below Windows command-line limits.
if(CMAKE_GENERATOR MATCHES "^Ninja")
    set(CMAKE_NINJA_FORCE_RESPONSE_FILE TRUE CACHE INTERNAL "Use Ninja response files")
endif()

# The release workflow passes the tag's version (fw-v0.1.1 builds 0.1.1). Your own
# builds are 0.0.0-dev. This used to be 99.6.2, higher than anything upstream ships,
# because the check-in went to Xiaozhi's cloud and it installs any newer version it is
# offered. The check-in is seren-soma now (CONFIG_OTA_URL is blank by default), and
# seren-soma only offers firmware when asked to, so the real number can be used.
if(DEFINED ENV{SOMA_FW_VERSION} AND NOT "$ENV{SOMA_FW_VERSION}" STREQUAL "")
    set(PROJECT_VER "$ENV{SOMA_FW_VERSION}")
else()
    set(PROJECT_VER "0.0.0-dev")
endif()
add_definitions(-DFIRMWARE_VERSION=\"${PROJECT_VER}\")

# Add this line to disable the specific warning
add_compile_options(-Wno-missing-field-initializers)

# Auto-load a local sdkconfig overlay (git-ignored) when present. Lets
# self-hosted / custom deployments pin CONFIG_STACKCHAN_SERVER_URL,
# CONFIG_OTA_URL, etc. without touching committed defaults.
# Manual equivalent: SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.local" idf.py build
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig.defaults.local")
    set(SDKCONFIG_DEFAULTS
        "${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig.defaults;${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig.defaults.local"
        CACHE STRING "ESP-IDF sdkconfig default files (auto-extended with local overlay)" FORCE)
    message(STATUS "StackChan: detected sdkconfig.defaults.local, applying overlay")
endif()

# Tailnet (microlink) is opt-in and costs nothing when CONFIG_STACKCHAN_TAILNET
# is off. EXTRA_COMPONENT_DIRS must come BEFORE project.cmake for the components
# to be discoverable at all; the EXCLUDE_COMPONENTS gate must come AFTER
# project() so sdkconfig has been read.
#
# Only the top-level components/ dir is registered. microlink vendors a second,
# byte-identical copy of wireguard_lwip under components/microlink/components/,
# and adding both would fail on a duplicate component name. This matches
# microlink's own examples/basic_connect/CMakeLists.txt.
#
# Fetch it first:  python3 ./fetch_repos.py
set(MICROLINK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third-party/microlink/components")
# IDF 6 resolves a registered component's requirements even if it is excluded later,
# and microlink still asks for the removed 'json' component. So it is only registered
# when something actually turns the tailnet on; sdkconfig isn't parsed yet, so read it.
set(TAILNET_REQUESTED FALSE)
foreach(cfg "sdkconfig" "sdkconfig.defaults.local")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${cfg}")
        file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/${cfg}" tailnet_on REGEX "^CONFIG_STACKCHAN_TAILNET=y")
        if(tailnet_on)
            set(TAILNET_REQUESTED TRUE)
        endif()
    endif()
endforeach()
if(TAILNET_REQUESTED AND EXISTS "${MICROLINK_DIR}")
    list(APPEND EXTRA_COMPONENT_DIRS "${MICROLINK_DIR}")
endif()

# Appendages (docs/appendages.md, "Built in"): each kind is a component of its own under
# appendages/appendage_<kind>/, with its own version, and a build carries only the kinds it is asked for
# (Chad, 2 Dec 2026: "The Firmware would be recompiled with the selected appendage list on the
# fly"). SOMA_APPENDAGES is the list, from the environment or -D, comma or semicolon separated:
#   SOMA_APPENDAGES=flashlight,fan,button,pixel idf.py build
# Unset is every kind there is; "none" is none. Where each one is plugged stays the robot's saved
# list; a saved line of a kind this build doesn't carry is refused at boot, by name.
set(APPENDAGE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/appendages")
if(DEFINED ENV{SOMA_APPENDAGES} AND NOT DEFINED SOMA_APPENDAGES)
    set(SOMA_APPENDAGES "$ENV{SOMA_APPENDAGES}")
endif()
# appendages/appendage_<kind>/ is one kind; the prefix keeps "button" or "fan" from meeting a component
# of the same name elsewhere in the build.
file(GLOB appendage_dirs LIST_DIRECTORIES true RELATIVE "${APPENDAGE_ROOT}" "${APPENDAGE_ROOT}/appendage_*")
set(APPENDAGE_KNOWN "")
foreach(d ${appendage_dirs})
    if(NOT d STREQUAL "appendage_core" AND EXISTS "${APPENDAGE_ROOT}/${d}/idf_component.yml")
        string(REGEX REPLACE "^appendage_" "" k "${d}")
        list(APPEND APPENDAGE_KNOWN "${k}")
    endif()
endforeach()
list(SORT APPENDAGE_KNOWN)
if(NOT DEFINED SOMA_APPENDAGES)
    set(APPENDAGE_KINDS ${APPENDAGE_KNOWN})
elseif(SOMA_APPENDAGES STREQUAL "none" OR SOMA_APPENDAGES STREQUAL "")
    set(APPENDAGE_KINDS "")
else()
    string(REPLACE "," ";" APPENDAGE_KINDS "${SOMA_APPENDAGES}")
    list(TRANSFORM APPENDAGE_KINDS STRIP)
    list(REMOVE_DUPLICATES APPENDAGE_KINDS)
    list(SORT APPENDAGE_KINDS)
    foreach(k ${APPENDAGE_KINDS})
        if(NOT k IN_LIST APPENDAGE_KNOWN)
            message(FATAL_ERROR "SOMA_APPENDAGES asks for \"${k}\"; this tree has: ${APPENDAGE_KNOWN}")
        endif()
    endforeach()
endif()
list(APPEND EXTRA_COMPONENT_DIRS "${APPENDAGE_ROOT}/appendage_core")
foreach(k ${APPENDAGE_KINDS})
    list(APPEND EXTRA_COMPONENT_DIRS "${APPENDAGE_ROOT}/appendage_${k}")
endforeach()
string(REPLACE ";" "," appendage_words "${APPENDAGE_KINDS}")
message(STATUS "Soma appendages in this build: ${appendage_words}")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# Before project(): main's requirements are worked out in a pass of their own, and it reads this there.
# IDF builds only the components something requires, so main requires each chosen kind by name.
idf_build_set_property(SOMA_APPENDAGE_KINDS "${APPENDAGE_KINDS}")
project(stack-chan)

if(NOT CONFIG_STACKCHAN_TAILNET)
    # Keep the default build byte-identical to a tree without microlink.
    idf_build_set_property(EXCLUDE_COMPONENTS "microlink;wireguard_lwip" APPEND)
    message(STATUS "StackChan: tailnet disabled, microlink excluded from the build")
else()
    if(NOT EXISTS "${MICROLINK_DIR}")
        message(FATAL_ERROR
            "CONFIG_STACKCHAN_TAILNET is enabled but third-party/microlink is missing. "
            "Run: python3 ./fetch_repos.py")
    endif()
    message(STATUS "StackChan: tailnet ENABLED (microlink)")
endif()
