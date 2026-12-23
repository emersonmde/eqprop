"""Part-level parameters for the EqProp XOR Rev B.1 board, and Monte Carlo sampling.

Every number here is tagged with where it came from:
  [DS]   manufacturer datasheet value (link in SOURCES)
  [BOM]  docs/bom-pcbway.csv / cad/eqprop-xor/design-manifest.json in the repo
  [FIT]  fitted/derived from datasheet limits (method in the comment)
  [ASM]  assumption where no datasheet number was reachable; flagged in the report

A `Board` is one simulated physical board: every resistor, pot segment, offset and
diode drawn once. Temperature and supply are applied at solve time, so the same
board can be trained at one temperature and checked at another.
"""

from dataclasses import dataclass, field
import numpy as np

T0 = 298.15          # 25 C in kelvin
K_B_Q = 8.617333262e-5  # k/q in V/K

SOURCES = {
    "TLV9064": "https://www.ti.com/lit/gpn/tlv9064 (SBOS839K, VS=5V table)",
    "TMUX1133": "https://www.ti.com/lit/pdf/SCDS412 (VDD=5V table)",
    "BAT42W": "https://www.vishay.com/docs/86404/bat42w.pdf ; https://www.st.com/resource/en/datasheet/bat42.pdf",
    "BAT42WS_vendor_fit": "https://www.diodes.com/spice/download/505/BAT42WS.spice.txt (Diodes Inc, high-current fit)",
    "ADS1115": "https://www.ti.com/lit/ds/symlink/ads1115.pdf (Tables 6-1/6-2, +/-4.096 V)",
    "MCP4251": "Microchip DS22060B (site blocked here); family values cross-read from MCP401x DS21978C and the MCP4251 DC table excerpt",
    "MCP4822": "Microchip DS20002249B (site blocked here); values from memory of the datasheet, flagged [ASM]",
    "resistors": "docs/bom-pcbway.csv: TNPW e3 0.1% 25 ppm/K, CRCW 1% 100 ppm/K",
}

# ---------------------------------------------------------------- op-amps
# TLV9064/TLV9062 at VS=5V [DS]: Vos 0.3 mV typ, 1.6 mV max (25C), 2 mV max over temp;
# drift 0.53 uV/C typ; Ib 0.5 pA typ; Aol 130 dB typ (104 dB min); swing 20 mV from rails at 10k.
OPAMP_VOS_SIGMA = 0.5e-3      # [FIT] normal, clipped at the 1.6 mV max
OPAMP_VOS_MAX = 1.6e-3
OPAMP_DRIFT_SIGMA = 0.53e-6   # V/C
OPAMP_AOL = 10 ** (130 / 20)  # typ; min 1.6e5
OPAMP_SWING = 0.02            # V from each rail (10k load)

# Comparator TLV3202 [ASM]: offset ~1 mV typ, 5 mV max (TI's SPICE model not used)
COMP_VOS_SIGMA = 1.5e-3
COMP_VOS_MAX = 5e-3

# ---------------------------------------------------------------- mux
# TMUX1133 VDD=5V [DS]: Ron 2 ohm typ, 4 ohm max (25C), 4.5 max to 85C; leakage 3 pA typ, 0.1 nA max.
MUX_RON_TYP = 2.0
MUX_RON_MAX = 4.0
MUX_RON_TC = 0.004            # [ASM] ~0.4 %/C, typical CMOS switch

# ---------------------------------------------------------------- digital pot
# MCP4251-104 [DS family]: RAB 100k +/-20%; RW 75 ohm typ (max ~125-160 at 5V);
# rheostat INL +/-1 LSB max (0.25 typ), DNL +/-0.5 LSB max; RAB tempco 50 ppm/C typ
# (-20..70C), 150 ppm/C over -40..125C; terminal current 2.5 mA max; leakage ~100 nA (spec column).
POT_RAB_NOM = 100e3
POT_RAB_TOL = 0.20            # uniform per package (conservative: full spec range)
POT_MATCH_SIGMA = 0.005       # [ASM] mismatch between the two pots in one package
POT_SEG_SIGMA = 0.10          # [FIT] per-segment error -> DNL ~ +/-0.3 LSB, INL bridge ~0.8 LSB rms mid-scale
POT_RW_RANGE = (50.0, 125.0)  # [FIT] typ 75
POT_TC = 50e-6                # [DS] typ
POT_I_MAX = 2.5e-3
POT_LEAK_25C_SIGMA = 1e-9     # [ASM] per H/Y node, net; doubles every 10 C. The 100 nA spec is a corner case.
N_TAPS = 256

