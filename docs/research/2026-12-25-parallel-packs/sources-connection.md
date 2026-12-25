---
name: parallel-pack-connection-watch
description: Sources opened on paralleling battery packs (inrush, voltage window, closing order, fault reconnect), URLs and fetch pitfalls (2026-12-25)
metadata:
  type: reference
---

Watch done 2026-12-25. URLs, titles, dates only.

Pitfall: WebFetch cannot read most PDFs (FlateDecode) but saves them; Read the saved path with `pages` (works).

Opened:
- https://nuvationenergy.com/wp-content/uploads/2022/05/Nuvation-Grid-Battery-Controller-Software-Reference-Manual-1.pdf (2018-10-08; section 3.3 connection policy, p.9-10)
- https://nuvationenergy.com/wp-content/uploads/2024/06/Nuvation-Energy-Multi-Stack-Controller-Product-Manual_r3.2.pdf (2024-06-13)
- https://trek.systems/wp-content/uploads/2025/04/109358-Lynx_Smart_BMS-pdf-en.pdf (rev 12, 02/2025; ch.8 = PDF p.29-33)
- https://www.orionbms.com/manuals/pdf/parallel_strings.pdf (undated, ~2012)
- https://www.mdpi.com/1996-1073/14/10/2841 (2021-05-14, Chou et al.)
- https://www.mdpi.com/2079-9292/10/12/1448 (2021-06-17, Lim et al.)
- https://static.elitesecurity.org/uploads/3/9/3960353/_experimental_evaluation_of_paral.pdf (Bruen & Marco, JPS 310, 2016)
- https://raw.githubusercontent.com/foxBMS/foxbms-2/master/src/app/application/bms/bms.c (and config/bms_cfg.h)
- https://raw.githubusercontent.com/dalathegreat/Battery-Emulator/main/Software/src/devboard/safety/parallel_safety.cpp
- https://raw.githubusercontent.com/LibreSolar/bms-firmware/main/app/src/bms_common.c
- https://www.ti.com/lit/ug/sluuby2b/sluuby2b.pdf (rev May 2022; OCDL p.41-42)
- https://www.victronenergy.com/media/pg/Lithium_SuperPack_NG/en/troubleshooting.html
- https://www.victronenergy.com/media/pg/The_Wiring_Unlimited_book/en/battery-bank-wiring.html
- https://polinovel.com/wp-content/uploads/2022/10/User-Manual-Polinovel-Lithium-Battery-2022.pdf (2022-09)
- https://mitsubishicritical.com/wp-content/uploads/2025/06/CD-Battery-Condensed-Installation-Operating-Procedures-MR-PLP-PLM.pdf (C&D 41-6965, 2023-07)

Not opened (leads): https://www.researchgate.net/publication/339148278 (inrush estimation, hot swap).
Gaps: no source for closing a voltage group simultaneously under load; no majority-group-first rule.
