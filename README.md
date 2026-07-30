# ESP32-Robot-WebRTC

Using board [ESP32-P4-Module-DEV-KIT](https://docs.waveshare.com/ESP32-P4-Module-DEV-KIT/Resources-And-Documents), with [Schematic Diagram](https://files.waveshare.com/wiki/ESP32-P4-Module-DEV-KIT/ESP32-P4-Module-DEV-KIT.pdf).
This repo is an end-to-end ESP-IDF demo workspace for building a small remote-controlled robot / device prototype with:

- ESP32-P4 WebRTC video/audio streaming
- Browser-based control page
- MQTT command bridge
- CAN bus command forwarding
- ESP32-C3 CAN receiver and dual-servo controller
- Local Docker Cloud Center stack based on Janus, Caddy, and Mosquitto
- [Aliyun ECS Deployment Guide](cloud_center/ALIYUN_ECS_DEPLOYMENT.md)

This repository is intended as a quick development entry point for experimenting with ESP32 WebRTC streaming, web-to-device control, and CAN/servo actuation in one integrated workflow.

![display](../assets/display.jpg)

https://github.com/user-attachments/assets/2f8988e1-435c-417a-9031-e2dc0ea89c77

## Repo layout

- `IDF_esp32p4_webrtc/`: ESP32-P4 WebRTC publisher firmware (camera/audio + MQTT command bridge).
- `IDF_esp32c3_servo_control/`: ESP32-C3 CAN receiver + dual-servo controller.
- `cloud_center/`: Janus + Caddy + Mosquitto + dashboard Docker stack — see [`doc/design.md`](../doc/design.md) for the architecture.

## 1) Start the Cloud Center stack

```bash
cd cloud_center
./run.sh
```

This generates every secret the stack needs and starts it. Open `http://<your-host-ip>:8090/` to sign in (the operator token is printed once, the first time you run this).

## 2) (Not yet available) Register this firmware with the Cloud Center

The registration flow described below this section is what the *previous* Cloud Center backend expected. The current one (`cloud_center/backend/`) implements a different, simpler protocol — see [`doc/design.md`](../doc/design.md) §3 — and this firmware has not been updated to match it yet. Concretely: `POST /device/register` no longer takes `site_id`/`registration_token` at all, and it now lives on a separate LAN-only port (`:8092`) rather than the dashboard's port. Registering this firmware's current build against today's Cloud Center will not work until the firmware side is updated to speak the new protocol.

## 3) Flash ESP32-P4 WebRTC firmware

```bash
source "$IDF_PATH/export.sh"
cd IDF_esp32p4_webrtc
idf.py build flash monitor
```

If serial port is not auto-detected:

```bash
idf.py -p /dev/ttyACM0 build flash monitor
```

### Test servos on the ESP32-P4 console

The P4 drives GPIO 26 as servo `0` and GPIO 27 as servo `1` with a 50 Hz PWM signal, for
continuous-rotation SG90 servos. Both start stopped (1500 us pulse).

```text
servo 0 0          # GPIO 26: pulse in reverse for 100 ms, then stop
servo 1 1          # GPIO 27: pulse forward for 100 ms, then stop
servo_speed 0 -100 # GPIO 26: run at full speed in reverse
servo_speed 1 0    # GPIO 27: stop
```

Power the servos from a suitable external 5 V supply and connect its ground to the P4 ground.

### WiFi setup

WiFi credentials are not baked in at build time — the P4 only ever connects using whatever is saved in NVS. On a fresh device (or if it fails to connect after repeated retries — wrong password, AP out of range, credentials cleared, etc.) it opens an open (no password) SoftAP named `ESP32Setup-XXYYZZ` (XXYYZZ from its MAC) and serves a setup page.

To configure WiFi:

1. Connect a phone/laptop to the `ESP32Setup-XXYYZZ` WiFi network.
2. The setup page should pop up automatically (captive portal detection) within a few
   seconds. If it doesn't, open `http://192.168.4.1` in a browser.
3. Pick your network from the scanned list and enter its password.
4. Tap Connect — the device saves the credentials to NVS and reboots to join your network.

### Cloud Center registration (protocol out of date — see §2 above)

The P4 hosts a second, always-on status page at `http://<device-ip>:8081/` (distinct from the WiFi setup AP page above) that currently takes a Cloud Center URL, a site ID, and a per-site registration token, and calls `POST /device/register` with those plus this device's Janus room/PIN and MQTT topic prefix. None of that matches the current backend (§2) — there's no site ID anymore, no token, and the request/response shape is different (`doc/design.md` §3). This page needs to be rewritten to: take just a Cloud Center URL, call the new `POST /device/register` shape, and save the MQTT/Janus connection info *it gets back* to NVS, instead of reporting connection info it already had baked in via Kconfig.

## 4) Flash ESP32-C3 servo controller (optional)

```bash
source "$IDF_PATH/export.sh"
cd IDF_esp32c3_servo_control
idf.py build flash monitor
```

Pin mapping is in:

- `IDF_esp32c3_servo_control/main/app_config.h`

## 5) Runtime flow (current)

1. Open web page and connect MQTT.
2. Web sends `OPEN_WEBRTC` + heartbeat.
3. ESP32-P4 starts WebRTC and publishes status.
4. Web attaches to Janus when status reports ready.
5. Robot/Servo buttons send MQTT commands (`ROBOT_*`, `SERVO_*`) continuously while pressed.
6. P4 forwards control commands to CAN.
7. C3 receives CAN and drives servos.

## 6) Hardware

Recommended hardware setup:

* ESP32-P4 development board with camera/audio support
  * The default hardware setup uses the [ESP32P4-Function-Ev-Board](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32p4/esp32-p4-function-ev-board/user_guide.html), which includes an SC2336 camera.
* ESP32-C3 development board
* CAN transceiver modules for the ESP32-P4 and ESP32-C3 sides
* One or two servos
* External 5V power supply for servos
* Common ground between ESP32-C3, servo power, and CAN transceiver
* Host machine running Docker

## 7) Detailed docs

- [Cloud Center architecture](../doc/design.md)
- [Aliyun ECS Deployment Guide](../cloud_center/ALIYUN_ECS_DEPLOYMENT.md)
- [Cloud Center details](../cloud_center/README.md)
- [MQTT-Controlled WebRTC Flow](../cloud_center/MQTT_WEBRTC_CONTROL_FLOW.md)
- ESP32-P4 project config/options: `IDF_esp32p4_webrtc/main/Kconfig`
- ESP32-C3 app config: `IDF_esp32c3_servo_control/main/app_config.h`
- [ESP32-P4 console CLI reference](doc/CLI.md)
