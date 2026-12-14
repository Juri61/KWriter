"""Exercise actual HTTP served by the native editor and the existing Obsidian importer."""
import http.client
import os
import select
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from urllib.parse import urlsplit

host, shared = (Path(arg).resolve() for arg in sys.argv[1:])
repo = Path(__file__).resolve().parents[3]
original = '原生笔记\n中文原稿。\n'
with tempfile.TemporaryDirectory(prefix='kwriter-native-lan-') as tmp:
    base = Path(tmp)
    doc = base / '原生文稿.md'
    doc.write_text(original)
    command = [str(host), '--headless', '--file', str(doc), '--replay', '-',
               '--rime-shared', str(shared), '--rime-user', str(base / 'rime')]
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          text=True, bufsize=1) as editor:
        try:
            def keys(text):
                editor.stdin.write(text)
                editor.stdin.flush()

            keys('Ctrl+Shift+e\nWait 1600\ni\nEscape\nCtrl+Space\nX\nCtrl+s\nWait 3800\nCtrl+Shift+e\nu\ni\nWait 2600\n')
            if not select.select([editor.stdout], [], [], 8)[0]:
                editor.kill()
                raise AssertionError('No export session\n' + editor.stderr.read())
            link = editor.stdout.readline().strip()
            assert link, editor.stderr.read()
            url = urlsplit(link)
            assert url.hostname == '127.0.0.1' and len(url.path) == 34

            def fetch(method, path, body=None):
                connection = http.client.HTTPConnection(url.hostname, url.port, timeout=2)
                try:
                    connection.request(method, path, body)
                    reply = connection.getresponse()
                    return reply.status, reply.getheader('Content-Type'), reply.read()
                finally:
                    connection.close()

            assert fetch('GET',url.path+'status')[2].splitlines()[1]==b'0'
            assert fetch('POST',url.path+'inbox',b'test.md\nbad')[0]==405
            assert not (base/'收件箱').exists()
            deadline=time.monotonic()+4
            while fetch('GET',url.path+'status')[2].splitlines()[1]!=b'1':
                assert time.monotonic()<deadline
                time.sleep(.1)
            status, _, html = fetch('GET', url.path)
            assert status == 200 and b'obsidian://kwriter-import?url=' in html
            assert fetch('GET', '/wrong/document.md')[0] == 404
            assert fetch('POST', url.path+'document.md')[0] == 405
            assert fetch('POST',url.path+'inbox',b'../bad.md\nbad')[0]==400
            assert fetch('POST','/bad/inbox',b'test.md\nbad')[0]==405
            status, media, content = fetch('GET', url.path + 'document.md')
            assert status == 200 and media.startswith('text/markdown') and content.decode() == original
            assert doc.read_text() == original + 'X'
            subprocess.run(['node', str(repo / 'obsidian-plugin/test.js')],
                           env=dict(os.environ, KWRITER_NATIVE_TEST_URL=link), check=True, timeout=5)
            deadline=time.monotonic()+6
            while fetch('GET',url.path+'status')[2].splitlines()[1]!=b'0':
                assert time.monotonic()<deadline
                time.sleep(.15)
            assert fetch('GET',url.path+'document.md')[2].decode()==original+'X'
            assert fetch('POST',url.path+'inbox',b'stop.md\nx')[0]==405
            keys('Enter\nCtrl+d\nEnter\nv\nv\nr\nEscape\nEscape\nEscape\nCtrl+q\n')
            assert (base/'收件箱/回传.md').read_text()=='原文'
            assert (base/'收件箱/回传 2.md').read_text()=='新版'*5000
            editor.stdin.close()
            assert editor.wait(timeout=9) == 0, editor.stderr.read()
            assert doc.read_text()==original+'X'
            assert (base/'收件箱/改名后.md').read_text()=='改稿\n新内容。'
            def replay(sequence):
                subprocess.run(command,input=sequence,text=True,check=True,capture_output=True,timeout=5)
            preview=base/'compare.svg'
            subprocess.run([*command,'--preview',str(preview),'--font-px','26'],input='Ctrl+d\nEnter\n',
                           text=True,check=True,capture_output=True,timeout=5)
            scene=preview.read_text()
            assert '取稿后本机也有改动' in scene and '新内容' in scene and '原生笔记' in scene
            replay('Ctrl+d\nEnter\nr\ny\nCtrl+q\n')
            assert doc.read_text()=='改稿\n新内容。',doc.read_text()
            assert any(p.read_text()==original+'X' for p in (base/'.versions').glob('*/*重要.md'))
            try:
                fetch('GET', url.path+'document.md')
                assert False, 'Listener left open after exit'
            except ConnectionRefusedError:
                pass
        finally:
            if editor.poll() is None:
                editor.kill()
print('Native editor LAN snapshot remains fixed after edits, imports via KWriter Keep, and closes on exit')
