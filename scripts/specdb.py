#!/usr/bin/env python3
"""Check (and list) GPUInfo's reference specification file.

    scripts/specdb.py check [packaging/Data/gpu-specs.txt]
    scripts/specdb.py list  [packaging/Data/gpu-specs.txt]
    scripts/specdb.py urls  [packaging/Data/gpu-specs.txt]   (network)

urls asks every source address once and lists those that do not answer
with a page (it does not compare the values with the page). check fails when a record breaks the rules in the file's header: IDs in
the form [vvvv:dddd] or [vvvv:dddd ssss:tttt], known field names only,
no record twice, numeric memory sizes, a scope from the list in the file's
header, lines GPUInfo can read whole, and at least one source line with an
https URL per record. The file is plain text, so it can be updated
without a new GPUInfo; run check before shipping a new version of it.
"""
import re
import sys
from pathlib import Path

FIELDS = {'name', 'chip', 'family', 'memory_size_mib', 'memory_type', 'memory_bus_width', 'memory_bandwidth',
          'shader_units', 'base_clock', 'boost_clock', 'memory_clock', 'board_power', 'kind', 'scope', 'source'}
SCOPES = {'reference model', 'integrated graphics', 'shared ID', 'emulated device', 'board'}
MAX_LINE = 1000     # GPUInfo's parser (src/specdb.c) reads lines of up to 1023 bytes
HEAD = re.compile(r'^\[([0-9a-f]{4}):([0-9a-f]{4})(?: ([0-9a-f]{4}):([0-9a-f]{4}))?\]$')
UNITS = {'memory_bus_width': r'^\d+ bit$', 'memory_bandwidth': r'^\d+(\.\d+)? GB/s$',
         'base_clock': r'^\d+ MHz$', 'boost_clock': r'^\d+ MHz$', 'memory_size_mib': r'^\d+$'}


def parse(path):
    records, errors, cur, version = [], [], None, None
    for n, raw in enumerate(Path(path).read_text(encoding='ascii').split('\n'), 1):
        line = raw.strip()
        if len(raw) > MAX_LINE:
            errors.append('%d: line of %d bytes; GPUInfo reads at most %d' % (n, len(raw), MAX_LINE))
        if line.startswith('# version '):
            version = line[10:].strip()
        if not line or line.startswith('#'):
            continue
        m = HEAD.match(line)
        if m:
            cur = {'id': line, 'line': n, 'fields': {}, 'sources': []}
            records.append(cur)
            continue
        if line.startswith('['):
            errors.append('%d: malformed record start %r' % (n, line))
            cur = None
            continue
        if cur is None or ':' not in line:
            errors.append('%d: line outside a record or without "key: value"' % n)
            continue
        key, value = (x.strip() for x in line.split(':', 1))
        if key not in FIELDS:
            errors.append('%d: unknown field %r in %s' % (n, key, cur['id']))
        elif key == 'source':
            cur['sources'].append(value)
        elif key in cur['fields']:
            errors.append('%d: %s given twice in %s' % (n, key, cur['id']))
        else:
            cur['fields'][key] = value
            if key in UNITS and not re.match(UNITS[key], value):
                errors.append('%d: %s %r does not have the form %s' % (n, key, value, UNITS[key]))
    return version, records, errors


def check(path):
    version, records, errors = parse(path)
    if not version or not re.match(r'^\d{4}-\d{2}-\d{2}$', version):
        errors.append('no "# version YYYY-MM-DD" line')
    seen = {}
    for r in records:
        if r['id'] in seen:
            errors.append('%d: %s also at line %d' % (r['line'], r['id'], seen[r['id']]))
        seen[r['id']] = r['line']
        if not any(re.search(r'https://\S+', s) for s in r['sources']):
            errors.append('%d: %s has no source with an https URL' % (r['line'], r['id']))
        if 'name' not in r['fields']:
            errors.append('%d: %s has no name' % (r['line'], r['id']))
        scope = r['fields'].get('scope')
        if scope not in SCOPES:
            errors.append('%d: %s has scope %r; one of %s' % (r['line'], r['id'], scope, ', '.join(sorted(SCOPES))))
        elif scope == 'board' and r['id'].count(':') != 2:
            errors.append('%d: %s is a board record without subsystem IDs' % (r['line'], r['id']))
    for e in errors:
        print(e)
    print('%s: version %s, %d records, %d problems' % (path, version, len(records), len(errors)))
    return 1 if errors else 0


def urls(path):
    import urllib.request
    seen, bad = {}, 0
    for r in parse(path)[1]:
        for src in r['sources']:
            m = re.search(r'https://\S+', src)
            if not m or m.group(0) in seen:
                continue
            url = m.group(0)
            try:
                req = urllib.request.Request(url, method='GET', headers={'User-Agent': 'gpuinfo-specdb-check'})
                with urllib.request.urlopen(req, timeout=30) as resp:
                    seen[url] = resp.status
            except Exception as e:  # noqa: BLE001 - every failure is reported
                seen[url] = getattr(e, 'code', None) or type(e).__name__
            if seen[url] != 200:
                bad += 1
                print('%s  %s (%s)' % (seen[url], url, r['id']))
    print('%d addresses, %d did not answer with a page' % (len(seen), bad))
    return 1 if bad else 0


def main():
    op = sys.argv[1] if len(sys.argv) > 1 else 'check'
    path = sys.argv[2] if len(sys.argv) > 2 else str(Path(__file__).resolve().parent.parent /
                                                       'packaging/Data/gpu-specs.txt')
    if op == 'check':
        return check(path)
    if op == 'urls':
        return urls(path)
    if op == 'list':
        for r in parse(path)[1]:
            print(r['id'], r['fields'].get('name', '?'))
        return 0
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main())
