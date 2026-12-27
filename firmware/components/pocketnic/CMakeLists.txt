idf_component_register(SRCS "src/netif.c" "src/owner.c" "src/pace.c" "src/pnic_link.c" "src/pocketnic.c"
                            "src/radio.c" "src/report.c" "src/request.c" "src/route.c"
                       INCLUDE_DIRS "src"
                       REQUIRES esp_netif esp_event
                       PRIV_REQUIRES bt lwip nvs_flash esp_timer
                                     # only for the names of their error codes
                                     esp_http_client esp-tls mbedtls)
