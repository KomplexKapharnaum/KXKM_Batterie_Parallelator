# BMU BLE protocol

Format version 1 (the first byte of the park characteristics). Source of truth:
`firmware-idf/components/bmu_ble/`, `bmu_ble_victron_gatt/`,
`bmu_types/include/bmu_ble_wire.h`. Reference frames produced by that code:
`firmware-idf/test/frames/ble_frames_v1.json` (`make frames` in
`firmware-idf/test`; `make ci` fails if the file and the code differ).

Not verified on a board or with a phone: everything here is checked on the host
only.

All integers are little-endian, structures are packed.

## Changes since the first version of format 1

Byte layouts, lengths, UUIDs, handles and enum values are unchanged. What
changes for an application:

| Item | Before | Now |
|------|--------|-----|
| 0x003E read | open | authenticated link only |
| 0x003E notification | every subscriber | authenticated subscribers only |
| Channel flag 0x08, 0x003B bit 2, park flag 0x08 | cleared by itself (low current, silent sensor) | holds until confirmed on the screen or reboot |
| Channel flag 0x10 | waiting for the low return threshold | waiting for the low return (cause 1) or the high return (cause 2) |
| Cause of the last cut after an overvoltage | set at the cut | set only if a re-read confirms it; else 0 |
| Service Changed | never | indicated to bonded devices at each boot |

## Discovery

| Item | Value |
|------|-------|
| Advertised name and GAP name | `KXKM-BMU-<device name>-XXXX` |
| `XXXX` | last two bytes of the chip Bluetooth MAC (`esp_read_mac(ESP_MAC_BT)`), upper-case hexadecimal |
| Length | 26 characters at most; `KXKM-BMU-<device name>` is cut from the end, the suffix is always kept (12 characters of device name fit) |
| Empty device name | `KXKM-BMU-XXXX` |
| Scan response | 128-bit UUID of the Battery service |

The same name is shown on the BMU screen (top left). The device name is read at
boot: a rename over 0x0038 shows up after a reboot.

When the Victron Instant Readout advertising is running (it needs a 32-digit
key in `CONFIG_BMU_VICTRON_BLE_KEY`, empty by default), the advertising data
rotates every 500 ms: full name as above, then two Victron slots with a
6-character name, `K-XXXX`, so that it fits next to the manufacturer data.
`K-XXXX` is not a prefix of the full name: match on the Battery service UUID,
not on the name.

After a firmware update, bonded devices are told to rediscover the services
("Service Changed", at each boot). Not verified with a phone: if the Park
service is missing, forget the device in the phone settings and pair again.

## Links and security

- At most 3 simultaneous links (`CONFIG_BMU_BLE_MAX_CONNECTIONS`). With 3, the
  BMU stops advertising.
- At most 3 bonded devices (`CONFIG_BT_NIMBLE_MAX_BONDS`, published in 0x003E).
  A full table refuses a new device.
- Pairing: LE Secure Connections, 6-digit code shown on the BMU screen, only in
  the window opened from the screen (60 s). The code is valid 30 s. Three failed
  codes close the window.
- A link that is not paired is dropped after 30 s, or after 5 s when the window
  is closed and a bonded device is connected.
- **Reads are open**, without pairing, **except 0x003E**, which needs an
  encrypted, authenticated link with a 16-byte key, to read and to be notified.
  Of the pairing state, an unpaired device only sees "window open" (bit 0x10 of
  0x003C). Do not read 0x003E before pairing: the security request it triggers,
  with the window closed, gets the link dropped.
- **Every write** needs the same authenticated link (ATT error 0x05, 0x0C or
  0x0F otherwise).
- No BLE write acknowledges an ERROR or a fleet overload: screen only.

## UUIDs

BMU services: `4B584B4D-SSSS-4B4D-424D-55424C450000`, `SSSS` below.
SmartShunt service: `68C100SS-B17F-4D3A-A290-34AD6499937C`.

The services are registered in this order: Battery, System, Control,
SmartShunt, Park. New characteristics go at the end of the Park service so that
no existing handle moves.

Flags: R = read, N = notify, W = write (authenticated).

## Notifications

- The stack sends to the links that subscribed, and only to them; 0x003E only
  to the authenticated ones.
- A notification carries at most MTU - 3 bytes (20 with the default MTU of 23);
  a longer value is **truncated**. Negotiate a larger MTU (the firmware
  prefers 256) or treat a short notification as "changed" and read the value.
- A long read is served in fragments and the value is rebuilt for each of them:
  a long table can mix two instants.
- The periodic timers run only while at least one link is connected.
- No notification is sent for the state that existed before the subscription:
  read once after subscribing.

