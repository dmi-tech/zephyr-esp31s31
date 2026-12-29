zephyr_linker_sources(SECTIONS ${CMAKE_CURRENT_SOURCE_DIR}/linker/http_sections.ld)
zephyr_linker_section(
    NAME http_resource_desc_sht41_http_service
    KVMA RAM_REGION
    GROUP RODATA_REGION
)

set(OTAFLEET_WEB_DIST_DIR ${OTAFLEET_TELEMETRY_ROOT_DIR}/apps/web_browser/dist)
set(OTAFLEET_WEB_GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${OTAFLEET_WEB_GENERATED_DIR})

set(OTAFLEET_WEB_REQUIRED_FILES
    ${OTAFLEET_WEB_DIST_DIR}/index.html
    ${OTAFLEET_WEB_DIST_DIR}/assets/app.js
    ${OTAFLEET_WEB_DIST_DIR}/assets/app.css
)

foreach(OTAFLEET_WEB_FILE IN LISTS OTAFLEET_WEB_REQUIRED_FILES)
    if(NOT EXISTS ${OTAFLEET_WEB_FILE})
        message(FATAL_ERROR
            "Missing web asset: ${OTAFLEET_WEB_FILE}. Run scripts/build_web.sh or use a target build wrapper.")
    endif()
endforeach()

generate_inc_file_for_target(app
    ${OTAFLEET_WEB_DIST_DIR}/index.html
    ${OTAFLEET_WEB_GENERATED_DIR}/web_index_html_gz.inc
    --gzip)
generate_inc_file_for_target(app
    ${OTAFLEET_WEB_DIST_DIR}/assets/app.js
    ${OTAFLEET_WEB_GENERATED_DIR}/web_app_js_gz.inc
    --gzip)
generate_inc_file_for_target(app
    ${OTAFLEET_WEB_DIST_DIR}/assets/app.css
    ${OTAFLEET_WEB_GENERATED_DIR}/web_app_css_gz.inc
    --gzip)
target_include_directories(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${OTAFLEET_WEB_GENERATED_DIR}
)
target_sources(app PRIVATE src/http/web_app.c)

target_sources(app PRIVATE src/dashboard/dashboard_policy.c)
