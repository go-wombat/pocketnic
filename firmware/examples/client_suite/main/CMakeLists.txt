idf_component_register(SRCS "main.c" "realtime.c" "wifi.c"
                       PRIV_REQUIRES pocketnic nvs_flash esp_timer esp_http_client esp_wifi esp-tls lwip esp_driver_gpio esp_driver_usb_serial_jtag esp_pm)
