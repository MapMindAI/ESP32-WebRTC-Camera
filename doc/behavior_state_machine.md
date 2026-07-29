# WebRTC session behavior state machine

The firmware runs three largely independent state layers on top of each other:

1. **MQTT session control** (`main/main.c`) — the layer Cloud Center actually drives. Tracks
   whether a WebRTC session should be open at all, and auto-recovers/auto-closes it.
2. **Peer connection state** (`components/esp_peer`, `components/esp_webrtc`) — ICE/DTLS/SCTP
   connection status for whichever session layer 1 currently has open. Firmware code only sees
   this as an `esp_webrtc_event_type_t` callback; the raw `esp_peer_state_t` value is logged
   directly as `PeerConnectionState: N`.
3. **Janus reconnect watchdog** (`main/webrtc.c`) — a background retry loop that reopens a
   session after a signaling/connect failure, independent of layer 1's MQTT commands.

A fourth piece, the on-device "door bell" ring/accept/deny call flow (`door_bell_state_t`), still
exists in `main/webrtc.c` but is bypassed under Janus signaling (see
[Legacy door-bell call flow](#legacy-door-bell-call-flow-mostly-inactive) below) — it's not part
of the flow Cloud Center drives.

## Layer 1: MQTT session control (`main/main.c`)

State lives in a handful of module-static variables, not an explicit enum:

| Variable | Meaning |
|---|---|
| `webrtc_is_running()` | `true` once `start_webrtc()` has allocated a peer connection (`webrtc/main/webrtc.c`'s `webrtc` handle is non-NULL). Does **not** mean media is flowing — see [Gotchas](#gotchas). |
| `webrtc_is_connected()` | `true` only after `ESP_WEBRTC_EVENT_CONNECTED` fires (layer 2, ICE/DTLS done). |
| `s_last_heartbeat_ms` | Timestamp of the last `HEARTBEAT` or `OPEN_WEBRTC` MQTT command. |
| `s_last_open_request_ms` | Timestamp of the last `HEARTBEAT`/`OPEN_WEBRTC`; cleared to `0` by `CLOSE_WEBRTC` or a heartbeat timeout. |
| `s_last_recover_ms` | Timestamp of the last stuck-connecting auto-restart, to enforce a cooldown. |

### Commands (`mqtt_control_cmd_handler`, `main.c:322`)

| MQTT command | Effect |
|---|---|
| `OPEN_WEBRTC` | Refreshes heartbeat/open timestamps; calls `start_webrtc(NULL)` **only if** `!webrtc_is_running()`. |
| `HEARTBEAT` | Same timestamp refresh; also calls `start_webrtc(NULL)` if not already running (so a heartbeat can itself (re)open a session). |
| `CLOSE_WEBRTC` | Clears `s_last_open_request_ms` and calls `stop_webrtc()` unconditionally. |
| anything else (`ROBOT_*`, `SERVO_*`, …) | Forwarded to `send_cmd()` in `webrtc.c` — servo/robot control, unrelated to session lifecycle. |

### Watchdog (`mqtt_control_loop`, `main.c:378`, polled every main-loop tick)

Two independent auto-actions, in this order:

1. **Stuck-connecting auto-recover** — if `running && !connected` and all of:
   - an open was requested within the last `WEBRTC_HEARTBEAT_TIMEOUT_MS` (45s),
   - that open request is older than `WEBRTC_CONNECT_RECOVER_TIMEOUT_MS` (20s) and still hasn't
     connected,
   - the last auto-recover was more than `WEBRTC_CONNECT_RECOVER_COOLDOWN_MS` (15s) ago,

   then: log `"WebRTC stuck in connecting state, auto-restarting for recovery"`, `stop_webrtc()`,
   publish `connecting`/`auto_recover_restart`, `start_webrtc(NULL)`, and return (skip the
   heartbeat check this tick).

2. **Heartbeat timeout** — if `running` and no `HEARTBEAT`/`OPEN_WEBRTC` has arrived for
   `WEBRTC_HEARTBEAT_TIMEOUT_MS` (45s): log `"Heartbeat timeout, stopping WebRTC to save power"`,
   `stop_webrtc()`, publish `stopped`/`heartbeat_timeout`, reset both timestamps to `0`.

Status is also republished unconditionally every `WEBRTC_STATUS_PUB_PERIOD_MS` (5s) as
`{"webrtc": "ready"|"connecting"|"idle", "running": ..., "connected": ..., "wifi_rssi": ...}` on
MQTT topic `status` (see `MQTT_WEBRTC_CONTROL_FLOW.md` in `cloud_center/` for the wire format).

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> Connecting: OPEN_WEBRTC / HEARTBEAT
    Connecting --> Connected: ESP_WEBRTC_EVENT_CONNECTED
    Connecting --> Idle: stuck >20s (auto-recover restart)
    Connected --> Idle: CLOSE_WEBRTC
    Connected --> Idle: no HEARTBEAT for 45s (timeout)
    Connected --> Connecting: ESP_WEBRTC_EVENT_DISCONNECTED (Janus retry, layer 3)
```

## Layer 2: peer connection state (`esp_peer` / `esp_webrtc`)

`esp_peer_state_t` (`components/esp_peer/include/esp_peer.h:20`) is the raw state esp_peer's ICE
agent reports; `esp_webrtc.c`'s `pc_on_state()` (`components/esp_webrtc/src/esp_webrtc.c:237`)
logs it verbatim as `PeerConnectionState: N` and translates a subset into the
`esp_webrtc_event_type_t` events `main/webrtc.c`'s `webrtc_event_handler()` actually reacts to:

| `esp_peer_state_t` | Value | App-visible event | App reaction |
|---|---|---|---|
| `CLOSED` | 0 | — | |
| `DISCONNECTED` | 1 | `DISCONNECTED` | `stop_stream()`; app: reset door-bell state, `webrtc_connected=false`, `cleanup_webrtc_handle()` + `schedule_janus_retry()` (layer 3) |
| `NEW_CONNECTION` | 2 | — | |
| `CANDIDATE_GATHERING` | 3 | `CONNECTING` | |
| `PAIRING` | 4 | — | |
| `PAIRED` | 5 | `PAIRED` | sets up RTP transformers, logs the paired remote address |
| `CONNECTING` | 6 | — | |
| `CONNECTED` | 7 | `CONNECTED` | **`start_stream()`** — this is what actually opens the media/encoder pipeline; app sets `webrtc_connected=true` and switches to the stable bitrate profile |
| `CONNECT_FAILED` | 8 | `CONNECT_FAILED` | app: reset door-bell state (no explicit Janus-retry call here — relies on the caller's own `start_webrtc()`/`open_h264` failure paths, which do call `schedule_janus_retry()`) |
| `DATA_CHANNEL_CONNECTED` | 9 | `DATA_CHANNEL_CONNECTED` | |
| `DATA_CHANNEL_OPENED` | 10 | `DATA_CHANNEL_OPENED` | |
| `DATA_CHANNEL_CLOSED` | 11 | `DATA_CHANNEL_CLOSED` | |
| `DATA_CHANNEL_DISCONNECTED` | 12 | `DATA_CHANNEL_DISCONNECTED` | |

A healthy session's log sequence is `2 → 3 → 4 → 5 → 6 → 7 → 9`, matching ICE gathering → pairing
→ ICE connected → DTLS/SRTP done → SCTP data channel up.

## Layer 3: Janus reconnect watchdog (`main/webrtc.c`)

Only active when `CONFIG_DOORBELL_SIGNALING_JANUS` is set (the mode this firmware actually runs
in). State: `janus_retry_running`, `janus_retry_stop` (both plain `bool`s, **not** mutex-guarded —
see [Gotchas](#gotchas)).

- `schedule_janus_retry()` (`webrtc.c:133`) spawns `janus_retry_task` unless one is already
  running, `janus_retry_stop` is set, or there's no network. Called from every `start_webrtc()`
  failure path (`esp_webrtc_open` failure, `esp_webrtc_start` failure) and from the
  `DISCONNECTED` event handler.
- `janus_retry_task` (`webrtc.c:114`) loops every `JANUS_RETRY_INTERVAL_MS` (5s): if
  `webrtc == NULL` it calls `start_webrtc(NULL)` itself, logging `"Janus unavailable, retrying
  WebRTC start..."`; it exits on success, on `janus_retry_stop`, or if the network drops.
- `stop_webrtc()` (`webrtc.c:839`) sets `janus_retry_stop = true` **before** tearing down the
  handle, permanently silencing the retry loop until the next `start_webrtc()` call resets
  `janus_retry_stop = false` (`webrtc.c:675`).

This means an intentional `CLOSE_WEBRTC` (or the layer-1 heartbeat timeout, which also calls
`stop_webrtc()`) fully disables background reconnects — the session stays closed until an
explicit `OPEN_WEBRTC`/`HEARTBEAT` arrives again.

## Legacy door-bell call flow (mostly inactive)

`door_bell_state_t` (`webrtc.c:43`: `NONE` / `RINGING` / `CONNECTING` / `CONNECTED`) and the
`OPEN_DOOR` / `ACCEPT_CALL` / `DENY_CALL` commands (`door_bell_on_cmd()`, `webrtc.c:257`) implement
a ring → accept/deny call flow, driven by the physical ring button (`key_monitor_thread` →
`send_cmd("ring")`, `webrtc.c:633`) and by custom data sent over the *WebRTC signaling channel*
(not MQTT). Under Janus signaling, `start_webrtc()` calls
`esp_webrtc_enable_peer_connection(webrtc, true)` immediately after opening
(`webrtc.c:803`) instead of waiting for `ACCEPT_CALL`, so this ring/accept/deny gate is bypassed
in practice — Cloud Center's MQTT `OPEN_WEBRTC` is what actually starts the call. This state
machine is kept for the (currently disabled) HTTP-signaling doorbell mode; don't expect
`ACCEPT_CALL`/`DENY_CALL` to gate anything when `CONFIG_DOORBELL_SIGNALING_JANUS` is set.

## Gotchas

- **`OPEN_WEBRTC`/`HEARTBEAT` are silently dropped once `webrtc_is_running()` is already true.**
  `mqtt_control_cmd_handler` (`main.c:330-333`) only logs `"MQTT command: OPEN_WEBRTC"` *inside*
  the `if (!webrtc_is_running())` guard — there's no `else`, so a repeated open request while a
  session is already open produces **zero log output**, not an error. If you're staring at logs
  wondering why a reconnect attempt did nothing, check whether `webrtc_is_running()` was already
  true rather than assuming the MQTT message was lost.

- **"Running" (and even layer 2's `CONNECTED`/`DATA_CHANNEL_CONNECTED`) does not mean video is
  flowing.** `ESP_PEER_STATE_CONNECTED` only reflects ICE/DTLS/SRTP completion; the actual media
  pipeline (camera → H.264 encoder → RTP) is brought up asynchronously afterward by
  `start_stream()`. A failure in that pipeline (for example, the hardware H.264 encoder rejecting
  its config — see the `esp_video_codec` FOURCC/`pic_type` bug fixed in
  `components/esp_video_codec/src/encoder/esp_video_enc_h264.c`) leaves the peer connection
  looking healthy (`PeerConnectionState: 7`, then `9`) while `Bitrate` on the viewer stays at
  `0kbps` indefinitely. From the MQTT layer's point of view this looks identical to a working
  session, and it stays "running" until the 45s heartbeat timeout closes it — which also blocks
  every `OPEN_WEBRTC` retry in between via the guard above.

- **Shared state across tasks, no locks.** `webrtc`, `janus_retry_stop`, and
  `janus_retry_running` (`webrtc.c`) are touched from three different FreeRTOS tasks: the MQTT
  event task (`mqtt_control_cmd_handler` → `start_webrtc()`/`stop_webrtc()`), the main loop task
  (`mqtt_control_loop`'s auto-recover/heartbeat-timeout paths), and `janus_retry_task` itself.
  None of it is mutex-guarded. It's been fine in practice because the actual mutation points are
  narrow and mostly serialized by the 5s/45s timing margins involved, but don't assume atomicity
  if you're adding a new caller.
