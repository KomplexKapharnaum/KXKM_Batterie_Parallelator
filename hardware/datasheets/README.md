# Datasheet caches

`extracted/INA237.json` : hand-read cache of the TI INA237 datasheet
(SBOSA20A, May 2022), shaped like the `datasheets` skill cache and the
`AMS1117-3.3.json` precedent of `reed-relay-tester`. Status: DRAFT, pending
validation by the PI against the PDF (the date will be written in
`source.note`).

The PDF itself is not committed (third-party document in a shared
repository). Fetch it again and check the hash:

    curl -L -o INA237.pdf https://www.ti.com/lit/ds/symlink/ina237.pdf
    shasum -a 256 INA237.pdf   # bd31a3a82fb8e946d22607fbc0ba830c55bb5179bf91b54a9269fe5c17039c19

The INA237 is a digital monitor: the family property `gain` is absent
(`gain_error_max_pct` is given instead) and the full scale is given per
ADCRANGE (`vsense_fs_adcrange0/1`).
