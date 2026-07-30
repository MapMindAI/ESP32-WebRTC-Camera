# Console CLI

`main/main.c`'s `init_console()` starts an `esp_console` REPL (prompt `esp>`) over whichever
transport is selected in `idf.py menuconfig` under `Component config > ESP System Settings >
Channel for console output` (UART, USB CDC, or USB Serial/JTAG). Connect with `idf.py monitor`
(or any serial terminal) at the configured baud rate and type a command name, optionally
followed by arguments, then Enter.

## WiFi

### `wifi <ssid> [password]`

Connect immediately to a network, bypassing whatever is saved in NVS. Reconfigures and
restarts the WiFi driver in station mode right away (no reboot needed). Does **not** persist
the credentials — a successful connection is saved to NVS automatically once an IP is
obtained (see `common/network.c`'s `IP_EVENT_STA_GOT_IP` handler), but a failed attempt
leaves NVS untouched.

```text
wifi MyNetwork MyPassword
wifi MyOpenNetwork
```

### `wifi_clear`

Erase the WiFi SSID/password saved in NVS. Takes effect on the next boot — it does not
disconnect or reboot the device itself. After rebooting with no saved credentials, the
device connects with an empty SSID, fails immediately, and (after repeated retries) falls
back to the `ESP32Setup-XXYYZZ` SoftAP setup page described in the top-level `README.md`'s
"WiFi setup" section.

```text
wifi_clear
```

### `cloud_center_reregister`

Discard the cached Cloud Center provisioning (MQTT credentials, Janus room/pin) in NVS and
register again immediately. Takes effect immediately, no reboot needed.

Normally you shouldn't need this manually: if the Janus room in the SDP offer fails with "No
such room" (Janus's rooms are in-memory only, per `cloud_center/README.md` — most commonly
this happens because the Janus container was restarted while the device stayed registered
against its old room), `start_webrtc()` (`main/webrtc.c`) detects `ESP_PEER_ERR_NOT_EXISTS`
from the Janus signaling layer and calls this automatically before its usual 5s retry, so a
stale room self-heals within a couple of retries. Run the command by hand if you want to force
fresh credentials/room right away instead of waiting for that to trigger.

```text
cloud_center_reregister
```

## WebRTC / signaling

### `start`

Start signaling and WebRTC (equivalent to receiving an `OPEN_WEBRTC`/`HEARTBEAT` MQTT
command).

### `stop`

Stop WebRTC and signaling.

### `cmd [name]`

Send a control command into the running WebRTC session's data channel (e.g. `ring`, or any
of the robot/servo command strings the web client sends). Defaults to `ring` if no argument
is given.

```text
cmd ring
```

### `close [channel_index]`

Close a WebRTC data channel by index (defaults to `0`).

### `rec2play`

Run the capture-to-player loopback test (`test_capture_to_player()`), useful for checking the
capture/render pipeline without a live WebRTC session.

## Servos

These drive continuous-rotation SG90 servos: 0 speed holds a 1500 us pulse (stopped). These
servos have a mechanical deadband around the 1500 us center (`SERVO_SPEED_DEADBAND` in
`servo_controller.h`, currently 20) where pulse width changes don't move them, so nonzero speed
magnitudes are rescaled onto the pulse range outside the deadband — magnitude 1 lands just past
the deadband edge, magnitude 100 is full speed. Every nonzero speed value actually moves the
servo; only 0 stops it.

### `servo <0|1> <0|1>`

Run servo 0 (GPIO 26) or servo 1 (GPIO 27) at full speed for `SERVO_PULSE_DURATION_MS` (100 ms),
then stop. Direction `0` runs in reverse, `1` runs forward.

```text
servo 0 0
servo 1 1
```

### `servo_speed <0|1> <-100 to 100>`

Set a servo's continuous-rotation speed. Negative values run in reverse, positive values run
forward, magnitude sets speed, and `0` stops.

```text
servo_speed 0 -100
servo_speed 1 0
```

## Diagnostics

### `i`

Print current system memory and CPU usage (`sys_state_show()`).

### `m`

Measure system loading for ~1.5 seconds and print the result.

### `assert`

Deliberately dereference a null pointer to trigger a crash/panic — for exercising the panic
handler, not for normal use.
