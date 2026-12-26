#!/usr/bin/env python3
"""Repeat the real H.264 samples of format18.mp4 with fresh MP4 sample tables.

No transcoding and no synthetic frame payloads.  The output is video-only so
long decode/presentation tests cannot claim A/V-sync coverage.  Python's
standard library is sufficient; OpenCV/ffmpeg are not needed.
"""
import argparse
import struct
from pathlib import Path


def atoms(data):
    out = []
    pos = 0
    while pos + 8 <= len(data):
        size = struct.unpack_from('>I', data, pos)[0]
        name = data[pos + 4:pos + 8]
        header = 8
        if size == 1:
            size = struct.unpack_from('>Q', data, pos + 8)[0]
            header = 16
        elif size == 0:
            size = len(data) - pos
        if size < header or pos + size > len(data):
            raise ValueError('invalid MP4 atom at %d' % pos)
        out.append((name, pos, size, header))
        pos += size
    if pos != len(data):
        raise ValueError('trailing bytes in MP4 atom list')
    return out


def make_atom(name, payload):
    return struct.pack('>I4s', len(payload) + 8, name) + payload


def children(data, atom_info):
    name, pos, size, header = atom_info
    return data[pos + header:pos + size]


def child(data, atom_info, wanted):
    for info in atoms(children(data, atom_info)):
        if info[0] == wanted:
            return info
    raise KeyError(wanted)


def nested_payload(block, path):
    for name in path:
        info = next(a for a in atoms(block) if a[0] == name)
        block = children(block, info)
    return block


def full_entries(payload, entry_size, prefix=8):
    if len(payload) < prefix or (len(payload) - prefix) % entry_size:
        raise ValueError('invalid full-box table')
    count = struct.unpack_from('>I', payload, 4)[0]
    if count * entry_size + prefix != len(payload):
        raise ValueError('table count does not match atom size')
    return payload[:4], [payload[prefix + i * entry_size:prefix + (i + 1) * entry_size]
                         for i in range(count)]


def sample_offsets(trak):
    stbl = nested_payload(trak, [b'mdia', b'minf', b'stbl'])
    tables = {a[0]: children(stbl, a) for a in atoms(stbl)}
    sizes_payload = tables[b'stsz']
    sample_size, count = struct.unpack_from('>II', sizes_payload, 4)
    if sample_size:
        sizes = [sample_size] * count
    else:
        if len(sizes_payload) != 12 + count * 4:
            raise ValueError('bad stsz')
        sizes = list(struct.unpack_from('>%dI' % count, sizes_payload, 12))
    _, stsc = full_entries(tables[b'stsc'], 12)
    entries = [struct.unpack('>III', x) for x in stsc]
    _, stco = full_entries(tables[b'stco'], 4)
    chunks = [struct.unpack('>I', x)[0] for x in stco]
    result = []
    sample_index = 0
    sc_index = 0
    for chunk_number, chunk_offset in enumerate(chunks, 1):
        while sc_index + 1 < len(entries) and entries[sc_index + 1][0] <= chunk_number:
            sc_index += 1
        per_chunk = entries[sc_index][1]
        offset = chunk_offset
        for _ in range(per_chunk):
            if sample_index >= len(sizes):
                raise ValueError('too many samples in stsc')
            result.append(offset)
            offset += sizes[sample_index]
            sample_index += 1
    if sample_index != len(sizes):
        raise ValueError('stsc/stsz sample count mismatch')
    return result, sizes, tables


def replace_tables(trak, replacements):
    def rebuild(block, path):
        out = []
        for info in atoms(block):
            name, pos, size, header = info
            payload = block[pos + header:pos + size]
            if not path and name in replacements:
                out.append(replacements[name])
            elif path and name == path[0]:
                out.append(make_atom(name, rebuild(payload, path[1:])))
            else:
                out.append(block[pos:pos + size])
        return b''.join(out)
    return rebuild(trak, [b'mdia', b'minf', b'stbl'])