# ---------------------------------------------------------------- resistors [BOM]
TOL_THIN = 0.001   # TNPW 0.1%, 25 ppm/K
TC_THIN = 25e-6
TOL_THICK = 0.01   # CRCW 1%, 100 ppm/K
TC_THICK = 100e-6

# ---------------------------------------------------------------- BAT42W
# Datasheet [DS] only bounds the I-V: VF <= 0.40 V @ 10 mA, <= 0.65 V @ 50 mA, <= 1 V @ 200 mA;
# IR <= 0.5 uA @ 25 V (25 C), <= 100 uA @ 25 V (100 C). No typical low-current curve numbers
# were readable, and the one vendor SPICE model found (Diodes Inc BAT42WS: IS=87.5u N=3.51)
# is a high-current curve fit that is unphysical in the uA range this circuit uses.
# [FIT] Thermionic-emission Schottky: N ~1.02-1.15, Rs 5-12 ohm. VF(10 mA) <= 0.40 V with
# Rs ~8 ohm needs Is >~ 3e-8; IR(25 V) <= 0.5 uA (IR is a few x Is from barrier lowering)
# caps Is <~ 3e-7. So the lot-level Is(25C) is drawn log-uniform in [2e-8, 3e-7].
# IR rising ~200x from 25 to 100 C implies EG ~0.6-0.69 eV with XTI=2.
DIODE_IS_RANGE = (2e-8, 3e-7)
DIODE_N_RANGE = (1.02, 1.15)
DIODE_RS_RANGE = (5.0, 12.0)
DIODE_EG_RANGE = (0.60, 0.69)
DIODE_XTI = 2.0
DIODE_UNIT_SIGMA = 0.15       # [ASM] log-normal spread of Is between diodes on one reel

# The repo's nominal diode (sim/eqprop/diode.py), for cross-checks
REPO_DIODE = dict(Is=1e-7, N=1.1, Rs=0.0, EG=0.69, XTI=2.0)

# ---------------------------------------------------------------- ADS1115 [DS]
ADC_LSB = 4.096 / 32768        # 125 uV at PGA +/-4.096 V
ADC_NOISE_860SPS = 267e-6 / 6.6  # 266.93 uVpp at 860 SPS -> ~40 uV rms Gaussian before quantization
ADC_OFFSET_SIGMA = 1 * ADC_LSB   # [DS] +/-1 LSB typ (3 max, differential at 2.048 V)
ADC_GAIN_SIGMA = 0.0005          # [DS] 0.01% typ, 0.15% max

# ---------------------------------------------------------------- MCP4822 [ASM]
DAC_VREF_TOL = 0.02     # internal 2.048 V reference, ~+/-2%
DAC_OFFSET_SIGMA = 5e-3  # offset error typ small, max ~0.75% FSR (30 mV)
DAC_INL_SIGMA = 4e-3    # INL bow, typ +/-2 LSB, max +/-12 LSB (1 mV LSB at gain 2)

# ---------------------------------------------------------------- supply
VCC_RANGE = (4.70, 5.10)  # [ASM] USB 5V after PTC + ideal diode + load switch drops


def _clipped_normal(rng, sigma, limit, size=None):
    return np.clip(rng.normal(0.0, sigma, size), -limit, limit)


