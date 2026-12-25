# ESP-IDF Firmware (Production)

ESP-IDF 5.4 firmware for the ESP32-S3-BOX-3: INA237 + TCA9535 battery
protection, LVGL display, NimBLE, Victron (VE.Direct input, SmartShunt GATT
emulation, BLE scanner, Instant Readout advertising).

There is no IP network: no WiFi, MQTT, InfluxDB, OTA, VRM or SNTP. There is
no wall-clock source either; every timestamp is time since boot.

## Build & Flash

```bash
source ~/esp/esp-idf/export.sh
idf.py build
idf.py -p /dev/cu.usbmodem* flash monitor
idf.py menuconfig
```

`sdkconfig.defaults` only applies to a freshly generated `sdkconfig`: delete
the local `sdkconfig` after changing it.

**Erasing NVS from outside** (`erase_region`, `erase-flash`) also erases the
protection latches (ERROR, LOCKED, operator OFF, fleet overload): the firmware
sees a first boot and closes the batteries again after the reconnect delay.
Only when the firmware itself erases a corrupted NVS does it keep every
channel open, until the store is reset (screen or paired BLE).

## Boot sequence (`main/main.cpp`)

1. BMU I2C bus, then blind all-off of the TCA9535 outputs
2. NVS and runtime configuration, RTOS queues
3. Display
4. BLE
5. Internal FAT, USB MSC (if enabled), battery labels
6. I2C scan, channel placement by address, AHT30
7. Protection, battery manager (Ah), SOH task, R_int task
8. BLE Victron, VE.Direct
9. Protection task, then I2C hotplug
10. Display updates

## Tasks created by the firmware

| Task | Priority | Stack (bytes) | Period | Notes |
|------|----------|---------------|--------|-------|
| `protection` | 8 | 8192 | 200 ms | sole owner of the MOSFET outputs |
| `vedirect` | 5 | 4096 | on UART data | `CONFIG_BMU_VEDIRECT_ENABLED` (enabled in `sdkconfig.defaults`, RX on GPIO21) |
| `hotplug` | 3 | 3072 | 10 s | `CONFIG_BMU_I2C_HOTPLUG_*` |
| `rint` | 2 | 4096 | on request | R_int measurement |
| `Ah_all` | 1 | 4096 | 1 s | Ah integration |
| `soh` | 1 | 6144 | 1 s | SOH sampling, inference per 60 s window; stack not measured on target |

Display refresh and BLE notifications run from `esp_timer` callbacks; LVGL
and NimBLE have their own tasks. The task watchdog (15 s) panics and reboots.

## Protection

- States: CONNECTED, DISCONNECTED, RECONNECTING, ERROR, LOCKED.
- ERROR is latched and acknowledged on the screen only. The reason of the
  latch is kept in RAM and shown in the channel detail (unknown after a reboot).
- Overvoltage: a channel is cut on the first reading above the profile high cut,
  whatever its value. ERROR only if the overvoltage is read on
  `CONFIG_BMU_OVERVOLTAGE_CONFIRM_CYCLES` (5, about 1 s) consecutive cycles, or
  above 30,000 mV on an immediate re-read. A suspect reading (above 35 V or a
  jump of more than 30 %) cuts at once but latches only after three in a row.
- The overvoltage cause and the high return requirement are set if an immediate
  re-read is still above the high return threshold: a parasite reading leaves
  neither.
- LOCKED after `CONFIG_BMU_NB_SWITCH_MAX` cuts; the counter is cleared after
  `CONFIG_BMU_SWITCH_COUNT_RESET_S` of stable connection.
- Fleet overload keeps everything open until acknowledged on the screen. The
  acknowledgement judges the commanded channels only, not a forced or stuck one.
- ERROR, LOCKED, operator OFF and fleet overload persist across reboots
  (NVS namespace `bmu_prot`).
