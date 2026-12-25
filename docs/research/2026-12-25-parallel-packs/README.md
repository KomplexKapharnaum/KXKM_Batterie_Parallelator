# Parallel packs: sources of the 2026-12-25 watch

Lists of the sources opened for the closing policy of `bmu_protection`
(voltage window, group closing, return thresholds, stray channel). URLs,
titles and dates only: the conclusions drawn from them are in
`firmware-idf/CLAUDE.md` and in the commit messages of `refonte/firmware`.

- `sources-connection.md`: paralleling rules, inrush, reconnection
- `sources-hw-architecture.md`: ideal diodes, breakers, INA237 alert
- `sources-ocv-equalization.md`: OCV, relaxation, equalization current
- `sources-protection-logic.md`: latches, hysteresis, limiter modules
- `closing-current.py`, `closing-current.out.txt`: parametric estimate
  of the equalization current at closing, and its output

Not bench-validated: the channel resistance and the closing current
remain to be measured on the board.
