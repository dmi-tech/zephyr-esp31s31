# OTA contract, state and crypto wrappers private to this board repository.
# The caller supplies the pinned MCUboot crypto backend and its include paths.
include_guard(GLOBAL)

function(otafleet_ota_core target)
    set(OTAFLEET_OTA_CORE_DIR "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    target_include_directories(${target} PRIVATE "${OTAFLEET_OTA_CORE_DIR}/include")
    target_sources(${target} PRIVATE
        "${OTAFLEET_OTA_CORE_DIR}/src/ota_contract.c"
        "${OTAFLEET_OTA_CORE_DIR}/src/ota_durable_state.c"
        "${OTAFLEET_OTA_CORE_DIR}/src/ota_ed25519.c")
endfunction()

# Provisioning needs only the persisted-state format, not transport or crypto.
function(otafleet_ota_state target)
    set(OTAFLEET_OTA_CORE_DIR "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    target_include_directories(${target} PRIVATE "${OTAFLEET_OTA_CORE_DIR}/include")
    target_sources(${target} PRIVATE "${OTAFLEET_OTA_CORE_DIR}/src/ota_durable_state.c")
endfunction()
