# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/lsb_web.c" "src/lsb_web_api.c" "src/lsb_web_auth.c" "src/lsb_web_json.c" "src/lsb_web_qr.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES lsb_lamp lsb_ble lsb_codec lsb_settings lsb_log lsb_net lsb_mqtt lsb_ota lsb_homekit
                  esp_http_server esp_timer esp_system esp_app_format esp_hw_support heap mbedtls lwip json log
                  freertos spi_flash espressif__qrcode)

# The one-file web UI, built from web/src/ and the language data in i18n/
# by tools/build_web.py at build time.
idf_build_get_property(python PYTHON)
set(page_dir "${CMAKE_CURRENT_BINARY_DIR}/page")
set(page "${page_dir}/index.html.gz")
file(GLOB_RECURSE page_sources CONFIGURE_DEPENDS
    "${PROJECT_DIR}/web/src/*" "${PROJECT_DIR}/i18n/ui/*")
add_custom_command(
    OUTPUT "${page}"
    COMMAND ${python} "${PROJECT_DIR}/tools/build_web.py" --out "${page_dir}"
    DEPENDS ${page_sources} "${PROJECT_DIR}/i18n/languages.json" "${PROJECT_DIR}/tools/build_web.py"
            "${PROJECT_DIR}/tools/i18n.py"
    COMMENT "Building the web UI"
    VERBATIM)
add_custom_target(lsb_web_page DEPENDS "${page}")
add_dependencies(${COMPONENT_LIB} lsb_web_page)
target_add_binary_data(${COMPONENT_LIB} "${page}" BINARY DEPENDS lsb_web_page)
