# Desk Knob companion app (Android)

Kotlin + Jetpack Compose. A relay between the phone and the knob over Bluetooth LE; it has no camera of its own.
The knob takes photos by sending a Bluetooth HID volume-up key to the phone's own camera app. Protocol: `docs/ble-protocol.md`.

## Build

You need the Android SDK (platform 35, build-tools 35) and a JDK 21 (not newer).

    cd android
    echo "sdk.dir=$HOME/Android/Sdk" > local.properties
    JAVA_HOME=$HOME/Android/jdk/jdk-21.0.13.1+2 ./gradlew assembleDebug

The APK is `app/build/outputs/apk/debug/app-debug.apk`. Install with `adb install -r app/build/outputs/apk/debug/app-debug.apk`.

## Pair

1. Turn on pairing mode on the knob.
2. Open the app and tap "Add the knob" (grant Bluetooth first). Compare the six digits in the system dialog with the knob and confirm.
3. Work through the permission list on the Home screen: Bluetooth, Photos, Notifications, Notification access, Display over other apps, Usage access, Unrestricted battery.

"Forget the knob" stops the service and clears the app's memory; also remove "Desk Knob" in the phone's Bluetooth settings.

## What it does

A foreground service (notification "Connected to Desk Knob") keeps the link up with the app closed, reconnects by itself, and starts at boot
when a knob is paired.

- Sends `HELLO <phone model>` after every connection.
- Photos: a new photo from any camera app is sent as `PHOTO <n>` + a 360x360 centre-cropped JPEG (under 60000 bytes, rotation applied).
- `CAMOPEN` (shutter pressed): replies `CAMREADY` if the camera app is already in the foreground (needs "Usage access"), else launches it and replies `CAMLAUNCHED` (needs "Display over other apps"; without it an "Open camera" notification is shown to tap). The photo review on the knob is a preview only; nothing is deleted on the phone.
- Notifications: each new phone notification goes to the knob as an `N` line (needs notification access), preceded by an `NI` line with the app's small icon as a 32x32 alpha mask and RGB565 colour (omitted when the icon is unusable).
- Wi-Fi and Bluetooth of the knob: while connected, the app shows them and can turn Wi-Fi on or off, look for, join and forget networks,
  start pairing mode and forget paired devices. On a phone with Wi-Fi Easy Connect, Share
  sends one of the phone's networks to the knob, and the app never sees the password. Other phones can fill in the name of the Wi-Fi they are on
  (needs location, asked for then), or take a saved network with its password from a screenshot of the QR code that the phone's Wi-Fi settings show under Share. They are kept on the knob (`docs/settings.md`).
- Now playing: `M` and `J` lines from the active media session, and `MEDIA play|next|previous` and `SEEK <s>` from the knob control it.

Not tested against real hardware yet.
