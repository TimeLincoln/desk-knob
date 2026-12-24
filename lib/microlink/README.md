microlink 2.3.0 (https://github.com/CamM2325/microlink), a Tailscale client for the ESP32. MIT licence, see LICENSE; the WireGuard part in `wg`
is BSD-3-Clause (its files say so).

Changed for the knob, which has little fast memory to spare: the tasks' stacks, the queues and the buffers are in the PSRAM (about 6 KB of fast
memory in use instead of 95 KB). `include/ml_config.h` holds the options that ESP-IDF's menu would set. Because of the stacks, `src/nvs_far.cpp`
in the knob's own code does the library's reads and writes of the settings store.
