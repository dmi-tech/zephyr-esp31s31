# One watchdog handoff implementation for runtime and factory provisioning.
# Hardware selection remains devicetree's watchdog0 alias.
function(otafleet_ota_watchdog target)
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include")
    target_sources(${target} PRIVATE
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/ota_watchdog_policy.c"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/zephyr/ota_watchdog.c")
endfunction()
