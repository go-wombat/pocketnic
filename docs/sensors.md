# Sensors

The app can show what your device measures. One line:

```c
pocketnic_set_sensor("Temperature", 23.4, "°C");
```

The value appears on the device's page. Call it again with the same name to change it:

```c
pocketnic_set_sensor("Temperature", 23.6, "°C");
pocketnic_set_sensor("Humidity", 48, "%");
pocketnic_set_sensor("Soil", 31, "%");
```

- Name and unit are up to you. The unit may be empty.
- Give temperatures in `°C`. The app shows °F to people who use that.
- Call it as often as you like, for example after every measurement. PocketNIC sends only changes, at most once a minute, to save battery.
- While the phone is away, only the newest value is kept. The app then shows the last one it has seen.
- At most 8 sensors, names up to 31 bytes, units up to 11.
- To tell the user when something is too warm or too dry, use a [notification](notifications.md).
