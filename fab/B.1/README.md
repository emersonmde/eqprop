# EqProp XOR board, revision B.1: released manufacturing files

These are the exact files uploaded to PCBWay for the B.1 prototype
boards. The assembled B.1 boards were built from them. They were exported on
2026-09-10 with KiCad 9.0.7 by `tools/export_manufacturing.py` from commit
`f1ba7cce7b5f01f769748a7b97b53a0ac5d654af`.

| File | Contents | Used for |
|---|---|---|
| `pcbway-gerbers.zip` | Copper, solder mask, paste and silkscreen Gerbers for both sides, board outline, Gerber job file, Excellon drill file | Bare PCB fabrication |
| `bom-pcbway.csv` | Bill of materials grouped by part: references, quantity, value, footprint, manufacturer part number, tolerance/rating, datasheet, assembly notes. 131 fitted parts | Assembly |
| `positions-smd.csv` | Pick-and-place positions of the 124 SMD parts, in millimetres from the KiCad global origin, all on the top side | Assembly |
| `assembly-support.zip` | `assembly-top.svg` and `assembly-bottom.svg` drawings and `schematic.pdf` (nine pages) | Assembly reference; one archive because PCBWay accepts a single supporting attachment |
| `SHA256SUMS` | SHA-256 of the four files above | Integrity check |
| `release-sources.json` | SHA-256 of the design sources at the release commit | Release tracking (below) |

Check the files with `shasum -a 256 -c SHA256SUMS` in this folder.

## Board

- 106 × 88 mm, two layers, FR-4 (TG150 was selected), 1.6 mm, 1 oz copper
- Black solder mask and white silkscreen on both sides, ENIG finish, tented vias
- 0.25 mm minimum track width and clearance, 0.6/0.3 mm vias, 0.3 mm minimum
  hole, 0.5 mm copper-to-edge clearance. J1 (GCT USB4085) alone has 0.15 mm
  pad-to-pad spacing, matching the vendor land pattern; this is the only
  clearance exception (`cad/eqprop-xor/eqprop-xor.kicad_dru`).
- 131 fitted parts: 124 SMD on the top side and seven through-hole parts:
  U3 (Arduino Nano A000005, classic 5 V, on headers), SW1, SW2, D_GRN1,
  D_GRN2, D_PWR1 and J1.

## Ordering from these files

1. **PCB:** upload `pcbway-gerbers.zip` and select the board settings above.
   Check the fab's reading of size, layer count, holes and both silkscreens.
2. **Assembly:** upload `bom-pcbway.csv` as the BOM, `positions-smd.csv` as
   the placement file and `assembly-support.zip` as the supporting attachment.
   Ask for these in the assembly notes:
   - SW3 (Omron B3U-1000P) is not washable: install it after wet cleaning, or
     use a compatible process.
   - Use the classic 5 V Nano A000005 with headers, fitted after reflow.
     No other Nano variant.
   - Assemble all seven through-hole parts.
   - Keep the listed manufacturer part numbers, tolerances and footprints;
     review every proposed substitution before accepting it.
3. Before approving production, compare the assembler's placement and polarity
   preview with `assembly-top.svg`: IC pin 1, diode and LED cathodes, J1 and
   the Nano's orientation. Do not accept clearance reductions beyond the J1
   exception.

Stock, prices and lead times are not part of this release; check them when
ordering.

## Keeping releases current

`sim/tests/test_fab_release.py` checks that:

- every file here still matches `SHA256SUMS`;
- `bom-pcbway.csv` lists the same parts, part for part, as
  `docs/bom-pcbway.csv`;
- the schematic sheets, PCB, custom rules, project libraries, design
  manifest, source BOM and the design-rule and net-class settings of
  `eqprop-xor.kicad_pro` are unchanged since the release commit.

A design change therefore fails that test until a new release exists. To make
one:

1. Run `python tools/export_manufacturing.py` from a clean commit. It
   validates the design (ERC, DRC with schematic parity, netlist, BOM and
   placement population) and writes `build/manufacturing/` together with
   `build/pcbway-gerbers.zip` and `build/assembly-support.zip`.
2. Create `fab/<revision>/` and copy in the two archives,
   `manufacturing/bom-pcbway.csv`, `manufacturing/positions-smd.csv` and
   `manufacturing/release-sources.json` (add `"revision": "<revision>"`).
   Check that `source_has_uncommitted_changes` is `false`.
3. In that folder run
   `shasum -a 256 pcbway-gerbers.zip bom-pcbway.csv positions-smd.csv assembly-support.zip > SHA256SUMS`
   and add a README like this one.

Release folders are compared in name order, so the last one (for example
`C.1` after `B.1`) is the current release. Keep earlier folders: they record
what was built.