| Characteristics | When |
|-----------------|------|
| 0x0010-0x002F (present channels), 0x003A, 0x003B | every 1 s |
| SmartShunt 11, 12, 13, 14, 17 | every 1 s |
| 0x0021, 0x0025 | every 10 s |
| 0x003C, 0x003D, 0x003E | on change, checked every 1 s |
| 0x0033 | on each command, to the writing link only; see "Command status" |
| 0x0035, SmartShunt 15, 16 | declared notifiable, never notified |

## Battery service (0x0001)

Channel `i` (0 to 31) is slot `i`: board `i / 4`, channel `i % 4`. It is shown
as battery `i + 1`.

### 0x0010 + i, R N, 18 bytes

Reading a channel at or above the channel count returns ATT error 0x01.

| Offset | Type | Field | Unit, meaning |
|--------|------|-------|---------------|
| 0 | i32 | voltage_mv | mV. 0 = no measurement |
| 4 | i32 | current_ma | mA, positive = discharge (sign not verified on the bench). Last known value |
| 8 | u8 | state | see "State" |
| 9 | i32 | ah_discharge_mah | mAh since boot |
| 13 | i32 | ah_charge_mah | mAh since boot |
| 17 | u8 | nb_switch | counted reconnections; 0xFF = not available |

### 0x0038, W, 1 byte

R_int measurement: channel 0-31, or 0xFF for all connected channels. Present
when `CONFIG_BMU_RINT_ENABLED`. ATT error 0x0D: bad length or channel. ATT
error 0x0E: less than 10 s since the previous request, or a measurement is
running. An accepted request is only queued; the protection can still refuse
silently. These ATT errors are not recorded in 0x003E.

### 0x0039, R, 11 bytes per channel, no count byte

| Offset | Type | Field | Unit |
|--------|------|-------|------|
| 0 | u16 | r_ohmic | 0.1 mOhm |
| 2 | u16 | r_total | 0.1 mOhm |
| 4 | u16 | v_load | mV |
| 6 | u16 | v_ocv | mV |
| 8 | i16 | i_load | mA |
| 10 | u8 | valid | 1 or 0 |

All zero = never measured.

### 0x003A, R N, 7 bytes per channel, no count byte

| Offset | Type | Field | Meaning |
|--------|------|-------|---------|
| 0 | u8 | soh_pct | 0-100. Unvalidated estimate |
| 1 | u16 | r_ohmic | 0.1 mOhm |
| 3 | u16 | r_total | 0.1 mOhm |
| 5 | u8 | rint_valid | 1 or 0 |
| 6 | u8 | confidence | 100 = SOH available, 0 = not available |

### 0x003B, R N, 1 + 2 x n bytes

u8 count `n`, then per channel: u8 flags (bit 2, 0x04: conducting out of
command; other bits 0), u8 always 100 (ignore).

0x003A and 0x003B exist when `CONFIG_BMU_BLE_SOH_ENABLED`.

## System service (0x0002), read only

| UUID | Flags | Format |
|------|-------|--------|
| 0x0020 | R | firmware version, ASCII, no terminator |
| 0x0021 | R N | u32 free heap, bytes |
| 0x0022 | R | u32 seconds since boot |
| 0x0023 | R | neutralised (no IP network): ASCII `disconnected` |
| 0x0024 | R | u8 nb_ina (channels), u8 nb_tca (boards), u8 topology valid |
| 0x0025 | R N | solar charger, 15 bytes |
| 0x0026 | R | u8 count (4 at most), then 19 bytes per Victron device seen |

0x0025:

| Offset | Type | Field | Unit |
|--------|------|-------|------|
| 0 | i16 | battery voltage | mV |
| 2 | i16 | charge current | mA |
| 4 | u16 | panel voltage | mV |
| 6 | u16 | panel power | W |
| 8 | u8 | charge state | VE.Direct CS code |
| 9 | u8 | error code | 0 = none |
| 10 | u32 | yield today | Wh |
| 14 | u8 | valid | 0 = no VE.Direct data, every field is 0 |

Values above 32.767 V / A (i16) or 65.535 V (u16) do not fit.

0x0026, per device: u8 record type (1 solar, 2 battery, 3 inverter, 4 DC-DC),
6 bytes address (as received), u8 decrypted, 10 bytes data (zero if not
decrypted), i8 RSSI (always 0).

## Control service (0x0003)

| UUID | Flags | Content |
|------|-------|---------|
| 0x0030 | W | ON/OFF: 2 bytes, channel, 0 = OFF, other = ON |
| 0x0031 | W | actions: 1 or 2 bytes, channel, action (0 if absent) |
| 0x0032 | W | thresholds: neutralised, ATT error 0x03 (compile-time) |
| 0x0033 | R N | status of the last command, 3 bytes |
| 0x0034 | W | WiFi: neutralised, ATT error 0x03 |
| 0x0035 | R N | WiFi status: neutralised, 50 zero bytes |
| 0x0036 | R W | channel labels |
| 0x0037 | R W | MQTT: neutralised, read 48 zero bytes, write ATT error 0x03 |
| 0x0038 | R W | device name |

