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

### `servo <0|1> <0-180>`

Set servo 0 (GPIO 26) or servo 1 (GPIO 27) to an angle in degrees.

```text
servo 0 0
servo 1 180
```

### `servo_us <0|1> <1000-2000>`

Set a servo to an exact pulse width in microseconds (SG90 range 1000-2000 us).

```text
servo_us 0 1500
```

### `servo_off <0|1>`

Disable PWM output on a servo.

## Diagnostics

### `i`

Print current system memory and CPU usage (`sys_state_show()`).

### `m`

Measure system loading for ~1.5 seconds and print the result.

### `assert`

Deliberately dereference a null pointer to trigger a crash/panic — for exercising the panic
handler, not for normal use.
