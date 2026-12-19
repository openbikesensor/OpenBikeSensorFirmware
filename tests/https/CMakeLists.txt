cmake_minimum_required(VERSION 3.22)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
project(obs_https_test)

if(NOT IDF_TARGET STREQUAL "esp32")
    message(FATAL_ERROR "Build this test app with idf.py set-target esp32")
endif()

if(NOT "$ENV{IDF_VERSION}" VERSION_EQUAL "6.0.1")
    message(FATAL_ERROR "This test app requires ESP-IDF v6.0.1")
endif()
