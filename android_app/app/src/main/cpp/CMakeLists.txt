cmake_minimum_required(VERSION 3.22.1)
project(pebble_gl LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(SWIFT_LIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../jniLibs/${ANDROID_ABI}")

add_library(PebbleAndroid SHARED IMPORTED)
set_target_properties(PebbleAndroid PROPERTIES
    IMPORTED_LOCATION "${SWIFT_LIB_DIR}/libPebbleAndroid.so"
)

add_library(pebble_gl SHARED
    pebble_gl.cpp
)

target_link_options(pebble_gl PRIVATE
    "-Wl,-z,max-page-size=16384"
)

target_link_libraries(pebble_gl
    PebbleAndroid
    GLESv3
    EGL
    android
    log
)
