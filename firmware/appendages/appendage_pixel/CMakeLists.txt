include(${CMAKE_CURRENT_LIST_DIR}/../appendage.cmake)
appendage_kind(SRCS pixel.cpp REQUIRES espressif__led_strip esp_timer)
