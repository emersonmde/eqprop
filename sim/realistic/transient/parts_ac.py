"""Time-domain (AC) part parameters for the settling study. Same source tags as board_model/parts.py.

[DS]  datasheet value      [DSF] value from a same-family datasheet (part's own was unreachable)
[ASM] assumption           every [ASM] is listed in the README with why.
"""

# TLV9064 / TLV9062 (TI SBOS839) [DS]: GBW 10 MHz, slew 6.5 V/us, Vos/Aol as in parts.py.
OPAMP_GBW = 10e6
OPAMP_SLEW = 6.5e6            # V/s
OPAMP_PM_POLE = 17e6          # [ASM] 2nd pole placed for ~60 deg unity-gain phase margin
OPAMP_RO = 150.0              # [ASM] open-loop output impedance, typ curve region for this family
OPAMP_CIN = 4e-12             # [ASM] common-mode input capacitance per input
OPAMP_AOL_DB = 120.0          # transient model gain (DC accuracy is the DC model's job)

# MCP4251 (DS22060, site blocked) [DSF] MCP4021 family table, f=1 MHz:
# CA ~75 pF, CW ~120 pF, CB ~75 pF; wiper settling 5 us (50k) -> ~10 us at 100k [ASM].
POT_CA = 75e-12
POT_CW = 120e-12
POT_CB = 75e-12
POT_BREAK_US = 1.0            # [ASM] wiper break-before-make gap when a tap changes
POT_GLITCH_Q = 5e-12          # [ASM] charge kicked into the wiper node on a tap change (C)

# BAT42W (Vishay 86404) [DS]: CD 7 pF typ at VR=1 V, 1 MHz -> CJO ~10 pF at 0 V [FIT], trr 5 ns.
DIODE_CJO = 10e-12
DIODE_VJ = 0.35
DIODE_M = 0.5
DIODE_TT = 5e-9

# TMUX1133 (TI SCDS412) [DS]: transition ~15 ns; [ASM] charge injection ~3 pC, Con ~15 pF.
MUX_TRANS = 15e-9
MUX_QINJ = 3e-12
MUX_CON = 15e-12

# MCP4822 (DS20002249, site blocked) [ASM from memory of datasheet]: slew 0.55 V/us, settle 4.5 us.
DAC_SLEW = 0.55e6
DAC_TAU = 0.8e-6

# ADS1115 [DS]: 860 SPS -> 1.163 ms conversion; single-shot, single-cycle settling; 150 uA while
# converting, 0.5 uA powered down. Board RC in front: 100 ohm + 1 nF C0G (C10/C11/C27/C28) [BOM].
ADC_TCONV = 1 / 860.0
ADC_I_ACTIVE = 150e-6
R_ADC = 100.0
C_ADC = 1e-9

# Board parasitics [ASM]
C_TRACE = 5e-12               # per signal node
C_COMP_IN = 2e-12

# References [BOM]: 1 uF X7R 16 V 0805 on V_LOW_RAW, V_HIGH_RAW, V_MID_RAW.
# [ASM] DC-bias derating to ~0.7 uF at 1-4 V; X7R dielectric absorption ~2.5 %, modelled as two
# series-RC branches (1.5 % of C with tau 100 ms, 1 % with tau 2 s).
C_REF = 0.7e-6
DA_BRANCHES = [(0.015, 0.1), (0.010, 2.0)]

# Supply path [DS/ASM]: MF-NSMF025X PTC 0.45 ohm min, 2.3 ohm max after trip (Bourns);
# LM66100 ~0.08 ohm, TPS22918 ~0.05 ohm [DS typ]; USB cable + host loop 0.2-0.5 ohm [ASM].
R_SUPPLY_RANGE = (0.8, 3.0)
C_BULK = 20e-6               # 3 x 10 uF X5R derated + many 100 nF [ASM]

# Loads that switch while training [ASM unless noted]
I_L_LED_RANGE = (3e-3, 9e-3)   # Nano "L" LED on D13 (1 k or 330 ohm depending on clone)
I_GREEN = (5.0 - 1.9) / 2200   # [BOM] R_LED_G1 / R_LED_R1 2.2 k, one of the two always on
GREEN_MISMATCH = 0.05          # [ASM] Vf mismatch -> current differs ~5 % between the two LEDs
I_I2C_PULLUP = 5.0 / 4700      # [BOM] R20/R21 4.7 k: each line draws ~1.06 mA while low
