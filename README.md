# lora_scale

Zephyr application for the **Heltec WiFi LoRa 32 V3** (`heltec_wifi_lora32_v3/esp32s3/procpu`): load cell (NAU7802), SSD1306 OLED + button UI, battery sense on ADC1, optional LoRaWAN uplinks, and NVS-backed configuration.

## Prerequisites

- **Zephyr SDK** 1.0 or newer ([sdk-ng releases](https://github.com/zephyrproject-rtos/sdk-ng/releases)). Install and ensure `cmake` / toolchain are on `PATH` as described in the [Zephyr Getting Started Guide](https://docs.zephyrproject.org/latest/develop/getting_started/index.html).
- **Python** 3.10+.
- **Git**.

## Workspace layout

This repository includes a west manifest (`west.yml`) and supports an in-tree
workspace under `build/`.

### Initial setup (from this repo root)

```bash
python3 -m venv .venv
source .venv/bin/activate
pip install -r requirements.txt
west update
pip install -r build/ext/zephyr/scripts/requirements.txt
```

For each new shell session:

```bash
source .venv/bin/activate
export ZEPHYR_BASE="$PWD/build/ext/zephyr"
source build/ext/zephyr/zephyr-env.sh
```

## Build

From the **repo root**:

```bash
west build app
```

Notes:

- With the workspace `.west/config` defaults, the build directory is
  `build/<board>/<app>/` (for example `build/heltec_wifi_lora32_v3/esp32s3/procpu/app/`).
- Incremental rebuilds: `west build app` from the repo root (same as the first build).
- Keep the venv **activated** during `west build`; Zephyr runs the `esptool`
  CLI when producing the ESP32 image, and it comes from `requirements.txt`.


