# MOSFET board gate drive: VGS above the absolute maximum (2026-12-25)

Modification note. No KiCad file was changed. Nothing was measured on a board
and nothing was simulated.

**Status: the fix is not cleared for use with batteries.** It brings VGS within
rating (static calculation). Its behaviour under current, on a capacitive bus
and at turn-off under load is not verified: stage 2 of section 4 is mandatory,
and the bus capacitance (section 2.6) has to be provided by the owner.

## 0. Sources

Schematics (paths from the repository root):

| Id | File | Role |
|----|------|------|
| SCH-A | `hardware/pcb-bmu-v2/BMU_switch_mosfet/BMU_switch_mosfet.kicad_sch` | switch board, BC847CLT1G |
| SCH-B | `hardware/PCB/PCB BMU v2.0/BMU_switch_mosfet/BMU_switch_mosfet.kicad_sch` | switch board, older copy |
| SCH-C | `hardware/pcb-bmu-v2/BMU_switch_mosfet.kicad_sch` | switch board, BC337 through-hole |
| SCH-M | `hardware/pcb-bmu-v2/BMU v2.kicad_sch` with sheets `batteries.kicad_sch`, `I2C.kicad_sch` | mother board |

Datasheets (downloaded from the manufacturer and read):

| Id | Part | Document |
|----|------|----------|
| DS1 | IRF4905S (D2PAK) | Infineon / IR, PD-97034, dated 8/5/05 |
| DS2 | BC847 | onsemi BC846ALT1/D, rev. 21 |
| DS3 | MMSZ12T1G | onsemi MMSZ2V4T1/D, rev. 13 |
| DS4 | CRCW resistors | Vishay, document 20035, rev. 14-Apr-2026 |
| DS5 | MCP16331 | Microchip DS20005308C |

## 1. Finding

### 1.1 Circuit (SCH-A)

The board switches one battery channel with two back-to-back groups of four
P-channel IRF4905STRLPBF (D2PAK), drains tied together on `/Drain`.

| Net | Nodes | Meaning |
|-----|-------|---------|
| `/+BATT_IN` | sources of Q2, Q3, Q4, Q5; R2.2; U2 pins 1-10 | group 1 source |
| `Net-(Q1-C)` | Q1 pin 3 (collector); gates of Q2-Q5; R2.1 | group 1 gate |
| `/+BATT OUT` | sources of Q7, Q8, Q9, Q10; R5.2; U3 pins 1-10 | group 2 source |
| `Net-(Q10-G)` | Q11 pin 3 (collector); gates of Q7-Q10; R5.1 | group 2 gate |
| `GND` | Q1 pin 2, Q11 pin 2 (emitters); R1.2; U1.1 | |
| `/CMD_Switch_bat` | U1.2; R1.1; R3.2; R4.2 | command |
| `Net-(Q1-B)`, `Net-(Q11-B)` | R3.1 to Q1 pin 1; R4.1 to Q11 pin 1 | bases |

R1 to R5 are all 10 kΩ 0603. There is no zener, no divider and no collector
resistor on either gate net. The only command input of the board is
`/CMD_Switch_bat`.

### 1.2 Gate-source voltage with the channel closed

Q1 and Q11 saturate, so `VGS = -(Vbat - VCE(sat))`. VCE(sat) is at most 0.25 V
(DS2 p.2, IC = 10 mA, IB = 0.5 mA). The limit for the mounted package is
**VGS = ±20 V** (DS1 p.1, Absolute Maximum Ratings).

| Vbat | \|VGS\| | Above the 20 V limit |
|------|-------|----------------------|
| 24 V | 23.75 to 24.0 V | +3.75 V |
| 27 V | 26.75 to 27.0 V | +6.75 V |
| 30 V | 29.75 to 30.0 V | +9.75 V |

±20 V is an absolute maximum rating, not an operating condition. Beyond it the
manufacturer guarantees nothing: the gate oxide may fail at once or after time,
typically leaving the gate shorted or leaking. A board that works today is not
evidence that it is within rating. A failed MOSFET in one of the two groups may
leave a channel that no longer opens, or no longer closes.

### 1.3 The three schematic copies differ

