---
name: parallel-pack-hw-architecture-watch
description: Hardware architectures for paralleling battery packs (ideal diode, hot swap, breaker, precharge, fuses, INA237 alert, IRF4905, TCA9535), URLs opened and fetch pitfalls (2026-12-25)
metadata:
  type: reference
---

Watch done 2026-12-25. Software connection rules are in `sources-connection.md`.

Pitfalls: analog.com and mouser.com PDFs time out ("No data for 30s"); arrow-watermarked mirrors (chipdip, distrelec, bdtic) work. PDFs: WebFetch saves them, Read with `pages`. patents.google 503 that day.

Opened:
- https://www.ti.com/lit/ds/symlink/ina237.pdf (SBOSA20A, 2022-05)
- https://www.infineon.com/dgdl/irf4905pbf.pdf?fileId=5546d462533600a4015355e32165197c (Rev 2.2, 2026-07-23)
- https://www.ti.com/lit/ds/symlink/tca9535.pdf (SCPS201F, 2026-09)
- https://www.ti.com/lit/ds/symlink/tps3823.pdf (SLVS165O, 2025-03)
- https://www.ti.com/lit/ds/symlink/lm74700-q1.pdf (SNOSD17G, 2020-12)
- https://www.ti.com/lit/ds/symlink/lm7480-q1.pdf (SNOSD95C, 2020-12)
- https://www.ti.com/lit/ds/symlink/lm5069.pdf (SNVS452G, 2020-01)
- https://www.bdtic.com/download/linear/LTC4359.pdf (4359f)
- https://static.chipdip.ru/lib/358/DOC033358001.pdf (LTC4368 Rev C)
- https://media.distrelec.com/Web/Downloads/_t/ds/Linear_Technology_LTC4370_eng_tds.pdf (4370f)
- https://www.infineon.com/assets/row/public/documents/24/42/infineon-designing-with-power-mosfets-applicationnotes-en.pdf (V1.1, 2022-02-10)
- https://www.vishay.com/docs/48468/_ms8772259-1810-didyouknow-rs_rh-nh.pdf (MS8772259-1810)
- https://www.victronenergy.com/media/pg/The_Wiring_Unlimited_book/en/dc-wiring.html
- https://www.mdpi.com/1996-1073/11/2/309 (2018-02-01)

Not opened: https://patents.google.com/patent/US20140009106 (bleed/precharge before paralleling), https://assets.nexperia.com/documents/application-note/AN50006.pdf.
Gap: no peer-reviewed source opened on resistor precharge between parallel packs.