@dataclass
class Pot:
    rab25: float
    rw: float
    seg: np.ndarray          # 256 relative segment errors (sum normalized to 0)

    def resistance(self, tap, temp_c=25.0):
        """Two-terminal A-to-(W tied B) resistance for wiper code 0..256."""
        rab = self.rab25 * (1 + POT_TC * (temp_c - 25.0))
        cum = self._cum
        r_wb = rab * cum[tap]
        r_aw = rab - r_wb
        shunt = self.rw * r_wb / (self.rw + r_wb) if r_wb > 0 else 0.0
        return r_aw + shunt

    def __post_init__(self):
        w = (1.0 + self.seg) / N_TAPS
        w = w / w.sum()
        self._cum = np.concatenate([[0.0], np.cumsum(w)])


@dataclass
class Diode:
    Is: float
    N: float
    Rs: float
    EG: float
    XTI: float = DIODE_XTI

    def is_at(self, temp_c):
        """SPICE level-1 saturation current temperature law (same as ngspice)."""
        t = temp_c + 273.15
        vt = K_B_Q * t
        return self.Is * (t / T0) ** (self.XTI / self.N) * np.exp((t / T0 - 1.0) * self.EG / (self.N * vt))


@dataclass
class Board:
    """One Monte Carlo instance of the physical board (temperature/supply applied later)."""
    # reference dividers (ohms) R1/R2 mid, R3/R4 low, R5/R6 high
    r_div: dict
    vos: dict                 # op-amp/comparator offsets at 25C, V (keys below)
    drift: dict               # V/C
    mux_ron: dict             # per switch path: 'x1','x1c','x2','x2c'
    r_series: np.ndarray      # 16 x 2.49k
    pots: list                # 16 Pot
    diodes: list              # D1 (H1->Vmid), D2 (Vmid->H1), D3 (H2->Vmid), D4 (Vmid->H2)
    pump: dict                # 'A','B' -> dict of R_H1..R values
    pred_r: dict              # R_D1..R_D4
    thr_r: dict               # R_TH1, R_TH2, R_HYS1, R_HYS2
    leak25: dict              # net leakage into H1,H2,YP,YN at 25C (A)
    adc: dict                 # offset, gain
    buf_vos: dict             # U17 per channel
    dac: dict                 # vref, offset A/B, inl amp A/B
    vcc: float
    seed: int = 0

    @property
    def opamp_ids(self):
        return list(self.vos)


def nominal_board(vcc=5.0, diode=None):
    """All parts exactly nominal (no offsets, ideal tolerances)."""
    d = diode or dict(Is=1e-7, N=1.1, Rs=0.0, EG=0.69)
    pots = [Pot(POT_RAB_NOM, 75.0, np.zeros(N_TAPS)) for _ in range(16)]
    return Board(
        r_div=dict(R1=10e3, R2=10e3, R3=33e3, R4=8.2e3, R5=8.2e3, R6=33e3),
        vos={k: 0.0 for k in ("vlow", "vhigh", "vmid_h1", "vmid_h2", "vmid_pump", "pumpA", "pumpB", "pred", "comp")},
        drift={k: 0.0 for k in ("vlow", "vhigh", "vmid_h1", "vmid_h2", "vmid_pump", "pumpA", "pumpB", "pred", "comp")},
        mux_ron=dict(x1=2.0, x1c=2.0, x2=2.0, x2c=2.0),
        r_series=np.full(16, 2490.0),
        pots=pots,
        diodes=[Diode(d["Is"], d["N"], d["Rs"], d["EG"]) for _ in range(4)],
        pump={c: dict(Rin=1e6, Rset=1e6, Rref=10e3, Rfb=20e3, Rout=1e6) for c in "AB"},
        pred_r=dict(R_D1=100e3, R_D2=100e3, R_D3=100e3, R_D4=100e3),
        thr_r=dict(R_TH1=4.99e3, R_TH2=5.62e3, R_HYS1=10e3, R_HYS2=2e6),
        leak25=dict(H1=0.0, H2=0.0, YP=0.0, YN=0.0),
        adc=dict(offset=0.0, gain=0.0),
        buf_vos=dict(H1=0.0, H2=0.0, YP=0.0, YN=0.0),
        dac=dict(vref=2.048, offA=0.0, offB=0.0, inlA=0.0, inlB=0.0),
        vcc=vcc,
    )


