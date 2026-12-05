idf_component_register(
    SRCS
        "main.c"
        "frame_codec.c"
        "adpcm.c"
        "serial_link.c"
        "wifi_ap.c"
        "audio_out.c"
        "moose_id.c"
        "status_led.c"
    INCLUDE_DIRS "."
    REQUIRES driver esp_wifi esp_netif esp_event esp_timer nvs_flash
)
