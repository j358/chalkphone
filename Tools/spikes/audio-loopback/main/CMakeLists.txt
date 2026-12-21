idf_component_register(SRCS "audio_loopback.c" "rate_convert.c"
                       INCLUDE_DIRS "."
                       REQUIRES usb esp_timer)
