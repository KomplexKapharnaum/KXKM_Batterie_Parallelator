"""Gate drive of one P-channel group (4 x IRF4905S) of BMU_switch_mosfet. Pure Python.

Schematic (hardware/pcb-bmu-v2/BMU_switch_mosfet/BMU_switch_mosfet.kicad_sch):
  Q1/Q11 BC847CLT1G, R2/R5 = 10k gate-source, Q2-Q5 and Q7-Q10 IRF4905STRLPBF.
Datasheets:
  IRF4905S, PD-97034 (8/5/05): p1 VGS +/-20 V; p2 Qg 120 typ / 180 max nC at -10 V,
      Qgs 32, Qgd 53 nC, VGS(th) -2..-4 V; p4 Fig 6 gate charge curve.
  MMSZ12T1G, onsemi MMSZ2V4T1/D rev 13, p2: VZ 11.2..12.7 V at 1 mA.
  BC847, onsemi BC846ALT1/D rev 21, p2: VCE(sat) <= 0.25 V at IC=10 mA, IB=0.5 mA.
"""
from math import log

VGS_MAX = 20.0
VZ = (11.2, 12.0, 12.7)          # min, nom, max
VCE = (0.0, 0.1, 0.25)           # min, typ, max
TOL = 0.01                       # resistor tolerance
N = 4                            # MOSFETs in parallel
VPL, QA, QB = 6.3, 32e-9, 78e-9  # Fig 6, ID=-42 A, VDS=-28 V curve (85 nC is -44 V)
QGD = QB - QA
C_LO = QA / 6.1                   # F, slope below the plateau (per FET)
CHI = (172e-9 - QB) / (15.0 - 6.4)  # F, slope above the plateau (per FET)
# Fig 3 (25 C, VDS=-25 V): |VGS| at 2.5 A and 10 A per FET (10 A and 40 A channel)
PLATEAU = {10: 4.4, 40: 5.0}


def dc(vbat, rs, r2, vz=12.0, vce=0.1, zener=True):
    """Steady state, transistor on. Returns VGS, IC, IZ and powers (SI units)."""
    v = vbat - vce
    div = v * r2 / (rs + r2)
    vgs = min(div, vz) if zener else div
    ic = (v - vgs) / rs if rs else float("nan")
    iz = max(ic - vgs / r2, 0.0) if rs else float("nan")
    return dict(vgs=vgs, ic=ic, iz=iz, pz=vgs * iz, prs=ic * ic * rs if rs else 0.0,
                pr2=vgs * vgs / r2, pq=vce * ic)


def charge(v, vpl=VPL):
    """Gate charge of one FET at |VGS| = v (above the plateau)."""
    return C_LO * vpl + QGD + CHI * (v - vpl)


def t_off(v0, r, k=1.0, vend=2.0, vpl=VPL):
    """Discharge through R2 only. Returns (to plateau, plateau, to vend) in s."""
    return (r * N * CHI * k * log(v0 / vpl), N * QGD * k * r / vpl,
            r * N * C_LO * k * log(vpl / vend))


def t_on(vbat, rs, r2, vtarget=10.0, k=1.0, vpl=VPL):
    """Charge from the Thevenin source (Vth, Rth) until |VGS| = vtarget."""
    vth = (vbat - 0.1) * r2 / (rs + r2)
    rth = rs * r2 / (rs + r2)
    delay = rth * N * C_LO * k * log(vth / (vth - vpl))
    miller = N * QGD * k * rth / (vth - vpl)
    top = rth * N * CHI * k * log((vth - vpl) / (vth - vtarget))
    return delay, miller, top


# Constant-current (upper bound) transition energy, one group dissipating:
# V*I*(plateau/2) while VDS swings + V*I*(current ramp/2) between VTH and vpl.
VTH = 3.0                       # typical, middle of -2..-4 V


def e_off(v, i, r, vpl, k=1.0):
    tm = N * QGD * k * r / vpl
    ti = r * N * C_LO * k * log(vpl / VTH)
    return v * i * (tm + ti) / 2, tm + ti


def e_on(v, i, rs, r2, vpl, k=1.0):
    vth = (v - 0.1) * r2 / (rs + r2)
    rth = rs * r2 / (rs + r2)
    tm = N * QGD * k * rth / (vth - vpl)
    ti = rth * N * C_LO * k * log((vth - VTH) / (vth - vpl))
    return v * i * (tm + ti) / 2, tm + ti


