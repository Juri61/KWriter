"""Cross-build, verify, and package the native Kindle builds."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

from audit_rime_elf import audit

ROOT = Path(__file__).resolve().parents[1]
BASE = ROOT / 'native/standalone'
BUILD = ROOT / '.build'
DIST = ROOT / 'dist'
VERSION = 'KWriter-0.4.0'
APP_FILES = ['screen_keyboard.cpp', 'app.cpp', 'core.cpp', 'scene.cpp', 'document_store.cpp', 'input_evdev.cpp', 'touch_evdev.cpp', 'rime_client.cpp', 'lan_export.cpp', 'writing_history.cpp', 'third_party/qrcodegen/qrcodegen.cpp']
COMPILED = ('default.yaml', 'kwriter.table.bin', 'kwriter.reverse.bin',
            'kwriter_full.prism.bin', 'kwriter_sogou.prism.bin', 'kwriter_flypy.prism.bin', 'kwriter_natural.prism.bin',
            'kwriter_full.schema.yaml', 'kwriter_sogou.schema.yaml', 'kwriter_flypy.schema.yaml', 'kwriter_natural.schema.yaml',
            'kwriter_full_correct.schema.yaml', 'kwriter_sogou_correct.schema.yaml', 'kwriter_flypy_correct.schema.yaml', 'kwriter_natural_correct.schema.yaml',
            'wubi86.table.bin', 'wubi86.reverse.bin', 'kwriter_wubi86.prism.bin', 'kwriter_wubi86.schema.yaml',
            'wubi98.table.bin', 'wubi98.reverse.bin', 'kwriter_wubi98.prism.bin', 'kwriter_wubi98.schema.yaml')


def run(args, **kwargs):
    subprocess.run([str(arg) for arg in args], cwd=ROOT, check=True, **kwargs)


def prepare_shared(shared, deployer):
    shared.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=shared.parent) as scratch:
        data = Path(scratch) / 'shared'
        user = Path(scratch) / 'user'
        user.mkdir()
        shutil.copytree(ROOT / 'rime/shared', data)
        run([deployer, 'deploy', data, user])
        compiled = data / 'build'
        compiled.mkdir()
        for name in COMPILED:
            shutil.copyfile(user / 'build' / name, compiled / name)
        shutil.copytree(data, shared, dirs_exist_ok=True)


def archive(name, entries):
    target = DIST / name
    temporary = target.with_suffix('.zip.tmp')
    with zipfile.ZipFile(temporary, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=6) as bundle:
        for member, file in sorted(entries.items()):
            bundle.write(file, member)
    with zipfile.ZipFile(temporary) as bundle:
        assert bundle.testzip() is None
        assert set(bundle.namelist()) == set(entries)
        for member, file in entries.items():
            assert bundle.read(member) == file.read_bytes()
            assert '..' not in Path(member).parts and not member.startswith('/')
    if name.endswith('-Kindle.zip'):
        run([sys.executable, BASE / 'tests/elf_compat_test.py', temporary])
    temporary.replace(target)
    return target


def build_wubi_hints(directory):
    # Join the shipped dictionaries offline. Prefer the full code to an abbreviation.
    codes = {}
    for i, name in enumerate(('wubi86', 'wubi98')):
        for line in (ROOT / 'rime/shared' / (name + '.dict.yaml')).read_text().splitlines():
            fields = line.split('\t')
            if len(fields) < 2 or len(fields[0]) != 1 or not fields[1].isalpha():
                continue
            glyph, code = fields[:2]
            pair = codes.setdefault(glyph, ['', ''])
            if len(code) > len(pair[i]):
                pair[i] = code
    rows = {}
    for line in (ROOT / 'rime/shared/kwriter.dict.yaml').read_text().splitlines():
        fields = line.split('\t')
        if len(fields) >= 2 and fields[0] in codes and fields[1].isalpha():
            rows.setdefault(fields[1], {})[fields[0]] = codes[fields[0]]
    with (directory / 'wubi-hints.tsv').open('w') as out:
        for reading in sorted(rows):
            for glyph, pair in rows[reading].items():
                print(reading, glyph, *pair, sep='\t', file=out)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--zig', default=os.environ.get('KWRITER_ZIG', 'zig'))
    parser.add_argument('--sysroot', default=os.environ.get('KWRITER_SYSROOT'))
    parser.add_argument('--shared', type=Path, help='Use an already deployed Rime data directory')
    parser.add_argument('--defer-loopback', action='store_true', help='Run the two loopback checks separately if the build sandbox disallows bind')
    parser.add_argument('--install-only', action='store_true', help='Skip separate source archive for local test builds')
    options = parser.parse_args()
    if not options.sysroot:
        parser.error('set KWRITER_SYSROOT or pass --sysroot')
    rime_host = BUILD / 'rime-host/build-bridge'
    shared = options.shared.resolve() if options.shared else BUILD / 'rime-data-native/shared'
    if not options.shared:
        prepare_shared(shared, rime_host / 'kwrime-tool')
    build_wubi_hints(shared)
    rime_arm = BUILD / 'rime-kindlehf/build-bridge'
    fbink = BUILD / 'fbink-arm'
    out = BUILD / 'kwriter-native-build'
    out.mkdir(exist_ok=True)
    DIST.mkdir(exist_ok=True)
    sources = [BASE / name for name in APP_FILES]
    flags = ['-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror']
    run([sys.executable, ROOT / 'scripts/build_standalone_fbink.py',
         '--zig', options.zig, '--sysroot', options.sysroot])
    host = out / 'kwriter-native-host'
    run(['clang++', *flags, '-pedantic', '-DKWRITER_HEADLESS', '-DKWRITER_TEST_RENAME_FALLBACK', *sources,
         '-L' + str(rime_host), '-lkwriter_rime', '-Wl,-rpath,' + str(rime_host), '-o', host])
    probe_test = out / 'power-probe-test'
    run(['clang++', *flags, BASE / 'tests/power_probe_test.cpp', '-o', probe_test])
    with tempfile.TemporaryDirectory() as fake_kernel:
        run([probe_test, fake_kernel])
    rotation_test = out / 'fbink-rotation-test'
    run(['clang', '-std=c11', '-Wall', '-Wextra', '-Werror',
         BASE / 'tests/fbink_rotation_test.c', '-o', rotation_test])
    run([rotation_test])
    for suite, source in [('core', 'core.cpp'), ('input', 'input_evdev.cpp'), ('touch_decoder', 'touch_evdev.cpp'), ('input_source', 'input_evdev.cpp'), ('screen_keyboard', 'screen_keyboard.cpp'), ('lan_expiry', 'lan_export.cpp')]:
        test = out / (suite + '-test')
        run(['clang++', *flags, BASE / source, BASE / 'tests' / (suite + '_test.cpp'), '-o', test])
        if suite != 'lan_expiry' or not options.defer_loopback:
            run([test])
    run([sys.executable, BASE / 'tests/launcher_test.py'])
    preview = DIST / (VERSION + '-preview.svg')
    run([sys.executable, BASE / 'tests/replay_test.py', host, shared, preview])
    run([sys.executable, BASE / 'tests/workspace_test.py', host, shared])
    run(['node', ROOT / 'obsidian-plugin/test.js'])
    run(['node', BASE / 'tests/power_csv_test.js'])
    if not options.defer_loopback:
        run([sys.executable, BASE / 'tests/lan_export_test.py', host, shared])
    else:
        print('Loopback checks deferred to a separate run', flush=True)
    fault_test = out / 'fbink-fault-test'
    run(['clang++', *flags, '-pedantic', '-DKWRITER_TEST_FBINK', *sources, BASE / 'tests/fbink_fault_stub.cpp',
         '-L' + str(rime_host), '-lkwriter_rime', '-Wl,-rpath,' + str(rime_host), '-o', fault_test])
    run([sys.executable, BASE / 'tests/fbink_fault_test.py', fault_test, shared])
    env = dict(os.environ, ZIG_LOCAL_CACHE_DIR=str(fbink / 'zig-cache'), ZIG_GLOBAL_CACHE_DIR=str(fbink / 'zig-global-cache'))
    docs = ROOT / 'docs/kwriter-native-pw6.md'
    install_root = 'extensions/kwriter-native/'
    install = {install_root + p.name: p for p in (BASE / 'config.xml', BASE / 'menu.json', BASE / 'launch.sh')}
    for runtime in ('kindlehf','kindlepw2','kindle5'):
        legacy = runtime != 'kindlehf'
        cpu = 'cortex_a8' if runtime=='kindle5' else 'cortex_a9'
        dest = out
        prefix = install_root
        extra = ['-Wl,-T,' + str(BASE / 'legacy.ld')]
        if legacy:
            dest = out / runtime
            dest.mkdir(exist_ok=True)
            prefix += runtime+'/'
            rime_arm = BUILD / ('rime-'+runtime) / 'build-bridge'
            extra.append(rime_arm.parent / 'legacy_alloc.o')
            fbink = BUILD / ('fbink-'+runtime)
            run([sys.executable, ROOT / 'scripts/build_standalone_fbink.py',
                 '--zig', options.zig, '--sysroot', options.sysroot, '--legacy', '--cpu',cpu,'--output', fbink])
        app = dest / 'kwriter-native'
        run([options.zig, 'c++', '-target', 'arm-linux-gnueabi.2.12' if legacy else 'arm-linux-gnueabihf.2.20', '-mcpu='+cpu,
             '--sysroot=' + str(options.sysroot), *flags, '-ffile-prefix-map=' + str(ROOT) + '=/kwriter',
             '-Wl,-rpath,$ORIGIN', '-Wl,-s', *sources, *extra, '-L' + str(rime_arm.relative_to(ROOT)), '-lkwriter_rime',
             '-L' + str(fbink.relative_to(ROOT)), '-lkwriter_fbink', '-o', app], env=env)
        report = [audit(app, legacy), audit(rime_arm / 'libkwriter_rime.so', legacy),
                  json.loads((fbink / 'elf-audit.json').read_text())]
        assert set(report[0]['needed']) >= {'libkwriter_fbink.so', 'libkwriter_rime.so'}
        report_path = dest / 'elf-audit.json'
        report_path.write_text(json.dumps(report, indent=2) + '\n')
        for path in (app, rime_arm / 'libkwriter_rime.so', fbink / 'libkwriter_fbink.so'):
            install[prefix + path.name] = path
    install['documents/KWriter Native.sh'] = BASE / 'KWriter Native.sh'
    install['KHP.zh-CN.md'] = ROOT / 'docs/KHP.md'
    install['LICENSES/GPL-3.0.txt'] = ROOT / 'LICENSE'
    install['LICENSES/AGPL-3.0-only.txt'] = ROOT / 'LICENSES/AGPL-3.0-only.txt'
    install[install_root + 'LICENSE.FBInk'] = fbink / 'corresponding-source/FBInk-LICENSE'
    skk = BASE / 'third_party/skk'
    install[install_root + 'kanji.tsv'] = skk / 'kanji.tsv'
    install[install_root + 'licenses/SKK.txt'] = skk / 'NOTICE.txt'
    qr = BASE / 'third_party/qrcodegen'
    install[install_root + 'licenses/QR-Code-generator-MIT.txt'] = qr / 'LICENSE'
    for license_file in (ROOT / 'native/rime_bridge/licenses').iterdir():
        if license_file.is_file():
            install[install_root + 'licenses/' + license_file.name] = license_file
    for p in shared.iterdir():
        if p.is_file():
            install[install_root + 'rime/shared/' + p.name] = p
    for name in COMPILED:
        install[install_root + 'rime/shared/build/' + name] = shared / 'build' / name

    source = {str(p.relative_to(ROOT)): p for directory in [BASE, ROOT / 'native/rime_bridge']
              for p in directory.rglob('*') if p.is_file() and '__pycache__' not in p.parts}
    for name in ('build_standalone_release.py', 'build_standalone_fbink.py', 'audit_rime_elf.py',
                 'build_rime_native.py', 'fetch_rime_sources.py'):
        source['scripts/' + name] = ROOT / 'scripts' / name
    for name, path in install.items():
        if '/rime/shared/' in name and '/rime/shared/build/' not in name:
            source['rime/shared/' + path.name] = path
    for path in (ROOT / 'third_party/source-archives').rglob('*.tar.gz'):
        source[str(path.relative_to(ROOT))] = path
    for name in ('README.md', 'LICENSE', 'LICENSES/AGPL-3.0-only.txt',
                 'docs/BUILD.md', 'docs/KHP.md', 'THIRD_PARTY.md'):
        source[name] = ROOT / name
    for name in ('main.js','test.js','manifest.json','styles.css','package.py','README.md'):
        source['obsidian-plugin/'+name] = ROOT / 'obsidian-plugin' / name
    source['LICENSE.FBInk'] = fbink / 'corresponding-source/FBInk-LICENSE'
    source['docs/kwriter-native-pw6.md'] = docs
    source['docs/pw6-checklist.md'] = ROOT / 'docs/pw6-checklist.md'
    desktop = {'LICENSE.txt': ROOT / 'LICENSES/AGPL-3.0-only.txt'}
    for name in ('main.js', 'manifest.json', 'styles.css', 'README.md'):
        desktop['Desktop/kwriter-keep/' + name] = ROOT / 'obsidian-plugin' / name
    desktop['Desktop/Power.html'] = ROOT / 'docs/Power.html'
    source['docs/Power.html'] = ROOT / 'docs/Power.html'
    for path in ('docs/START-HERE.zh-CN.md', 'docs/wordmark.svg', 'scripts/check-local.sh', 'CHANGELOG.md', '.gitignore'):
        source[path] = ROOT / path
    install['START-HERE.zh-CN.md'] = ROOT / 'docs/START-HERE.zh-CN.md'
    install = {key:p for key,p in install.items() if not (p.parent == shared and (p.suffix == '.yaml' or p.name == 'source-manifest.json'))}
    install['安装说明.txt'] = ROOT / 'docs/安装说明.txt'
    source['docs/安装说明.txt'] = ROOT / 'docs/安装说明.txt'
    for path in ('docs/RELEASE.md', '.gitattributes', '.github/ISSUE_TEMPLATE/problem.md'):
        source[path] = ROOT / path
    files = [archive(VERSION + '-Kindle.zip', install)]
    if not options.install_only:
        files.append(archive(VERSION + '-Desktop.zip',desktop))
        files.append(archive(VERSION + '-source.zip', source))
    (DIST / (VERSION + '-SHA256SUMS.txt')).write_text(''.join(
        hashlib.sha256(path.read_bytes()).hexdigest() + '  ' + path.name + '\n' for path in files))
    for path in files:
        print(f'Verified {path.name} ({path.stat().st_size:,} bytes)')


if __name__ == '__main__':
    main()