| | SCH-A | SCH-B | SCH-C |
|-|-------|-------|-------|
| Transistors | Q1, Q11 BC847CLT1G | Q1, Q6 BC847 | Q1, Q6 BC337 |
| Footprint | SOT-23 | SOT-23 | TO-92 |
| Symbol pins | 1 B, 2 E, 3 C | **1 C, 2 B, 3 E** | 1 C, 2 B, 3 E |
| Gate network | as in 1.1 | same topology | same topology (nets renamed) |

DS2 p.1 gives the SOT-23 BC847 as **1 = base, 2 = emitter, 3 = collector**.
SCH-A is right. SCH-B keeps the BC337 pin numbering on a SOT-23 footprint, and
its `.kicad_pcb` routes it that way (Q1 pad 1 on the gate net, pad 3 on `GND`).

Consequence on a board built from SCH-B with a real BC847 (deduced from the
netlist and DS2, **not verified on hardware**): the base sits on the gate node,
the collector on `GND`. With the command low, current flows from the battery
through R2, base-emitter and R3 to the command net, and the base-collector
junction clamps the gate node near ground. The MOSFETs would then conduct
**regardless of the command**. The same VGS overstress applies.

Fabrication files do not tell which one was built:

- SCH-A folder: gerbers dated 2025-02-12; `jlcpcb/project.db` lists
  BC847CLT1G (LCSC C150094) for Q1 and Q11.
- SCH-B folder: gerbers dated 2025-01-13; `jlcpcb/project.db` lists Q1 and Q6
  with value "BC337", footprint SOT-23-3, LCSC C150094 (the BC847CLT1G number).
- SCH-C: the current `.kicad_pcb` has no track segment, but
  `hardware/pcb-bmu-v2/jlcpcb/gerber/` holds switch-board gerbers dated
  2025-01-06 (content not examined).

**How to tell on a board** (unpowered, continuity). Test **every board**, one by
one. Two independent checks on the SOT-23 transistor of each group (positions
read from the two `.kicad_pcb` files):

| Check | SCH-A layout | SCH-B layout |
|-------|--------------|--------------|
| From the R2 (R5) pad that reaches the MOSFET gates | the **single** leg (pin 3) | one of the **paired** legs (pin 1) |
| From `GND` (U1 pin 1) | one of the **paired** legs (pin 2) | the **single** leg (pin 3) |

Both checks must agree. If they show the SCH-B layout, do not connect a battery:
the fix below is then not enough, the transistor pinout must be reworked first,
which this note does not cover. If they disagree, or if the transistor is a
through-hole TO-92, stop.

The reference texts of R2 and R5 are hidden on the silkscreen in the A and B
PCB files, so locate parts by position, not by silk.

### 1.4 Not established

- No VGS measurement on any board; no damaged part identified.
- Which version was fabricated and assembled. The only hint found is in
  `hardware/CLAUDE.md`, two rows of its revision table, quoted as written:

  ```
  | BMU v1 | Manufactured | `PCB/` |
  | BMU v2 | Production-ready (ERC 0, BOM 107 composants, Gerbers JLCPCB) | `pcb-bmu-v2/` |
  ```

  SCH-B sits under `PCB/`, SCH-A under `pcb-bmu-v2/`. These rows say nothing
  about the switch board actually assembled.
- Which MOSFET date code and manufacturer are actually fitted.
- Whether boards already powered at 24-30 V have degraded gates.

## 2. Proposed fix

### 2.1 Circuit

For each of the two gate networks:

- **Zener across the gate-source resistor** (in parallel with R2, and with R5):
  cathode to the source (battery side), anode to the gate.
- **Series resistor Rs between the transistor collector and the gate node**
  (Q1 pin 3, Q11 pin 3). Rs limits the zener current.

```
  source (+BATT) ──┬──────┬───── S of 4 x IRF4905
                  R2    DZ (cathode up)
   gate node ──────┴──────┴───── G of 4 x IRF4905
                   │
                  Rs   (new)
                   │
                 Q1 collector ; emitter to GND
```

### 2.2 Zener voltage

Window: high enough for full enhancement, low enough to keep margin to 20 V.

- RDS(on) is specified at VGS = -10 V (20 mΩ max, DS1 p.2). DS1 has no
  RDS(on)-versus-VGS curve; Fig. 1 (p.3) shows output curves from -4.5 to
  -15 V. So 10 V is taken as the floor.
