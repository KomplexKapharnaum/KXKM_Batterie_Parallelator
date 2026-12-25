# CLAUDE.md

iPhone companion app of the KXKM BMU (up to 32 channels, 16 in practice). It
talks to the BMU over Bluetooth Low Energy only, for field technicians. No
network, no external dependency, iOS 17 minimum. It is never a safety device:
protection lives in the firmware.

The rewrite is in two slices. Slice 1 (this code) is the foundation: protocol,
domain, link, journal, tests and a placeholder screen. Slice 2 is the screens.

## Build and test

The project is described by `project.yml`; regenerate it, do not edit the
`.pbxproj`.

```sh
cd iosApp
xcodegen generate
xcodebuild -project KXKMBmu.xcodeproj -scheme KXKMBmu \
  -destination 'platform=iOS Simulator,name=iPhone 17e' build
xcodebuild -project KXKMBmu.xcodeproj -scheme KXKMBmu \
  -destination 'platform=iOS Simulator,name=iPhone 17e' test
```

Swift 6 language mode with complete strict concurrency.

## Architecture

| Folder | Content | Imports |
|--------|---------|---------|
| `KXKMBmu/Protocol` | value types, decoders, the only encoders, CRC | Foundation |
| `KXKMBmu/Domain` | park state, channel status, command state machine, texts | Foundation |
| `KXKMBmu/Bluetooth` | `BMUTransport`, CoreBluetooth and simulated transports, `BMUSession` | only `CoreBluetoothTransport` imports CoreBluetooth |
| `KXKMBmu/Audit` | JSON-lines journal, 12-month purge, CSV export, observer | Foundation |
| `KXKMBmu/App` | entry point and placeholder screen | SwiftUI |

`Protocol` and `Domain` must not import CoreBluetooth or SwiftUI.

- `BMUSession` (`@MainActor @Observable`) holds all the sequencing: pairing
  probe, initial and periodic reads (2 s live, 10 s slow), subscriptions, CRC
  pairing of 0x003C/0x003D, command writes, journal. Time comes from an injected
  clock and `tick()`, so tests drive it with `SimulatedTransport`.
- A transport does no sequencing. A disconnection asked for by the app produces
  no event.
- Screens read `session.state` (`ParkState`), `status(of:)`, `alerts`,
  `session.tracker`, and take their French texts from `Catalog`.
- A command is `request()` (returns what to confirm) then `confirm()`. Nothing
  is written otherwise. One command at a time, except OFF, which only needs a
  link and supersedes a pending ON of the same channel.

## Rules that must not regress

- A decoder never returns a default value: typed `DecodeError`, or
  `.unknown(raw)` for a future enumeration value.
- "Not available" is not zero (voltage 0, switch count 0xFF, SOH confidence 0,
  `valid` 0).
- "Cut" or "connected" comes from a reading, and only when 0x0010 and 0x003D
  agree. A cut is verified on a reading made at least 2 s after the result.
- No encoder for thresholds, WiFi, MQTT or the device name. No acknowledge of
  ERROR or fleet overload.
- Every frame constant cites `docs/ble-protocol.md` or the firmware.
- UI texts in French; code and comments in English.

## Reference frames

`firmware-idf/test/frames/ble_frames_v1.json` is the decoder contract. It is
referenced by path (no copy) by the test bundle and, in Debug only, by the app
for the simulated transport. The file does not give the service of a UUID:
entries with `voltage_mv` belong to the Battery service.

## Not verified

Checked on the simulator only. Nothing was run on an iPhone or against a board:
scan and names, pairing dialog and ATT security errors, detection of a BMU that
forgot the phone, MTU and truncated notifications, long reads, timings with 16
batteries, background and foreground behaviour, state restoration.

A build on a simulator in Debug uses the simulated BMU and says so on screen; a
Release build has no simulated data.
