# ESP-IDF Components

18 components, namespace `bmu_*`.

| Group | Components |
|-------|------------|
| Drivers | `bmu_i2c`, `bmu_i2c_bitbang` (bus 2, must stay disabled), `bmu_ina237`, `bmu_tca9535`, `bmu_climate` |
| Protection | `bmu_types`, `bmu_protection` (state machine, latch store, Ah manager), `bmu_i2c_hotplug`, `bmu_rint`, `bmu_soh` |
| Interface | `bmu_display`, `bmu_ble` |
| Victron | `bmu_vedirect`, `bmu_ble_victron`, `bmu_ble_victron_gatt`, `bmu_ble_victron_scan` |
| Support | `bmu_config`, `bmu_storage` |

Most components follow `CMakeLists.txt`, `include/bmu_X.h`, `bmu_X.cpp`, with
a `Kconfig` when they have settings.

## Adding a New Component

1. Create `bmu_xyz/CMakeLists.txt`:
   ```cmake
   idf_component_register(
       SRCS "bmu_xyz.cpp"
       INCLUDE_DIRS "include"
       REQUIRES bmu_protection bmu_config  # public dependencies
       PRIV_REQUIRES mbedtls                # private ones
   )
   ```
2. Header in `include/bmu_xyz.h` with an `extern "C"` guard
3. Add it to `REQUIRES` in `firmware-idf/main/CMakeLists.txt` if `main` calls it
4. Add a Kconfig for configurable values

Requirements are resolved before `sdkconfig` is read: never make `REQUIRES`
depend on a `CONFIG_` value.

## Conventions

- One `bmu_xyz_init()` taking the contexts it needs
- FreeRTOS tasks: stack size from Kconfig (`CONFIG_BMU_XYZ_TASK_STACK`)
- Shared state: `xSemaphoreCreateMutex()`, 20-100 ms timeout
- Logs: `static const char *TAG = "XYZ";` then `ESP_LOGI(TAG, ...)`

## BLE GATT

- Battery service (0x0001): 0x0010-0x002F (batteries), 0x0038-0x003B (R_int, SOH, balancer state kept for the iOS app, there is no balancer)
- System service (0x0002): 0x0020-0x0026 (firmware, heap, uptime, IP (neutral), topology, solar, Victron scan)
- Control service (0x0003): 0x0030-0x0038 (commands, authenticated write for mutations; 0x0034, 0x0035, 0x0037 are neutralised)

Pattern: packed struct, UUID, read/write callback, entry in `s_X_chr_defs[]`,
notification from the service timer.

## Anti-Patterns

- No blocking calls (sleep, mutex wait over 100 ms) in a periodic callback
- Keep the terminating empty entry of `ble_gatt_chr_def[]` arrays
- Do not hardcode stack sizes: use Kconfig
- Do not rely on LOGD in critical paths (filtered out by default)