# --- control case, checkable by hand ---------------------------------------
c = dc(30.0, 10e3, 10e3, vz=12.0, vce=0.0)
# IC = (30-12)/10k = 1.8 mA; IR2 = 12/10k = 1.2 mA; IZ = 0.6 mA;
# PZ = 7.2 mW; PRs = 32.4 mW; PR2 = 14.4 mW
assert abs(c["ic"] - 1.8e-3) < 1e-9 and abs(c["iz"] - 0.6e-3) < 1e-9
assert abs(c["pz"] - 7.2e-3) < 1e-9 and abs(c["prs"] - 32.4e-3) < 1e-9
assert abs(c["pr2"] - 14.4e-3) < 1e-9 and c["vgs"] < VGS_MAX
assert abs(charge(10.0) - 120e-9) < 3e-9   # model against table Qg(typ) at -10 V
# hand case: 4 x 46 nC at 4.4 V / 10k = 0.44 mA -> 418 us; 30 V x 10 A x 418 us / 2
assert abs(t_off(12.0, 10e3, vpl=4.4)[1] - 418e-6) < 1e-6
assert abs(30 * 10 * t_off(12.0, 10e3, vpl=4.4)[1] / 2 - 62.7e-3) < 0.2e-3
bad = dc(30.0, 0.0, 10e3, vce=0.0, zener=False)   # known bad: as drawn today
assert bad["vgs"] == 30.0 and bad["vgs"] > VGS_MAX
print("control cases OK: hand case 1.8 mA / 0.6 mA / 7.2 mW; as-drawn case flagged > 20 V")
print(f"Qg model at 10 V: {charge(10.0)*1e9:.0f} nC (table typ 120)")

print("\n== As drawn (no series resistor, no zener), R2=10k")
for vb in (24.0, 27.0, 30.0):
    print(f"Vbat {vb:.0f} V: |VGS| {vb-0.25:.2f}..{vb:.2f} V, excess over 20 V "
          f"{vb-0.25-VGS_MAX:+.2f} V, R2 {vb*vb/10e3*1e3:.1f} mW, "
          f"supply per group {vb/10e3*1e3:.2f} mA")
print(f"highest supply keeping |VGS| <= 18 V as drawn: 18 V")

VARIANTS = {"A (Rs=10k, R2=10k)": (10e3, 10e3), "B (Rs=4.7k, R2=4.7k)": (4.7e3, 4.7e3)}
for name, (rs, r2) in VARIANTS.items():
    print(f"\n== Variant {name}, zener MMSZ12T1G")
    for vb in (24.0, 27.0, 30.0):
        n = dc(vb, rs, r2)
        print(f"Vbat {vb:.0f} V nom: VGS {n['vgs']:.2f} V, IC {n['ic']*1e3:.2f} mA, IZ {n['iz']*1e3:.2f} mA, "
              f"PZ {n['pz']*1e3:.1f} mW, PRs {n['prs']*1e3:.1f} mW, PR2 {n['pr2']*1e3:.1f} mW, "
              f"PQ {n['pq']*1e3:.2f} mW, supply/channel {2*n['ic']*1e3:.2f} mA "
              f"(as drawn {2*vb/10e3*1e3:.2f}, delta {2*(n['ic']-vb/10e3)*1e3:+.2f})")
    corners = [dc(vb, rs * a, r2 * b, vz, vce) for vb in (24.0, 30.0) for a in (1 - TOL, 1 + TOL)
               for b in (1 - TOL, 1 + TOL) for vz in VZ for vce in VCE]
    lo, hi = min(x["vgs"] for x in corners), max(x["vgs"] for x in corners)
    print(f"corners 24..30 V: VGS {lo:.2f}..{hi:.2f} V, margin to 20 V {VGS_MAX-hi:.2f} V")
    print("corners max: " + ", ".join(
        f"{k} {max(x[k] for x in corners)*1e3:.2f} m{u}" for k, u in
        (("ic", "A"), ("iz", "A"), ("pz", "W"), ("prs", "W"), ("pr2", "W"), ("pq", "W"))))
    print(f"VGS reaches 10 V at Vbat = {10.0*(rs+r2)/r2+0.25:.2f} V")
    ic_max = max(x["ic"] for x in corners)
    # VCE(sat) is specified at IC/IB = 20; IB = (V_CMD - 0.7 V) / R3 (10k)
    print(f"V_CMD needed for IC/IB <= 20: {0.7 + 10e3*ic_max/20:.2f} V")
    assert hi < VGS_MAX and lo >= 10.0

