# Notifications

Your device can show a notification on the phone. One line:

```c
pocketnic_notify("Time to water the plant");
```

The user sees it with the name of your device, also while the phone is locked. No server and no account are needed: the text goes to the phone over Bluetooth.

- The text is UTF-8, at most 160 bytes. Longer ones are cut.
- While the phone is away, the newest 4 wait on the device and arrive when it is back. If one is late, the app says how old it is. They are lost if the device restarts.
- iOS asks the user for permission. Each device also has its own switch in the app.
- The app shows at most 5 per minute and 30 per hour from one device and drops the rest.
- A muted phone stays quiet.

Do not rely on it for anything dangerous: the phone may be away, muted or switched off.
