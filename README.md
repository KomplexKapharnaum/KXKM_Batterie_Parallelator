<p align="center">
  <img src="docs/photos/bmu-bench-test.jpg" alt="BMU v1 on the test bench with six battery packs" width="640" />
</p>
<p align="center">
  <img src="BMU.jpeg" alt="BMU v2 PCB (3D render)" width="480" />
</p>

<h1 align="center">KXKM Batterie Parallelator</h1>

<p align="center">
  <strong>Battery Management Unit for parallel 24-30V packs</strong><br>
  Up to 32 batteries &middot; ESP32-S3 &middot; BLE &middot; iOS companion app
</p>

<p align="center">
  <a href="https://github.com/KomplexKapharnaum/KXKM_Batterie_Parallelator/actions/workflows/ci.yml">
    <img src="https://github.com/KomplexKapharnaum/KXKM_Batterie_Parallelator/actions/workflows/ci.yml/badge.svg" alt="CI" />
  </a>
  <a href="https://github.com/KomplexKapharnaum/KXKM_Batterie_Parallelator/actions/workflows/sim-host-tests.yml">
    <img src="https://github.com/KomplexKapharnaum/KXKM_Batterie_Parallelator/actions/workflows/sim-host-tests.yml/badge.svg" alt="QA" />
  </a>
  <img src="https://img.shields.io/badge/ESP--IDF-v5.4-blue" alt="ESP-IDF" />
  <img src="https://img.shields.io/badge/license-GPLv3-green" alt="License" />
  <img src="https://img.shields.io/badge/tests-26%20passed-brightgreen" alt="Tests" />
</p>

---

## Overview

The **KXKM Batterie Parallelator** is an embedded Battery Management Unit (BMU) that safely parallels multiple battery packs (24-30V) for off-grid stage installations. Each battery is individually monitored (voltage, current, temperature) and can be disconnected in microseconds via MOSFET switches.