print("\n== Turn-off through R2 alone (to |VGS| = 2 V); typ / max charge (x1.5)")
for name, v0, r in (("as drawn, 24 V", 24.0, 10e3), ("as drawn, 30 V (Fig 6 extrapolated)", 30.0, 10e3),
                    ("variant A (VGS 12 V)", 12.0, 10e3), ("variant B (VGS 12 V)", 12.0, 4.7e3)):
    for k in (1.0, 1.5):
        a, b, d = t_off(v0, r, k)
        print(f"{name:38} k={k}: start->plateau {a*1e6:6.0f} us, plateau {b*1e6:5.0f} us, "
              f"plateau->2 V {d*1e6:5.0f} us, total {(a+b+d)*1e6:6.0f} us")
print("plain time constant R2 x C_hi (4 FETs): "
      f"10k {10e3*N*CHI*1e6:.0f} us, 4.7k {4.7e3*N*CHI*1e6:.0f} us")

print("\n== Turn-on to |VGS| = 10 V; typ / max charge")
for name, (rs, r2) in VARIANTS.items():
    for vb in (24.0, 30.0):
        for k in (1.0, 1.5):
            a, b, d = t_on(vb, rs, r2, k=k)
            print(f"{name:22} {vb:.0f} V k={k}: delay {a*1e6:5.0f} us, plateau {b*1e6:5.0f} us, "
                  f"to 10 V {d*1e6:5.0f} us, total {(a+b+d)*1e6:5.0f} us")
ib = (2.5 - 0.7) / 10e3
print(f"as drawn, order of magnitude only: IB {ib*1e3:.2f} mA x hFE 270 -> "
      f"{N*charge(10.0)/(ib*270)*1e6:.0f} us to move {N*charge(10.0)*1e9:.0f} nC")

print("\n== Opening / closing with the plateau set by the channel current (to 2 V)")
for i_ch, vpl in PLATEAU.items():
    for name, v0, r in (("as drawn 30 V", 30.0, 10e3), ("A", 12.0, 10e3), ("B", 12.0, 4.7e3)):
        a, b, d = t_off(v0, r, vpl=vpl)
        print(f"{i_ch} A channel (plateau {vpl} V) {name:14} delay {a*1e6:4.0f} us, plateau {b*1e6:4.0f} us, "
              f"tail {d*1e6:4.0f} us, total {(a+b+d)*1e6:4.0f} us")
    for name, (rs, r2) in VARIANTS.items():
        for vb in (24.0, 30.0):
            a, b, d = t_on(vb, rs, r2, vpl=vpl)
            print(f"{i_ch} A channel closing {name[0]} {vb:.0f} V to 10 V: {(a+b+d)*1e6:4.0f} us")

print("\n== Transition energy, 30 V, constant current, one group (4 FETs together)")
print("   equivalent square pulse = E / (V x I)")
for i_ch, vpl in PLATEAU.items():
    for name, (e, t) in (("closing A", e_on(30, i_ch, 10e3, 10e3, vpl)),
                         ("closing B", e_on(30, i_ch, 4.7e3, 4.7e3, vpl)),
                         ("opening A (= as drawn)", e_off(30, i_ch, 10e3, vpl)),
                         ("opening B", e_off(30, i_ch, 4.7e3, vpl))):
        print(f"{i_ch} A {name:24} {e*1e3:6.1f} mJ, transition {t*1e6:4.0f} us, square pulse {e/(30*i_ch)*1e6:4.0f} us")

print("\n== Capacitive bus, closing on an empty capacitor: E = C V^2 / 2 (all series elements)")
for c_bus in (100e-6, 1e-3, 10e-3):
    print(f"C = {c_bus*1e3:5.1f} mF: {0.5*c_bus*24**2:6.3f} J at 24 V, {0.5*c_bus*30**2:6.3f} J at 30 V")

print("\n== Battery collapsed, channel commanded closed: |VGS| with variant A or B")
for vb in (10.0, 12.0, 18.0, 24.0):
    print(f"Vbat {vb:4.0f} V: |VGS| {(vb-0.1)/2:5.2f} V (as drawn {vb-0.1:5.2f} V)")

print("\n== Zener missing or open, divider only, 30 V")
for name, (rs, r2) in VARIANTS.items():
    print(f"{name}: |VGS| {30.0*r2/(rs+r2):.1f} V")

print("\n== Off-state output across 10 k from IDSS max (4 FETs, 25 C)")
print(f"4 x 25 uA x 10k = {4*25e-6*10e3:.2f} V")

print("\n== Command at 2.0 V: forced gain IC/IB at worst-case IC")
for name, ic in (("A", 1.90e-3), ("B", 4.04e-3)):
    print(f"{name}: {ic/((2.0-0.7)/10e3):.0f}")

print("\n== Stage 2 resistive loads at 30 V")
for i in (1, 5, 10):
    print(f"{i:2d} A: {30/i:4.1f} ohm, {30*i:4.0f} W; group drop at 5 mohm {5*i:3d} mV")