0x0036 read: u8 count, then 9 bytes per channel (8 characters at most, zero
padded). Write: channel, then 1 to 8 bytes of text (2 to 10 bytes in all).

0x0038 read: 32 bytes, zero padded. Write: 1 to 32 bytes, `A-Z a-z 0-9 _ -`.
The status reports success even if the name was rejected: read it back.

ON commands: one per 1 s per link (also action 4). OFF is never limited.

### 0x0031 actions

| Action | Effect | Channel byte |
|--------|--------|--------------|
| 0 | reset the counter of a channel, lift LOCKED, reintegrate a set-aside channel | channel |
| 1 | lift every LOCKED | ignored |
| 2 | declare the board of this channel removed | channel |
| 3 | reset the latch store (lost or unreadable) | ignored |
| 4 | charge the fleet: lift the return threshold of the eligible channels | ignored |

Any other action: status result 1.

### 0x0033 command status

| Offset | Type | Field |
|--------|------|-------|
| 0 | u8 | last_cmd: 0 ON/OFF, 1 action (0x0031), 2 thresholds, 3 WiFi, 4 channel label, 5 MQTT, 6 device name |
| 1 | u8 | channel, 0xFF if none. **After action 4: the number of channels concerned** (0 when refused) |
| 2 | u8 | result: 0 done, 1 invalid channel or action, 2 locked (ERROR, LOCKED, fleet overload, set aside), 3 refused or failed, 4 pending |

The value is shared by all links; its value at boot is `00 FF 00`. It is
notified to the link that wrote the command, if subscribed, before the write
response. Result 4 (ON while the bus is open) is followed by a second
notification with the final result (0, 2 or 3), at the latest after the
reconnection delay, to the same link if it is still connected. A write that
fails with an ATT error for its length is not recorded.

For OFF, result 0 means the opening was commanded and read back. It does not
prove that no current flows (forced channel).

## SmartShunt emulation (`68C10001-...`), read only

| SS | Flags | Type | Content |
|----|-------|------|---------|
| 11 | R N | u16 | mean voltage of connected channels, 0.01 V; 0 if none |
| 12 | R N | i16 | current: always 0 |
| 13 | R N | u16 | state of charge from voltage, 0.01 %, between the low and high cut of the compiled profile |
| 14 | R N | i32 | discharged Ah of the fleet, 0.1 Ah |
| 15 | R N | u16 | time to go: always 0xFFFF (not available) |
| 16 | R N | i16 | ambient temperature, 0.01 K; 0 = no sensor; **saturated at 32767 = 54.52 degC or more** |
| 17 | R N | u16 | alarms: bit 0 low voltage, 1 high voltage, 3 above 60 degC, 4 a channel in ERROR, 5 a channel LOCKED |
| 20 | R | text | `KXKM BMU` |
| 21 | R | text | device name |

The alarm of bit 3 uses the real temperature, not the saturated field.
Compatibility with VictronConnect or any Victron device is **not established**.

## Park service (0x0004), R N, no pairing needed

### 0x003C summary, 18 bytes

| Offset | Type | Field |
|--------|------|-------|
| 0 | u8 | version = 1 |
| 1 | u8 | park flags |
| 2 | u8 | lost boards awaiting confirmation, one bit per board |
| 3 | u8 | most loaded channel at the latched fleet overload; 0xFF if none or unknown (after a reboot) |
| 4 | u8 | chemistry: 0 Li-ion 7S, 1 LiFePO4 8S |
| 5 | u16 | low cut, mV |
| 7 | u16 | high cut, mV |
| 9 | u16 | return threshold after undervoltage, mV |
| 11 | u16 | reversible current threshold, mA |
| 13 | u16 | error current threshold, mA |
| 15 | u8 | number of channels |
| 16 | u16 | CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF, no reflection) of the whole 0x003D value |

Park flags:

| Bit | Meaning |
|-----|---------|
| 0x01 | fleet overload latched: everything stays open until acknowledged on the screen |
| 0x02 | latch store lost: nothing closes (action 3) |
| 0x04 | a removed board awaits confirmation (action 2, any channel of a board set in byte 2) |
| 0x08 | automatic closing suspended (latched alert on a channel). Short suspensions of about 1.5 s after an opening are not published |
| 0x10 | pairing window open |
| 0x20 | a channel is open for an R_int measurement |

Compare the CRC with the 0x003D value read; on a mismatch, read both again.

