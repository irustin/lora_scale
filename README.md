# lora_scale

Zephyr firmware for a small, battery-friendly LoRaWAN scale built on the Heltec WiFi LoRa 32 V3. It samples a 4-wire strain-gauge load cell through a NAU7802 24-bit ADC, shows live readings and status on the board's OLED, and uplinks calibrated mass plus battery voltage to a LoRaWAN network server (tested against ChirpStack on US915).

## Hardware

- **Heltec WiFi LoRa 32 V3** — ESP32-S3 + SX1262 LoRa radio, with the on-board SSD1306 OLED and user button used for the UI. Target: `heltec_wifi_lora32_v3/esp32s3/procpu`.
- **NAU7802** — 24-bit bridge ADC over I2C, reads the load cell.
- **Load cell** — any 4-wire strain-gauge bridge; developed against a single-point 10 kg beam.
- **Battery (optional)** — single-cell LiPo on the board's JST; pack voltage is monitored on ADC1 and reported in shell + uplinks.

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

## Flash and connect

```bash
west flash --build-dir build/app        # close any serial monitor first
```

Then open the console at 115200 baud (close `west flash` first because it holds
the port during reset):

```bash
python -m serial.tools.miniterm /dev/cu.usbserial-0001 115200 --raw
# or:  screen /dev/cu.usbserial-0001 115200
```

You should land at a `scale> ` prompt. Press `Tab` to see the available command
groups. Core commands:

| Command            | Purpose                                                     |
| ------------------ | ----------------------------------------------------------- |
| `scale status`     | Latest sample, calibration, battery, LoRaWAN join/uplinks.  |
| `cal show`         | Show load-cell calibration (offset + slope).                |
| `cal clear`        | Wipe calibration (triggers full recalibration via button).  |
| `node_id get/set`  | Read/write the device node id stored in NVS.                |
| `batt`             | Read battery voltage (mV).                                  |
| `lw show`          | Show LoRaWAN OTAA credentials, subband, DevNonce.           |
| `lw dev_eui <hex>` | Persist DevEUI (16 hex chars).                              |
| `lw join_eui <hex>`| Persist JoinEUI/AppEUI (16 hex chars).                      |
| `lw app_key <hex>` | Persist AppKey (32 hex chars; used for both NwkKey/AppKey). |
| `lw subband <N>`   | US915 sub-band 1..8 (0 = all channels). Takes effect after reboot. |
| `lw nonce reset`   | Reset persisted DevNonce to 0 (next join uses 1).           |
| `kernel reboot cold` | Cold-restart the node from the shell.                     |

## ChirpStack setup (SenseCAP / any gateway)

These steps assume **ChirpStack v4** and **LoRaWAN US915**. The device uses
**sub-band 2** (channels 8–15) by default in this README; match that to your
gateway.

1. **Gateway**
   - ChirpStack → *Gateways* → add (or verify) your gateway with region
     `us915_1` (a.k.a. `US915 FSB2`). The SenseCAP indoor gateway typically
     exposes a ChirpStack-Gateway-OS web UI on `http://<gw-ip>:8080/`.
   - Confirm the gateway reports **Online** and that its packet forwarder is
     pointed at the ChirpStack server's `3001/udp` (Semtech UDP) or
     `gRPC MQTT bridge`, whichever your deployment uses.

