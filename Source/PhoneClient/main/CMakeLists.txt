idf_component_register(
    SRCS "chalkphone_main.c" "wifi.c" "sip.c" "sip_msg.c" "digest.c" "led.c"
         "usb_audio.c" "buttons.c" "audio.c" "jitter.c" "g711.c" "g722.c" "agc.c" "rate_convert.c"
         "keypad.c" "setup.c"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_timer esp_rom lwip usb esp_driver_gpio esp_driver_uart esp_app_format
)
