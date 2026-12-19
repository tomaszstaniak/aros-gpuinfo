#!/usr/bin/env python3
"""Checks of GPUInfo's reports from the q35 machine of run-q35.sh.

The machine: std VGA (1234:1111) as the boot display and two virtio GPUs
(1af4:1050) behind two PCI Express root ports. Usage: check-q35.py DIR
"""
import json
import sys
from pathlib import Path

failures = []


def check(cond, what):
    print(('ok    ' if cond else 'FAIL  ') + what)
    if not cond:
        failures.append(what)


def main():
    d = Path(sys.argv[1])
    rc = dict(line.split() for line in (d / 'rc.txt').read_text().split('\n') if line.strip())
    for step in ('json', 'text', 'card', 'sensors'):
        check(rc.get(step) == '0', '%s report returned 0 (got %s)' % (step, rc.get(step)))
    r = json.loads((d / 'q35.json').read_text())
    devs = r['pci']['display_controllers']
    virtio = [x for x in devs if x['vendor_id'] == '0x1af4' and x['product_id'] == '0x1050']
    vga = [x for x in devs if x['vendor_id'] == '0x1234']
    check(len(virtio) == 2, 'two virtio GPUs found')
    check(len(vga) == 1 and not vga[0].get('pci_express'), 'std VGA found, no PCI Express')
    for x in virtio:
        a = x['address']
        p = x.get('pcie', {})
        check(p.get('status') == 'ok', a + ': PCI Express link read')
        check((p.get('max_speed'), p.get('max_width'), p.get('current_speed'), p.get('current_width')) == (1, 1, 1, 1),
              a + ': link 2.5 GT/s x1 at 2.5 GT/s x1')
        check(p.get('upstream', {}).get('status') == 'ok', a + ': upstream root port read')
        check(x.get('kind') == 'virtual', a + ': kind virtual')
        check(x.get('intx', {}).get('pin') == 'INTA', a + ': interrupt pin INTA')
        check(x.get('msix', {}).get('present') is True, a + ': MSI-X present')
        rb = x.get('resizable_bar', {}).get('status')
        check(rb in ('absent', 'unavailable', 'ok'), a + ': Resizable BAR status %s' % rb)
        check(x.get('extended_config') is True, a + ': extended configuration space readable (via %s)'
              % x.get('extended_config_source'))
    codes = [w['code'] for w in r.get('warnings', [])]
    check('IDENTICAL_ADAPTERS' in codes, 'IDENTICAL_ADAPTERS reported')
    check('PCI_CONFIG_INVALID' not in codes, 'no PCI_CONFIG_INVALID')
    s = json.loads((d / 'sensors.json').read_text())
    check(s.get('schema') == 'gpuinfo-sensors' and 'read_at' in s.get('sensors', {}), 'SENSORS gives the sensor object with its read time')
    card = (d / 'card.txt').read_text()
    links = [l for l in card.split('\n') if 'Bus interface' in l and 'PCIe Gen1 x1 @ PCIe Gen1 x1' in l]
    check(len(links) == 2, 'card view shows both links')
    print('%d failed' % len(failures))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