2. **Device profile**
   - *Device profiles* → *Add device profile*.
   - Region = `US915`, regional parameters = `RP002-1.0.3` (or whatever the
     latest your ChirpStack supports), MAC version = `LoRaWAN 1.0.4` (this
     matches the Zephyr LoRaMAC-node defaults).
   - Uplink interval: `60`, expected class: `A`, ADR: enabled.
   - **Codec** tab (optional): paste the JS decoder from
     [Uplink payload](#uplink-payload-and-codec) below.

3. **Application** → *Add application* (any name). Devices live under it.

4. **Device**
   - *Applications* → *(your app)* → *Add device*.
   - **DevEUI**: choose one (8 bytes, hex). Must match what's on the node.
   - Device profile: the one created above.
   - On the next screen ChirpStack shows / lets you set the **JoinEUI**
     (sometimes called AppEUI) and **AppKey**. Record all three.
   - *Advanced* → tick **Disable frame-counter validation** while prototyping
     so it tolerates reboots mid-development. Leave OTAA device-nonces
     validation on (the node now persists DevNonce in NVS so this works
     correctly).

5. **Provision the device over the scale shell** (one-time), using the
   credentials from ChirpStack. Hex is case-insensitive; no `0x` prefix.

   ```text
   lw dev_eui   0011223344556677
   lw join_eui  0000000000000000          # ChirpStack's default JoinEUI is zeros
   lw app_key   00112233445566778899aabbccddeeff
   lw subband   2                         # US915 FSB2
   lw show
   kernel reboot cold
   ```

   After reboot the LoRaWAN thread will start joining. You should see:

   ```text
   <inf> lora_scale: LoRaWAN: joining (OTAA), DevNonce=N
   <inf> lorawan:    Joined network! DevAddr: xxxxxxxx
   <inf> lora_scale: LoRaWAN: joined
   ```

   and `scale status` will flip from `not-joined` to `joined` with a growing
   `uplinks=` counter every `CONFIG_SCALE_SENSOR_PERIOD_MS` (default 10 s).

### Uplink payload and codec

Uplinks go out on **FPort 2** as a 10-byte big-endian struct (version 1). The
size is deliberately kept below the 11-byte DR_0 cap for US915 so cold-boot
uplinks go out before ADR has a chance to raise the data rate.

| Offset | Type    | Name      | Meaning                                                    |
| -----: | ------- | --------- | ---------------------------------------------------------- |
|    `0` | `uint8` | version   | Always `0x01` for this build.                              |
|    `1` | `uint8` | flags     | bit0 = `cal_valid`, bit1 = `have_sample`.                  |
|  `2-3` | `int16` | vbatt_dv  | Battery in 1/10 V (deci-volts). `0x8000` = unknown.        |
|  `4-5` | `int16` | grams     | Calibrated mass in grams (clamped to ±32,767).             |
|  `6-9` | `int32` | raw_adc   | NAU7802 24-bit sample (sign-extended to 32-bit).           |

The matching ChirpStack JavaScript codec lives at
[`chirpstack/decoder.js`](chirpstack/decoder.js). Copy its contents into the
device profile's **Codec** tab (or load it via the ChirpStack codec config if
you manage the server as code). After joining, the decoded uplink looks like:

```json
{
  "version": 1,
  "cal_valid": true,
  "have_sample": true,
  "vbatt_v": 4.2,
  "grams": 15,
  "raw_adc": 631840
}
```

## Troubleshooting LoRaWAN joins

- **`Rx 2 timeout` / `LoRaWAN join failed: -116` forever.** Almost always a
  stale **DevNonce** on the server: ChirpStack has already seen the nonce
  you're transmitting and silently drops the JoinRequest. Fix:
  1. ChirpStack → device → menu → **Flush OTAA device nonces**.
  2. On the node: `lw nonce reset` then `kernel reboot cold`.

  Do both together. If you only flush on one side, the counters can diverge
  again and joins resume failing.

- **JoinRequest visible in ChirpStack but no JoinAccept in reply.** Check that
  the **AppKey** on the node matches ChirpStack exactly (`lw show` vs the
  device page in the UI). A wrong AppKey makes the server silently drop the
  request — the request is valid LoRaWAN framing but its MIC doesn't verify.

- **JoinAccept visible on the gateway but node keeps timing out.** Widen the
  RX window tolerance (already set to `CONFIG_LORAWAN_SYSTEM_MAX_RX_ERROR=200`
  in [`app/prj.conf`](app/prj.conf)). Also confirm the gateway and the node
  agree on sub-band — the node advertises US915 **FSB2** (channels 8–15); the
  gateway must listen on the same block.

- **Nothing on ChirpStack's *LoRaWAN frames* tab.** The gateway isn't
  forwarding to the server. Check the gateway's forwarder target host/port,
  TLS/credentials, and that ChirpStack *Gateways* shows it as Online.

- **Want quieter logs once joined?** In `app/prj.conf`, drop
  `CONFIG_LORAWAN_LOG_LEVEL_DBG=y` and `CONFIG_LORA_LOG_LEVEL_DBG=y`, then
  rebuild + flash. The per-uplink SX126x SPI trace (~50 lines every 10 s)
  goes away.

## License

MIT — see [`LICENSE`](LICENSE).
