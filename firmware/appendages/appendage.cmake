# Shared by every kind's CMakeLists.txt: register the component, linked whole so its APPENDAGE_KIND
# registration survives the linker, with APPENDAGE_VERSION read from its own idf_component.yml.
#
#   include(${CMAKE_CURRENT_LIST_DIR}/../appendage.cmake)
#   appendage_kind(SRCS flashlight.cpp REQUIRES esp_driver_ledc esp_driver_gpio)
# A macro, not a function: IDF reads a component's requirements in a pass of its own, and the register
# call has to run in the component's own scope for that pass to see it.
macro(appendage_kind)
    cmake_parse_arguments(AK "" "" "SRCS;REQUIRES" ${ARGV})
    set(manifest "${CMAKE_CURRENT_LIST_DIR}/idf_component.yml")
    file(STRINGS "${manifest}" ver_line REGEX "^version:")
    string(REGEX REPLACE "^version:" "" ver "${ver_line}")
    string(REPLACE "\"" "" ver "${ver}")
    string(STRIP "${ver}" ver)
    if(NOT ver)
        message(FATAL_ERROR "${manifest} has no version: line")
    endif()
    idf_component_register(SRCS ${AK_SRCS}
                           WHOLE_ARCHIVE
                           PRIV_REQUIRES appendage_core espressif__cjson ${AK_REQUIRES})
    target_compile_definitions(${COMPONENT_LIB} PRIVATE APPENDAGE_VERSION="${ver}")
endmacro()
