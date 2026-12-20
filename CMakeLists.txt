set(HAPPY_SRCS
    "src/happy/device.cpp"
    "src/happy/entity.cpp"
    "src/happy/entities/alarm.cpp"
    "src/happy/entities/button.cpp"
    "src/happy/entities/day_mask.cpp"
    "src/happy/entities/lazy_sensor.cpp"
    "src/happy/entities/light.cpp"
    "src/happy/entities/ota.cpp"
    "src/happy/entities/select.cpp"
    "src/happy/entities/sensor.cpp"
    "src/happy/entities/status.cpp"
    "src/happy/entities/switch.cpp"
    "src/happy/entities/system_diagnostics.cpp"
    "src/happy/entities/text.cpp"
    "src/happy/entities/time.cpp"
    "src/happy/sensors/dht_sensor.cpp"
    "src/happy/transports/http_dashboard.cpp"
    "src/happy/transports/mqtt_device.cpp"
)

set(HAPPY_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/happy_generated")
set(HAPPY_DASHBOARD_GZ_OUT "${HAPPY_GEN_DIR}/dashboard.html.gz")
file(MAKE_DIRECTORY "${HAPPY_GEN_DIR}")

set(HAPPY_OPTIONAL_REQUIRES "")
if("dht" IN_LIST BUILD_COMPONENTS)
    list(APPEND HAPPY_OPTIONAL_REQUIRES dht)
endif()

idf_component_register(
    SRCS ${HAPPY_SRCS}
    INCLUDE_DIRS "src"
    REQUIRES
        app_update
        bootloader_support
        esp_app_format
        esp_common
        esp_driver_gpio
        esp_driver_tsens
        esp_http_client
        esp_http_server
        esp_https_ota
        esp_netif
        esp_system
        esp_timer
        esp_wifi
        espbase
        freertos
        log
        mqtt
        stack_json
        vfs
        ${HAPPY_OPTIONAL_REQUIRES}
    EMBED_FILES "${HAPPY_DASHBOARD_GZ_OUT}"
)

# Build the TypeScript WebComponents SPA into ${CMAKE_CURRENT_BINARY_DIR} via esbuild
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    find_program(HAPPY_NODE_EXE NAMES node)
    if(NOT HAPPY_NODE_EXE)
        message(FATAL_ERROR "Node.js is required to build the HAPPY web dashboard SPA.")
    endif()
    if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/web/node_modules/esbuild")
        message(FATAL_ERROR
            "HAPPY web dashboard dependencies are not installed.\n"
            "Run: npm --prefix \"${CMAKE_CURRENT_LIST_DIR}/web\" install"
        )
    endif()

    file(GLOB_RECURSE HAPPY_WEB_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_LIST_DIR}/web/src/*"
        "${CMAKE_CURRENT_LIST_DIR}/web/build.mjs"
    )

    add_custom_command(
        OUTPUT "${HAPPY_DASHBOARD_GZ_OUT}"
        COMMAND "${HAPPY_NODE_EXE}" "${CMAKE_CURRENT_LIST_DIR}/web/build.mjs" "${HAPPY_DASHBOARD_GZ_OUT}"
        DEPENDS ${HAPPY_WEB_SOURCES}
        WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/web"
        COMMENT "Bundling and gzipping HAPPY dashboard SPA..."
        VERBATIM
    )

    add_custom_target(generate_happy_dashboard DEPENDS "${HAPPY_DASHBOARD_GZ_OUT}")
    add_dependencies(${COMPONENT_LIB} generate_happy_dashboard)
endif()
