include_guard(GLOBAL)

function(otafleet_ota_provisioning_api target)
    target_include_directories(${target} PRIVATE
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include")
endfunction()

function(otafleet_ota_provisioning_runtime target)
    otafleet_ota_provisioning_api(${target})
    target_sources(${target} PRIVATE
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/ota_provisioning.c")
endfunction()
