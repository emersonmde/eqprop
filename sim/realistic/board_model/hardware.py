"""What the Nano firmware can actually touch: taps, mux bits, DAC codes, ADS1115 readings.

`SimHardware` wraps one BoardPhysics and exposes a HAL-like interface. The firmware model
(firmware_model.py) only talks to this interface, never to true node voltages, so the
training result includes every measurement error the real firmware would see:
  * ADS1115 at PGA +/-4.096 V: 125 uV LSB, ~40 uV rms input noise at 860 SPS (datasheet
    266.93 uVpp), per-board offset and gain error, plus each U17 buffer's own offset.
  * Supply noise: the network is ratiometric to +5V but the ADC reference is internal, so
    supply wander appears in every reading (white per conversion + slow drift between phases).
  * DAC: MCP4822 codes -> volts with reference/offset/INL errors (board.py), quantized at 1 mV.
"""

import numpy as np

from .board import BoardPhysics
from .parts import ADC_LSB, ADC_NOISE_860SPS


class SimHardware:
    def __init__(self, board, temp_c=25.0, vcc=None, adc_noise=ADC_NOISE_860SPS,
                 supply_white=0.3e-3, supply_drift=0.2e-3, seed=0, green_shift=0.0):
        self.ph = BoardPhysics(board, temp_c, vcc)
        self.rng = np.random.default_rng(seed + 1000003)
        self.adc_noise = adc_noise
        self.supply_white = supply_white
        self.supply_drift = supply_drift
        self.taps = np.full(16, 128, dtype=int)
        self.x = (0, 0)
        self.codes = (2048, 2048)
        self._state = None
        self._drift = 0.0
        self.conversions = 0
        self.spi_writes = 0
        # The two green LEDs draw slightly different currents, so +5 V (and with it the
        # ratiometric network) steps by green_shift volts when the comparator changes state.
        # Which LED draws more is random per board. 0 = off.
        sign = 1 if np.random.default_rng(seed + 77).random() < 0.5 else -1  # own rng: keeps noise paired
        self.green_shift = green_shift * sign
        self._comp = 0
        self.green_flips = 0

    # ---------------------------------------------------------- actuators
    def set_taps(self, taps):
        taps = np.asarray(taps, dtype=int)
        self.spi_writes += int(np.sum(taps != self.taps))
        self.taps = taps.copy()
        self._state = None

    def set_inputs(self, x1, x2):
        self.x = (int(x1), int(x2))
        self._state = None

    def set_dac(self, code_a, code_b):
        self.codes = (int(np.clip(code_a, 0, 4095)), int(np.clip(code_b, 0, 4095)))
        self._state = None

    # ---------------------------------------------------------- truth (for evaluation only)
    def settle(self):
        """Analog settling is not modeled (DC only): the network jumps to equilibrium."""
        if self._state is None:
            va = self.ph.dac_voltage("A", self.codes[0])
            vb = self.ph.dac_voltage("B", self.codes[1])
            self._state = self.ph.solve(self.taps, self.x, vdac=(va, vb))
            if self.green_shift:
                up, dn = self.ph.thresholds()
                p = self.ph.pred_voltage(self._state)
                new = 1 if p > up else 0 if p < dn else self._comp
                self.green_flips += int(new != self._comp)
                self._comp = new
            # each new phase: supply drifts a little (random walk)
            self._drift += self.rng.normal(0, self.supply_drift)
        return self._state

    # ---------------------------------------------------------- sensor
    def read_adc(self, n_avg=1):
        """Average of n_avg single-shot conversions per channel: (H1, H2, YP, YN) in volts."""
        st = self.settle()
        b = self.ph.b
        out = np.empty(4)
        for c, node in enumerate(("H1", "H2", "YP", "YN")):
            v = st[node]
            dsup = self._drift + self.rng.normal(0, self.supply_white, n_avg) - self.green_shift * self._comp
            vin = v * (1 + dsup / self.ph.vcc) + b.buf_vos[node] + b.adc["offset"]
            vin = vin + self.rng.normal(0, self.adc_noise, n_avg)
            code = np.clip(np.round(vin * (1 + b.adc["gain"]) / ADC_LSB), -32768, 32767)
            out[c] = code.mean() * ADC_LSB
        self.conversions += 4 * n_avg
        return out
