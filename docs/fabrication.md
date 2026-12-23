# PCBWay prototype fabrication and assembly

## Generate a package from this repository

The files the B.1 boards were made from are released in [fab/B.1](../fab/B.1/README.md); order from those to build more B.1 boards.

For a design change, run the simulation suite from README.md, then `python tools/export_manufacturing.py`. It runs KiCad ERC/DRC/parity, checks the exported netlist and BOM/placement population against the manifest, and creates `build/manufacturing/` plus `build/pcbway-gerbers.zip` and `build/assembly-support.zip` (both assembly drawings and the schematic, as one supporting attachment). The directory contains Gerbers/drill, grouped BOM, top SMD positions, schematic PDF, assembly drawings, check reports, hashes and `release-sources.json`, the fingerprint of the design sources. Source BOM updates use `python tools/generate_bom.py`.

The script refuses an existing destination to prevent mixing releases. Move a package you need to retain elsewhere, or explicitly remove disposable build output before exporting again. Files you upload for an order become a release: copy them into `fab/<revision>/` as fab/B.1/README.md describes ("Keeping releases current"), and do not silently regenerate them under the same order. KiCad writes the export time into Gerbers, drawings and the PDF, so a later export of the same design differs in those timestamps only. `sim/tests/test_fab_release.py` fails when the design sources differ from the latest release.

## Quote settings and upload sequence

Use the following reviewed preferences; verify actual available options and prices on PCBWay when quoting:

| Setting | Intended selection |
|---|---|
| Board | 106 × 88 mm; two layers |
| Material / thickness | FR-4, 1.6 mm |
| Copper | 1 oz |
| Solder mask | Black, both sides |
| Silkscreen | White, both sides |
| Finish | ENIG |
| Quantity | Last discussed: five boards, two assembled; confirm at order |
| Assembly | Turnkey preferred, including seven through-hole components |

Upload `pcbway-gerbers.zip` to the PCB fabrication quote, not the full source repository. For assembly provide the grouped BOM, positions-smd.csv and assembly-support.zip (assembly-top.svg, assembly-bottom.svg and schematic.pdf). The bottom guide drawing helps confirm the back silkscreen. Positions are in millimeters using the same KiCad global origin as fabrication exports; all 124 SMD parts are on top.

Review PCBWay's inferred size, layers, holes and silkscreen. Compare its placement/polarity preview with the assembly drawing, particularly IC pin 1, diodes/LEDs, USB connector and Nano orientation. The BOM has exact preferred MPNs, not confirmed stock. Review every substitution and update CAD/manifest/BOM together if accepted.

## Assembly questions to resolve

- B3U-1000P SW3 is not washable: confirm a compatible process or installation after wet cleaning.
- Confirm the classic 5 V A000005 Nano/module and its header supply/installation; do not substitute another Nano family member.
- Confirm assembly of the anchored USB connector, slide switches, LEDs and module in the through-hole operation.
- Retain precision resistor tolerances, mux/op-amp selection, Schottky diode technology and specified footprints.
- Confirm DFM exceptions are limited to the reviewed connector land pattern; do not approve global clearance reductions.

B.1 was ordered from the files in fab/B.1, and two assembled boards were received and tested on 2026-12-23 ([bench record](bench/2026-12-23-b1-bring-up.md)). For a new order, review final sourcing, DFM, quantities, shipping and total price before authorizing payment. Keep order IDs, prices and supplier contacts with your own records, not in this repository; the release folder records the uploaded files, their hashes and the source commit. Current website behavior/pricing must be checked live.
