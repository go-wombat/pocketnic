#pragma once
void ws_test(const char *url, unsigned count, unsigned size, unsigned hold_s);
void mqtt_test(const char *url, unsigned count, unsigned size, unsigned hold_s);
void mqtt_listen(const char *url, unsigned keepalive_s);  // 0: no keep-alive at all
