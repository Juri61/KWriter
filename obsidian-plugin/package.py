"""Build the optional manually installed Obsidian plugin; never opens a vault."""
from pathlib import Path
import json
import zipfile

HERE = Path(__file__).resolve().parent
manifest = json.loads((HERE / 'manifest.json').read_text())
target = HERE.parent / 'dist' / f'KWriter-Obsidian-{manifest["version"]}.zip'
target.parent.mkdir(exist_ok=True)
with zipfile.ZipFile(target, 'w', zipfile.ZIP_DEFLATED) as archive:
    for name in ('main.js', 'manifest.json', 'styles.css', 'README.md'):
        archive.write(HERE / name, f'{manifest["id"]}/{name}')
    archive.write(HERE.parent / 'src/kindlewriter.koplugin/LICENSE', f'{manifest["id"]}/LICENSE')
with zipfile.ZipFile(target) as archive:
    assert archive.testzip() is None
    assert json.loads(archive.read('kwriter-keep/manifest.json')) == manifest
    assert archive.read('kwriter-keep/main.js') == (HERE / 'main.js').read_bytes()
print(f'Built {target} ({target.stat().st_size:,} bytes)')
