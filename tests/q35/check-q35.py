#!/usr/bin/env python3
"""Checks of GPUInfo's reports from the q35 machine of run-q35.sh.

Usage: check-q35.py DIR [TOPOLOGY] [EXT_SOURCE]
TOPOLOGY is two (default), one, bridge or mixed, as in run-q35.sh; std VGA
(1234:1111) is the boot display in all. EXT_SOURCE (any, method,
attribute) says which pci.hidd path must report the extended
configuration space.
"""
import csv
import json
import sys
from pathlib import Path

failures = []
VIRTIO = {'two': 2, 'one': 1, 'bridge': 2, 'mixed': 1}
SOURCE = {'method': 'HasExtendedConfig()', 'attribute': 'aHidd_PCIDevice_ExtendedConfig'}


def check(cond, what):
    print(('ok    ' if cond else 'FAIL  ') + what)
    if not cond:
        failures.append(what)


def main():
    d = Path(sys.argv[1])
    topo = sys.argv[2] if len(sys.argv) > 2 else 'two'
    ext = sys.argv[3] if len(sys.argv) > 3 else 'any'
    rc = dict(line.split() for line in (d / 'rc.txt').read_text().split('\n') if line.strip())
    for step in ('json', 'text', 'card', 'sensors', 'monitor'):
        check(rc.get(step) == '0', '%s report returned 0 (got %s)' % (step, rc.get(step)))
    r = json.loads((d / 'q35.json').read_text())
    devs = r['pci']['display_controllers']
    virtio = [x for x in devs if x['vendor_id'] == '0x1af4' and x['product_id'] == '0x1050']
    std = [x for x in devs if x['vendor_id'] == '0x1234' and x['address'] == '00:01.0']
    check(len(virtio) == VIRTIO[topo], '%d virtio GPU(s) found (got %d)' % (VIRTIO[topo], len(virtio)))
    check(len(std) == 1 and not std[0].get('pci_express'), 'std VGA at 00:01.0, no PCI Express')
    for x in virtio:
        a = x['address']
        p = x.get('pcie', {})
        up = p.get('upstream', {})
        check(p.get('status') == 'ok', a + ': PCI Express link read')
        check((p.get('max_speed'), p.get('max_width'), p.get('current_speed'), p.get('current_width')) == (1, 1, 1, 1),
              a + ': link 2.5 GT/s x1 at 2.5 GT/s x1')
        check(up.get('status') == 'ok', a + ': upstream port read (%s)' % up.get('port_type'))
        check(x.get('kind') == 'virtual', a + ': kind virtual')
        check(x.get('intx', {}).get('pin') == 'INTA', a + ': interrupt pin INTA')
        check(x.get('msix', {}).get('present') is True, a + ': MSI-X present')
        check(x.get('extended_config') is True, a + ': extended configuration space readable (via %s)'
              % x.get('extended_config_source'))
        if ext != 'any':
            check(x.get('extended_config_source') == SOURCE[ext], a + ': reported by %s' % SOURCE[ext])
        # virtio GPUs have no Resizable BAR capability, and the list must read
        check(x.get('resizable_bar', {}).get('status') == 'absent', a + ': Resizable BAR absent (got %s)'
              % x.get('resizable_bar', {}).get('status'))
    if topo == 'bridge':
        behind = [x for x in virtio if x.get('pcie', {}).get('upstream', {}).get('port_type') == 'downstream switch port']
        check(len(behind) == 1, 'one GPU behind a switch: its upstream port is a downstream switch port')
    if topo == 'mixed':
        bochs = [x for x in devs if x['vendor_id'] == '0x1234' and x['address'] != '00:01.0']
        check(len(bochs) == 1, 'bochs-display found behind a root port')
        # behind a root port QEMU gives it a PCI Express capability; its IDs
        # are those of std VGA, so the two are identical adapters by ID
        check(len(bochs) == 1 and bochs[0].get('pcie', {}).get('status') == 'ok',
              'bochs-display behind a root port: PCI Express link read')
    codes = [w['code'] for w in r.get('warnings', [])]
    check(('IDENTICAL_ADAPTERS' in codes) == (topo != 'one'), 'IDENTICAL_ADAPTERS exactly when two cards share IDs')
    check('PCI_CONFIG_INVALID' not in codes, 'no PCI_CONFIG_INVALID')
    s = json.loads((d / 'sensors.json').read_text())
    check(s.get('schema') == 'gpuinfo-sensors' and 'read_at' in s.get('sensors', {}) and 'drivers' in s,
          'SENSORS gives the sensor set with its read time and drivers')
    card = (d / 'card.txt').read_text()
    links = [l for l in card.split('\n') if 'Bus interface' in l and 'PCIe Gen1 x1 @ PCIe Gen1 x1' in l]
    want = len([x for x in devs if x.get('pcie', {}).get('status') == 'ok'])
    check(len(links) == want and want >= VIRTIO[topo], 'card view shows the link of each PCI Express card')
    rows = list(csv.reader((d / 'monitor.csv').open()))
    check(len({len(x) for x in rows}) == 1, 'monitoring: every CSV row has the same number of fields')
    samples = [dict(zip(rows[0], x)) for x in rows[1:] if x[0] == 'sample' and x[4] != '0']
    check(len(samples) >= 3, 'monitoring: %d full samples' % len(samples))
    for x in devs:
        has = [s_.get(x['address'] + ' PCI Express generation', '') for s_ in samples]
        if x.get('pcie', {}).get('status') == 'ok':
            check(has and set(has) == {'1'}, x['address'] + ': monitoring reads PCI Express generation 1 (%s)' % set(has))
        else:
            check(set(has) == {''}, x['address'] + ': monitoring has no PCI Express values')
    print('%d failed' % len(failures))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
