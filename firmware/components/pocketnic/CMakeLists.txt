idf_component_register(SRCS "src/pnic_link.c" "src/pocketnic.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_netif esp_event
                       PRIV_REQUIRES bt lwip nvs_flash esp_timer)