- One chemistry per fleet, chosen at build time (`menuconfig`, "Chimie du
  parc"). The voltage thresholds follow the profile and cannot be edited:

  | Profile | High cut | Low cut | Return after undervoltage | Return after overvoltage |
  |---------|----------|---------|---------------------------|--------------------------|
  | Li-ion 7S (default) | 29,400 mV | 24,000 mV | 25,200 mV | 28,900 mV |
  | LiFePO4 8S | 29,200 mV | 24,000 mV | 25,600 mV | 28,000 mV |

- A channel the protection cut for undervoltage (confirmed by an immediate
  re-read; a single low reading cuts without this) reconnects **automatically**
  only once its open-circuit voltage reaches the return threshold. A manual ON
  (screen or paired BLE) closes it between the low cut and the return
  threshold, to charge it, and lifts that requirement; every other closing
  condition still applies, and going below the low cut cuts it again. The
  requirement is not persisted: after a reboot, a sensor change or a topology
  change, a channel above the low cut closes normally. Reconnections still
  count towards LOCKED.
- A channel cut for overvoltage reconnects automatically only below the high
  return threshold. Same mechanics as the low one: cleared by a confirmed
  closing, not required at boot, lifted by a manual ON; "mise en charge du
  parc" does not lift it.
- A channel "mise en charge" freed but did not close before the command expires
  gets its return requirement back.
- "Mise en charge du parc" (screen, or BLE 0x0031 action 4): lifts the return
  requirement of every channel between the low cut and the return threshold,
  and the same cycle closes the largest compatible group. Latches, operator OFF,
  the 500 mV window and the reconnect delay still apply. The closings are not
  counted. A channel not closed at once stays without the requirement.
- The cause of the last cut is kept per channel in RAM, published in the
  snapshot (not persisted).
- Forced or stuck channel: opening commanded and confirmed, yet more than
  `CONFIG_BMU_STRAY_CURRENT_MA` (500 mA) for `CONFIG_BMU_STRAY_CONFIRM_CYCLES`
  (5) cycles. Alert (screen banner and channel detail, log, BLE), **latched**:
  low current or a missing measurement never lifts it. It ends on the screen
  only ("Marche forcee terminee", refused while a channel concerned is not
  measured or has not stayed below `CONFIG_BMU_STRAY_RELEASE_MA` (250 mA) for 5
  cycles; a board declared removed is not waited for), or at reboot. While it
  holds:
  - nothing closes automatically (reconnection, group closing, R_int reclosing;
    R_int measurements are refused). A manual ON and "mise en charge du parc"
    are still accepted, under the usual conditions;
  - fleet overload is judged on the commanded closed channels only; the stray
    channel adds neither current nor capacity while it is commanded open;
  - no commanded channel is cut because of it.
  A channel commanded open for more than 500 ms never latches ERROR on its
  current (its voltage is still judged). The stray voltage is the bus reference
  only when no commanded channel is closed; if it cannot be measured then, the
  bus is unknown and no channel closes, even manually.
- Blind window: one reading above the detection threshold on an open channel
  already holds automatic closings. With no commanded channel closed, nothing
  closes automatically until every present open channel has been measured below
  250 mA on 5 consecutive cycles since it was opened (500 ms of register settling
  first): about 1.5 s after an opening, nothing added at boot.
- There is no balancer. R_int is measured on demand only (screen or BLE).
- Screen, BLE and R_int never drive a MOSFET: they go through
  `bmu_protection_request()`.

## SOH estimate (`bmu_soh`)

Advisory only: it never drives the protection.

- Inputs (`bmu_soh/include/bmu_soh_window.h`): the 13 values of
  `scripts/ml/extract_features.py` + `adapt_features.py`, in the
  `FEATURE_COLS` order of `train_fpnn.py`, over disjoint 60 s windows sampled
  every `CONFIG_BMU_SOH_SAMPLE_PERIOD_MS` (1 s). V and I come from the
  protection cache, Ah from the battery manager: no extra I2C traffic.
- Not available (-1; screen `---%`, BLE `soh_pct` 0 with confidence 0) until a
  window is complete (54 samples or more) and every input is defined. As in
  training, a window without a current step above 0.1 A has no `R_internal`
  and gives no estimate: a battery at rest or under constant load shows none.
  A missing sensor, more than 6 missed samples in a row or an Ah counter going
  back also give -1. The R_int measurement of `bmu_rint` is not a model input.
- Verified: parity of the inputs with the scripts (host suite
  `test_soh_features`). Not verified: the quality of the model on real
  batteries, the origin of the embedded `.tflite` and of its normalisation
  constants (no checkpoint in the repository), inference duration and stack.
- The training target of `train_fpnn.py` (`--soh-mode capacity`) is
  `1 - ah_cons / max(ah_cons)`, computed from one of the inputs: it is not a
  measured state of health.

## Storage

NVS, internal FAT (`/fatfs`), SD card on SPI (`/sdcard`, no caller of the SD
log functions at present). The `storage` (SPIFFS), `otadata` and `ota_1`
partitions of `partitions.csv` are no longer used; the table is unchanged.

## BLE

Protocol, byte by byte: `docs/ble-protocol.md`; reference frames for the iOS
application: `test/frames/ble_frames_v1.json`.

- Advertised name, GAP name and screen: `KXKM-BMU-<name>-XXXX`, `XXXX` from the
  chip Bluetooth MAC (`bmu_ble_compose_name`, taken at boot).
- Notifications go through `ble_gatts_chr_updated` (subscribers only); the
  command status is notified to the writing link.
- 0x003E needs an authenticated link to read, and is notified by explicit sends
  to authenticated subscribers only: never `ble_gatts_chr_updated` on it.
- At every boot "Service Changed" is indicated to bonded devices.
- CCCD writes that only set the "value changed" bit are not passed to the store
  (except for Service Changed).
- Park service 0x0004 (registered last, no handle moves): 0x003C summary,
  0x003D channels, 0x003E last refusal and pairing state. Published enum values
  are frozen in `bmu_types/include/bmu_ble_wire.h`.
- Refusal causes come from `bmu_protection_get_refusal()`, a diagnosis that
  takes part in no decision.
- Pairing: LE Secure Connections with a random 6-digit code shown on the BMU
  screen. New pairings are accepted only during the window opened from the
  screen (`CONFIG_BMU_BLE_PAIRING_WINDOW_S`, 60 s). Three failed codes close it.
  `CONFIG_BT_NIMBLE_SM_LEGACY` and a missing `NVS_PERSIST` stop the build.
- A link encrypted without a code is disconnected. Nothing is ever erased on
  its behalf: its address is whatever the peer announced.
- Store writes are filtered by type: keys need code + SC + 16 bytes; CCCD and
  peer address need an existing bond; a full CCCD table is not an error. A full
  bond table refuses the new device (no eviction).
- Re-pairing a known address needs the window and a code-based request. The old
  bond is set aside and restored if the pairing does not complete, unless the
  address got a new bond meanwhile (its CCCDs are lost; a power cut in between
  loses the bond). While a bond is aside, a code request from another link
  disconnects the holder, which restores it.
- While a link without a code is around, CCCD and peer address writes and
  deletions are ignored.
- "Forget all devices" drops every link first; no key is written meanwhile.
- Every writable characteristic requires an authenticated link and a 16-byte
  key. All reads are open, battery labels and device name included.
- ON commands: one per `CONFIG_BMU_BLE_SWITCH_MIN_INTERVAL_MS` per link; OFF is
  never limited. R_int requests: one per `CONFIG_BMU_BLE_RINT_MIN_INTERVAL_S`
  overall.
- 0x0031 cannot acknowledge an ERROR or a fleet overload (screen only). Action 0
  also reintegrates a channel set aside after failed closings. Action 4 is
  "mise en charge du parc": the channel byte is ignored, it is rate limited like
  an ON, and byte 1 of the 0x0033 status carries the number of channels
  concerned (result 0), 0 when refused (result 2: fleet overload, 3: other).
- Threshold writes (0x0032) are refused: thresholds are compile-time.
- The WiFi (0x0034, 0x0035), MQTT (0x0037) and IP (0x0023) characteristics
  stay in the GATT table so the handles do not move: reads return a neutral
  value, writes are refused with "write not permitted".
- Pure rules live in `bmu_ble/include/bmu_ble_logic.h` (host suite
  `test_security`).

### Known limits

- The stack runs one security procedure by default, and a paired phone's key
  request is then left unanswered (not replayed) while a stranger holds it. The
  project `CMakeLists.txt` defines `MYNEWT_VAL_BLE_SM_MAX_PROCS` as
  `CONFIG_BT_NIMBLE_MAX_CONNECTIONS` for the whole build, and `bmu_ble.cpp`
  fails to compile otherwise. The stack counts pending procedures as bonds when
  checking for room; the application decides on the stored bonds only.
- Only one pairing code is shown at a time: a stranger pairing during the window
  can make the legitimate phone be refused.
- A stranger reconnecting in a loop can occupy the three connections.
- The ON rate limit is per link.

## Screen

- Alert banner over every tab: fleet overload, latch store lost, lost board
  awaiting confirmation, forced or stuck channels, pairing in progress, pairing closed or refused. The
  pairing code is drawn over everything.
- Commands are posted without waiting; the result, refusal included, is shown at
  a following refresh. "Forget all devices" runs in its own task.
- Channel detail: state, cause, and one action when relevant (Acquitter,
  Deverrouiller, Reintegrer), confirmed, with the refusal shown.
- Config tab, "SECURITE" section: acknowledge fleet overload, unlock all, reset
  latch store, confirm removed board, mise en charge du parc, marche forcee
  terminee, pair a device,
  forget all devices.
- Screen/channel rules: `bmu_display/include/bmu_ui_logic.h`. Labels have no
  accents (built-in LVGL font).

## Safety

- I2C accesses go through `bmu_i2c_lock()` / `bmu_i2c_unlock()`.
- A failed sensor read is never treated as 0 A.
- Every pack has its own internal BMS (cell-level protection). The BMU only
  measures pack voltage and current: it is a second barrier, at fleet level.
- The hardware forced-on jumper (J3, `/MANUAL_SW`, closes the four channels of
  a board) bypasses the firmware. The firmware cannot read it nor open those
  channels; it only reports them, and only when current flows: below the
  detection threshold a forced or stuck channel is invisible (once raised, the
  alert holds). **No alert does
  not prove the jumper is absent**: a channel the firmware commands closed
  cannot be told apart from a forced one, and a forced channel carrying little
  current is not seen.
- A channel waiting for its return threshold stays open until its pack voltage
  rises by itself, the pack is charged, or an operator switches it ON.

## Anti-patterns

- Do not read a frozen `nb_ina`: use `prot->nb_ina` / `mgr->nb_ina`, which
  follow hotplug.
- Do not forget to add a new component to `REQUIRES` in `main/CMakeLists.txt`.
- Do not call `ble_gap_adv_set_fields()` without `name`: macOS/iOS lose the
  advertisement.
