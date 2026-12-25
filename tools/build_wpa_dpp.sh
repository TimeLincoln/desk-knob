#!/bin/bash
# Makes lib/wpa_dpp/libwpa_supplicant.a: the framework's own Wi-Fi security library, with the same settings plus Easy Connect (DPP), which
# is off in the ready-made one. Needed again only when the platform version in platformio.ini changes. Downloads about 5 GB into .idf.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=$PWD/lib/wpa_dpp/libwpa_supplicant.a
FRAME=~/.platformio/packages/framework-arduinoespressif32-esp32s3-libs
VERSION=$(sed -n 's/^CONFIG_IDF_INIT_VERSION="\(.*\)"/v\1/p' $FRAME/sdkconfig)
mkdir -p .idf/dpp/main
cd .idf
[ -d esp-idf ] || git clone -q --depth 1 -b "$VERSION" https://github.com/espressif/esp-idf.git
export IDF_TOOLS_PATH=$PWD/tools
esp-idf/install.sh esp32s3
. esp-idf/export.sh
cd dpp
cat > CMakeLists.txt <<'END'
cmake_minimum_required(VERSION 3.22)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
set(COMPONENTS main)
project(dpp)
END
echo 'idf_component_register(SRCS "main.c" REQUIRES esp_wifi wpa_supplicant nvs_flash)' > main/CMakeLists.txt
echo 'void app_main(void) {}' > main/main.c
# without the entries for the setting, its old names and the "# default:" marks before them: those would turn it off again
python3 - "$FRAME/sdkconfig" <<'END'
import re, sys
s = re.sub(r"(# default:\n)?# CONFIG_(WPA|WIFI_RMT|ESP_WIFI)_DPP_SUPPORT is not set\n", "", open(sys.argv[1]).read())
open("sdkconfig", "w").write(s + "\nCONFIG_ESP_WIFI_DPP_SUPPORT=y\n")
END
idf.py -B build reconfigure
grep -q '^CONFIG_ESP_WIFI_DPP_SUPPORT=y' sdkconfig
ninja -C build esp-idf/wpa_supplicant/libwpa_supplicant.a
xtensa-esp32s3-elf-strip -g -o "$OUT" build/esp-idf/wpa_supplicant/libwpa_supplicant.a
echo "Made $OUT from ESP-IDF $VERSION"
