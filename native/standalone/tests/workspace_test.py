"""Exercise library, snapshots, chapter operations and long-text edits."""
from pathlib import Path
import subprocess
import sys
import tempfile

host, shared = sys.argv[1:]
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    lib = root/'notes'
    lib.mkdir()
    a, b = lib/'a.md', lib/'b.md'
    a.write_text('abc')
    b.write_text('def')

    def run(*keys, file=a, preview=None):
        result = subprocess.run([host,'--headless','--library',str(lib),'--file',str(file),
                                 '--rime-shared',shared,'--rime-user',str(root/'ime'),'--replay','-',
                                 *(['--preview',str(preview)] if preview else [])],
                                text=True,input='\n'.join(keys)+'\n',capture_output=True,timeout=20)
        assert result.returncode == 0, result.stderr

    def tools(n):
        return ['Ctrl+p',*['Down']*5,'Enter',*['Down']*n,'Enter']

    run('Enter','Left',*tools(8),'Ctrl+Space','x','Ctrl+q')
    assert a.read_text()=='abxc'
    run('Enter','Ctrl+Space','y')
    assert a.read_text()=='abxyc'
    run('Enter',*tools(7),'Down','Down','Enter','r')
    assert a.read_text()=='abc', a.read_text()
    assert any(f.read_text()=='abxyc' for f in (lib/'.versions').glob('*/*重要.md'))
    run('Tab','Up','Enter','Escape','Enter','Left')
    run('Enter','Ctrl+Space','q')
    assert a.read_text()=='abqc'
    run('Enter','Backspace')
    assert a.read_text()=='abc'
    run('Tab','Up','Enter','z','Enter')
    renamed=lib/'az.md'
    assert renamed.read_text()=='abc' and not a.exists()
    run('Delete','Enter','Tab','Down','Down','Enter','Enter',file=renamed)
    assert renamed.read_text()=='abc' and (lib/'.az.md.native-state').exists()
    run('Tab','Enter','Right','p','e','Up','m',file=renamed)
    assert (lib/'合稿/全稿-1.md').read_text()=='def\n\nabc'
    assert (lib/'合稿/并章-1.md').read_text()=='def\n\nabc'
    run('Enter','End','Left',*tools(10),'c','Enter',file=renamed)
    assert renamed.read_text()=='ab' and (lib/'c.md').read_text()=='c'
    run('Enter','Ctrl+PageDown','Ctrl+Space','x',file=renamed)
    assert (lib/'c.md').read_text()=='cx'
    run('Tab','Down','Down','Down','Enter','d','e','f','Enter','Enter','Ctrl+Space','x',file=renamed)
    assert b.read_text()=='defx'
    b.write_text('短篇\n第二段文字\n尾声')
    run('Enter','Up','Home','Ctrl+k',file=b)
    b.write_text('新段落\n'+b.read_text())
    run('Enter','Ctrl+Shift+k','Enter','Ctrl+Space','x',file=b)
    assert b.read_text()=='新段落\n短篇\nx第二段文字\n尾声', b.read_text()
    run('Enter','Ctrl+Shift+k','Delete','Escape','Ctrl+d','Escape',file=b)
    b.write_text('大江东去。\n'*20000)
    run('Enter','Ctrl+Space',*['x']*100,'Enter','Backspace','Ctrl+z','Ctrl+y',file=b)
    assert b.read_text()=='大江东去。\n'*20000+'x'*100
    conflict=lib/'draft.md'
    conflict.write_text('保留原文')
    pending=lib/'.draft.md.native-recovery'
    pending.write_text('未保存的草稿')
    run('c','Ctrl+q',file=conflict)
    assert conflict.read_text()=='保留原文' and not pending.exists()
    assert (lib/'恢复稿-1.md').read_text()=='未保存的草稿'
    # Obstruct the backup path. Save As must still be able to rescue edits.
    rescue=lib/'rescue.md'
    rescue.write_text('原稿')
    (lib/'.rescue.md.native-backup').mkdir()
    run('Enter','Ctrl+Space','x','Ctrl+s','Ctrl+Shift+s',*'saved','Enter','Ctrl+q',file=rescue)
    assert rescue.read_text()=='原稿' and (lib/'saved.md').read_text()=='原稿x'
    assert not (lib/'.rescue.md.native-recovery').exists()
    run('Delete','Enter',file=lib/'saved.md')
    (lib/'saved.md').write_text('同名新稿')
    run('Tab','Down','Down','Enter','Enter',file=lib/'saved.md')
    assert (lib/'saved.md').read_text()=='同名新稿'
    assert (lib/'saved (2).md').read_text()=='原稿x'
    # A received revision stays untouched while applying a subset of changes.
    local=lib/'local.md'
    initial='本机开头\n不变\n本机结尾\n'
    remote='电脑开头\n不变\n电脑结尾\n新增\n'
    local.write_text(initial)
    run('Enter','Ctrl+q',file=local)
    source=(lib/'.local.md.native-state').read_text().split()[0]
    inbox=lib/'收件箱'
    inbox.mkdir()
    (inbox/'remote.md').write_text(remote)
    (inbox/'.remote.md.native-state').write_text(f'v012345 0 0 0 0 0 0 {source} 123 100\n')
    compare=['Enter','Ctrl+d','Enter','m']
    run(*compare,'Space','v','r','Escape','Escape','Escape',file=local)
    assert local.read_text()==initial
    run(*compare,'Right','Space','Right','Space','v','r','y',file=local)
    assert local.read_text()=='本机开头\n不变\n电脑结尾\n新增\n',local.read_text()
    assert (inbox/'remote.md').read_text()==remote
    assert any(f.read_text()==initial for f in (lib/'.versions'/source).glob('*重要.md'))
    (inbox/'remote.md').write_text('本机开头\n新增\n')
    run(*compare,'Space','Right','Space','r','y',file=local)
    assert local.read_text()=='本机开头\n新增\n'
    # Management opens on the first Tab even when the parent row is selected.
    branch=lib/'branch'
    branch.mkdir()
    (branch/'leaf.md').write_text('一章')
    run('Up','Enter','Tab','Escape','Up','Enter',file=lib/'missing.md')
    run('Delete','Enter',file=lib/'missing.md')
    assert not branch.exists()
    assert next((lib/'.trash').glob('*/branch/leaf.md')).read_text()=='一章'
    run('Tab','Down','Down','Enter','Enter',file=lib/'missing.md')
    # There may already be an older trashed file. Restore branch explicitly.
    if not branch.exists():
        run('Tab','Down','Down','Enter','Down','Enter',file=lib/'missing.md')
    assert (branch/'leaf.md').read_text()=='一章'
    preview=root/'name.svg'
    run('Ctrl+n',*'KWriter: Notes?', 'Enter',file=lib/'missing.md',preview=preview)
    assert '名称不支持「:」' in preview.read_text()
    assert not list(lib.glob('KWriter*'))
    # The form keeps the typed name, so removing just the colon is enough.
    run('Ctrl+n',*'KWriter: Notes', 'Enter',*['Left']*6,'Backspace','Enter',file=lib/'missing.md')
    punctuated=lib/'KWriter Notes.md'
    assert punctuated.exists()
    run('Ctrl+n',*"Draft -1, A+B (v2)!",'Enter',file=lib/'missing.md')
    assert (lib/'Draft -1, A+B (v2)!.md').exists()
    run('Enter','Ctrl+p',*['Down']*5,'Enter','Up','Enter','Enter',file=punctuated)
    assert not punctuated.exists()
    target=lib/'tab-delete.md'
    target.write_text('试写')
    run('Tab','Up','Up','Enter','Escape','Enter','Enter',file=target)
    assert not target.exists()
    run('Tab','Down','Down','Enter',file=lib/'missing.md',preview=preview)
    assert 'tab-delete.md' in preview.read_text()

print('Workspace recovery, chapters, search and 100k-character editing PASS')
