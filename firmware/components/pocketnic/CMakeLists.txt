idf_component_register(SRCS "src/ask.c" "src/asking.c" "src/battery.c" "src/card.c" "src/clock.c" "src/health.c" "src/listen.c" "src/message.c" "src/netif.c" "src/notice.c" "src/notify.c" "src/owner.c" "src/pace.c" "src/pnic_link.c" "src/pocketnic.c" "src/program.c"
                            "src/radio.c" "src/report.c" "src/request.c" "src/route.c" "src/say.c" "src/sensor.c" "src/sensors.c" "src/share.c" "src/time.c" "src/voice.c" "src/wifi.c" "src/wifi_message.c"
                       INCLUDE_DIRS "src"
                       REQUIRES esp_netif esp_event
                       PRIV_REQUIRES bt lwip nvs_flash esp_timer esp_wifi esp_driver_tsens
                                     # only for the names of their error codes
                                     esp_http_client esp-tls mbedtls)
