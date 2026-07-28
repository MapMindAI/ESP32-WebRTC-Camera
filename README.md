# ESP32-Robot-WebRTC

This repo is an end-to-end ESP-IDF demo workspace for building a small remote-controlled robot / device prototype with:

- ESP32-P4 WebRTC video/audio streaming
- Browser-based control page
- MQTT command bridge
- CAN bus command forwarding
- ESP32-C3 CAN receiver and dual-servo controller
- Local Docker gateway stack based on Janus, Caddy, and Mosquitto
- [Aliyun ECS Deployment Guide (WebRTC + MQTT Gateway)](webrtc_public_gateway/ALIYUN_ECS_DEPLOYMENT.md)

This repository is intended as a quick development entry point for experimenting with ESP32 WebRTC streaming, web-to-device control, and CAN/servo actuation in one integrated workflow.

![display](../assets/display.jpg)

https://github.com/user-attachments/assets/2f8988e1-435c-417a-9031-e2dc0ea89c77

## Repo layout

- `IDF_esp32p4_webrtc/`: ESP32-P4 WebRTC publisher firmware (camera/audio + MQTT command bridge).
- `IDF_esp32c3_servo_control/`: ESP32-C3 CAN receiver + dual-servo controller.
- `webrtc_public_gateway/`: Janus + Caddy + Mosquitto docker stack and web control page.


## 1) One-command config bootstrap

Generate Janus secrets and sync room settings into gateway + firmware `sdkconfig`:

```bash
cd webrtc_public_gateway
./scripts/bootstrap_janus_and_sdkconfig.sh --room-id 1234 --signal-url http://192.168.19.25:8080/janus
```

## 2) Start gateway stack

```bash
cd webrtc_public_gateway
docker compose up -d --force-recreate
```

Open:

- `http://<your-host-ip>:8080/`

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

The P4 drives GPIO 26 as servo `0` and GPIO 27 as servo `1` with a 50 Hz PWM signal. Both start at 90 degrees.

```text
servo 0 0          # GPIO 26: move to 0 degrees
servo 1 180        # GPIO 27: move to 180 degrees
servo_us 0 1500    # GPIO 26: use an exact 1500 us pulse (SG90 range: 1000-2000 us)
servo_off 1        # stop PWM on GPIO 27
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

### Cloud Center registration

Once the P4 has joined WiFi, it hosts a second, always-on status page at `http://<device-ip>:8081/` (distinct from the WiFi setup AP page above) for registering this device with a [Cloud Center](../cloud_center/README.md).

1. Open `http://<device-ip>:8081/` (find `<device-ip>` in the serial monitor log, e.g. `Cloud Center status page at http://192.168.1.42:8081/`).
2. Enter the Cloud Center's URL (e.g. `http://192.168.1.50:8090`), the site ID this device belongs to, and that site's registration token (see [`cloud_center/README.md`](../cloud_center/README.md#enabling-device-self-registration-for-a-site) for how an operator generates one).
3. Tap "Save & register" — the device saves the config to NVS and immediately attempts to register (`POST /device/register`). The page shows the last attempt's result and keeps retrying/re-announcing in the background, so it also recovers automatically if the Cloud Center is briefly unreachable.

This requires Janus signaling mode (`DOORBELL_SIGNALING_JANUS` under `idf.py menuconfig` → "DoorBell Local Demo" → "Signaling backend") — the device reports its Janus room/PIN and MQTT topic prefix as part of registration. The site itself must already exist in the Cloud Center's `sites.json`; self-registration only adds/updates this one device within it.

The same Cloud Center URL also sets the device's MQTT broker: there's no separate MQTT broker URI to configure anywhere (the old `DOORBELL_MQTT_BROKER_URI` Kconfig option is gone) — the firmware connects to `mqtt://<cloud-center-host>:1883`, i.e. it assumes the site's Mosquitto broker is reachable at the same host as the Cloud Center. The MQTT bridge only starts once a Cloud Center URL is configured, and restarts automatically if you change it.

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

- [Aliyun ECS Deployment Guide (WebRTC + MQTT Gateway)](../webrtc_public_gateway/ALIYUN_ECS_DEPLOYMENT.md)
- [Gateway details](../webrtc_public_gateway/README.md)
- [MQTT-Controlled WebRTC Flow](../webrtc_public_gateway/MQTT_WEBRTC_CONTROL_FLOW.md)
- ESP32-P4 project config/options: `IDF_esp32p4_webrtc/main/Kconfig`
- ESP32-C3 app config: `IDF_esp32c3_servo_control/main/app_config.h`
- [ESP32-P4 console CLI reference](doc/CLI.md)
