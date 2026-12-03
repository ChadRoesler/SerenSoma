include(${CMAKE_CURRENT_LIST_DIR}/../appendage.cmake)
appendage_kind(SRCS button.cpp REQUIRES esp_driver_gpio esp_timer)
