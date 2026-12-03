include(${CMAKE_CURRENT_LIST_DIR}/../appendage.cmake)
appendage_kind(SRCS fan.cpp REQUIRES esp_driver_i2c esp_timer)
