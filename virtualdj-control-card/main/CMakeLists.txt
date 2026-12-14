idf_component_register(
    SRCS "main.c"
         "vdj_protocol.c"
         "vdj_app_state.c"
         "vdj_config.c"
         "vdj_net.c"
         "vdj_ui.c"
    INCLUDE_DIRS "."
    REQUIRES bsp esp_event esp_http_client esp_http_server esp_hw_support esp_netif esp_timer esp_wifi lwip nvs_flash
)

target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/vdj_font_cjk_16.c"
)
