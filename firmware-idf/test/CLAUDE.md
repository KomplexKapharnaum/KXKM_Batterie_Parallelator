# ESP-IDF Host Tests

Unity tests run on the host (Linux/macOS), no hardware. 14 suites.

## Running

```bash
cd firmware-idf/test
make all                    # build and run every suite
make build/test_overcurrent # build one suite
make lifepo4                # test_overcurrent with the LiFePO4 8S profile
```

## Suites

`test_security` compiles the production headers `bmu_ble_logic.h` and
`bmu_ui_logic.h`. `test_overcurrent` builds `bmu_i2c`,
`bmu_climate`, `bmu_rint` (`bmu_rint.cpp`), `bmu_ina237`, `bmu_tca9535`,
`bmu_battery_manager`, `bmu_i2c_hotplug`, `bmu_protection_store` and
`bmu_protection` against the stubs in `test_overcurrent/stubs/`.

`test_snapshot` and `test_health_score` include `bmu_types.h` and test logic
written in the test file. `test_soh_features` compiles the production header
`bmu_soh_window.h` and compares its 13 model inputs with
`soh_reference.h`, generated from `scripts/ml` (input parity only, not model
quality). Regenerate after a change to those scripts:

```bash
uv run --no-project --with numpy==2.5.0 --with pandas==3.0.3 \
    --with pyarrow==24.0.0 python test_soh_features/gen_soh_reference.py
```

The other suites test a copy of the logic held in
the test file: they do not detect a regression in the component.

| Suite | Subject |
|-------|---------|
| `test_overcurrent` | protection, drivers, hotplug, R_int (real sources) |
| `test_security` | BLE pairing rules, screen state/action rules (real headers) |
| `test_soh_features` | SOH model inputs against the training scripts (real header) |
| `test_protection` | V/I/imbalance/lock state machine (copy) |
| `test_rint` | R_int computation and JSON formatting (copy) |
| `test_snapshot` | snapshot structure |
| `test_health_score` | health score |
| `test_ble_soh` | SOH BLE payload (copy) |
| `test_ble_victron` | Instant Readout payload encoding (copy) |
| `test_victron_gatt` | SmartShunt GATT encoding (copy) |
| `test_victron_scan` | scan frame parsing (copy) |
| `test_vedirect_parser` | VE.Direct frame parsing (copy) |
| `test_config_labels` | battery labels (copy) |
| `test_i2c_bitbang` | bit-bang I2C (copy) |

Not covered: `bmu_soh.cpp` (sampling task, inference), `bmu_ble` and `bmu_display` (apart from their rule
headers), `bmu_config`, `bmu_storage`.

## Anti-Patterns

- Host tests use their own Makefile, not `idf.py build`
- Do not link the whole ESP-IDF stack: stub I2C and BLE
