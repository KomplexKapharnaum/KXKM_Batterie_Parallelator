# ESP-IDF Host Tests

Unity tests run on the host (Linux/macOS), no hardware. 15 suites.

**Rule: a test compiles the production code, or its file header and the table
below mark it as a copy.** There is no copy suite at present.

## Running

```bash
cd firmware-idf/test
make ci                     # full rebuild, every suite, both chemistry profiles
make all                    # every suite, default profile, incremental
make build/test_overcurrent # build one suite
make lifepo4                # test_overcurrent with the LiFePO4 8S profile
make frames                 # rewrite frames/ble_frames_v1.json
```

`make` fails if a suite fails or runs no case, if no suite ran, or if a
`test_*` directory is missing from `SUITES`. Every binary depends on all
component sources, headers, Kconfig files and stubs.

Unity v2.6.1 is downloaded into `unity/` once; the SHA-256 of its three files
is checked on every build (values in the `Makefile`).

## Suites

| Suite | Cases | Compiles (production) | Subject |
|-------|:-----:|-----------------------|---------|
| `test_overcurrent` | 265 | `bmu_i2c`, `bmu_climate`, `bmu_rint.cpp`, `bmu_ina237`, `bmu_tca9535`, `bmu_battery_manager`, `bmu_i2c_hotplug`, `bmu_protection_store`, `bmu_protection` | protection, drivers, hotplug, R_int sequence |
| `test_security` | 51 | `bmu_ble_logic.h`, `bmu_ui_logic.h` | BLE pairing rules, screen state/action rules |
| `test_soh_features` | 18 | `bmu_soh_window.h` | SOH model inputs against the training scripts |
| `test_health_score` | 9 | `bmu_i2c.cpp` | device health score |
| `test_snapshot` | 4 | protection sources | snapshot published to screen and BLE |
| `test_rint` | 17 | `bmu_rint.cpp` | preconditions and R_int computation |
| `test_vedirect_parser` | 14 | `bmu_vedirect.cpp` | UART task: parsing, checksum, link timeout |
| `test_victron_scan` | 12 | `bmu_ble_victron_scan.cpp` | received advertisements, decoding, table |
| `test_ble_victron` | 13 | `bmu_ble_victron.cpp` | emitted Instant Readout advertisements |
| `test_victron_gatt` | 19 | `bmu_ble_victron_gatt.cpp` | SmartShunt characteristics |
| `test_ble_soh` | 7 | `bmu_ble_battery_svc.cpp` | byte layout of characteristic 0x003A |
| `test_config_labels` | 10 | `bmu_config.cpp` | battery labels and their file |
| `test_i2c_bitbang` | 8 | `bmu_i2c_bitbang.c` | wire protocol against a simulated slave |
| `test_ble_notify` | 31 | battery, system, control, park services, SmartShunt | who is notified, park state, refusals, pairing state |
| `test_ble_frames` | 2 | the same | every readable value of 34 cases against `frames/ble_frames_v1.json` |

How they reach the code without changing it:

- Several test files `#include` the component source, to reach static
  functions or to replace an ESP-IDF name (`xTaskCreate`, `fopen`).
- `test_health_score`, `test_snapshot` and `test_rint` include
  `test_overcurrent.cpp` for its fakes, with its `main()` renamed.
- Stubs: `test_overcurrent/stubs/` for the protection, `stubs_io/` for radio,
  UART, GPIO and NVS. The BLE service suites share
  `test_ble_frames/main/ble_fakes.h` (faked protection accessors). The other `CONFIG_BMU_*` values come from the Kconfig
  files of `bmu_config` and `bmu_rint`, or are written in the test file.
- The interface suites run under AddressSanitizer and UBSan (leak detection
  off).

Limits:

- `stubs_io/mbedtls/aes.h` is not AES. The Victron suites pin the layout this
  firmware writes and reads, not interoperability with Victron devices.
- NimBLE's parsing of the advertisement structure is replaced.

`soh_reference.h` is generated from `scripts/ml` (input parity only, not model
quality). Regenerate after a change to those scripts:

```bash
uv run --no-project --with numpy==2.5.0 --with pandas==3.0.3 \
    --with pyarrow==24.0.0 python test_soh_features/gen_soh_reference.py
```

Not covered: `bmu_soh.cpp` (sampling task, inference), `bmu_storage`,
`bmu_display` apart from its rule header, `bmu_ble.cpp` (pairing, store,
advertising, GAP events), `main/`. `make ci` also runs `test_ble_victron` with
the LiFePO4 profile. A protocol change is deliberate: run `make frames`, read
the diff, update `docs/ble-protocol.md`.

## CI

`.github/workflows/esp-idf-ci.yml` runs `make ci`, builds the firmware with
both chemistry profiles (`ci/sdkconfig.lifepo4` is layered on
`sdkconfig.defaults`) and checks each generated `sdkconfig` with
`ci/check_sdkconfig.sh`.

## Anti-Patterns

- Host tests use their own Makefile, not `idf.py build`
- Do not link the whole ESP-IDF stack: stub I2C and BLE
- Do not copy production logic into a test file
