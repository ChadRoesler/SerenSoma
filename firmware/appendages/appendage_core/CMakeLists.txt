# The appendage registry's shared half: the Kind/Instance interface, events, night ceilings, the
# I2C bus handle. Always in the build; the kinds are firmware/appendages/<kind>/, chosen by
# SOMA_APPENDAGES in the root CMakeLists.txt.
idf_component_register(SRCS appendage_core.cpp
                       INCLUDE_DIRS include
                       REQUIRES esp_driver_i2c
                       PRIV_REQUIRES espressif__cjson esp_timer log)