- **MMSZ12T1G**, SOD-123, 500 mW: VZ = 11.2 to 12.7 V at 1 mA (DS3 p.2),
  25 °C. Margin to 20 V: 7.3 V. The typical temperature coefficient at 12 V
  read from DS3 p.4 (Fig. 1 and 2) is about +7.6 mV/°C (about +0.46 V at 85 °C).
- A 15 V zener (14.25 to 15.75 V at 5 mA) would leave only about 4 V of margin
  for a resistance gain that DS1 does not quantify. Not proposed.

### 2.3 Values: two variants

| | **A (recommended)** | B (faster opening) |
|-|---------------------|--------------------|
| Rs (two, one per group) | 10 kΩ 1 %, 0603, e.g. CRCW060310K0FKEA | 4.7 kΩ 1 %, 0805, e.g. CRCW08054K70FKEA |
| R2, R5 | unchanged, 10 kΩ | replaced by 4.7 kΩ 1 %, 0603, e.g. CRCW06034K70FKEA |
| Zener (two) | MMSZ12T1G | MMSZ12T1G |

Ratings at 70 °C (DS4 p.1-2, standard operation): 0603 0.10 W, 0805 0.125 W.

In both variants Rs equals the gate-source resistor, so if the zener is missing
or open the divider still limits the gate to about 15 V at 30 V. This does not
hold for a shorted zener (VGS = 0, channel stays open).

The trade-off: A consumes least and keeps R2/R5. B halves the opening energy
(section 2.5) for about 4 mA more per channel than A at 30 V, two more
resistors to replace, and a higher command voltage for the datasheet saturation
guarantee (section 2.4).

### 2.4 Closed channel, permanent (nominal values, per group)

| | A 24 V | A 30 V | B 24 V | B 30 V |
|-|--------|--------|--------|--------|
| VGS magnitude | 11.95 V | 12.0 V | 11.95 V | 12.0 V |
| Transistor collector current | 1.19 mA | 1.79 mA | 2.54 mA | 3.81 mA |
| Zener current | 0 | 0.59 mA | 0 | 1.26 mA |
| Zener dissipation | 0 | 7.1 mW | 0 | 15 mW |
| Rs dissipation | 14 mW | 32 mW | 30 mW | 68 mW |
| R2 / R5 dissipation | 14 mW | 14 mW | 30 mW | 31 mW |
| Transistor dissipation | 0.12 mW | 0.18 mW | 0.25 mW | 0.38 mW |

At 24 V with a nominal 12 V zener, the Rs/R2 divider alone sets VGS.

Over 24-30 V with resistor tolerance, VZ 11.2-12.7 V and VCE 0-0.25 V, both
variants give **\|VGS\| = 11.2 to 12.7 V**. Worst case, variant A: 1.90 mA
collector, 8.9 mW zener, 36 mW Rs. Variant B: 4.04 mA, 19 mW, 76 mW.
\|VGS\| stays at or above 10 V down to Vbat = 20.3 V.

Drain from the battery per channel (both groups, zener and resistor current
included; base current from the command not counted):

| Vbat | As drawn | A | B |
|------|----------|---|---|
| 24 V | 4.80 mA | 2.39 mA (-2.41) | 5.09 mA (+0.29) |
| 30 V | 6.00 mA | 3.58 mA (-2.42) | 7.62 mA (+1.62) |

Variant A **reduces** the closed-channel consumption. As drawn, R2 and R5 also
dissipate up to 90 mW each at 30 V in an 0603, close to a 0.10 W rating (the
rating of the fitted part was not checked).

Transistor saturation: the datasheet guarantees VCE(sat) at IC/IB = 20
(DS2 p.2), with `IB ≈ (V_CMD - 0.7 V) / 10 kΩ`. That ratio is the test
condition of the guarantee, not a threshold at which the transistor leaves
saturation. The guarantee covers variant A for V_CMD ≥ 1.65 V and variant B for
V_CMD ≥ 2.72 V. **V_CMD is not established**: the firmware command goes from the
expander through D2 (1N4148W), so about 3.3 V less a diode drop, also loaded by
an LED. At 2.0 V the worst-case ratio is 15 for A and 31 for B (outside the
guarantee). Measure V_CMD, and for B check VCE ≤ 0.25 V.

Q1 and Q11 see at most Vbat when open (30 V, VCEO 45 V, DS2 p.1). Transients on
the battery lines were not assessed.

