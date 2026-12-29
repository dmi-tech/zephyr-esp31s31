# Board-local OTA status integration.
include_guard(GLOBAL)

function(otafleet_ota_integration target)
    target_include_directories(${target} PRIVATE
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include")
    target_sources(${target} PRIVATE
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/otafleet_network_time.c"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/ota_status_led.c")
endfunction()
