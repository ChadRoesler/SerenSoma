include(${CMAKE_CURRENT_LIST_DIR}/../appendage.cmake)
appendage_kind(SRCS flashlight.cpp REQUIRES esp_driver_ledc esp_driver_gpio esp_timer)
