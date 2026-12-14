"""Fetch only pinned archives, verify before extracting to the private build tree."""
import hashlib
import json
import shutil
from pathlib import Path
import tarfile
import urllib.request

ROOT=Path(__file__).resolve().parents[1]
def main():
    manifest=json.loads((ROOT/'native/rime_bridge/dependencies.json').read_text())
    base=ROOT/'.build/rime-host';downloads=base/'downloads';downloads.mkdir(parents=True,exist_ok=True)
    for item in manifest['sources']:
        path=downloads/item['archive']
        bundled=ROOT/'third_party/source-archives/rime'/item['archive']
        if not path.exists() and bundled.is_file():
            shutil.copyfile(bundled,path)
        if not path.exists():
            with urllib.request.urlopen(item['url'],timeout=90)as source:path.write_bytes(source.read())
        assert hashlib.sha256(path.read_bytes()).hexdigest()==item['sha256'], 'checksum mismatch: '+path.name
        if not(base/item['directory']).exists():
            with tarfile.open(path)as archive:archive.extractall(base,filter='data')
        assert(base/item['directory']).is_dir()
        print('Verified',path.name)
if __name__=='__main__':main()
