"""Small read-only ELF32 audit; no host execution of target code."""
import argparse
from collections import Counter
import json
import struct
import tempfile
import zipfile
from pathlib import Path

def check_relocations(p, data, headers, tags):
    # Only ELF32 REL is used by these builds. Read virtual addresses as the
    # dynamic loader does, without relying on section names or debug symbols.
    if any(t in tags for t in (7, 8, 9, 35, 36, 37, 0x6000000f, 0x60000011)):
        raise ValueError(f'{p}: unsupported packed or RELA relocations')
    counts = Counter()
    relative = tags.get(0x6ffffffa, 0)  # DT_RELCOUNT
    if relative > tags.get(18, 0) // 8:
        raise ValueError(f'{p}: invalid DT_RELCOUNT')
    for name, addr, size, allowed in (
        ('REL', 17, 18, {17, 21, 23}),  # TLS_DTPMOD32, GLOB_DAT, RELATIVE
        ('JMPREL', 23, 2, {22}),        # JUMP_SLOT
    ):
        length = tags.get(size, 0)
        if not length:
            continue
        va = tags.get(addr, 0)
        if (not va or va % 4 or length % 8 or tags.get(19, 8) != 8
                or (addr == 23 and tags.get(20) != 17)):
            raise ValueError(f'{p}: invalid {name} layout')
        offsets = [off + va - base for t, off, base, _, n, *_ in headers
                   if t == 1 and base <= va and va + length <= base + n]
        if len(offsets) != 1 or offsets[0] + length > len(data):
            raise ValueError(f'{p}: unmapped {name}')
        for i in range(length // 8):
            target, info = struct.unpack_from('<II', data, offsets[0] + i * 8)
            kind = info & 255
            if kind not in allowed:
                raise ValueError(f'{p}: {name}[{i}] unexpected reloc type {kind:#x}')
            if (addr == 17 and i < relative and kind != 23) or (kind == 23 and info >> 8):
                raise ValueError(f'{p}: invalid RELATIVE entry {i}')
            if not any(t == 1 and flags & 2 and base <= target and target + 4 <= base + mem
                       for t, _, base, _, _, mem, flags, _ in headers):
                raise ValueError(f'{p}: non-writable relocation target {target:#x}')
            counts[hex(kind)] += 1
    return dict(counts)


def audit(path,legacy=False):
    p=Path(path);data=p.read_bytes()
    assert data[:7]==b'\x7fELF\x01\x01\x01', 'requires ELF32 little endian'
    h=struct.unpack_from('<HHIIIIIHHHHHH',data,16)
    kind,machine,_,_,phoff,shoff,flags,_,phsize,phnum,shsize,shnum,shstr=h
    if machine!=40 or flags>>24!=5 or flags&0x600!=(0x200 if legacy else 0x400):
        raise ValueError(f'{p}: wrong ARM EABI or float ABI')
    loader='ld-linux.so.3' if legacy else 'ld-linux-armhf.so.3'
    headers=[struct.unpack_from('<8I',data,phoff+i*phsize) for i in range(phnum)]
    # Read what ld.so sees, independently of the section name table.
    dynamic=[ph for ph in headers if ph[0]==2]
    if len(dynamic)!=1:raise ValueError(f'{p}: missing or ambiguous PT_DYNAMIC')
    ph=dynamic[0]
    tags={}
    for off in range(ph[1],ph[1]+ph[4],8):
        tag,val=struct.unpack_from('<iI',data,off)
        if not tag:break
        tags[tag]=val
    # DT_REL + DT_RELSZ must meet DT_JMPREL when both tables exist.
    if tags.get(18) and tags.get(2):
        end=tags[17]+tags[18]
        if tags.get(20)!=17 or end!=tags[23]:
            raise ValueError(f'{p}: incompatible ARM REL end {end:#x}, JMPREL {tags[23]:#x}')
    relocations=check_relocations(p,data,headers,tags)
    if p.name in ('kwriter-native','kwrime-tool'):
        assert [string for string in (data[h[1]:h[1]+h[4]].rstrip(b'\0').decode() for h in headers if h[0]==3)]==['/lib/'+loader]
    sections=[struct.unpack_from('<IIIIIIIIII',data,shoff+i*shsize)for i in range(shnum)]
    def section(s):return data[s[4]:s[4]+s[5]]
    def string(blob,offset):return blob[offset:blob.index(b'\0',offset)].decode()
    names=section(sections[shstr]);named={string(names,s[0]):s for s in sections}
    needed=[];rpaths=[];versions=[];exports=[];imports=[]
    for s in sections:
        if s[1]==6:
            strings=section(sections[s[6]])
            for off in range(s[4],s[4]+s[5],8):
                tag,value=struct.unpack_from('<iI',data,off)
                if tag==1:needed.append(string(strings,value))
                if tag in(15,29):rpaths.append(string(strings,value))
        if s[1]==11:
            strings=section(sections[s[6]])
            for off in range(s[4],s[4]+s[5],16):
                name,_,_,info,_,index=struct.unpack_from('<IIIBBH',data,off)
                if not index and info>>4==1:imports.append(string(strings,name))
                if index and info>>4 in(1,2):exports.append(string(strings,name))
    if '.gnu.version_r'in named:
        s=named['.gnu.version_r'];strings=section(sections[s[6]]);off=s[4]
        while True:
            _,count,_,aux,nxt=struct.unpack_from('<HHIII',data,off)
            a=off+aux
            for _ in range(count):
                _,_,_,name,anext=struct.unpack_from('<IHHII',data,a)
                versions.append(string(strings,name));a+=anext
            if not nxt:break
            off+=nxt
    allowed={'libc.so.6','libm.so.6','libdl.so.2','libpthread.so.0','librt.so.1',loader,'libkwriter_rime.so','libkwriter_fbink.so'}
    assert set(needed)<=allowed,needed
    assert all(v.startswith('GLIBC_')and tuple(map(int,v[6:].split('.')))<=((2,12) if legacy else (2,20))for v in versions),versions
    assert b'/Users/'not in data,'local home path embedded in binary'
    if p.suffix=='.so':
        prefix='kw_fbink_' if p.name=='libkwriter_fbink.so' else 'kwrime_'
        assert exports and all(n.startswith(prefix) for n in exports),exports
        assert not rpaths,rpaths
    if p.name in ('kwrime-tool','kwriter-native'):assert rpaths==['$ORIGIN'],rpaths
    return {'file':p.name,'elf':'ELF32 little-endian ARM EABI5 '+('soft-float' if legacy else 'hard-float'),'flags':hex(flags),
            'needed':needed,'required_versions':sorted(set(versions)),
            'relocations':relocations,'imports':imports,'rpaths':rpaths,'exports':exports,'bytes':len(data),'execution_verified':False}

def audit_bundle(archive):
    """Check each firmware ABI in isolation, using only bytes in the ZIP."""
    result = {}
    with zipfile.ZipFile(archive) as bundle, tempfile.TemporaryDirectory() as tmp:
        for folder in ('', 'kindlepw2/', 'kindle5/'):
            reports = []
            for name in ('kwriter-native', 'libkwriter_fbink.so', 'libkwriter_rime.so'):
                member = 'extensions/kwriter-native/' + folder + name
                if bundle.namelist().count(member) != 1:
                    raise ValueError(f'missing or duplicate {member}')
                path = Path(tmp) / name
                path.write_bytes(bundle.read(member))
                report = audit(path, bool(folder))
                if not report['relocations']:
                    raise ValueError(f'{member}: missing dynamic relocations')
                result[member] = report
                reports.append(report)
            app, *libs = reports
            for lib in libs:
                if lib['file'] not in app['needed']:
                    raise ValueError(f"missing dependency {lib['file']}")
            exported = {symbol for lib in libs for symbol in lib['exports']}
            missing = {symbol for report in reports for symbol in report['imports']
                       if symbol.startswith(('kw_fbink_', 'kwrime_'))} - exported
            if missing:
                raise ValueError(f"{folder}unresolved bundled symbols: {sorted(missing)}")
    return result


if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('files',nargs='+');p.add_argument('--legacy',action='store_true');a=p.parse_args()
    print(json.dumps([audit_bundle(path) if zipfile.is_zipfile(path) else audit(path,a.legacy) for path in a.files],indent=2))
