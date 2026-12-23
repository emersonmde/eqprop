"""Released manufacturing files must stay intact and match the design they came from.

Each fab/<revision>/ folder holds the exact files uploaded for that board
revision. A design change without a new release folder fails
test_design_unchanged_since_current_release; fab/B.1/README.md explains how
to make a release.
"""
import csv
import hashlib
import json
from pathlib import Path
import shutil
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import release_sources  # noqa: E402

RELEASE_FILES = ['pcbway-gerbers.zip', 'bom-pcbway.csv', 'positions-smd.csv',
                 'assembly-support.zip']
RELEASE_METADATA = ['README.md', 'SHA256SUMS', 'release-sources.json']
# Folders are named by board revision (B.1, B.2, C.1, ...); the last in name
# order is the current release.
RELEASES = sorted(p.parent for p in (ROOT / 'fab').glob('*/release-sources.json'))
CURRENT = RELEASES[-1] if RELEASES else None


def read_sums(folder):
    sums = {}
    for line in (folder / 'SHA256SUMS').read_text().splitlines():
        digest, name = line.split(maxsplit=1)
        sums[name.lstrip('*')] = digest
    return sums


def bom_by_reference(path):
    """One entry per reference, whether the BOM is grouped or not."""
    parts = {}
    with path.open(newline='') as f:
        for row in csv.DictReader(f):
            refs = [r.strip() for r in row['References'].split(',') if r.strip()]
            assert len(refs) == int(row['Quantity']), (
                f'{path.name}: quantity {row["Quantity"]} for {len(refs)} references '
                f'({row["References"]})')
            fields = {k: v for k, v in row.items() if k not in ('References', 'Quantity')}
            for ref in refs:
                assert ref not in parts, f'{path.name}: {ref} listed twice'
                parts[ref] = fields
    return parts


def test_a_release_exists():
    assert CURRENT is not None, 'No fab/<revision>/release-sources.json found'


@pytest.mark.parametrize('folder', RELEASES, ids=lambda p: p.name)
def test_release_files_match_sha256sums(folder):
    sums = read_sums(folder)
    assert sorted(sums) == sorted(RELEASE_FILES), (
        f'fab/{folder.name}/SHA256SUMS must list exactly {RELEASE_FILES}')
    for name, digest in sums.items():
        actual = hashlib.sha256((folder / name).read_bytes()).hexdigest()
        assert actual == digest, (
            f'fab/{folder.name}/{name} differs from SHA256SUMS. Released files must '
            f'stay exactly as uploaded; restore it from git.')
    extra = sorted(p.name for p in folder.iterdir()
                   if p.name not in RELEASE_FILES + RELEASE_METADATA)
    assert not extra, f'Unexpected files in fab/{folder.name}: {extra}'


def test_released_bom_matches_source_bom():
    released = bom_by_reference(CURRENT / 'bom-pcbway.csv')
    source = bom_by_reference(ROOT / release_sources.SOURCE_BOM)
    assert set(released) == set(source), (
        f'Parts only in fab/{CURRENT.name}: {sorted(set(released) - set(source))}; '
        f'only in {release_sources.SOURCE_BOM}: {sorted(set(source) - set(released))}')
    differing = [f'{ref} {field}: released {released[ref][field]!r}, '
                 f'source {source[ref].get(field)!r}'
                 for ref in sorted(source) for field in released[ref]
                 if released[ref][field] != source[ref].get(field)]
    assert not differing, (f'fab/{CURRENT.name}/bom-pcbway.csv and '
                           f'{release_sources.SOURCE_BOM} differ:\n  ' + '\n  '.join(differing))


def test_design_unchanged_since_current_release():
    recorded = json.loads((CURRENT / 'release-sources.json').read_text())
    changed = release_sources.differences(recorded, ROOT)
    if changed:
        pytest.fail(
            f'Design sources changed since release {CURRENT.name} '
            f'(commit {recorded["source_commit"][:7]}):\n  - ' + '\n  - '.join(changed) +
            f'\nThe files in fab/{CURRENT.name}/ no longer describe this design. If the '
            f'change is intended, export a new release (fab/B.1/README.md, "Keeping '
            f'releases current"). If not, restore these files from commit '
            f'{recorded["source_commit"][:7]}.', pytrace=False)


# The checks above must actually catch edits. These run them on a copy.

def _copy_design(tmp_path):
    shutil.copytree(ROOT / release_sources.CAD, tmp_path / release_sources.CAD,
                    ignore=shutil.ignore_patterns('*-backups', 'fp-info-cache', '*.kicad_prl'))
    (tmp_path / 'docs').mkdir()
    shutil.copy(ROOT / release_sources.SOURCE_BOM, tmp_path / release_sources.SOURCE_BOM)
    return tmp_path, release_sources.fingerprint(tmp_path)


def _edit_project(root, change):
    path = root / release_sources.PROJECT
    project = json.loads(path.read_text())
    change(project)
    path.write_text(json.dumps(project, indent=2))


def test_change_detection_catches_pcb_edit(tmp_path):
    root, recorded = _copy_design(tmp_path)
    assert release_sources.differences(recorded, root) == []
    pcb = root / release_sources.CAD / 'eqprop-xor.kicad_pcb'
    pcb.write_text(pcb.read_text().replace('(width 0.25)', '(width 0.3)', 1))
    assert release_sources.differences(recorded, root) == [
        'cad/eqprop-xor/eqprop-xor.kicad_pcb: changed']


def test_change_detection_catches_net_class_edit(tmp_path):
    root, recorded = _copy_design(tmp_path)

    def narrow_default_clearance(project):
        default = next(c for c in project['net_settings']['classes'] if c['name'] == 'Default')
        default['clearance'] = 0.2

    _edit_project(root, narrow_default_clearance)
    assert release_sources.differences(recorded, root) == [
        f'{release_sources.PROJECT} [net_settings.classes]: changed']


def test_change_detection_ignores_project_rewrites_by_kicad(tmp_path):
    root, recorded = _copy_design(tmp_path)

    def rewrite_exclusions(project):
        project['erc']['erc_exclusions'] = [
            [entry[0].split('|/')[0] + '|||', entry[1]]
            for entry in project['erc']['erc_exclusions']]

    _edit_project(root, rewrite_exclusions)
    assert release_sources.differences(recorded, root) == []


def test_change_detection_catches_added_sheet(tmp_path):
    root, recorded = _copy_design(tmp_path)
    (root / release_sources.CAD / 'extra.kicad_sch').write_text('(kicad_sch)')
    assert release_sources.differences(recorded, root) == [
        'cad/eqprop-xor/extra.kicad_sch: added']