def sample_board(seed, diode_is_range=DIODE_IS_RANGE, vcc_range=VCC_RANGE):
    rng = np.random.default_rng(seed)

    def thin(v):
        return v * (1 + _clipped_normal(rng, TOL_THIN / 2, TOL_THIN))

    def thick(v):
        return v * (1 + _clipped_normal(rng, TOL_THICK / 2, TOL_THICK))

    ids = ("vlow", "vhigh", "vmid_h1", "vmid_h2", "vmid_pump", "pumpA", "pumpB", "pred")
    vos = {k: float(_clipped_normal(rng, OPAMP_VOS_SIGMA, OPAMP_VOS_MAX)) for k in ids}
    vos["comp"] = float(_clipped_normal(rng, COMP_VOS_SIGMA, COMP_VOS_MAX))
    drift = {k: float(rng.normal(0, OPAMP_DRIFT_SIGMA)) for k in vos}

    # Eight MCP4251 packages, two pots each. Weight k (0-based) -> package k//2.
    pots = []
    for pkg in range(8):
        rab_pkg = POT_RAB_NOM * (1 + rng.uniform(-POT_RAB_TOL, POT_RAB_TOL))
        rw_pkg = rng.uniform(*POT_RW_RANGE)
        for _ in range(2):
            seg = rng.normal(0, POT_SEG_SIGMA, N_TAPS)
            pots.append(Pot(rab_pkg * (1 + rng.normal(0, POT_MATCH_SIGMA)),
                            rw_pkg * (1 + rng.normal(0, 0.05)), seg))

    lot_is = np.exp(rng.uniform(np.log(diode_is_range[0]), np.log(diode_is_range[1])))
    lot_n = rng.uniform(*DIODE_N_RANGE)
    lot_eg = rng.uniform(*DIODE_EG_RANGE)
    diodes = [Diode(lot_is * np.exp(rng.normal(0, DIODE_UNIT_SIGMA)),
                    lot_n * (1 + rng.normal(0, 0.01)),
                    rng.uniform(*DIODE_RS_RANGE), lot_eg) for _ in range(4)]

    pump = {c: dict(Rin=thin(1e6), Rset=thin(1e6), Rref=thin(10e3), Rfb=thin(20e3), Rout=thin(1e6))
            for c in "AB"}

    return Board(
        r_div=dict(R1=thin(10e3), R2=thin(10e3), R3=thin(33e3), R4=thin(8.2e3),
                   R5=thin(8.2e3), R6=thin(33e3)),
        vos=vos, drift=drift,
        mux_ron={k: rng.uniform(1.5, MUX_RON_MAX) for k in ("x1", "x1c", "x2", "x2c")},
        r_series=np.array([thick(2490.0) for _ in range(16)]),
        pots=pots,
        diodes=diodes,
        pump=pump,
        pred_r=dict(R_D1=thin(100e3), R_D2=thin(100e3), R_D3=thin(100e3), R_D4=thin(100e3)),
        thr_r=dict(R_TH1=thin(4.99e3), R_TH2=thin(5.62e3), R_HYS1=thick(10e3), R_HYS2=thick(2e6)),
        leak25={k: float(rng.normal(0, POT_LEAK_25C_SIGMA)) for k in ("H1", "H2", "YP", "YN")},
        adc=dict(offset=float(rng.normal(0, ADC_OFFSET_SIGMA)), gain=float(rng.normal(0, ADC_GAIN_SIGMA))),
        buf_vos={k: float(_clipped_normal(rng, OPAMP_VOS_SIGMA, OPAMP_VOS_MAX)) for k in ("H1", "H2", "YP", "YN")},
        dac=dict(vref=2.048 * (1 + rng.uniform(-DAC_VREF_TOL, DAC_VREF_TOL)),
                 offA=float(rng.normal(0, DAC_OFFSET_SIGMA)), offB=float(rng.normal(0, DAC_OFFSET_SIGMA)),
                 inlA=float(rng.normal(0, DAC_INL_SIGMA)), inlB=float(rng.normal(0, DAC_INL_SIGMA))),
        vcc=float(rng.uniform(*vcc_range)),
        seed=seed,
    )
