cmake_minimum_required(VERSION 3.24)
project(happy_tests CXX C)

# Enforce modern C++26
set(CMAKE_CXX_STANDARD 26)
set(CMAKE_C_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG        v1.17.0
)

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(googletest)

FetchContent_Declare(
  ArduinoJson
  GIT_REPOSITORY https://github.com/bblanchon/ArduinoJson.git
  GIT_TAG        v7.3.0
)

FetchContent_MakeAvailable(ArduinoJson)

enable_testing()

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../espbase/emulated espbase_emulated)

set(STACK_JSON_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../../../managed_components/stack_json/src")

add_executable(happy_tests
    mocks/mock_httpd.cpp
    mocks/mock_mqtt.cpp
    entities/sensor_test.cpp
    entities/entities_test.cpp
    sensors/dht_sensor_test.cpp
    transports/http_dashboard_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/happy/device.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/happy/entity.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/happy/transports/http_dashboard.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/happy/transports/mqtt_device.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/happy/entities/alarm.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/happy/entities/button.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/happy/entities/day_mask.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/happy/entities/lazy_sensor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/happy/entities/light.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/happy/entities/select.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/happy/entities/sensor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/happy/entities/status.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/happy/entities/switch.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/happy/entities/text.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/happy/entities/time.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/happy/sensors/dht_sensor.cpp
    ${STACK_JSON_SRC}/stack_json/document.cpp
    ${STACK_JSON_SRC}/stack_json/buffer.cpp
    ${STACK_JSON_SRC}/stack_json/chunked_buffer.cpp
    ${STACK_JSON_SRC}/stack_json/parser.cpp
    ${STACK_JSON_SRC}/stack_json/printer.cpp
    ${STACK_JSON_SRC}/stack_json/pretty_buffer.cpp
)

target_compile_definitions(happy_tests PRIVATE
    HAPPY_HTTP_DASHBOARD_NO_EMBED
    HAPPY_DHT_MOCK
)

target_include_directories(happy_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
    ${CMAKE_CURRENT_SOURCE_DIR}/../emulated/esp-idf/include
    ${STACK_JSON_SRC}
)

target_link_libraries(happy_tests PRIVATE
    espbase_emulated
    gtest_main
    ArduinoJson
)

include(GoogleTest)
gtest_discover_tests(happy_tests)

