"""Small read-only ELF32 audit; no host execution of target code."""
import argparse
import json
import struct
from pathlib import Path

def audit(path,legacy=False):
    p=Path(path);data=p.read_bytes()
    assert data[:7]==b'\x7fELF\x01\x01\x01', 'requires ELF32 little endian'
    h=struct.unpack_from('<HHIIIIIHHHHHH',data,16)
    kind,machine,_,_,phoff,shoff,flags,_,phsize,phnum,shsize,shnum,shstr=h
    assert machine==40 and flags&0x600==(0x200 if legacy else 0x400),'wrong ARM float ABI'
    loader='ld-linux.so.3' if legacy else 'ld-linux-armhf.so.3'
    if p.name in ('kwriter-native','kwrime-tool'):
        headers=[struct.unpack_from('<8I',data,phoff+i*phsize) for i in range(phnum)]
        assert [string for string in (data[h[1]:h[1]+h[4]].rstrip(b'\0').decode() for h in headers if h[0]==3)]==['/lib/'+loader]
    sections=[struct.unpack_from('<IIIIIIIIII',data,shoff+i*shsize)for i in range(shnum)]
    def section(s):return data[s[4]:s[4]+s[5]]
    def string(blob,offset):return blob[offset:blob.index(b'\0',offset)].decode()
    names=section(sections[shstr]);named={string(names,s[0]):s for s in sections}
    needed=[];rpaths=[];versions=[];exports=[]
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
        assert exports and all(n.startswith('kwrime_')for n in exports),exports
        assert not rpaths,rpaths
    if p.name in ('kwrime-tool','kwriter-native'):assert rpaths==['$ORIGIN'],rpaths
    return {'file':p.name,'elf':'ELF32 little-endian ARM EABI5 '+('soft-float' if legacy else 'hard-float'),'flags':hex(flags),
            'needed':needed,'required_versions':sorted(set(versions)),
            'rpaths':rpaths,'exports':exports,'bytes':len(data),'execution_verified':False}

if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('files',nargs='+');p.add_argument('--legacy',action='store_true');a=p.parse_args()
    print(json.dumps([audit(path,a.legacy)for path in a.files],indent=2))
