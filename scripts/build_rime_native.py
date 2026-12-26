"""Build pinned Rime sources in an isolated prefix (never a global install)."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tarfile

ROOT = Path(__file__).resolve().parents[1]
SOURCES = ROOT / '.build/rime-host'
DEPS = [('yaml-cpp-0.8.0', ['-DYAML_CPP_BUILD_TESTS=OFF', '-DYAML_CPP_BUILD_TOOLS=OFF']),
        ('leveldb-1.23', ['-DLEVELDB_BUILD_TESTS=OFF', '-DLEVELDB_BUILD_BENCHMARKS=OFF', '-DLEVELDB_INSTALL=ON']),
        ('marisa-trie-0.3.1', ['-DENABLE_TOOLS=OFF', '-DBUILD_TESTING=OFF'])]

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--target', choices=['host', 'kindlehf', 'kindlepw2', 'kindle5'], default='host')
    parser.add_argument('--toolchain')
    args = parser.parse_args()
    manifest=json.loads((ROOT/'native/rime_bridge/dependencies.json').read_text())
    for item in manifest['sources']:
        archive=SOURCES/'downloads'/item['archive']
        assert archive.is_file()and hashlib.sha256(archive.read_bytes()).hexdigest()==item['sha256'], 'Run scripts/fetch_rime_sources.py first'
    base = ROOT / '.build' / ('rime-' + args.target)
    prefix = base / 'prefix'
    prefix.mkdir(parents=True, exist_ok=True)
    if args.target!='host':
        assert args.toolchain,'Kindle requires an explicit verified toolchain'
        triple='arm-linux-gnueabi.2.12' if args.target in ('kindlepw2','kindle5') else 'arm-linux-gnueabihf.2.20'
        cpu='cortex_a8' if args.target=='kindle5' else 'cortex_a9'
        os.environ['KWRITER_ARM_CPU']=cpu
        os.environ['KWRITER_ARM_TARGET']=triple
        os.environ['KWRITER_NATIVE_PREFIX']=str(prefix)
    # Regex is header-only in pinned Boost 1.87; never link a host Boost archive.
    installed=Path(os.getenv('KWRITER_BOOST_HEADERS','/opt/homebrew/include/boost'))
    assert '#define BOOST_VERSION 108700' in (installed/'version.hpp').read_text()
    if not (prefix/'include/boost/version.hpp').exists():
        shutil.copytree(installed,prefix/'include/boost',dirs_exist_ok=True)
    p=SOURCES/'librime-1.17.0/CMakeLists.txt'
    s=p.read_text().replace('find_package(Boost 1.74.0 REQUIRED COMPONENTS regex)',
                           'find_package(Boost 1.87.0 REQUIRED) # Regex is header-only in pinned Boost 1.87')
    p.write_text(s)
    def run(cmd):
        print(' '.join(map(str,cmd)), flush=True)
        subprocess.run(list(map(str,cmd)), check=True)
    link_flags=[]
    if args.target in ('kindlepw2','kindle5'):
        compat=base/'legacy_alloc.o'
        run([Path(os.environ['KWRITER_ZIG_ROOT'])/'zig','cc','-target',triple,'-mcpu='+cpu,
             '-O2','-fPIC','-c',ROOT/'native/rime_bridge/legacy_alloc.c','-o',compat])
        link_flags=['-DCMAKE_EXE_LINKER_FLAGS='+str(compat),'-DCMAKE_SHARED_LINKER_FLAGS='+str(compat)]
    common = link_flags + ['-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_POSITION_INDEPENDENT_CODE=ON',
              '-DBUILD_SHARED_LIBS=OFF', '-DCMAKE_INSTALL_PREFIX='+str(prefix),
              '-DCMAKE_CXX_FLAGS=-ffile-prefix-map='+str(ROOT)+'=. -ffile-prefix-map=/private/tmp=/tmp -I'+str(prefix/'include'),
              '-DCMAKE_PREFIX_PATH='+str(prefix), '-DCMAKE_POLICY_VERSION_MINIMUM=3.5']
    if args.toolchain:
        common += ['-DCMAKE_TOOLCHAIN_FILE='+str(Path(args.toolchain).resolve()),
                   '-DCMAKE_FIND_ROOT_PATH='+str(prefix),
                   f'-DCMAKE_CXX_FLAGS=-target {triple} -mcpu={cpu} -DBOOST_ALL_NO_EMBEDDED_GDB_SCRIPTS -ffile-prefix-map='+str(ROOT)+'=. -ffile-prefix-map=/private/tmp=/tmp -I'+str(prefix/'include')]
    def configure(name, extra):
        build = base / ('build-'+name)
        run(['cmake','-S', SOURCES/name,'-B',build,*common,*extra])
        return build
    for name,opts in DEPS:
        build=configure(name,opts)
        run(['cmake','--build',build,'-j','4'])
        run(['cmake','--install',build])
    name='OpenCC-ver.1.1.9'
    opencc_flags=['-DUSE_SYSTEM_MARISA=ON','-DENABLE_DARTS=OFF','-DLIBMARISA='+str(prefix/'lib/libmarisa.a')]
    # OpenCC bakes its fallback data prefix into Config.cpp. This target is
    # never installed by CMake: only its archive/headers are copied below.
    if args.target!='host':opencc_flags+=['-DCMAKE_INSTALL_PREFIX=/usr']
    build=configure(name,opencc_flags)
    run(['cmake','--build',build,'--target','libopencc','-j','4'])
    (prefix/'include/opencc').mkdir(parents=True,exist_ok=True)
    for pattern in ('*.h','*.hpp'):
        for p in (SOURCES/name/'src').glob(pattern): shutil.copy2(p,prefix/'include/opencc'/p.name)
    shutil.copy2(build/'src/libopencc.a',prefix/'lib/libopencc.a')
    extra=['-DBUILD_STATIC=ON','-DENABLE_LOGGING=OFF','-DBUILD_TEST=OFF',
           '-DENABLE_THREADING=OFF','-DBUILD_MERGED_PLUGINS=OFF','-DENABLE_TIMESTAMP=OFF']
    if args.target=='host': extra+=['-DCMAKE_PREFIX_PATH='+str(prefix)+';/opt/homebrew']
    else:
        extra+=['-DBoost_NO_BOOST_CMAKE=ON','-DBoost_INCLUDE_DIR='+str(prefix/'include'),'-DCMAKE_DISABLE_FIND_PACKAGE_ICU=ON']
        for name,lib,header in [('YamlCpp','yaml-cpp',''),('LevelDb','leveldb',''),('Marisa','marisa',''),('Opencc','opencc','')]:
            extra+=['-D'+name+'_INCLUDE_PATH='+str(prefix/'include'),'-D'+name+'_LIBRARY='+str(prefix/'lib'/('lib'+lib+'.a'))]
    build=configure('librime-1.17.0',extra)
    run(['cmake','--build',build,'-j','4'])
    run(['cmake','--install',build])
    bridge=base/'build-bridge'
    if args.target in ('kindlepw2','kindle5'):
        link_flags=[flag+' -Wl,-T,'+str(ROOT/'native/standalone/legacy.ld') for flag in link_flags]
    elif args.target=='kindlehf':
        link_flags=['-DCMAKE_SHARED_LINKER_FLAGS=-Wl,-T,'+str(ROOT/'native/standalone/legacy.ld')]
    extra=[]
    if args.toolchain: extra+=['-DCMAKE_TOOLCHAIN_FILE='+str(Path(args.toolchain).resolve()),'-DCMAKE_FIND_ROOT_PATH='+str(prefix),
        f'-DCMAKE_CXX_FLAGS=-target {triple} -mcpu={cpu} -ffile-prefix-map='+str(ROOT)+'=. -ffile-prefix-map=/private/tmp=/tmp']
    run(['cmake','-S',ROOT/'native/rime_bridge','-B',bridge,'-DCMAKE_BUILD_TYPE=Release',
         '-DCMAKE_PREFIX_PATH='+str(prefix),*link_flags,*extra])
    run(['cmake','--build',bridge,'-j','4'])
    print('Rime prefix:',prefix,flush=True)

if __name__=='__main__': main()
