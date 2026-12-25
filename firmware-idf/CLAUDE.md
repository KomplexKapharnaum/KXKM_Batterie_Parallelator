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
channel open, until the store is reset over BLE (no screen entry yet).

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
| `vedirect` | 5 | 4096 | on UART data | only with `CONFIG_BMU_VEDIRECT_ENABLED` (default n) |
| `hotplug` | 3 | 3072 | 10 s | `CONFIG_BMU_I2C_HOTPLUG_*` |
| `rint` | 2 | 4096 | on request | R_int measurement |
| `Ah_all` | 1 | 4096 | 1 s | Ah integration |
| `soh` | 1 | 6144 | 10 s | TFLite inference; stack not measured on target |

Display refresh and BLE notifications run from `esp_timer` callbacks; LVGL
and NimBLE have their own tasks. The task watchdog (15 s) panics and reboots.

## Protection

- States: CONNECTED, DISCONNECTED, RECONNECTING, ERROR, LOCKED.
- ERROR is latched and acknowledged on the screen only.
- LOCKED after `CONFIG_BMU_NB_SWITCH_MAX` cuts; the counter is cleared after
  `CONFIG_BMU_SWITCH_COUNT_RESET_S` of stable connection.
- Fleet overload keeps everything open until acknowledged on the screen.
- ERROR, LOCKED, operator OFF and fleet overload persist across reboots
  (NVS namespace `bmu_prot`).
- There is no balancer. R_int is measured on demand only (screen or BLE).
- Screen, BLE and R_int never drive a MOSFET: they go through
  `bmu_protection_request()`.

## Storage

NVS, internal FAT (`/fatfs`), SD card on SPI (`/sdcard`, no caller of the SD
log functions at present). The `storage` (SPIFFS), `otadata` and `ota_1`
partitions of `partitions.csv` are no longer used; the table is unchanged.

## BLE

Pairing is currently "Just Works" (no passkey). The WiFi (0x0034, 0x0035),
MQTT (0x0037) and IP (0x0023) characteristics stay in the GATT table so the
handles do not move: reads return a neutral value, writes are refused with
"write not permitted".

## Safety

- I2C accesses go through `bmu_i2c_lock()` / `bmu_i2c_unlock()`.
- A failed sensor read is never treated as 0 A.

## Anti-patterns

- Do not read a frozen `nb_ina`: use `prot->nb_ina` / `mgr->nb_ina`, which
  follow hotplug.
- Do not forget to add a new component to `REQUIRES` in `main/CMakeLists.txt`.
- Do not call `ble_gap_adv_set_fields()` without `name`: macOS/iOS lose the
  advertisement.