Built by [L'Electron Rare](https://lelectronrare.fr) for [KompleX KapharnaüM](https://komplex-kapharnaum.net) (Villeurbanne, France) — a live arts company deploying digital scenography in public spaces without grid power.

### Key Features

| Feature | Description |
|---------|-------------|
| Per-battery protection | Under/over-voltage, over-current, imbalance detection |
| Auto-reconnection | 10 s delay, lock after 5 reconnections (kept across reboots) |
| R_int measurement | On demand, over BLE |
| Victron integration | BLE Instant Readout + GATT SmartShunt emulation + device scanner |
| Touchscreen UI | 320x240 LVGL display with battery grid, SOH, charts |
| iOS companion app | BLE real-time monitoring, offline cache, role-based access |
| No IP network | The firmware has no WiFi, MQTT, InfluxDB or OTA |

---

## Quick Start

```bash
# ESP-IDF firmware (production)
cd firmware-idf
source ~/esp/esp-idf/export.sh
idf.py build
idf.py -p /dev/cu.usbmodem* flash monitor

# PlatformIO (legacy Arduino)
pio run -e kxkm-s3-16MB --target upload

# Run all tests (no hardware needed)
pio test -e sim-host          # 13 PlatformIO tests
cd firmware-idf/test && make ci  # 13 ESP-IDF host suites

# Cloud stack (kxkm-ai server)
cd kxkm-api && cp .env.example .env && docker compose up -d
```

---

## Architecture

```
          ┌──────────────────────────┐
          │    ESP32-S3-BOX-3        │
          │    320x240 LVGL display  │◄──BLE──► iOS app, Victron
          │    NimBLE (no IP stack)  │
          └────────────┬─────────────┘
                       │ I2C (dock bus)
          ┌────────────┴────────────┐
    ┌─────▼──────┐            ┌─────▼──────┐
    │ TCA9535 ×8 │            │ INA237 ×32 │
    │ MOSFET+LED │            │ V and I    │
    └────────────┘            └────────────┘
```

One TCA9535 and four INA237 per board.

### Firmware Components (ESP-IDF, `firmware-idf/components`)

| Component | Role |
|-----------|------|
| `bmu_protection` | Sole owner of the switches: channel states, latches, fleet overload |
| `bmu_ina237` / `bmu_tca9535` | Sensor and expander drivers |
| `bmu_i2c` / `bmu_i2c_bitbang` | I2C buses (the bit-bang bus is not covered by protection) |
| `bmu_i2c_hotplug` | Board detection and channel holds |
| `bmu_rint` | Internal resistance, on demand |
| `bmu_soh` | On-device SOH estimate (TFLite Micro) |
| `bmu_ble` | NimBLE GATT services |
| `bmu_ble_victron` / `_gatt` / `_scan` | Victron advertising, SmartShunt emulation, scanner |
| `bmu_vedirect` | VE.Direct input (enabled in `sdkconfig.defaults`, RX on GPIO21) |
| `bmu_display` | LVGL screen |
| `bmu_climate` | AHT30 temperature and humidity |
| `bmu_config` / `bmu_storage` / `bmu_types` | Settings, NVS/FAT/SD, shared types |

### Protection Logic

- A channel closes only if its voltage, current, sensor health and the 10 s
  delay allow it, and its voltage is within 0.5 V of the estimated bus. With
  no channel closed, the largest group within 0.5 V closes at once.
- After an undervoltage cut a channel reconnects by itself only once its
  open-circuit voltage reaches the return threshold. A manual ON closes it
  below that threshold (above the low cut) to charge it.
- The first reading above the profile high cut opens the channel, whatever its
  value. After an over-voltage cut it reconnects by itself only below the high
  return threshold, or on a manual ON.
- Out of range or over 10 A: the channel opens and may reconnect.
- Over 14 A confirmed by a second reading, over-voltage above the profile
  cut-off lasting about 1 s, or a reading above 30 V confirmed by a second one
  (above 35 V, or after a jump of more than 30 %: by three in a row): ERROR,
  latched until acknowledged on the screen. A shorter over-voltage only opens
  the channel.
- A channel conducting while commanded open (hardware forced mode or a
  stuck MOSFET) raises an alert and suspends automatic closures; it is never
  latched on its current, since the firmware cannot open it. The alert holds
  until the operator confirms on the screen that forced mode is over (refused
  while current flows or a channel concerned is not measured), or a reboot.
- With no channel closed, nothing closes automatically until every open
  channel has been measured quiet since it was opened (about 1.5 s).
- More than 5 reconnections: LOCKED, lifted from the screen or over BLE.
- Net bus current beyond what the closed channels can carry: all open; a
  single fleet latch may follow, acknowledged on the screen.
- ERROR, LOCKED, operator OFF and the fleet latch survive a reboot.
- Current on a channel commanded open (forced-on jumper or stuck MOSFET) is
  reported; the firmware cannot interrupt it.

| Voltage threshold | Li-ion 7S (default) | LiFePO4 8S |
|-------------------|---------------------|------------|
| High cut | 29,400 mV | 29,200 mV |
| Low cut | 24,000 mV | 24,000 mV |
| Return after undervoltage | 25,200 mV | 25,600 mV |
| Return after over-voltage | 28,900 mV | 28,000 mV |

| Threshold | Default |
|-----------|---------|
| Max current | 10,000 mA |
| Closing voltage window | 500 mV |
| In-service imbalance | 1,000 mV |
| Reconnect delay | 10,000 ms |
| Reconnection limit | 5 |

A fleet has a single chemistry, chosen at build time (`idf.py menuconfig`); the
four voltage thresholds follow it and cannot be edited separately. The
protection uses the Kconfig values.

Every pack has its own internal BMS: the BMU is a second barrier at fleet level,
not a cell-level protection. The hardware forced-on jumper closes the channels
of a board without the firmware, which cannot open them and only reports them
when current flows.

### LED Behavior

| State | LED |
|-------|-----|
| Connected | Solid green |
| Disconnected | Solid red |
| Error | **Blinking red** (~1 Hz) |
| Locked | Solid red |

---

## iOS Companion App

<p align="center">
  <strong>KXKM BMU</strong> &mdash; SwiftUI + CoreBluetooth
</p>

| Feature | Transport |
|---------|-----------|
| Real-time battery dashboard | BLE (2s poll) |
| Battery detail + voltage chart | BLE |
| Switch ON/OFF + reset | BLE (role-gated) |
| Protection config (0.025V/A step) | BLE |
| WiFi config for BMU | BLE |
| Audit trail + filtering | Local SQLDelight |
| Offline mode with cache indicator | Auto-fallback |
| SOH dashboard + R_int | BLE + REST |
| Victron device scanning | BLE passive |

**3 roles**: Admin (full), Technician (control), Viewer (read-only) — PIN + Face ID.

**Code**: `iosApp/` (Xcode, CoreBluetooth) + `kxkm-bmu-app/` (KMP Shared Kotlin)

---

## Victron BLE Integration

The BMU interacts with the Victron ecosystem via three mechanisms:

| Mechanism | Direction | Protocol |
|-----------|-----------|----------|
| Instant Readout | BMU → VictronConnect | AES-CTR encrypted advertising (PID 0xA389) |
| GATT SmartShunt | BMU → any BLE client | 9 read-only characteristics (V, I, SOC, Ah, TTG, T, alarm) |
| Device Scanner | Victron devices → BMU | Passive BLE scan, AES decrypt, 8 device cache |

Supported Victron record types: Solar (0x01), Battery (0x02), Inverter (0x03), DC-DC (0x04).

---

## Cloud Infrastructure

The firmware no longer sends anything to this stack. It remains in `kxkm-api/`.

Docker stack on `kxkm-ai` server:

| Service | Port | Role |
|---------|------|------|
| Mosquitto | 1883, 9001 | MQTT broker (authenticated) |
| InfluxDB 2.7 | 8086 | Time-series storage (org=kxkm, bucket=bmu) |
| Telegraf | - | MQTT → InfluxDB bridge |
| FastAPI | 8400 | REST API (sync, history, audit) |
| Grafana 11 | 3001 | 3 dashboards (live, fleet, solar) |

**Setup**: `cp .env.example .env` — fill all secrets (API key, InfluxDB token, MQTT credentials, Grafana password, CORS origins). All secrets via `${...}` env vars, `chmod 600 .env`.

---

## Testing

No hardware required.

### PlatformIO sim-host (13 tests)

```bash
pio test -e sim-host
```

| Suite | Tests | Covers |
|-------|:-----:|--------|
| `test_protection` | 10 | V/I/imbalance/lock state machine |
| `test_battery_route_validation` | - | Index bounds + state checks |
| `test_influx_buffer_codec` | - | InfluxDB line-protocol encoding |
| `test_web_mutation_rate_limit` | 3 | Sliding window + multi-IP |
| `test_web_route_security` | 9 | Constant-time token + Bearer |
| `test_ws_auth_flow` | 7 | Combined auth + rate limit |
| `test_mqtt_influx_codec` | 3 | JSON MQTT + topic parsing |
| `test_emulation_bench` | - | Emulation benchmark |

### ESP-IDF Host Tests (13 suites)

```bash
cd firmware-idf/test && make ci
```

`make ci` rebuilds and runs every suite, and `test_overcurrent` with both
chemistry profiles. Every suite compiles production code.

| Suite | Tests | Covers |
|-------|:-----:|--------|
| `test_overcurrent` | 222 | Protection, drivers, hotplug, R_int sequence |
| `test_security` | 45 | BLE pairing rules, screen state/action rules |
| `test_soh_features` | 18 | SOH model inputs against the training scripts |
| `test_victron_gatt` | 18 | SmartShunt GATT characteristics |
| `test_rint` | 17 | R_int preconditions and computation |
| `test_vedirect_parser` | 14 | VE.Direct parsing and checksum |
| `test_victron_scan` | 12 | Received advertisements |
| `test_ble_victron` | 11 | Emitted Instant Readout advertisements |
| `test_config_labels` | 10 | Battery labels |
| `test_health_score` | 9 | Device health score |
| `test_i2c_bitbang` | 8 | Bit-bang I2C wire protocol |
| `test_ble_soh` | 7 | SOH BLE payload |
| `test_snapshot` | 4 | Published snapshot |

### CI/CD Pipelines

| Pipeline | Trigger | Gate |
|----------|---------|------|
| `ci.yml` | push/PR | sim-host 13 tests pass |
| `sim-host-tests.yml` | push/PR | + S3 build + RAM ≤75% + Flash ≤85% |
| `esp-idf-ci.yml` | main, victron, refonte/**, PR | ESP-IDF host tests, build of both chemistry profiles, sdkconfig check, flash ≤70% of 2MB OTA |

**Current flash usage**: 81% (1.69 MB / 2 MB OTA partition) — 19% headroom.

---

## Security Audit

**All findings resolved** as of 2026-04-07.

<details>
<summary><strong>Phase 1 — Migration (March 2026): 7/7 resolved</strong></summary>

| ID | Finding | Status |
|----|---------|--------|
| CRIT-001 | Obsolete function calls | ✅ |
| CRIT-002 | Unreliable global Nb_INA | ✅ |
| CRIT-003 | I2C access without mutex | ✅ |
| CRIT-004 | Missing mutex init | ✅ |
| HIGH-005 | WebSocket V/I race | ✅ |
| HIGH-006 | reconnect_time race | ✅ |
| HIGH-007 | Uninitialized globals | ✅ |

</details>

<details>
<summary><strong>Phase 2 — Deep audit (March-April 2026): 13/13 resolved</strong></summary>

| ID | Severity | Finding | Fix |
|----|----------|---------|-----|
| CRIT-A | Critical | mV/V unit mismatch | ESP-IDF: mV everywhere |
| CRIT-B | Critical | Imbalance vs config instead of fleet max | bmu_protection |
| CRIT-C | Critical | Deadlock in web switch | bmu_web |
| CRIT-D | Critical | Unauthenticated routes | bmu_web_security |
| HIGH-1 | High | Negative overcurrent ignored | Bidirectional factor |
| HIGH-2 | High | Unauthenticated WebSocket | Token on first frame |
| HIGH-3 | High | XSS in /log | cJSON null check |
| HIGH-4 | High | MQTT plaintext | Mosquitto auth + .env |
| HIGH-5 | High | I2C speed change unguarded | I2CLockGuard |
| HIGH-7 | High | Public battery_voltages[] | state_mutex |
| HIGH-8 | High | Influx task crash on SD fail | influx_store fallback |
| MED-1 | Medium | No permanent lock (F08) | BMU_STATE_LOCKED |
| MED-010 | Medium | mV/V harmonization | mV throughout |

</details>

<details>
<summary><strong>Infrastructure audit (April 2026): 5/5 resolved</strong></summary>

| Finding | Fix |
|---------|-----|
| Mosquitto anonymous access | Auth + password file |
| Hardcoded secrets in docker-compose | All via .env (chmod 600) |
| Default InfluxDB token | Rotated (44-char random) |
| CORS allow_origins=["*"] | Restricted via env var |
| Offline data loss | FAT/SD persistence + replay |

</details>

---

## Hardware

### PCB Revisions

| Version | Status | Files |
|---------|--------|-------|
| BMU v1 | Manufactured | `hardware/PCB/` |
| BMU v2 | Production-ready (ERC 0, BOM 107) | `hardware/pcb-bmu-v2/` |

### Key ICs

| IC | Package | Role | I2C Address |
|----|---------|------|-------------|
| INA237 | VSSOP-10 | Power monitor (V/I/P) | 0x40-0x4F (16 max) |
| TCA9535 | TSSOP-24 | GPIO expander (switches + LEDs) | 0x20-0x27 (8 max) |
| ISO1540 | SOIC-8 | Galvanic I2C isolator | - |
| IRF4905 | D2PAK | P-channel MOSFET (55V, 74A) | - |

### I2C Mapping

```
TCA_0 (0x20) → INA 0x40-0x43 → Batteries 1-4
TCA_1 (0x21) → INA 0x44-0x47 → Batteries 5-8
TCA_2 (0x22) → INA 0x48-0x4B → Batteries 9-12
TCA_3 (0x23) → INA 0x4C-0x4F → Batteries 13-16
```

Topology constraint: `Nb_TCA × 4 == Nb_INA` — mismatch triggers fail-safe (all OFF).

---

## Project Structure

```
KXKM_Batterie_Parallelator/
├── firmware-idf/          # ESP-IDF 5.4 firmware (25 components)
│   ├── components/        # Modular ESP-IDF components
│   ├── main/              # app_main entry point
│   └── test/              # Unity host tests (14 suites)
├── firmware/              # Legacy PlatformIO/Arduino firmware
│   ├── src/               # Source modules
│   ├── test/              # sim-host tests (8 suites, 13 tests)
│   └── lib/INA237/        # Local INA237 driver fork
├── iosApp/                # iOS SwiftUI app (CoreBluetooth)
├── kxkm-bmu-app/          # KMP shared Kotlin module
│   └── shared/            # Cross-platform domain logic
├── kxkm-api/              # Docker stack (Mosquitto, InfluxDB, FastAPI, Grafana)
├── hardware/              # KiCad schematics + Gerbers (v1 + v2)
├── specs/                 # Kill_LIFE gates (S0-S3)
├── docs/                  # Specs, plans, governance, research
├── grafana/dashboards/    # 3 Grafana dashboard JSONs
└── scripts/               # CI, QA, ML pipeline
```

---

## About KompleX KapharnaüM

[KompleX KapharnaüM](https://komplex-kapharnaum.net) is a live arts company based in Villeurbanne (Lyon, France), active for 20+ years in street arts, live performance, and digital creation. The company develops its own embedded hardware platform (K32, ESP32-based) and maintains open-source tools on [GitHub](https://github.com/KomplexKapharnaum).

---

## License

[GNU General Public License v3.0](LICENSE)

---

<p align="center">
  <sub>Built with ESP-IDF, LVGL, NimBLE, SwiftUI, FastAPI, InfluxDB, and Grafana.</sub><br>
  <sub>Developed by <a href="https://lelectronrare.fr">L'Electron Rare</a> for <a href="https://komplex-kapharnaum.net">KompleX KapharnaüM</a></sub>
</p>
