"""The EqProp XOR board, Rev B.1, as one network description.

This file is the one place the board's network is written down. The
firmware's lib/eqprop_core/src/board_map.h and board_map.cpp are generated
from it:

    python3 tools/gen_board_map.py            # rewrite both files
    python3 tools/gen_board_map.py --check    # fail if they have drifted

Where the facts come from:
  - The network (terminals, which weight joins what, nudge signs, rails,
    dataset, pot model) is the repo's sim/eqprop/xor.py make_xor_network()
    and sim/eqprop/network.py WeightParams. Terminals are numbered the same
    way (sources 0..5, then nodes 6..9), so a weight here is the same
    connection as in the Python Network. tools/test_gen_board_map.py checks
    this against xor.py when the repo is next to the firmware.
  - Which pot chip and wiper holds each weight, the chip selects, the ADC
    inputs, the DAC channels, the comparator thresholds and the pump
    strength come from the schematic (docs/firmware.md and docs/kicad/*.md),
    because the Python Network has no board details.
"""
from gen_board_map import Board, Pot, Dac, Source, Node, Weight, Pump, Sample, Function


def truth(outputs):
    """Samples for a function of X1 and X2. outputs: its answers for inputs
    00, 01, 10, 11 (X1 then X2); 1 is a 300 mV target, 0 is 0 mV. The order
    is the repo's XOR_DATASET."""
    return [Sample(bits, 300 if out == "1" else 0)
            for bits, out in zip(("00", "01", "10", "11"), outputs)]


BOARD = Board(
    name="XorRevB1",
    ns="xor_revb1",
    title="EqProp XOR board, Rev B.1",
    network_note="The 2-2-1 XOR network on Rev B.1",

    # MCP4251 pots in chip-select order, then the MCP4822 DAC. The pin is
    # only a comment here; src/pins.h drives them (the test checks they agree).
    pots=[
        Pot("U6", "CS_POT1", "D4"),
        Pot("U7", "CS_POT2", "D5"),
        Pot("U8", "CS_POT3", "D6"),
        Pot("U9", "CS_POT4", "D7"),
        Pot("U10", "CS_POT5", "D8"),
        Pot("U11", "CS_POT6", "D10"),
        Pot("U12", "CS_POT7", "A2"),
        Pot("U13", "CS_POT8", "A3"),
    ],
    dac=Dac("U14", "CS_DAC", "D9"),

    # ADS1115 address: ADDR grounded.
    adc_address=0x48,

    # Inputs, in sample bit order (bit 0 = first).
    inputs=["X1", "X2"],

    # Sources (the repo's fixed nodes 0..5), in the repo's order.
    sources=[
        Source("X1", input="X1"),
        Source("X1_COMP", input="X1", invert=True),
        Source("X2", input="X2"),
        Source("X2_COMP", input="X2", invert=True),
        Source("V_LOW", level="low"),
        Source("V_HIGH", level="high"),
    ],
    # V_LOW and V_HIGH come from a 33k / 8.2k divider on +5V (xor.py).
    divider_kohm=(33.0, 8.2),

    # Nodes (the repo's free nodes), each read by one ADS1115 input
    # through its buffer.
    nodes=[
        Node("H1", ain=0),
        Node("H2", ain=1),
        Node("YP", ain=2),
        Node("YN", ain=3),
    ],

    # W1..W16 as in make_xor_network(): (name, from, to, pot, wiper).
    weights=[
        Weight("W1", "X1", "H1", "U6", 0),
        Weight("W2", "X1", "H2", "U6", 1),
        Weight("W3", "X1_COMP", "H1", "U7", 0),
        Weight("W4", "X1_COMP", "H2", "U7", 1),
        Weight("W5", "X2", "H1", "U8", 0),
        Weight("W6", "X2", "H2", "U8", 1),
        Weight("W7", "X2_COMP", "H1", "U9", 0),
        Weight("W8", "X2_COMP", "H2", "U9", 1),
        Weight("W9", "V_LOW", "H1", "U10", 0),
        Weight("W10", "V_LOW", "H2", "U10", 1),
        Weight("W11", "V_HIGH", "H1", "U11", 0),
        Weight("W12", "V_HIGH", "H2", "U11", 1),
        Weight("W13", "H1", "YP", "U12", 0),
        Weight("W14", "H1", "YN", "U12", 1),
        Weight("W15", "H2", "YP", "U13", 0),
        Weight("W16", "H2", "YN", "U13", 1),
    ],

    # Howland pumps: the repo's nudge_signs (+1 into YP, -1 into YN) and
    # output_pos/neg (prediction = YP - YN). DAC A drives YP, B drives YN.
    pumps=[
        Pump("YP", dac="A", sign=+1),
        Pump("YN", dac="B", sign=-1),
    ],

    # What SW3 trains, picked by where SW1 and SW2 sit (written X1 then X2)
    # when training starts. XOR is the repo's XOR_DATASET, and its samples
    # must stay as they are: the ID stored with saved weights covers them.
    functions=[
        Function("XOR", switches="00", samples=truth("0110")),
        Function("OR", switches="10", samples=truth("0111")),
        Function("NAND", switches="01", samples=truth("1110")),
        Function("AND", switches="11", samples=truth("0001")),
    ],

    # Comparator U18 thresholds on PRED (the green LEDs), mV.
    class_high_mv=163,
    class_low_mv=132,

    # Weight: a 2.49k resistor to the A pin of one MCP4251-104 channel whose
    # W and B pins are tied (pins 5/6 and 9/10 on the schematic). R_AB is
    # 100k +-20% and R_W 75 ohm typical (160 max at 5.5 V) per the datasheet,
    # DS22060; the repo's WeightParams uses the same values. The firmware's
    # formula is in network.h tapResistance().
    r_series=2490.0,
    r_wiper=75.0,
    r_pot=100000.0,
    max_tap=256,

    # Pumps: 2 uA per volt of DAC output; MCP4822 at gain 2x with the
    # 2.048 V reference gives 1 mV per code.
    pump_ua_per_v=2.0,
    dac_mv_per_code=1.0,
    # Own-node swing the self-test expects for a +-250 code pump step with
    # every weight at tap 0, from the circuit model.
    model_pump_swing_uv=59000,

    notes="""\
The ADS1115 reads H1, H2, YP and YN through buffers on AIN0..AIN3.
Each Howland pump sources I = 2 uA/V * (V_DAC - V_MID_PUMP) into its node.
Input muxes MUX_A (X1) and MUX_B (X2): select low gives X = V_LOW (0),
high gives X = V_HIGH (1); X_COMP is the opposite. SW1/SW2 reach the
muxes through 10k, so the Nano can override them by driving the pins.
A weight is about 2.565k at tap 256 and 102.49k at tap 0 (network.h).
""",
)