### 0x003D channels, 2 + 5 x n bytes (162 at most)

u8 version = 1, u8 `n`, then per channel:

| Offset | Type | Field |
|--------|------|-------|
| 0 | u8 | state |
| 1 | u8 | channel flags |
| 2 | u8 | cause of the last cut (RAM, lost at reboot) |
| 3 | u8 | cause of the ERROR latch; 0 if not in ERROR or unknown |
| 4 | u8 | counted reconnections, saturated at 255 |

Channel flags:

| Bit | Meaning |
|-----|---------|
| 0x01 | operator stop |
| 0x02 | opening not confirmed: may still conduct |
| 0x04 | set aside after failed closings |
| 0x08 | conducting out of command (forced jumper or stuck MOSFET). **Latched**: stays with no current until "marche forcee terminee" on the screen, or a reboot; no BLE command clears it. It may then be commanded closed (manual ON). Its absence does not prove anything below 500 mA |
| 0x10 | waiting for a return threshold: the low one (cause of the last cut 1, undervoltage) or the high one (cause 2, overvoltage: 28.9 V Li-ion 7S, 28.0 V LiFePO4 8S, not published) |
| 0x20 | ON accepted, waiting for the group |
| 0x40 | present on the bus (sensor ready, board answering) |
| 0x80 | held open: sensor or board silent |

State: 0 CONNECTED, 1 DISCONNECTED, 2 RECONNECTING (commanded closed), 3 ERROR,
4 LOCKED. DISCONNECTED does not prove the path is open: check flags 0x02 and
0x08.

Cut and ERROR cause: 0 none or unknown, 1 undervoltage, 2 overvoltage,
3 overcurrent, 4 voltage jump, 5 imbalance, 6 sensor changed, 7 hotplug hold,
8 topology, 9 operator, 10 fleet overload, 11 too many cuts, 12 closing not
confirmed, 13 R_int measurement.

### 0x003E last refusal and pairing, 11 bytes (authenticated)

R N, flags read-encrypted and read-authenticated. Subscribing does not send the
current value: read it once after pairing.

| Offset | Type | Field |
|--------|------|-------|
| 0 | u8 | version = 1 |
| 1 | u8 | refusal counter: 0 = no refusal since boot, +1 per refusal, 255 is followed by 1 |
| 2 | u8 | command of the refusal (`last_cmd` of 0x0033), 0xFF if none |
| 3 | u8 | channel of the refusal, 0xFF if none |
| 4 | u8 | cause |
| 5 | u8 | pairing window open (1/0) |
| 6 | u16 | seconds left in the window, 0 when closed |
| 8 | u8 | failed codes of the current or last window |
| 9 | u8 | bonded devices |
| 10 | u8 | bond capacity |

Neither the pairing code nor any peer address is ever published.

The refusal is the last one over **all links**; refusals of screen commands are
not recorded. It is stored before 0x0033 is notified, so read 0x003E on a
result 1, 2 or 3 and compare the counter. The cause is a diagnosis made when
the command is answered; it takes part in no decision.

| Cause | Meaning |
|-------|---------|
| 0 | none |
| 1 | channel in ERROR |
| 2 | channel LOCKED or reconnection counter exceeded |
| 3 | fleet overload latched |
| 4 | latch store lost |
| 5 | topology invalid or channel absent |
| 6 | voltage out of range |
| 7 | voltage gap to the bus outside the window |
| 8 | reconnection delay running |
| 9 | channel set aside |
| 10 | hotplug hold |
| 11 | R_int measurement running on the channel |
| 12 | a channel conducts out of command. Not produced by any BLE command |
| 13 | ON rate limit |
| 14 | nothing concerned (no channel to charge, store already sound, board still answering) |
| 15 | unknown (no answer, I2C write failed, measurement missing, request replaced or cancelled) |
| 16 | current out of range |
| 17 | invalid channel or action, or neutralised characteristic |

## Victron Instant Readout advertising

Manufacturer data, company 0x02E1, AES-CTR encrypted, 18 bytes. Battery record
(plain, 10 bytes): remaining Ah u16 (**always 0xFFFF**: the firmware knows no
capacity), voltage u16 0.01 V, current i16 0.1 A, state of charge u16 0.1 %
(between the low and high cut of the profile), consumed Ah u16 0.1 Ah. When no
data is available the ten encrypted bytes are zeros. Compatibility with real
Victron devices is **not established**.

## Known limits

- 3 links; a stranger reconnecting in a loop can occupy them.
- An unpaired link is dropped after 30 s (5 s, see above), even if it only
  reads.
- The status, the last refusal and the R_int request interval are shared by all
  links.
- Notifications are best effort: with many channels and several subscribers the
  stack may run out of buffers. Not measured on a board.
