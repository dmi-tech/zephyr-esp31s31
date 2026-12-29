# Zephyr transport/wire integration. DNS resolution and TLS ownership are
# explicit sibling modules; applications depend on this facade only.
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/../dns/module.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../tls/module.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../provisioning/module.cmake")

function(otafleet_ota_transport target)
    target_include_directories(${target} PRIVATE
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../core/include")
    otafleet_ota_dns(${target})
    otafleet_ota_provisioning_api(${target})
    target_sources(${target} PRIVATE
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/ota_transport.c"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/ota_json_member.c"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/ota_wire.c")
    if(CONFIG_OTAFLEET_OTA_PUBLIC_RELAY)
        otafleet_ota_tls(${target})
        target_sources(${target} PRIVATE
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/ota_wss_upgrade.c"
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/ota_wss_open.c"
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/ota_wss_bio.c"
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/ota_wss_session.c"
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/ota_wss_io.c"
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/ota_wss_http.c")
    endif()
endfunction()