def replace_duration(trak, repeat):
    def rebuild(block, path):
        out = []
        for info in atoms(block):
            name, pos, size, header = info
            payload = block[pos + header:pos + size]
            if name == b'tkhd' or (not path and name == b'mdhd'):
                payload = bytearray(payload)
                offset = 20 if name == b'tkhd' else 16
                if payload[0] != 0 or len(payload) < offset + 4:
                    raise ValueError('only version-zero duration fields are supported')
                duration = struct.unpack_from('>I', payload, offset)[0]
                struct.pack_into('>I', payload, offset, duration * repeat)
                out.append(make_atom(name, bytes(payload)))
            elif path and name == path[0]:
                out.append(make_atom(name, rebuild(payload, path[1:])))
            else:
                out.append(block[pos:pos + size])
        return b''.join(out)
    return rebuild(trak, [b'mdia'])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--repeat', type=int, default=4)
    args = parser.parse_args()
    if args.repeat < 1 or args.repeat > 100:
        parser.error('--repeat must be between 1 and 100')
    source = args.source.read_bytes()
    root = atoms(source)
    moov_info = next(a for a in root if a[0] == b'moov')
    moov = children(source, moov_info)
    video_trak = None
    for trak_info in atoms(moov):
        if trak_info[0] != b'trak':
            continue
        trak = children(moov, trak_info)
        payload = nested_payload(trak, [b'mdia', b'hdlr'])
        if payload[8:12] == b'vide':
            video_trak = trak
            break
    if video_trak is None:
        raise ValueError('no video track found')
    offsets, sizes, tables = sample_offsets(video_trak)
    sample_count = len(offsets)
    media = b''.join(source[o:o + n] for o, n in zip(offsets, sizes))
    repeat = args.repeat
    new_count = sample_count * repeat
    replacements = {}

    flags, runs = full_entries(tables[b'stts'], 8)
    replacements[b'stts'] = make_atom(b'stts', flags + struct.pack('>I', len(runs)) + b''.join(
        struct.pack('>II', struct.unpack_from('>I', run, 0)[0] * repeat,
                    struct.unpack_from('>I', run, 4)[0]) for run in runs))
    stsz_payload = tables[b'stsz'][:4] + struct.pack('>II', 0, new_count) + b''.join(
        struct.pack('>I', n) for n in sizes * repeat)
    replacements[b'stsz'] = make_atom(b'stsz', stsz_payload)
    stsc_flags = tables[b'stsc'][:4]
    replacements[b'stsc'] = make_atom(b'stsc', stsc_flags + struct.pack('>IIII', 1, 1, 1, 1))
    if b'stss' in tables:
        flags, sync = full_entries(tables[b'stss'], 4)
        sync_values = [struct.unpack('>I', x)[0] for x in sync]
        replacements[b'stss'] = make_atom(b'stss', flags + struct.pack('>I', len(sync_values) * repeat) +
                                          b''.join(struct.pack('>I', value + r * sample_count)
                                                   for r in range(repeat) for value in sync_values))
    if b'ctts' in tables:
        flags, runs = full_entries(tables[b'ctts'], 8)
        replacements[b'ctts'] = make_atom(b'ctts', flags + struct.pack('>I', len(runs) * repeat) +
                                          b''.join(runs * repeat))

    def build_moov(chunk_offsets):
        replacements[b'stco'] = make_atom(b'stco', tables[b'stco'][:4] +
            struct.pack('>I', new_count) + b''.join(struct.pack('>I', x) for x in chunk_offsets))
        trak = replace_tables(video_trak, replacements)
        trak = replace_duration(trak, repeat)
        others = []
        for info in atoms(moov):
            if info[0] == b'trak':
                continue  # the selected video trak is inserted below; audio is dropped
            if info[0] == b'mvhd':
                payload = bytearray(children(moov, info))
                duration = struct.unpack_from('>I', payload, 16)[0]
                struct.pack_into('>I', payload, 16, duration * repeat)
                others.append(make_atom(b'mvhd', bytes(payload)))
            else:
                others.append(moov[info[1]:info[1] + info[2]])
        # Keep mvhd first and video trak immediately after it; drop audio trak.
        mvhd = next(x for x in others if x[4:8] == b'mvhd')
        tail = [x for x in others if x[4:8] != b'mvhd']
        return make_atom(b'moov', mvhd + make_atom(b'trak', trak) + b''.join(tail))

    moov_new = build_moov([0] * new_count)
    ftyp = next(source[a[1]:a[1] + a[2]] for a in root if a[0] == b'ftyp')
    media_start = len(ftyp) + len(moov_new) + 8
    chunk_offsets = []
    position = media_start
    for n in sizes * repeat:
        chunk_offsets.append(position)
        position += n
    moov_new = build_moov(chunk_offsets)
    output = ftyp + moov_new + make_atom(b'mdat', media * repeat)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(output)
    print('%s: %d real H.264 samples -> %d, %d bytes, video-only, repeat=%d' %
          (args.output, sample_count, new_count, len(output), repeat))


if __name__ == '__main__':
    main()