**New behaviour at low battery voltage.** With Rs equal to the gate-source
resistor, below about 24 V the gate gets only about half the battery voltage:

| Vbat | 24 V | 18 V | 12 V | 10 V |
|------|------|------|------|------|
| \|VGS\| with A or B | 11.95 V | 8.95 V | 5.95 V | 4.95 V |
| \|VGS\| as drawn | 23.9 V | 17.9 V | 11.9 V | 9.9 V |

If a short circuit drags the battery down to 12 V, the gate has only about 6 V
and the MOSFETs can go into current saturation (high VDS, large dissipation)
instead of staying fully on. From DS1 Fig. 3 (p.3), 6 V corresponds to roughly
40 A per device and 5 V to roughly 10 A per device (typical, 25 °C). The
board as drawn keeps them fully on in that case. Short-circuit behaviour was not
analysed.

### 2.5 Switching times and transition energy

Model: gate charge of one MOSFET from DS1 Fig. 6 (p.4), **VDS = -28 V curve**,
ID = -42 A: 32 nC to the plateau (6.3 V), 78 nC at its end, then about 11 nC/V
(119 nC at 10 V against 120 nC typical in the table p.2), times four in
parallel. The 85 nC plateau end and the table values Qgd = 53 nC belong to
VDS = -44 V; with 53 nC instead of 46 nC the plateau phases below are 15 %
longer. "Max" scales the charge by 180/120. These are estimates read from
typical curves, not measurements.

The plateau voltage depends on the current. 6.3 V is for 42 A **per MOSFET**.
From the transfer curve (DS1 Fig. 3, p.3), at 2.5 A and 10 A per MOSFET
(10 A and 40 A per channel, equal sharing) it is about **4.4 V and 5.0 V**. The
gate then discharges through the resistor with less current, so the opening
plateau is longer than a 6.3 V estimate gives, which was optimistic.

**Opening** (transistor off, gate discharged by R2 / R5 alone, down to
\|VGS\| = 2 V, the smallest threshold, DS1 p.2), typical charge:

| Channel current | Case | Delay (still fully on) | Plateau | Plateau to 2 V | Total |
|-----------------|------|------------------------|---------|----------------|-------|
| 10 A | As drawn, 30 V | 0.84 ms | 0.42 ms | 0.17 ms | 1.42 ms |
| 10 A | A | 0.44 ms | 0.42 ms | 0.17 ms | 1.02 ms |
| 10 A | B | 0.21 ms | 0.20 ms | 0.08 ms | 0.48 ms |
| 40 A | As drawn, 30 V | 0.78 ms | 0.37 ms | 0.19 ms | 1.34 ms |
| 40 A | A | 0.38 ms | 0.37 ms | 0.19 ms | 0.94 ms |
| 40 A | B | 0.18 ms | 0.17 ms | 0.09 ms | 0.44 ms |

With the max charge, multiply by 1.5. The as-drawn delay at 30 V uses the curve
beyond its 15 V end.

**Variant A does not reduce the opening energy.** The plateau and the
plateau-to-threshold phases are identical before and after: only the delay,
during which the MOSFETs are still fully on, gets shorter. Only variant B, with
its lower gate-source resistor, divides the opening energy by about two.

**Closing**, time to reach \|VGS\| = 10 V, typical charge, 10 A or 40 A channel:
about 0.47 ms (24 V) and 0.29 ms (30 V) for A, 0.22 ms and 0.14 ms for B.

As drawn, closing takes an order of magnitude of 5 to 10 µs (the transistor
gain depends on the current; not calculated accurately). **Both variants make
closing much slower than today**, so the MOSFETs spend longer in linear
operation at each closing.

**Current sharing in linear operation must not be assumed.** VGS(th) spreads
from -2 to -4 V (DS1 p.2), and the 25 °C and 150 °C transfer curves of DS1
Fig. 3 cross near 6 V: below that point a hotter MOSFET conducts more. Around
the plateau, one device of the four may take most of the current.

**Transition energy**, 30 V, upper-bound assumption of a constant current while
the voltage swings, only one group dissipating (the other conducts through its
body diodes), all four devices together, typical charge:

