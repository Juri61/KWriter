"""Exercise the release guard with the real ZIP and in-memory broken copies."""
from io import BytesIO
from pathlib import Path
import struct
import sys
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'scripts'))
from audit_rime_elf import audit_bundle


def damage(data, mode):
    blob = bytearray(data)
    phoff = struct.unpack_from('<I', blob, 28)[0]
    size, count = struct.unpack_from('<HH', blob, 42)
    segments = [struct.unpack_from('<8I', blob, phoff + i * size) for i in range(count)]
    dynamic = next(seg for seg in segments if seg[0] == 2)
    entries = {struct.unpack_from('<I', blob, i)[0]: i + 4
               for i in range(dynamic[1], dynamic[1] + dynamic[4], 8)}
    start = struct.unpack_from('<I', blob, entries[23])[0]
    if mode == 'gap':
        struct.pack_into('<I', blob, entries[23], start + 4)
    else:
        offset = next(off + start - va for t, off, va, _, n, *_ in segments
                      if t == 1 and va <= start < va + n)
        blob[offset + 4] = 0x54
    return blob


def rejected(member, data, expected):
    buf = BytesIO()
    with zipfile.ZipFile(buf, 'w') as copy:
        for name, original in files.items():
            copy.writestr(name, data if name == member else original)
    try:
        audit_bundle(buf)
    except ValueError as exc:
        assert expected in str(exc), exc
    else:
        raise AssertionError(f'{member}: expected {expected}')


archive = sys.argv[1]
reports = audit_bundle(archive)
with zipfile.ZipFile(archive) as bundle:
    files = {name: bundle.read(name) for name in reports}
for name, content in files.items():
    rejected(name, damage(content, 'gap'), 'incompatible ARM REL end')
    rejected(name, damage(content, 'type'), 'unexpected reloc type 0x54')
    other = name.replace('/kindlepw2/', '/') if '/kindlepw2/' in name else name.replace(
        'extensions/kwriter-native/', 'extensions/kwriter-native/kindlepw2/')
    rejected(name, files[other], 'wrong ARM EABI')
    if name.endswith('libkwriter_fbink.so'):
        rejected(name, content.replace(b'kw_fbink_set_alternate', b'kw_fbink_set_alternatX'),
                 'unresolved bundled symbols')
print(sum(sum(r['relocations'].values()) for r in reports.values()),
      'relocations verified and 20 incompatible bundles rejected')
