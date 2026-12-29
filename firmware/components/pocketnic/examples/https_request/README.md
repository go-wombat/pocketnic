# HTTPS request through the phone

Opens a web page through a paired iPhone every 10 seconds. The PocketNIC app does the pairing. Hold **BOOT** for 5 seconds to forget the phone and pair again.

```bash
idf.py set-target esp32s3   # or esp32c5, esp32c6, esp32p4
idf.py flash monitor
```

The ESP32-P4 needs an ESP32-C6 on the same board, see [ESP32-P4](https://github.com/go-wombat/pocketnic/blob/main/docs/driver.md#esp32-p4).