| Transition | 10 A | 40 A |
|------------|------|------|
| Closing, A | 15 mJ | 67 mJ |
| Closing, B | 7 mJ | 32 mJ |
| Opening, A (= as drawn) | 75 mJ | 285 mJ |
| Opening, B | 35 mJ | 134 mJ |
| Equivalent square pulse, opening A / B | 0.25 / 0.12 ms | 0.24 / 0.11 ms |

Single-device safe operating area (DS1 Fig. 8, p.4: Tc = 25 °C, single pulse;
read by eye at 30 V): about 45 A for 100 µs and 17 A for 1 ms, so roughly 30 A
for 250 µs (interpolated).

- **10 A per channel**: even if a single MOSFET takes everything, the opening
  pulse of A (30 V, 10 A, 0.25 ms) is about a third of that figure. **Variant A
  is defensible up to 10 A per channel** on this estimate, for a load that is
  not capacitive (section 2.6).
- **40 A cut by a single channel is not demonstrated safe, neither for A nor
  for the board as drawn**: one device taking 40 A for 0.25 ms at 30 V is above
  the curve. With equal sharing it would be inside, but sharing cannot be
  assumed. B (0.11 ms) is at the limit, with no margin once the case is warm.

These are typical curves and a resistive or constant-current picture. Inductive
overshoot and repeated pulses were not assessed.

### 2.6 Capacitive bus: the data that can invalidate the fix

Without a precharge circuit, closing a channel onto an empty capacitive bus
dissipates about ½·C·V² in the series path, whatever the switching speed:

| Bus capacitance | 24 V | 30 V |
|-----------------|------|------|
| 0.1 mF | 0.03 J | 0.045 J |
| 1 mF | 0.29 J | 0.45 J |
| 10 mF | 2.9 J | 4.5 J |

With A or B the gate rises slowly, so the MOSFETs are expected to take most of
that energy (today, with a hard drive, more of it goes into wiring and battery
resistance). The figures above are far larger than the transition energies of
section 2.5.

**The real bus capacitance is not established.** The mother board netlist has no
capacitor on `+BATT` itself (C12 and C13 sit behind J3), so it comes from the
loads. **Ask the owner for it** (input capacitance of everything connected to
the bus, and whether anything precharges it). A large value can rule out this
fix without a precharge stage.

## 3. Rework on existing boards (no new PCB)

Read from the `.kicad_pcb` of the SCH-A folder. Coordinates are those of the
PCB file, in mm. **All physical access, clearances and part fit are to be
checked on the board.**

R2 and R5 sit electrically between the collector and the MOSFET gates: their
pads are exactly the gate and source nodes.

| | Group 1 | Group 2 |
|-|---------|---------|
| Zener across | R2: cathode on pad 2 (`/+BATT_IN`, x=159.93 y=132.00), anode on pad 1 (gate, x=161.57 y=132.00) | R5: cathode on pad 2 (`/+BATT OUT`, x=126.20 y=127.03), anode on pad 1 (gate, x=126.20 y=128.68) |
| Cut for Rs | F.Cu track, 0.2 mm wide, between Q1 pad 3 and R2 pad 1: straight part x=162.00, y=132.43 to 144.59 | F.Cu track, 0.2 mm, between Q11 pad 3 and R5 pad 1: straight part y=149.83, x=126.55 to 154.00 (or x=126.03, y=128.97 to 149.31) |

Steps per group:

1. Remove all batteries. Check the SOT-23 wiring (section 1.3).
2. Cut the track once, without touching neighbouring copper. Check with a
   meter: collector to R2/R5 pad 1 must now be open.
3. Scrape the solder mask on both sides of the cut and solder Rs across it.
4. Solder the zener across R2/R5. The pads are 1.64 mm between centres,
   shorter than a SOD-123, so the leads will overlap the resistor ends. Check
   the band (cathode) faces the battery side.
5. Variant B only: replace R2/R5 with 4.7 kΩ.
6. Secure the added parts against vibration after the measurements of
   section 4.

Alternative without cutting: lift Q1 (Q11) pin 3 and put Rs between the lifted
leg and its pad. Smaller parts stress the leg; to be judged on the board.

The SCH-B PCB has the same R2/R5 positions but a different SOT-23 footprint and
needs the transistor rework first. The SCH-C (through-hole) case is not covered.

## 4. Measurement before batteries are reconnected

