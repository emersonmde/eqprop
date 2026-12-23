"""Fingerprint the design sources a manufacturing release is exported from.

A release folder under fab/ stores this fingerprint in release-sources.json.
sim/tests/test_fab_release.py compares it with the working tree, so a design
change without a new release fails the tests.
"""
import hashlib
import json
from pathlib import Path

CAD = 'cad/eqprop-xor'
PROJECT = f'{CAD}/eqprop-xor.kicad_pro'
SOURCE_BOM = 'docs/bom-pcbway.csv'

# KiCad rewrites the project file by itself (ERC exclusion keys, colours,
# view settings), so only the sections that change exported output are
# compared: design rules and track/via sizes (Gerber job file, DRC) and the
# net classes with their assignments (job file clearances, schematic PDF).
PROJECT_SECTIONS = [
    ('board', 'design_settings', 'rules'),
    ('board', 'design_settings', 'track_widths'),
    ('board', 'design_settings', 'via_dimensions'),
    ('board', 'design_settings', 'diff_pair_dimensions'),
    ('net_settings', 'classes'),
    ('net_settings', 'netclass_patterns'),
    ('net_settings', 'netclass_assignments'),
]


def _sha256(data):
    return hashlib.sha256(data).hexdigest()


def source_files(root):
    """Schematic sheets, PCB, custom rules, project libraries, the design manifest
    (the export checks the netlist and BOM against it) and the source BOM."""
    cad = Path(root) / CAD
    paths = [*cad.glob('*.kicad_sch'), *cad.glob('*.kicad_pcb'), *cad.glob('*.kicad_dru'),
             *cad.glob('*.kicad_sym'), *cad.glob('*.pretty/*.kicad_mod'),
             *cad.glob('*lib-table'), cad / 'design-manifest.json', Path(root) / SOURCE_BOM]
    return sorted(p.relative_to(root).as_posix() for p in paths
                  if not p.name.startswith('_autosave-'))


def project_settings(root):
    """SHA-256 of each compared project-file section, in canonical JSON."""
    project = json.loads((Path(root) / PROJECT).read_text())
    out = {}
    for path in PROJECT_SECTIONS:
        value = project
        for key in path:
            value = value.get(key) if isinstance(value, dict) else None
        canonical = json.dumps(value, sort_keys=True, separators=(',', ':'))
        out['.'.join(path)] = _sha256(canonical.encode())
    return out


def fingerprint(root):
    root = Path(root)
    return {'files': {f: _sha256((root / f).read_bytes()) for f in source_files(root)},
            'project_settings': project_settings(root)}


def differences(recorded, root):
    """Human-readable list of what differs between a recorded fingerprint and root."""
    now = fingerprint(root)
    found = []
    for name in sorted(set(recorded['files']) | set(now['files'])):
        before, after = recorded['files'].get(name), now['files'].get(name)
        if before != after:
            state = 'added' if before is None else 'removed' if after is None else 'changed'
            found.append(f'{name}: {state}')
    for section in sorted(set(recorded['project_settings']) | set(now['project_settings'])):
        if recorded['project_settings'].get(section) != now['project_settings'].get(section):
            found.append(f'{PROJECT} [{section}]: changed')
    return found
