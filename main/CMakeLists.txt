idf_component_register(SRCS "main.cpp" "display.cpp" "services.cpp" "internet.cpp" "native_apps.cpp" "apps/stopwatch.cpp" "apps/calculator.cpp"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_app_format app_update driver esp_driver_gpio esp_driver_i2c esp_driver_uart esp_event esp_http_client esp_netif esp_timer esp_wifi json mbedtls nvs_flash)
if(QUBIT_STOPWATCH)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE QUBIT_STOPWATCH=1)
endif()