**Stage 1 alone does not allow the return to batteries.** It draws at most a few
milliamperes with no load: it checks the gate voltage, not behaviour in linear
operation, heating or on-resistance. Stage 2 is mandatory.

### 4.1 Stage 1: gate voltage, no load

**Setup.** Switch board alone, unplugged from the mother board and from all
batteries. Current-limited lab supply: negative on `GND` (U1 pin 1), positive
on `+BATT_IN` (U2). Command: from a second limited supply on U1 pin 2,
referenced to the same ground, 3.3 V unless stated. No load on U3. Current
limit 20 mA on the main supply.

**Probing.** Group 1 across R2, group 2 across R5. Use a differential probe, or
two channels referred to supply negative (source on CH1, gate on CH2, display
CH1 - CH2). Never clip a probe ground to the source. With the channel closed,
`+BATT OUT` comes up through group 1 and the body diodes of group 2, so both
gates can be read from one supply.

**Before the fix** (unmodified board): 12, 15, then **18 V maximum**. Expected
\|VGS\| = supply minus at most 0.25 V, on both groups. This proves the defect by
linearity without exceeding the rating. Expected supply current about
supply / 10 kΩ per conducting group (3.6 mA total at 18 V). With the command at
0 V, \|VGS\| must be about 0 V; if the MOSFETs conduct anyway, stop (section
1.3).

**After the fix**: 12, 18, 20, 22, 24, 27, 30 V, reading both groups at each
step and continuing only if the step passes. Then repeat the whole sequence
with the supply on `+BATT OUT` (U3) instead.

**Low command level.** A 3.3 V test is more favourable than reality (the
firmware command goes through D2). Repeat the 24 V and 30 V steps with the
command at **2.0 V**, then with the **real mother board** and firmware driving
the command, and record V_CMD at U1 pin 2.

| Supply | Expected \|VGS\|, A or B |
|--------|------------------------|
| 12 V | about 5.9 V |
| 18 V | about 8.9 V |
| 22 V | about 10.9 V |
| 24 to 30 V | 11.2 to 12.7 V |

Expected supply current, both groups, command high:

| Supply | A | B |
|--------|---|---|
| 24 V | about 2.4 mA | about 5.1 mA |
| 30 V | about 3.6 mA | about 7.6 mA |

**Acceptance**, both groups, both supply sides:

- steady, command high, 24 to 30 V: **11.0 V ≤ \|VGS\| ≤ 13.0 V**;
- command low: \|VGS\| < 0.5 V, and across a 10 kΩ (≥ 0.25 W) resistor on the
  other side **at most 1.0 V** at about 25 °C. This is the maximum leakage of the
  four MOSFETs of the blocking group (IDSS 25 µA each, DS1 p.2) into 10 kΩ; it
  rises with temperature (200 µA each at 125 °C);
- transients (single-shot capture at command on, command off, and supply
  connection by a switch at 30 V): peak **\|VGS\| < 18 V**;
- VCE of Q1 and Q11 ≤ 0.25 V with the command high, at 3.3 V, 2.0 V and with the
  real mother board;
- supply current within ±20 % of the table.

Passing this stage does **not** guarantee the condition of gates that have
already been driven at 24-30 V: damage can be latent. Replace the MOSFETs if
there is any doubt (abnormal supply current, low VGS).

### 4.2 Stage 2: under current (mandatory)

Resistive load on U3, supply on `+BATT_IN` able to deliver more than 10 A with
an adjustable current limit, fuse in series, both transistor commands as above.
Then repeat in the other direction. Start at the lowest current and stop at the
first failure.

1. **On-resistance**, channel closed, at 5 A then 10 A: voltage from each source
   net to `/Drain` (MOSFET tab), sensed at the parts, not at the supply leads.
   Accept **at most 5 mΩ per group at 25 °C** (20 mΩ max per MOSFET at -10 V,
   DS1 p.2, divided by 4): 25 mV at 5 A, 50 mV at 10 A.
2. **Closing and opening captures** of VDS, ID and VGS, single shot, at 30 V on
   a resistive load of 1 A (30 Ω, 30 W), 5 A (6 Ω, 150 W) then 10 A (3 Ω,
   300 W). Accept: no oscillation, \|VGS\| < 18 V, VDS peak below 44 V (80 % of
   55 V, proposed margin), and the VDS-ID-duration pulse inside DS1 Fig. 8 as if
   a single MOSFET took it all, derated for the measured case temperature.
