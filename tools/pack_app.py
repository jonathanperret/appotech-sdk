#!/usr/bin/env python3
"""Pack a build's manifest and segment files into one .apx file that apx_app_launch() (src/app_launch.c, examples/sd-boot) starts from
the SD card. Any layout works, including LAYOUT=large. Format, all little-endian:

  header (96 bytes): magic 'APXA', version 1, header_bytes, entry, window_count, segment_count, board[32], build_id[24],
                     clock_policy (0 inherit-loader-96, 1 sdk-pll1-144), header_crc (CRC-32 of header+tables with this field 0), 8 reserved
  windows:  {base, length} x window_count      the manifest's reservations, ascending; cleared before loading
  segments: {address, bytes, memory_bytes, crc32, file_offset} x segment_count, ascending
  segment data at file_offset (4-byte aligned)
"""
import argparse
import hashlib
import json
import struct
import zlib
from pathlib import Path

MAGIC = 0x41585041
HEADER = struct.Struct('<6I32s24s4I')
assert HEADER.size == 96


def pack(manifest_path: Path, output: Path) -> dict:
    manifest = json.loads(manifest_path.read_text())
    windows = sorted((base, length) for base, length in manifest['reservations'])
    segments = []
    for segment in sorted(manifest['segments'], key=lambda s: s['address']):
        data = (manifest_path.parent / segment['file']).read_bytes()
        if len(data) != segment['bytes'] or hashlib.sha256(data).hexdigest() != segment['sha256']:
            raise ValueError(f"{segment['file']}: does not match the manifest")
        segments.append((segment['address'], data, segment['memory_bytes']))
    if not 1 <= len(windows) <= 8 or not 1 <= len(segments) <= 16:
        raise ValueError('apx_app_launch takes 1..8 windows and 1..16 segments')
    for base, length in windows:
        if base < 0x02080000 or base + length > 0x02400000:
            raise ValueError(f'window {base:#x}+{length:#x} is outside the claimable DDR 0x02080000..0x02400000')
    header_bytes = HEADER.size + 8 * len(windows) + 20 * len(segments)
    offset = (header_bytes + 3) & ~3
    table = b''
    for address, data, memory in segments:
        table += struct.pack('<5I', address, len(data), memory, zlib.crc32(data), offset)
        offset = (offset + len(data) + 3) & ~3
    window_table = b''.join(struct.pack('<2I', base, length) for base, length in windows)
    policy = 1 if manifest.get('clock_policy') == 'sdk-pll1-144' else 0
    fields = [MAGIC, 1, header_bytes, manifest['entry'], len(windows), len(segments),
              manifest['board'].encode()[:31], manifest['build_id'].encode()[:23], policy]
    crc = zlib.crc32(HEADER.pack(*fields, 0, 0, 0) + window_table + table)
    blob = bytearray(HEADER.pack(*fields, crc, 0, 0) + window_table + table)
    for _, data, _ in segments:
        blob += bytes(-len(blob) % 4) + data
    output.write_bytes(blob)
    return {'output': str(output), 'bytes': len(blob), 'entry': hex(manifest['entry']), 'board': manifest['board'],
            'windows': [[hex(b), hex(l)] for b, l in windows], 'segments': len(segments)}


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('manifest', type=Path)
    parser.add_argument('-o', '--output', type=Path, help='default: <manifest name>.apx next to the manifest')
    args = parser.parse_args()
    output = args.output or args.manifest.with_name(args.manifest.name.replace('.manifest.json', '') + '.apx')
    print(json.dumps(pack(args.manifest, output), indent=2))


if __name__ == '__main__':
    main()
