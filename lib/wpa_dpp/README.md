`libwpa_supplicant.a` of ESP-IDF 6.1.1 for the ESP32-S3, built by `tools/build_wpa_dpp.sh` with the settings of the Arduino framework plus
Wi-Fi Easy Connect (`CONFIG_ESP_WIFI_DPP_SUPPORT`). `tools/wpa_dpp.py` puts it before the framework's own copy, which has that turned off.
It is wpa_supplicant by Jouni Malinen and contributors (BSD, see COPYING) with Espressif's parts (Apache License 2.0).