3. **Temperature of each of the eight MOSFETs** (thermal camera or
   thermocouples) with 10 A held until stable, and after a series of
   open/close cycles, to see how the current is shared. Proposed criterion, not
   from a datasheet: no more than 10 °C between the four of a group.
4. **Real bus capacitance**: repeat the closing capture with it (or an
   equivalent capacitor, starting empty), after the owner has given the value.
   Without that value the fix is not cleared.

Stage 2 covers up to 10 A per channel only. It does not clear 40 A.

## 5. Related points (not addressed by this fix)

### 5.1 `MANUAL_SW`: intentional forced-on mode

This is a deliberate backup function, confirmed by the owner: it closes the
four channels of a board without the firmware.

What the schematic shows (SCH-M): jumper J3 feeds `+BATT` to U9 (MCP16331T),
whose output through L1 is `/MANUAL_SW`, set to about 4.98 V by R24 52.3 kΩ and
R25 10 kΩ (VFB = 0.800 V, DS5 p.3). D3, D7, D11 and D15 (1N4148W) connect it to
`/batteries1..4/CMD_Switch_bat`, OR-ed with the expander outputs through D2,
D6, D10, D14.

Consequences to document:

- the firmware cannot open these channels: a low expander output only reverse
  biases its diode;
- the firmware cannot read the jumper: `/MANUAL_SW` reaches no IC input;
- no software protection acts in this mode;
- **it does not start from a dead bus.** J3 pin 1 is on `+BATT` (mother board
  netlist), the bus net that also goes to H19-H22 and J11, on the output side of
  the switches by the naming of the connectors (the inter-board cabling is not
  established from the files). With all channels open and nothing else feeding
  the bus, U9 has no supply: manual mode only closes channels if the bus is
  already powered;
- the four channels close together, without the voltage-difference check done by
  the firmware: **equalise the batteries before fitting J3**;
- **do not remove J3 under load** until this has been measured. Removing it does
  not cut the command at once: the converter input keeps C12 and C13 (10 µF
  each) and the rail keeps C19 and C20 (10 µF each). The command then falls
  slowly, and the MOSFETs can be expected to spend a long time in linear
  operation. Duration not calculated, not measured;
- the gate sees the same voltage as when the firmware closes the channel: both
  paths drive the same command net, and with the transistor saturated VGS does
  not depend on the command level. This relies on the header H23 (pin 2 = CMD)
  being cabled to U1 pin 2 of the switch board; the two boards are separate
  projects, so that mating is **not established from the files**. The VGS
  overstress therefore applies in manual mode too, and so does the fix.

### 5.2 Opening time through 10 kΩ only

Opening relies on R2 / R5 alone: about 1.4 ms in total today (section 2.5).
A shortens only the delay, B also the transition; neither is an active turn-off.
Whether this is fast enough for a short circuit was not assessed. A lead for a
next board revision, **not simulated**: an active turn-off with one emitter
follower stage per group.

### 5.3 No independent hardware cut-off

Reported by the audit. On the switch board, the single command net is the only
way to open the channel: there is no comparator, fuse-blow driver or second
switch element on it (SCH-A netlist). The rest of the system was not
re-examined for this note.

## 6. Calculation record

Values in sections 2.3 to 2.6 come from a small Python script
(`hw-gate-drive-vgs-2026-12-25.py`, next to this note; run it with
`python3 -I`, standard library only). The main formulas, to check by hand:

```
VGS = min( (Vbat - VCE) * R2 / (Rs + R2), VZ )
IC  = (Vbat - VCE - VGS) / Rs
IZ  = IC - VGS / R2
```

Control case: Vbat = 30 V, VCE = 0, VZ = 12 V, Rs = R2 = 10 kΩ gives
IC = 18 V / 10 kΩ = 1.8 mA, IR2 = 1.2 mA, IZ = 0.6 mA, PZ = 7.2 mW.

Opening control case, variant A, 10 A channel: gate current 4.4 V / 10 kΩ =
0.44 mA; plateau 4 × 46 nC / 0.44 mA = 418 µs; energy of that phase
30 V × 10 A × 418 µs / 2 = 63 mJ (the plateau-to-threshold phase adds about
12 mJ).
