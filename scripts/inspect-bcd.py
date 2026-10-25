#!/usr/bin/env python3
"""Read an existing Windows BCD hive without changing its boot configuration.

Requires the optional python-registry package. Unknown element data is retained
as hex rather than interpreted as an undocumented Windows device structure.
"""
import argparse
import hashlib
import json
from pathlib import Path
import sys


def inspect(path):
    from Registry import Registry

    hive = Registry.Registry(str(path))
    objects = []
    for obj in hive.open('Objects').subkeys():
        try:
            elements = obj.subkey('Elements').subkeys()
        except Registry.RegistryKeyNotFoundException:
            continue
        row = {'object': obj.name(), 'elements': {}}
        for element in elements:
            value = element.value('Element').value()
            if isinstance(value, bytes):
                data = {'hex': value.hex()}
                # BCD element format nibble: 2 = string; 5 = integer;
                # 6 = boolean. Device blobs are intentionally not decoded.
                kind = (int(element.name(), 16) >> 24) & 0xf
                if kind == 2:
                    data['text'] = value.decode('utf-16le').rstrip('\0')
                elif kind in (5, 6) and 0 < len(value) <= 8:
                    data['integer'] = int.from_bytes(value, 'little')
            else:
                data = {'value': value}
            row['elements'][element.name()] = data
        objects.append(row)
    return {'path': str(path.resolve()),
            'sha256': hashlib.sha256(path.read_bytes()).hexdigest(),
            'mode': 'READ_ONLY', 'objects': objects}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('hive', type=Path)
    args = parser.parse_args()
    try:
        result = inspect(args.hive)
    except ImportError:
        parser.exit(2, 'Missing optional dependency: install python-registry in a virtual environment.\n')
    except Exception as error:
        parser.exit(1, f'BCD inspection failed: {error}\n')
    json.dump(result, sys.stdout, indent=2)
    print()


if __name__ == '__main__':
    main()
