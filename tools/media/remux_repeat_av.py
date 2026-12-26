#!/usr/bin/env python3
"""Repeat the real format18 H.264/AAC tracks with fresh, interleaved MP4 tables.

No transcoding or synthetic media payloads. This fixture supports long A/V
clock tests; it does not represent a new network service or a live YouTube URL.
"""
import argparse
import struct
from pathlib import Path
from remux_repeat_video import (atoms, make_atom, children, nested_payload,
                                full_entries, sample_offsets, replace_tables,
                                replace_duration)


def decode_timestamps(spec):
    flags, runs = full_entries(spec['tables'][b'stts'], 8)
    del flags
    out = []
    timestamp = 0
    for run in runs:
        count, duration = struct.unpack('>II', run)
        for _ in range(count):
            out.append(timestamp)
            timestamp += duration
    if len(out) != spec['count']:
        raise ValueError('stts/stsz sample count mismatch')
    return out


def repeated_tables(spec, repeat):
    tables = spec['tables']
    count = spec['count']
    sizes = spec['sizes']
    new_count = count * repeat
    replacements = {}
    flags, runs = full_entries(tables[b'stts'], 8)
    replacements[b'stts'] = make_atom(b'stts', flags + struct.pack('>I', len(runs)) + b''.join(
        struct.pack('>II', struct.unpack_from('>I', run, 0)[0] * repeat,
                    struct.unpack_from('>I', run, 4)[0]) for run in runs))
    replacements[b'stsz'] = make_atom(b'stsz', tables[b'stsz'][:4] +
        struct.pack('>II', 0, new_count) + b''.join(struct.pack('>I', n) for n in sizes * repeat))
    replacements[b'stsc'] = make_atom(b'stsc', tables[b'stsc'][:4] +
                                      struct.pack('>IIII', 1, 1, 1, 1))
    if b'stss' in tables:
        flags, sync = full_entries(tables[b'stss'], 4)
        values = [struct.unpack('>I', x)[0] for x in sync]
        replacements[b'stss'] = make_atom(b'stss', flags + struct.pack('>I', len(values) * repeat) +
            b''.join(struct.pack('>I', value + r * count)
                     for r in range(repeat) for value in values))
    if b'ctts' in tables:
        flags, runs = full_entries(tables[b'ctts'], 8)
        replacements[b'ctts'] = make_atom(b'ctts', flags + struct.pack('>I', len(runs) * repeat) +
                                          b''.join(runs * repeat))
    return replacements


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--repeat', type=int, default=4)
    args = parser.parse_args()
    if not 1 <= args.repeat <= 100:
        parser.error('--repeat must be between 1 and 100')
    source = args.source.read_bytes()
    root = atoms(source)
    moov_info = next(a for a in root if a[0] == b'moov')
    moov = children(source, moov_info)
    specs = []
    for info in atoms(moov):
        if info[0] != b'trak':
            continue
        trak = children(moov, info)
        handler = nested_payload(trak, [b'mdia', b'hdlr'])[8:12]
        if handler not in (b'vide', b'soun'):
            raise ValueError('only the known video/audio tracks are supported')
        mdhd = nested_payload(trak, [b'mdia', b'mdhd'])
        timescale = struct.unpack_from('>I', mdhd, 12)[0]
        offsets, sizes, tables = sample_offsets(trak)
        spec = {'trak': trak, 'kind': handler, 'timescale': timescale,
                'offsets': offsets, 'sizes': sizes, 'tables': tables,
                'count': len(offsets)}
        if not timescale:
            raise ValueError('zero track timescale')
        spec['dts'] = decode_timestamps(spec)
        specs.append(spec)
    if [s['kind'] for s in specs] != [b'vide', b'soun']:
        raise ValueError('expected the original video track followed by audio')

    repeat = args.repeat
    for spec in specs:
        spec['replacements'] = repeated_tables(spec, repeat)

    # Merge by decode time within each repetition. Cross multiplication avoids
    # floating-point timestamps and keeps initial A/C prefill reads near mdat's
    # beginning instead of placing the entire audio track behind all video.
    layout = []
    for _ in range(repeat):
        cursors = [0] * len(specs)
        while any(cursors[i] < specs[i]['count'] for i in range(len(specs))):
            choices = [i for i in range(len(specs)) if cursors[i] < specs[i]['count']]
            def key(i):
                spec = specs[i]
                other = specs[1 - i]
                return spec['dts'][cursors[i]] * other['timescale']
            selected = min(choices, key=key)
            layout.append((selected, cursors[selected]))
            cursors[selected] += 1

    def build_moov(offset_lists):
        rebuilt = {}
        for i, spec in enumerate(specs):
            replacements = spec['replacements']
            new_count = spec['count'] * repeat
            replacements[b'stco'] = make_atom(b'stco', spec['tables'][b'stco'][:4] +
                struct.pack('>I', new_count) + b''.join(struct.pack('>I', x) for x in offset_lists[i]))
            rebuilt[i] = replace_duration(replace_tables(spec['trak'], replacements), repeat)
        out = []
        track_index = 0
        for info in atoms(moov):
            name = info[0]
            if name == b'trak':
                out.append(make_atom(b'trak', rebuilt[track_index]))
                track_index += 1
            elif name == b'mvhd':
                payload = bytearray(children(moov, info))
                if payload[0] != 0:
                    raise ValueError('only version-zero mvhd is supported')
                duration = struct.unpack_from('>I', payload, 16)[0]
                struct.pack_into('>I', payload, 16, duration * repeat)
                out.append(make_atom(name, bytes(payload)))
            else:
                out.append(moov[info[1]:info[1] + info[2]])
        return make_atom(b'moov', b''.join(out))

    zero_offsets = [[0] * (s['count'] * repeat) for s in specs]
    moov_new = build_moov(zero_offsets)
    ftyp = next(source[a[1]:a[1] + a[2]] for a in root if a[0] == b'ftyp')
    media_start = len(ftyp) + len(moov_new) + 8
    offsets = [[] for _ in specs]
    payloads = []
    position = media_start
    for track_index, sample_index in layout:
        spec = specs[track_index]
        size = spec['sizes'][sample_index]
        offsets[track_index].append(position)
        source_offset = spec['offsets'][sample_index]
        payloads.append(source[source_offset:source_offset + size])
        position += size
    moov_new = build_moov(offsets)
    if len(moov_new) + len(ftyp) + 8 != media_start:
        raise ValueError('moov size changed while patching offsets')
    output = ftyp + moov_new + make_atom(b'mdat', b''.join(payloads))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(output)
    print('%s: H.264 %d -> %d, AAC %d -> %d, %d bytes, interleaved A/V, repeat=%d' %
          (args.output, specs[0]['count'], specs[0]['count'] * repeat,
           specs[1]['count'], specs[1]['count'] * repeat, len(output), repeat))


if __name__ == '__main__':
    main()
