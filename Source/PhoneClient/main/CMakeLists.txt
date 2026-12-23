idf_component_register(
    SRCS "chalkphone_main.c" "wifi.c" "sip.c" "sip_msg.c" "digest.c" "led.c"
         "usb_audio.c" "buttons.c" "audio.c" "jitter.c" "g711.c" "g722.c" "agc.c" "rate_convert.c"
         "keypad.c" "setup.c" "identity.c" "srtp.c" "spike.c"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_timer esp_rom lwip usb esp_driver_gpio esp_driver_uart esp_app_format esp-tls mbedtls
)

# secrets.h is optional (settings compiled in, for test handsets). Decided here, not with __has_include in the source:
# ccache doesn't see a header appear or vanish, and would hand back the other build's object. A define
# changes the compiler command line, which ccache does hash. Watching the directory re-runs this check
# when the file is added or removed.
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/secrets.h")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CHALKPHONE_HAVE_SECRETS=1)
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}")
