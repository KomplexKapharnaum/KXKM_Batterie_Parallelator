---
name: bms-protection-logic-oss-products
description: Second pass on BMS protection state machines and parallel current-limiter modules (VESC, diyBMS, ENNOID, pack-bms, REC, JK, JBD, Pylontech, Batrium), opened URLs and pitfalls (2026-12-25)
metadata:
  type: reference
---

Watch done 2026-12-25. URLs only. Complements `sources-connection.md`.

Opened:
- https://raw.githubusercontent.com/vedderb/vesc_bms_fw/master/bms_if.c
- https://raw.githubusercontent.com/stuartpittaway/diyBMSv4ESP32/master/ESPController/src/Rules.cpp
- https://raw.githubusercontent.com/stuartpittaway/diyBMSv4ESP32/master/ESPController/src/main.cpp (first 100k chars only)
- https://raw.githubusercontent.com/EnnoidMe/ENNOID-BMS-Firmware/master/Modules/Src/modPowerElectronics.c (and modOperationalState.c)
- https://raw.githubusercontent.com/Lin-Chai49/pack-bms/main/src/bms.c (and repo README)
- https://github.com/jsivolt/BMS_demo (README only)
- https://www.rec-bms.com/datasheet/UserManual_REC_MS.pdf (error table p.13-15)
- https://www.jkbms.com/wp-content/uploads/2026/10/JK-BLMK-5A-V3.0-Battery-Parallel-Module-Manual.pdf (p.6-11)
- https://www.jkbms.com/wp-content/uploads/2024/06/JK-BMS-User-Manual-for-PB-series-jkbms.com_.pdf (PDF p.15, p.25)
- https://lifepo4.com.au/wp-content/uploads/2021/06/jbd_200a_bms_manual1.pdf (p.4-6)
- https://fortepowertech.com.au/wp-content/uploads/2026/01/5PMPA08-20078_US5000_V1.2_20251208.pdf (p.29, 33-34)
- https://www.batrium.com/pages/understanding-the-cellmon-advanced-configuration
- https://www.dalybms.com/news/specification-of-shunt-current-limiting-module/ (and -4/)

Pitfalls: diysolarforum and manuals.plus return 403; shozibrahman/dual-6s-hotswapable-battery-system returns 404; vendor PDFs need Read with `pages`.
Note: a search on "parallel battery packs ESP32" surfaces the caller's own project page; exclude it from peer comparisons.
Gaps: no published limiter schematic; no JBD parallel-module manual found.
