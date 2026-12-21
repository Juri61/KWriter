#!/usr/bin/env python3
"""Fetch hash-pinned source archives and cross-build the standalone FBInk backend.
No global installation, git checkout, device access, or target execution.
"""
import argparse, hashlib, json, os, shutil, subprocess, tarfile, urllib.request
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
MANIFEST=ROOT/'native/standalone/third_party/sources.json'
def run(cmd, **kw):
    subprocess.run([str(x) for x in cmd],check=True,**kw)
def main():
    ap=argparse.ArgumentParser()
    ap.add_argument('--zig',default=os.environ.get('KWRITER_ZIG','zig'))
    ap.add_argument('--sysroot',default=os.environ.get('KWRITER_SYSROOT'))
    ap.add_argument('--output',type=Path,default=ROOT/'.build/fbink-arm')
    ap.add_argument('--legacy',action='store_true')
    args=ap.parse_args();
    if not args.sysroot: ap.error("set KWRITER_SYSROOT or pass --sysroot")
    out=args.output.resolve();out.mkdir(parents=True,exist_ok=True)
    cache=ROOT/'.build/fbink-sources';cache.mkdir(parents=True,exist_ok=True)
    manifest=json.loads(MANIFEST.read_text()); source_dir=out/'sources';source_dir.mkdir(exist_ok=True)
    opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
    for item in manifest['sources']:
        archive=cache/item['archive']
        bundled=ROOT/'third_party/source-archives/fbink'/item['archive']
        if not archive.exists() and bundled.is_file():
            shutil.copyfile(bundled,archive)
        if not archive.exists():
            url='https://codeload.github.com/'+item['repository']+'/tar.gz/'+item['commit']
            with opener.open(url,timeout=90) as response: archive.write_bytes(response.read())
        if hashlib.sha256(archive.read_bytes()).hexdigest()!=item['sha256']:
            raise RuntimeError('source checksum mismatch: '+archive.name)
        dest=source_dir/item['name']
        if not dest.exists():
            with tarfile.open(archive) as bundle:
                members=bundle.getmembers();top=members[0].name.split('/')[0]
                bundle.extractall(source_dir,filter='data')
            (source_dir/top).rename(dest)
    fb=source_dir/'FBInk'
    for name in ('stb','libunibreak'):
        dest=fb/name
        if not dest.exists() or not any(dest.iterdir()):
            if dest.exists():dest.rmdir()
            shutil.copytree(source_dir/name,dest)
    zig=Path(shutil.which(args.zig) or args.zig).resolve();sysroot=Path(args.sysroot).resolve()
    if not (sysroot/'usr/include').is_dir() and (sysroot/'usr/lib').is_dir() and (zig.parent/'lib/libc/include/any-linux-any/linux/input.h').is_file():
        print('Using Zig bundled Linux headers with Kindle runtime libraries')
    elif not zig.is_file() or not (sysroot/'usr/include').is_dir():raise RuntimeError('Zig 0.15.2 and official kindlehf sysroot are required')
    if subprocess.check_output([str(zig),'version'],text=True).strip()!='0.15.2':raise RuntimeError('expected Zig 0.15.2')
    env=os.environ.copy(); env['ZIG_LOCAL_CACHE_DIR']=str(out/'zig-cache');env['ZIG_GLOBAL_CACHE_DIR']=str(out/'zig-global-cache')
    flags=['-target','arm-linux-gnueabi.2.12' if args.legacy else 'arm-linux-gnueabihf.2.20','-mcpu=cortex_a9','--sysroot='+str(sysroot),'-std=gnu11','-Wno-unknown-warning-option','-O2','-fPIC','-fvisibility=hidden','-ffunction-sections','-fdata-sections','-ffile-prefix-map='+str(ROOT)+'=/kwriter','-ffile-prefix-map='+str(sysroot)+'=/sysroot','-DFBINK_FOR_KINDLE','-DFBINK_MINIMAL','-DFBINK_WITH_DRAW','-DFBINK_WITH_OPENTYPE','-I'+str(fb),'-I'+str(fb/'libunibreak/src')]
    metrics=ROOT/'native/standalone/fbink_metrics.inc'
    translation_unit=out/'fbink-with-metrics.c'
    translation_unit.write_text('#include "fbink.c"\n#include "'+str(metrics)+'"\n')
    sources=[translation_unit,fb/'cutef8/utf8.c',fb/'cutef8/dfa.c']+[fb/'libunibreak/src'/n for n in ['linebreak.c','linebreakdata.c','unibreakdef.c','linebreakdef.c','eastasianwidthdef.c']]
    objects=[]
    for idx,src in enumerate(sources):
        obj=out/(str(idx)+'.o');run([zig,'cc',*flags,'-c',src,'-o',obj],env=env);objects.append(obj)
    # Export only our narrow ABI. FBInk implementation symbols stay hidden.
    wrapper=out/'backend.o'
    run([zig,'cc',*flags,'-fvisibility=default','-c',ROOT/'native/standalone/fbink_backend.c','-o',wrapper],env=env)
    lib=out/'libkwriter_fbink.so'
    layout=['-Wl,-T,'+str(ROOT/'native/standalone/legacy.ld')] if args.legacy else []
    run([zig,'cc',*flags,'-shared',*layout,'-Wl,--gc-sections','-Wl,-s','-Wl,-soname,libkwriter_fbink.so',*objects,wrapper,'-lm','-o',lib],env=env)
    # Ship corresponding original source archives and the local wrapper/build sources.
    dist=out/'corresponding-source';dist.mkdir(exist_ok=True)
    for item in manifest['sources']:shutil.copy2(cache/item['archive'],dist/item['archive'])
    for src in [MANIFEST,ROOT/'native/standalone/legacy.ld',ROOT/'native/standalone/fbink_backend.c',ROOT/'native/standalone/fbink_backend.h',ROOT/'native/standalone/fbink_rotation.h',ROOT/'native/standalone/kindle_models.h',metrics,Path(__file__),ROOT/'scripts/audit_rime_elf.py']:shutil.copy2(src,dist/src.name)
    shutil.copy2(fb/'LICENSE',dist/'FBInk-LICENSE')
    # Read-only audit uses the repository ELF parser, with this library's ABI prefix.
    audit_source=(ROOT/'scripts/audit_rime_elf.py').read_text().replace("n.startswith('kwrime_')","n.startswith('kw_fbink_')")
    audit_ns={'__name__':'fbink_elf_audit'};exec(compile(audit_source,'audit_rime_elf.py','exec'),audit_ns)
    report=audit_ns['audit'](lib,args.legacy)
    (out/'elf-audit.json').write_text(json.dumps(report,indent=2)+'\n')
    print(lib)
if __name__=='__main__':main()
