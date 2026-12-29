# Pure parser and replay/time-window policy; no networking or reset side effects.
function(otafleet_ota_recovery_policy target)
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include")
    target_sources(${target} PRIVATE
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/ota_recovery_policy.c")
endfunction()
