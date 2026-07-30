# ESP32-P4 WebRTC + Servo Firmware

ESP-IDF firmware for an [ESP32-P4-Module-DEV-KIT](https://docs.waveshare.com/ESP32-P4-Module-DEV-KIT/Resources-And-Documents) ([schematic](https://files.waveshare.com/wiki/ESP32-P4-Module-DEV-KIT/ESP32-P4-Module-DEV-KIT.pdf)) that streams camera/audio over WebRTC and exposes pan/tilt servo control, both driven remotely over MQTT.

This is the device-side half of [MapMindAI/HomeCenter](https://github.com/MapMindAI/HomeCenter), checked into that repo as the `IDF_esp32p4_webrtc` submodule. The other half — the Cloud Center Docker stack (Janus SFU, Mosquitto, dashboard, registration backend) — lives there, not in this repo. This README only covers what's in this repo; see [Relationship to the Cloud Center stack](#relationship-to-the-cloud-center-stack) below for how the two fit together.

https://github.com/user-attachments/assets/2f8988e1-435c-417a-9031-e2dc0ea89c77

## What's in this repo

- `main/` — application: WebRTC/Janus signaling and session state (`webrtc.c`), MQTT command bridge (`mqtt_bridge.c`), Cloud Center self-registration + on-device status page (`cloud_center_client.c`), servo PWM driver (`servo_controller.c`), console CLI and boot sequence (`main.c`).
- `common/` — WiFi station connect/retry + SoftAP provisioning portal (`network.c`, `wifi_provisioning.c`).
- `components/` — vendored WebRTC/media components (`esp_webrtc`, `esp_peer`, `esp_capture`, `av_render`, `esp_video_codec`, `codec_board`, `media_lib_sal`, `webrtc_utils`) — third-party/generated, update by pulling upstream rather than hand-editing.
- `doc/CLI.md` — console command reference.
- `doc/behavior_state_machine.md` — the WebRTC session/peer-connection/Janus-retry state machine.
- `POWER_PROBLEM.MD` — battery power instability symptoms/fix for this board.

## Relationship to the Cloud Center stack

This firmware talks to two services that the [HomeCenter](https://github.com/MapMindAI/HomeCenter) repo's `cloud_center/` Docker stack provides: Mosquitto (session lifecycle + servo/robot commands) and Janus (the actual WebRTC video/audio SFU). Both connections are provisioned dynamically at registration time — nothing is baked into `sdkconfig` at build time. See:

- [HomeCenter README](https://github.com/MapMindAI/HomeCenter) — how to bring up the Cloud Center stack (`cloud_center/run.sh`).
- [`doc/design.md`](https://github.com/MapMindAI/HomeCenter/blob/main/doc/design.md) §3 — the device registration protocol this firmware's `main/cloud_center_client.c` implements.
- [`doc/MQTT_WEBRTC_CONTROL_FLOW.md`](https://github.com/MapMindAI/HomeCenter/blob/main/doc/MQTT_WEBRTC_CONTROL_FLOW.md) — the full MQTT command/status wire protocol (WebRTC lifecycle + robot/servo commands), driven from the dashboard's Live View page.
- [`doc/ALIYUN_ECS_DEPLOYMENT.md`](https://github.com/MapMindAI/HomeCenter/blob/main/doc/ALIYUN_ECS_DEPLOYMENT.md) — deploying the Cloud Center stack to Aliyun ECS.

## Build & flash

```bash
source "$IDF_PATH/export.sh"
idf.py build flash monitor
```

If the serial port isn't auto-detected:

```bash
idf.py -p /dev/ttyACM0 build flash monitor
```

## First boot: WiFi setup

WiFi credentials are not baked in at build time — the device only ever connects using whatever is saved in NVS. On a fresh device (or if it fails to connect after repeated retries — wrong password, AP out of range, credentials cleared, etc.) it opens an open (no password) SoftAP named `ESP32Setup-XXYYZZ` (XXYYZZ from its MAC) and serves a setup page.

1. Connect a phone/laptop to the `ESP32Setup-XXYYZZ` WiFi network.
2. The setup page should pop up automatically (captive portal detection) within a few seconds. If it doesn't, open `http://192.168.4.1` in a browser.
3. Pick your network from the scanned list and enter its password.
4. Tap Connect — the device saves the credentials to NVS and reboots to join your network.

A successful `wifi <ssid> <password>` console command (see [`doc/CLI.md`](doc/CLI.md)) also saves credentials to NVS; `wifi_clear` erases them.

## Registering with a Cloud Center

The device hosts an always-on status page at `http://<device-ip>:8081/` where you enter a Cloud Center URL — the stack's LAN-only registration listener, e.g. `http://192.168.1.50:8092` (see [HomeCenter design doc](https://github.com/MapMindAI/HomeCenter/blob/main/doc/design.md) §6 for why registration is on a separate port from the dashboard). Saving that URL triggers `POST /device/register`, retried until it succeeds; the MQTT and Janus connection info the Cloud Center hands back is saved to NVS, and later boots skip registration and connect directly using those saved credentials.

This firmware declares capabilities `mqtt`, `servo_pan_tilt`, and (when Janus signaling is enabled — the default) `video` (`main/cloud_center_client.c`). It does not declare `robot_drive` — see [Robot drive](#robot-drive-not-implemented) below.

If saved MQTT credentials are ever rejected (e.g. the Cloud Center's registry was reset), the device re-registers automatically; `cloud_center_reregister` on the console forces it immediately.

## Servo pan/tilt control

Servo 0 (GPIO 26) tilts up/down, servo 1 (GPIO 27) pans left/right — continuous-rotation SG90s driven by a 50 Hz PWM signal (`main/servo_controller.c`), with 1500 µs held as the stopped/center pulse.

Two control paths, same underlying driver:

- **Console CLI** (see [`doc/CLI.md`](doc/CLI.md)): `servo <0|1> <0|1>` (one pulse then stop), `servo_speed <0|1> <-100..100>` (continuous, 0 = stop).
- **MQTT**, on the same command topic as WebRTC session control (`<device_id>/command`; full protocol in HomeCenter's [MQTT_WEBRTC_CONTROL_FLOW.md](https://github.com/MapMindAI/HomeCenter/blob/main/doc/MQTT_WEBRTC_CONTROL_FLOW.md)):
  - `SERVO_STEP_{UP|DOWN|LEFT|RIGHT}` — one click-step pulse, auto-stops.
  - `SERVO_START_{UP|DOWN|LEFT|RIGHT}` / `SERVO_STOP` — continuous movement while a button is held.
  - `SERVO_SPEED:{0-100}` — sets the magnitude used by both of the above.

Power the servos from a separate external 5 V supply with a common ground to the board — do not power servos or other high-current peripherals off the board's own 5 V rail (see [`POWER_PROBLEM.MD`](POWER_PROBLEM.MD)).

### Robot drive (not implemented)

The same MQTT protocol also defines robot-drive commands (`ROBOT_UP/DOWN/LEFT/RIGHT`, `ROBOT_ROTATE_LEFT/RIGHT`, `ROBOT_STOP`, `ROBOT_SPEED:`). The MQTT bridge accepts and forwards them, but `main/webrtc.c`'s `ProcessMoveCommand`/`ProcessMoveConfigCommand` are stubbed out (commented, always return `false`), so they're currently no-ops on this firmware.

## Runtime flow

1. Device boots, connects WiFi (saved NVS credentials, or the SoftAP setup flow above on a fresh device).
2. If a Cloud Center URL is saved, registers (or reconnects with previously-saved credentials) and starts the MQTT bridge.
3. MQTT publishes an `idle` status; WebRTC stays closed until requested.
4. The dashboard's Live View page sends `OPEN_WEBRTC` + a `HEARTBEAT` every 3s; the device starts WebRTC via Janus and publishes `connecting` then `ready`.
5. The browser attaches to Janus once status reports `ready`.
6. Pan/tilt buttons send `SERVO_*` commands over the same MQTT command topic, independent of WebRTC state.
7. `CLOSE_WEBRTC`, or 45s without a heartbeat, stops WebRTC; MQTT stays connected regardless.

See [`doc/behavior_state_machine.md`](doc/behavior_state_machine.md) for the full state machine (MQTT session control, peer-connection state, Janus reconnect watchdog).

## Hardware

- ESP32-P4 board with camera/audio support — default setup uses the [ESP32P4-Function-Ev-Board](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32p4/esp32-p4-function-ev-board/user_guide.html) (includes an SC2336 camera); the Waveshare kit linked above also works.
- Two continuous-rotation SG90 servos on GPIO 26 and GPIO 27.
- External 5 V supply for the servos, with a common ground shared with the board.
- Host machine running Docker, for the [Cloud Center stack](https://github.com/MapMindAI/HomeCenter).

## Docs

- [Console CLI reference](doc/CLI.md)
- [WebRTC session behavior state machine](doc/behavior_state_machine.md)
- [Battery power instability notes](POWER_PROBLEM.MD)
- Build-time options: `idf.py menuconfig` → "DoorBell Local Demo" (`main/Kconfig`) — signaling backend (Janus vs. local HTTP), device type/display name reported at registration.
- [HomeCenter](https://github.com/MapMindAI/HomeCenter) — Cloud Center stack, architecture, and deployment docs.
