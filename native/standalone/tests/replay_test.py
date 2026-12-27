"""Exercise real Rime and the production scene on the desktop."""
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from xml.etree import ElementTree as ET

host, shared, preview = (Path(arg).resolve() for arg in sys.argv[1:])
ns = {'s': 'http://www.w3.org/2000/svg'}

with tempfile.TemporaryDirectory(prefix='kwriter-native-test-') as temporary:
    root = Path(temporary)
    doc = root / '试写.md'
    keys = root / 'keys'
    base = [str(host), '--headless', '--font-px', '28', '--width', '1448', '--height', '1072',
            '--file', str(doc), '--replay', str(keys), '--rime-shared', str(shared),
            '--rime-user', str(root / 'rime')]

    def run(events, *args, check=True):
        keys.write_text(''.join(key + '\n' for key in events))
        return subprocess.run([*base, *args], text=True, capture_output=True, check=check, env=dict(os.environ, KWRITER_START_BATTERY="84"))

    def tap(x,y):
        return f'Tap {x/600} {y/800}'

    ui=root/'ui.svg'
    ui_args=('--width','600','--height','800','--preview',str(ui),'--file',str(root/'ui.md'))
    def ui_text():
        return [e.text for e in ET.parse(ui).findall('s:text',ns)]
    os.environ['KWRITER_LOCALE']='en_GB.UTF-8'
    run(['Disconnect','TapTarget key-Menu'],*ui_args)
    assert 'KWriter menu' in ui_text() and 'Save' in ui_text(),ui_text()
    assert 'footer-' not in ui.read_text()
    run(['Disconnect','TapTarget key-Menu','TapTarget window-row-6','TapTarget window-row-5',
         'TapTarget window-row-6',*['TapTarget key-'+c for c in 'kyou'],'TapTarget candidate0'],*ui_args)
    assert (root/'ui.md').read_text()=='きょう'
    run(['Disconnect'],*ui_args)
    assert 'IME' in ui_text()
    os.environ['KWRITER_LOCALE']='zh_CN'
    run(['Disconnect','TapTarget key-Language','TapTarget key-a','TapTarget key-b',
         'TapTarget key-Backspace','TapTarget key-Enter','TapTarget key-c'],*ui_args)
    assert (root/'ui.md').read_text().endswith('a\nc')
    assert '退格' not in ui_text() and '换行' not in ui_text()
    run(['Disconnect','Ctrl+n'],*ui_args)
    assert '确认' in ui_text()
    quick=root/'quick.md'
    quick_args=('--width','600','--height','800','--file',str(quick),'--preview',str(ui))
    run(['Disconnect',tap(150,778),'TapTarget window-row-6',*['TapTarget key-'+c for c in 'kyou'],
         'TapTarget candidate0','TapTarget key-Scheme','TapTarget window-row-0',
         'TapTarget key-n','TapTarget key-Scheme',*['TapTarget key-'+c for c in 'ihao'],'TapTarget candidate0'],*quick_args)
    assert quick.read_text()=='きょう你好' and '输入法' in ui_text(),(quick.read_text(),ui_text())
    run(['Disconnect','Ctrl+n','a','TapTarget key-Scheme','Escape','b','TapTarget key-Scheme',
         'TapTarget window-row-6','TapTarget key-k','TapTarget key-a','TapTarget candidate0'],*quick_args)
    assert '新建文稿' in ui_text() and 'abか' in ''.join(ui_text()),ui_text()
    run(['Ctrl+n',*('abcdefghij'*7)],*ui_args)
    assert '新建文稿' in ui_text() and ''.join(ui_text()[1:]).startswith('abcdefghij'*7),ui_text()
    del os.environ['KWRITER_LOCALE']
    skk = Path(__file__).resolve().parents[1]/'third_party/skk'
    jp = root/'jp.md'
    jp_args = ('--root',str(skk),'--file',str(jp))
    romaji = ['Ctrl+Shift+Space']*6
    run([*romaji,*'kanji','3',*'nihongo','Tab','Space',*'gakkou','3',
         *'taberu','3',*'ikimasu','3',*'kyou','Escape',*'susi','3'],*jp_args)
    assert jp.read_text()=='漢字日本語学校食べる行きます寿司', jp.read_text()
    run([*romaji,*'kanji','PageDown','1',*'kanji','PageDown','PageUp','4',
         *'kanjx','Backspace','i','3'],*jp_args)
    assert jp.read_text().endswith('感じ幹事漢字'),jp.read_text()
    run([*romaji,'Disconnect',*['TapTarget key-'+c for c in 'kanji'],
         'StaleTap candidate2','TapTarget candidate2'],*jp_args,'--width','600','--height','800')
    assert jp.read_text().endswith('幹事漢字漢字')
    print('Japanese dictionary, okurigana, paging, touch, editing and cancellation PASS')
    touch_file = root/'触摸.md'
    chinese = [tap(x,y) for x,y in [(420,666),(450,546),(330,606),(30,606),(510,546)]]
    compact = ('--width','600','--height','800','--file',str(touch_file))
    run(['Disconnect', *chinese, tap(55,494), tap(45,726), tap(90,606)], *compact)
    assert touch_file.read_text()=='你好？'
    for index,code in enumerate(('nihao','q;','uijp','nihk','wqiy','wqvb')):
        physical=root/f'physical{index}.md'
        virtual=root/f'virtual{index}.md'
        switches=['Ctrl+Shift+Space']*index
        run([*switches,*code,'Space'],'--file',str(physical))
        touch_keys=[]
        for ch in code:
            if ch==';':touch_keys.append('TapTarget key-Symbols')
            touch_keys.append('TapTarget key-'+ch)
        run([*switches,'Disconnect',*touch_keys,'StaleTap candidate0','TapTarget candidate0'],'--file',str(virtual))
        assert virtual.read_bytes()==physical.read_bytes() and virtual.read_bytes(),code
    touch_file.write_text('')
    run(['Disconnect',*chinese,'TapTarget key-Hide','TapTarget expand','TapTarget choice-next',
         'TapTarget choice-prev','TapTarget candidate0','TapTarget key-Language','TapTarget key-Shift',
         'TapTarget key-a','TapTarget key-Shift','TapTarget key-Backspace'],*compact)
    assert touch_file.read_text()=='你好'
    lost=root/'lost.md'
    result=run(['Shift+a','Disconnect','TouchLost','Shift+b'],'--file',str(lost))
    assert lost.read_text()=='A' and 'Exit: no input' in result.stderr
    run(['TouchLost','Shift+b'],'--file',str(lost))
    assert lost.read_text()=='AB'
    run(['n','i','Disconnect','AfterFiveMinutes','Reconnect','h','a','o','Space'],'--file',str(lost))
    assert lost.read_text()=='AB你好'
    result=run(['Shift+c','FailWrites','Disconnect','TouchLost','Retry1','Retry3','Retry10','Retry15'],
               '--file',str(lost),check=False)
    assert result.returncode==1 and result.stderr.count('No input: persistence failed')==5 and 'UNSAVED' in result.stderr
    result=run(['Shift+c','FailWrites','Disconnect','TouchLost','Retry1','TouchFound','WritesOK','AfterGrace'],
               '--file',str(lost))
    assert lost.read_text()=='AB你好C' and 'UNSAVED' not in result.stderr
    # Measure only the steady layer after activating the keyboard.
    measured=root/'steady.md'
    result=run(['Disconnect','TapTarget key-Language','ResetDamage',*['TapTarget key-a']*100],
               '--file',str(measured))
    assert measured.read_text()=='a'*100 and 'keyboard_refresh_pixels=0 ' in result.stderr,result.stderr
    # Page two selection uses the page that was actually painted.
    for style in ('touch','physical'):
        events=['Disconnect','TapTarget key-n','TapTarget key-i','TapTarget choice-next',
                'StaleTap candidate0','TapTarget candidate0'] if style=='touch' else ['n','i','PageDown','1']
        run(events,'--file',str(root/(style+'.md')),'--rime-user',str(root/(style+'-ime')))
    assert (root/'touch.md').read_bytes()==(root/'physical.md').read_bytes()
    # A directory at the backup path forces an actual atomic-save failure.
    rescue=root/'rescue.md'
    rescue.write_text('原')
    (root/'.rescue.md.native-backup').mkdir()
    (root/'救援稿-1.md').write_text('已有')
    result=run(['Shift+a','Disconnect','TouchLost'],'--file',str(rescue))
    assert 'Rescue copy verified' in result.stderr and rescue.read_text()=='原'
    assert (root/'救援稿-1.md').read_text()=='已有' and (root/'救援稿-2.md').read_text()=='原A'
    assert (root/'.rescue.md.native-recovery').read_text()=='原A'
    refresh_doc=root/'refresh.md'
    refreshed=run(['Disconnect',*['TapTarget key-'+c for c in 'nihao'],
                   'TapTarget key-Refresh','TapTarget candidate0','TapTarget key-Language',
                   'TapTarget key-Shift','TapTarget key-Refresh','TapTarget key-a'],
                  '--file',str(refresh_doc))
    assert refresh_doc.read_text()=='你好A'
    assert 'clean_passes=3 ' in refreshed.stderr, refreshed.stderr
    for w,h in [(600,800),(800,600),(758,1024),(1024,758),(1072,1448),(1448,1072),(1272,1696),(1696,1272)]:
        screen=root/f'screen-{w}.md'
        run(['Disconnect',*['TapTarget key-'+c for c in 'nihao'],'TapTarget candidate0',
             'TapTarget key-Hide','TapTarget expand','TapTarget key-Language','TapTarget key-a'],
            '--width',str(w),'--height',str(h),'--file',str(screen))
        assert screen.read_text()=='你好a', (w,h,screen.read_text())
        for font in [28,42,64]:
            last=root/'long-screen.md'
            last.write_text('测试文字。\n'*99)
            run(['Disconnect',*['TapTarget key-'+ch for ch in 'zhonghuarenmingongheguo']],
                '--file',str(last),'--width',str(w),'--height',str(h),'--font-px',str(font),'--preview',str(preview))
            items={e.get('data-id'):e for e in ET.parse(preview).getroot() if e.get('data-id')}
            caret=items['caret']
            assert int(caret.get('y'))+int(caret.get('height'))<=int(items['panel'].get('y'))
            # The preview and framebuffer share the same black icon spans.
            spans=[node for node in ET.parse(preview).findall('s:rect',ns)
                   if not node.get('data-id') and node.get('fill')=='rgb(0,0,0)']
            for key in ('key-Enter','key-Backspace'):
                x,y,bw,bh=(int(items[key].get(k)) for k in ('x','y','width','height'))
                inside=[r for r in spans if x<int(r.get('x'))<x+bw and y<int(r.get('y'))<y+bh]
                assert len(inside)>10 and all(int(r.get('x'))+int(r.get('width'))<=x+bw and
                    int(r.get('y'))+int(r.get('height'))<=y+bh for r in inside)
            outline=items['decoration-space-outline']
            hint=items['decoration-scheme-hint']
            assert outline.get('stroke')=='black' and 'decoration-left-key-q' not in items
            assert int(hint.get('x'))>=int(items['key- '].get('x'))+int(items['key- '].get('width'))
            assert int(hint.get('y'))>int(outline.get('y'))+int(outline.get('height'))//2
            labels={t.text:t for t in ET.parse(preview).findall('s:text',ns)}
            assert labels['空格'].get('text-anchor')=='middle'
            assert labels['全拼'].get('text-anchor')=='end' and labels['全拼'].get('fill')=='rgb(102,102,102)'
            assert int(labels['全拼'].get('font-size'))<int(labels['空格'].get('font-size'))
            for box in items.values():
                assert int(box.get('x'))+int(box.get('width'))<=w and int(box.get('y'))+int(box.get('height'))<=h
            (root/'.long-screen.md.native-recovery').unlink(missing_ok=True)
    print('Touch replay: six schemes, page selection, 100 static keys, 24 viewport cases and rescue PASS')
    for index,scheme in enumerate(('全拼','搜狗双拼','小鹤双拼','自然码双拼','五笔86','五笔98')):
        learn=root/f'learn{index}.md'
        options=('--file',str(learn),'--preview',str(preview),'--width','600','--height','800')
        switches=['Ctrl+Shift+Space']*index
        run([*switches,'Disconnect'],*options)
        assert scheme in preview.read_text() and '84%' in preview.read_text()
        if index>=4:
            query=[*switches,'Disconnect','TapTarget key-z','TapTarget key-n','TapTarget key-i']
            run(query,*options)
            assert '你 wqiy' in preview.read_text(),scheme
            (root/('.'+learn.name+'.native-recovery')).unlink()
            run([*query,'TapTarget candidate0','TapTarget key-w','TapTarget key-q','TapTarget key-i','TapTarget key-y','Space'],*options)
            assert learn.read_text().endswith('你') and len(learn.read_text())==2
    unplug = root / '断连.md'
    result = run(['Shift+a','Disconnect','AfterGrace','Shift+b'], '--file', str(unplug))
    assert 'Input: screen' in result.stderr and unplug.read_text()=='AB', result.stderr
    result = run(['Disconnect','Reconnect','AfterGrace','Shift+b'], '--file', str(unplug))
    assert 'Input: physical' in result.stderr and unplug.read_text()=='ABB', result.stderr

    pending = root / '待选.md'
    result = run([*'nihao','Space','n','i','Disconnect','AfterGrace'], '--file', str(pending))
    assert 'Input: screen' in result.stderr
    assert pending.read_text()=='你好' and (root/'.待选.md.native-recovery').read_text()=='你好ni'
    blocked = root / '阻塞.md'
    blocked.write_text('x'*(1024*1024-1))
    result = run(['n','i','Disconnect','AfterGrace','Reconnect','Escape','Shift+b'], '--file', str(blocked), check=False)
    assert 'Input: physical' in result.stderr and blocked.read_text().count('B')==1, result.stderr
    result=run(['n','i','Disconnect','TouchLost'],'--file',str(blocked))
    assert 'Rescue copy verified' in result.stderr and (root/'待选编码-1.md').read_text()=='ni'

    run([*'nihao', 'Space', 'Shift+m', 'a', 'c', ',', 'Ctrl+s'])
    assert doc.read_text() == '你好Mac，'
    run([*'kindle', 'Shift+Space', 'Ctrl+s'])
    assert doc.read_text().endswith('kindle ')
    doc.write_text('你好Mac，')
    run(['Ctrl+Shift+Space', 'q', ';', 'Space', 'Ctrl+s'])
    assert re.search(r'，[^q;]+$', doc.read_text())
    mixed = root / '混输.md'
    run(['Ctrl+Shift+Space', 'Shift+a', 'q', ';', 'Space', 'Ctrl+s'], '--file', str(mixed))
    assert re.fullmatch(r'A[^a-z; ]+', mixed.read_text()), mixed.read_text()
    mixed.write_text('')
    run(['Ctrl+Shift+Space','Ctrl+Shift+Space','Shift+a', *'uijp', 'Space', 'Ctrl+s'], '--file', str(mixed))
    assert mixed.read_text()=='A世界'


    keystrokes = root / '编辑按键.md'
    key_flags = ('--file', str(keystrokes))
    run([*'nihao', 'Shift+-', 'Ctrl+Space', 'Shift+-', '-', 'Ctrl+s'], *key_flags)
    assert keystrokes.read_text() == '你好——_-'
    run(['Shift+h', 'Shift+-', 'Ctrl+s'], *key_flags)
    assert keystrokes.read_text().endswith('H——')
    for key, expected in (('Backspace', '甲丙'), ('Delete', '甲乙'), ('Shift+Backspace', '甲乙')):
        keystrokes.write_text('甲乙丙')
        run(['Home', 'Right', 'Right', key, 'Ctrl+s'], *key_flags)
        assert keystrokes.read_text() == expected, (key, keystrokes.read_text())

    # The same pinyin lexicon serves both double pinyin layouts.
    rare_file = root / '生僻字.md'
    rare_preview = root / 'rare.svg'
    def rare_search(events, *args):
        run(events, *args)
        rare_file.with_name('.'+rare_file.name+'.native-recovery').unlink(missing_ok=True)

    stale_user = root / 'previous-rime'
    shutil.copytree(shared / 'build', stale_user / 'build')
    (stale_user / 'build' / 'kwriter.table.bin').write_bytes(b'old local build')
    rare_file.write_text('')
    run(['Ctrl+Shift+Space', *'xixisusu', 'Space', 'Ctrl+s'],
        '--file', str(rare_file), '--rime-user', str(stale_user))
    assert rare_file.read_text() == '窸窸窣窣'
    assert (stale_user / 'build' / 'kwriter.table.bin').read_bytes() == b'old local build'

    for switches in (['Ctrl+Shift+Space'], ['Ctrl+Shift+Space'] * 2):
        args = ('--file', str(rare_file), '--preview', str(rare_preview))
        rare_file.write_text('')
        run([*switches, *'xixisusu', 'Space', 'Ctrl+s'], *args)
        assert rare_file.read_text() == '窸窸窣窣', rare_file.read_text()
        for code, expected in [('ge', '舸'), ('yi', '翊'), ('xi', '窸'), ('su', '窣')]:
            for page in range(10):
                events = [*switches, *code, *(['PageDown'] * page)]
                rare_search(events, *args)
                entries = [node.text for node in ET.parse(rare_preview).findall('s:text', ns)]
                slot = next((label[0] for label in entries if re.fullmatch(r'[1-5]\. '+expected, label or '')), None)
                if slot:
                    rare_file.write_text('')
                    run([*events, slot, 'Ctrl+s'], *args)
                    assert rare_file.read_text() == expected, (code, expected, slot)
                    break
            else:
                raise AssertionError((code, expected, switches))
        rare_search([*switches, *'yi', *(['PageDown'] * 160)], *args)
        end_page = rare_preview.read_text()
        assert '›' not in end_page and re.search(r'[1-5]\. \S', end_page)
        rare_search([*switches, *'yi', *(['PageDown'] * 170)], *args)
        assert rare_preview.read_text() == end_page
        rare_search([*switches, *'qzqz', 'Tab', *(['PageDown'] * 20)], *args)
        # NearSearchCorrector can now rescue qzqz in both layouts.
        assert '1. ' in rare_preview.read_text() and '›' not in rare_preview.read_text()

    def compose(events):
        rare_file.write_text('')
        rare_search(events, *args)
        return [node.text or '' for node in ET.parse(rare_preview).findall('s:text', ns)]

    sg = ['Ctrl+Shift+Space']
    assert '回车输入原文' in compose([*sg,'a','PageDown'])
    # A custom high-weight 妳 can also produce 妳好 during typo correction.
    greeting = '妳好' if '1. 妳' in compose(list('ni')) else '你好'
    corrected = compose([*'nihso','Tab'])
    assert '1. '+greeting in corrected and any(t.endswith('. 你好') for t in corrected)
    if (shared / 'radicals.tsv').exists():
        for switches, normal, expected in [([], 'nihao', '你好'), (sg, 'ui', '是'), (sg*2, 'ui', '是'), (sg*3, 'ui', '是')]:
            assert '1. 翊 yi' in compose([*switches,'Shift+u',*'liyu'])
            compose([*switches,'Shift+u',*'liyu','1',*normal,'Space','Ctrl+s'])
            assert rare_file.read_text()=='翊'+expected
        for code, glyph in [('menbai','闝'),('zhouke','舸'),('xinji','愱'),('xinzhi','忮'),('huohuohuo','焱')]:
            compose(['Shift+u',*code,'Space','Ctrl+s'])
            assert rare_file.read_text()==glyph
        compose(['Shift+u',*'liyx','Left','Delete','u','Space','Ctrl+s'])
        assert rare_file.read_text()=='翊'
        compose(['Shift+u',*'liyu','Escape','Shift+u',*'liyu','Enter','Ctrl+s'])
        assert rare_file.read_text()=='Uliyu'
        compose(['Ctrl+Space','Shift+u',*'liyu','Ctrl+s'])
        assert rare_file.read_text()=='Uliyu'
        assert '1. 翊 yi' in compose(['Shift+u',*'liyu','PageDown','PageUp'])
        print('Inline U component lookup, editing, cancellation, literal and return to pinyin PASS')
    assert any(t.endswith('. 你好') for t in compose([*sg,*'nihj','Tab']))
    strict=compose([*sg,*'nihj'])
    assert not any(t.endswith('. 你好') for t in strict),strict
    assert compose([*sg,*'nihj','Tab','Tab'])==strict
    compose([*sg,*'nihj','Tab','2','Ctrl+s'])
    assert rare_file.read_text()=='你好'
    compose([*'nihao','Shift','?','Ctrl+s'])
    assert rare_file.read_text()=='你好？'
    assert 'ni|hao' in compose([*'nihao','Left'])
    assert 'ni h|ao' in compose([*'nihao','Left','Right'])
    compose([*sg,*'nihj','Left','Right','Delete','k','1','Ctrl+s'])
    assert rare_file.read_text()=='你好'
    # Let a pending edit reach the display, then idle with the popup open.
    idle=run([*sg,'n','Wait 70','i','Wait 980','Escape','Ctrl+s'],*args)
    assert 'quality_passes=3 ' in idle.stderr, idle.stderr
    assert 'clean_passes=1 ' in idle.stderr, idle.stderr
    phrase=[*sg,*'vegep;jwgoigdeyigegrjm']
    shown=compose(phrase)
    picked=next(t[3:] for t in shown if t.startswith('1. '))
    assert picked.startswith('这个评价过程') and picked.endswith('关键')
    compose([*phrase,'1','Ctrl+s'])
    assert rare_file.read_text()==picked
    shown=compose([*phrase,'a','1','Space','Ctrl+s'])
    assert rare_file.read_text()==picked and 'a|' in shown, (rare_file.read_text(),shown)
    compose([*phrase,'a','1','Escape','Ctrl+s'])
    assert rare_file.read_text()==picked

    sentence = '写到这里天色已经暗下来，我把眼前这一页重新读了一遍，然后在最后一句的末尾加上几个字'
    original = f'墨水屏写作。\n{sentence}\n下一段正文。\n最后一行。'
    doc.write_text(original)
    before = root / 'before.svg'
    movement = ['Up', 'Up', 'End']
    run(movement, '--preview', str(before), '--position', '35', '--line-focus')
    run([*movement, 'h', 'e'], '--preview', str(preview), '--position', '35', '--line-focus')

    def labels(path):
        return {node.text: (node.get('x'), node.get('y')) for node in ET.parse(path).findall('s:text', ns)}

    ime_prefs = root / 'ime-settings'
    ime_preview = root / 'ime-preview.svg'
    ime_doc = root / '小鹤试写.md'
    ime_flags = ('--file', str(ime_doc), '--preferences', str(ime_prefs), '--preview', str(ime_preview))
    # Load the old Sogou setting before switching the running Rime session.
    ime_prefs.write_text('28 50 0 0 0 1 0\n')
    run(['q', ';', 'Escape', 'Ctrl+Shift+Space', *'uijp', 'Space', ';', 'Ctrl+s'], *ime_flags)
    assert ime_doc.read_text() == '世界；'
    assert any('小鹤双拼' in label for label in labels(ime_preview))
    run(['Ctrl+Space', *'en', 'Ctrl+s'], *ime_flags)
    run(['Ctrl+Space', *'uijp', 'Space', 'Ctrl+s'], *ime_flags)
    assert ime_doc.read_text() == '世界；en世界'
    run(['Ctrl+Shift+Space', *'nihk', 'Space', 'Ctrl+s'], *ime_flags)
    assert any('自然码双拼' in label for label in labels(ime_preview))
    run([*'vsgo','1','Ctrl+s'],*ime_flags)
    assert ime_doc.read_text().endswith('你好中国')
    run([*'uijp', 'Escape', 'Ctrl+Shift+Space', *'wqiy', '2', *'wqiy', 'Space',
         *'vbg', '1', '7', 'Ctrl+s'], *ime_flags)
    assert ime_doc.read_text() == '世界；en世界你好中国仰泳你好7'
    assert any('五笔86' in label for label in labels(ime_preview))
    run([*'gggg', '1', 'Ctrl+s'], *ime_flags)
    assert ime_doc.read_text().endswith('仰泳你好7王')
    run(['Ctrl+Shift+Space', *'ggte','2',*'etgn','Space','Ctrl+s'], *ime_flags)
    assert any('五笔98' in label for label in labels(ime_preview)),labels(ime_preview)
    assert ime_doc.read_text().endswith('王五笔毛'),ime_doc.read_text()
    run([*'wqvb','Space','Ctrl+s'],*ime_flags)
    assert ime_doc.read_text().endswith('五笔毛你好')
    run(['Ctrl+Shift+Space', *'konnichiha', 'Space', 'Ctrl+s'], *ime_flags)
    assert ime_doc.read_text().endswith('五笔毛你好こんにちは'),ime_doc.read_text()
    run(['Disconnect', *['TapTarget key-'+c for c in 'gakkou'], 'TapTarget candidate1'], *ime_flags)
    assert ime_doc.read_text().endswith('こんにちはガッコウ'),ime_doc.read_text()
    run(['Ctrl+Shift+Space', *'nihao', 'Space', 'Ctrl+s'], *ime_flags)
    assert ime_doc.read_text().endswith('ガッコウ你好')

    old, new = labels(before), labels(preview)
    assert '84%' in new and '0 分钟' in new
    assert len({new[key][1] for key in ('84%', '0 分钟', '试写')}) == 1
    count_label=next(label for label in new if label.endswith(' 字'))
    assert int(new[count_label][0])<int(new['0 分钟'][0])<int(new['84%'][0])
    assert {'菜单 Ctrl+P','文稿 Ctrl+O','输入法 Ctrl+空格'} <= new.keys()
    assert '保存 Ctrl+S' not in new
    assert any(label.endswith(' 字') for label in new)

    for line in ('下一段正文。', '最后一行。'):
        assert old[line] == new[line], (old, new)
    candidates = [(label, pos) for label, pos in new.items() if re.match(r'^[1-5]\. ', label)]
    assert len(candidates) == 5 and len({pos[1] for _, pos in candidates}) == 1, candidates
    assert int(candidates[0][1][0]) > (1448-900)//2+10, candidates
    draft = root / '.试写.md.native-recovery'
    assert doc.read_text() == original and 'he' in draft.read_text()
    draft.unlink()
    samePane = root / 'same-pane.svg'
    run([*movement, 'h', 'e', 'r'], '--preview', str(samePane), '--position', '35', '--line-focus')
    def panel_bounds(frame):
        return [(e.get('x'),e.get('y'),e.get('width'),e.get('height'))
                for e in ET.parse(frame).findall('s:rect',ns) if e.get('stroke')=='black']
    assert panel_bounds(preview)==panel_bounds(samePane)
    draft.unlink()
    moved_pane=root/'moved-pane.svg'
    run([*movement, 'Home','h','e'], '--preview', str(moved_pane), '--position','35','--line-focus')
    assert panel_bounds(preview)[0][0]!=panel_bounds(moved_pane)[0][0]

    draft.unlink()

    long_doc = ('输入速度和页面刷新需要在真机上验证。\n' * 180).rstrip()
    doc.write_text(long_doc)
    result = run(['Up', 'Up', 'Home', *'nihao', 'Space', 'Ctrl+s'])
    assert doc.read_text().count('你好') == 1
    assert doc.read_text().replace('你好', '') == long_doc
    pixels = int(re.search(r'requested_pixels=(\d+)', result.stderr)[1])
    assert pixels < 1448 * 1072 * 4, result.stderr

    draft.write_text('')
    refused = run([], check=False)
    assert refused.returncode == 1 and 'pending recovery' in refused.stderr
    run([], '--recover')
    assert doc.read_text() == '' and not draft.exists()

    doc.write_text('你好，KWriter 2026！')
    setting = root / 'count-mode.txt'
    stats = root / 'stats.svg'
    args = ('--count-setting', str(setting), '--preview', str(stats))
    run([], *args)
    assert '4 字' in labels(stats)
    run(['Ctrl+w'], *args)
    assert '13 字符' in labels(stats) and setting.read_text() == 'characters\n'
    run(['Ctrl+w'], *args)
    assert '15 含标点' in labels(stats) and setting.read_text() == 'with-punctuation\n'
    run(['Ctrl+Shift+f'], *args)
    assert set(labels(stats)) == {'你好，KWriter 2026！'}
    run(['Ctrl+w'], *args)
    assert '4 字' in labels(stats)


    library = root / 'library'
    library.mkdir()
    original = library / '01-原稿.md'
    original.write_text('原稿。')
    initial = library / 'native-test.md'
    preview_target = root / 'library.svg'
    args = ('--file', str(initial), '--library', str(library), '--preview', str(preview_target))
    cold = run([], *args)
    assert 'IME initialization' not in cold.stderr
    assert '01-原稿.md' in labels(preview_target) and not initial.exists()
    initial_library = labels(preview_target)
    x,y=map(int,initial_library['多选 B'])
    run([f'Tap {(x+4)/1448} {(y-5)/1072}'],*args)
    pick=labels(preview_target)
    x,y=map(int,pick['[ ] 01-原稿.md'])
    run(['b',f'Tap {(x+4)/1448} {(y-5)/1072}'],*args)
    assert '[x] 01-原稿.md' in labels(preview_target)
    run(['b','a','Escape'],*args)
    assert labels(preview_target)==initial_library
    sort_root=root/'sort'
    subdir=sort_root/'CH00'
    subdir.mkdir(parents=True)
    sort_flags=('--file',str(sort_root/'draft.md'),'--library',str(sort_root),'--preview',str(preview_target))
    for j,name in enumerate(['a.md','longer.md','z.md']):
        item=subdir/name
        item.write_text(name)
        os.utime(item,(1000+[0,2,1][j]*100,1000+[0,2,1][j]*100))
    run(['b'],*sort_flags)
    x,y=map(int,labels(preview_target)['进入 ›'])
    run(['b',f'Tap {(x+3)/1448} {(y-4)/1072}','a'],*sort_flags)
    checked=labels(preview_target)
    assert '[x] a.md' in checked and '‹ 上一级' in checked and any('已选 3 项' in v for v in checked)
    for clicks,first in enumerate(['a.md','longer.md','a.md','z.md']):
        run(['Enter',*['s']*clicks],*sort_flags)
        files=labels(preview_target)
        assert any('共 3 项' in title for title in files),files
        assert len({files[k][0] for k in ('a.md','longer.md','z.md','‹ 上一级')})==1
        assert min(('a.md','longer.md','z.md'),key=lambda k:int(files[k][1]))==first
    pref=('--preferences',str(root/'sortprefs'))
    run(['Enter','Down','s'],*sort_flags,*pref)
    assert any('3 / 3' in title for title in labels(preview_target))
    run(['Enter','Down','Enter'],*sort_flags,*pref)
    assert 'longer.md' in labels(preview_target)
    run(['Enter','Down'],*sort_flags)
    assert any('1 / 3' in title for title in labels(preview_target))

    for caption, title in (('管理 Tab', '文稿管理'), ('新建 Ctrl+N', '新建文稿'),
                           ('文件夹 Ctrl+Shift+N', '新建文件夹')):
        x,y = map(int,initial_library[caption])
        assert y>1000
        run([f'Tap {(x+4)/1448} {(y-5)/1072}'], *args)
        assert any(label.startswith(title) for label in labels(preview_target))
    run(['Tap 0.5 0.5'], *args)
    assert initial_library==labels(preview_target)
    folder=library/'统计目录'
    (folder/'子目录').mkdir(parents=True)
    (folder/'子目录'/'子稿.md').write_text('甲乙丙丁')
    (folder/'.隐藏.md').write_text('隐藏文稿')
    run([], *args)
    listing=labels(preview_target)
    assert {'统计目录  /','01-原稿.md','2','4'} <= listing.keys()
    (folder/'子目录'/'子稿.md').write_text('hello!!')
    run([], *args, '--count-setting',str(setting))
    assert '1' in labels(preview_target)
    setting.write_text('characters\n')
    run([], *args, '--count-setting',str(setting))
    assert '5' in labels(preview_target)
    setting.write_text('with-punctuation\n')
    run([], *args, '--count-setting',str(setting))
    assert {'7','3'} <= labels(preview_target).keys()
    setting.write_text('words\n')
    name_x,name_y=map(int,listing['01-原稿.md'])
    assert name_x>36
    run([f'Tap 0.95 {(name_y-5)/1072}'], *args)
    assert '原稿。' in labels(preview_target)
    (folder/'子目录'/'子稿.md').unlink()
    (folder/'子目录').rmdir()
    (folder/'.隐藏.md').unlink()
    folder.rmdir()
    run(['Enter', 'Ctrl+p'], *args)
    assert 'KWriter 菜单' in labels(preview_target)
    run(['Ctrl+n', *'draft', 'Enter', *'nihao', 'Space', 'Ctrl+o', 'Up', 'Enter', 'Ctrl+g', 'Down', 'Enter'], *args)
    assert (library / 'draft.md').read_text() == '你好'
    assert original.read_text() == '原稿。' and '原稿。' in labels(preview_target)
    assert ET.parse(preview_target).getroot().get('width') == '1448'
    run(['Enter', 'Ctrl+g', 'Enter'], *args)
    assert ET.parse(preview_target).getroot().get('width') == '1072'
    run(['Ctrl+n', *'draft', 'Enter'], *args)
    assert '文件名已存在' in labels(preview_target)
    assert (library / 'draft.md').read_text() == '你好'
    (library / '.01-原稿.md.native-recovery').write_text('恢复文字。')
    run(['Enter'], *args)
    assert '恢复未保存的草稿' in labels(preview_target) and original.read_text() == '原稿。'
    run(['Enter', 'Enter', 'Ctrl+s'], *args)
    assert original.read_text() == '恢复文字。'

    run(['Ctrl+n', 'Ctrl+Space', *'nihao', 'Space', 'Enter'], *args)
    assert (library / '你好.md').exists()

    styled = root / 'styled.svg'
    source = '> 一段引用\n**粗体段落**\n正文'
    doc.write_text(source)
    run([], '--preview', str(styled))
    style_elements={e.text:e.get('font-weight') for e in ET.parse(styled).findall('s:text',ns)}
    assert '一段引用' in style_elements and style_elements['粗体段落']=='bold',style_elements
    assert doc.read_text()==source
    title_x,title_y=map(int,labels(styled)['试写'])
    run([f'Tap {(title_x+4)/1448} {(title_y-5)/1072}'], '--preview', str(styled))
    assert 'KWriter 菜单' in labels(styled)
    run(['Ctrl+p'], '--font-px', '64', '--width', '1272', '--height', '1696', '--preview', str(styled))
    large_menu = labels(styled)
    assert any(label.endswith('Esc 返回') for label in large_menu)
    assert '保存文稿' in large_menu and all('Ctrl+S' not in label for label in large_menu)

    autosaved = root / '自动保存.md'
    autosave_backup = root / '.自动保存.md.native-backup'
    autosaved.write_text('原文')
    run(['Ctrl+Space', 'x', 'Wait 1800', 'y', 'Wait 1600', 'z'], '--file', str(autosaved))
    assert autosaved.read_text() == '原文xyz' and autosave_backup.read_text() == '原文'
    run(['Ctrl+Space', 'a', 'Wait 3200', 'b'], '--file', str(autosaved))
    assert autosaved.read_text() == '原文xyzab' and autosave_backup.read_text() == '原文xyza'

    checks = root / 'editor-checks.svg'
    flags = ('--preview', str(checks))
    doc.write_text('你好。再见。你好。')
    run(['Ctrl+f', *'nihao', 'Space', 'Enter'], *flags)
    root_svg = ET.parse(checks).getroot()
    assert any(node.get('fill')=='rgb(96,96,96)' for node in root_svg if node.tag.endswith('rect'))
    run(['Ctrl+h', *'nihao', 'Space', 'Enter', *'zaijian', 'Space', 'Enter', 'Ctrl+s'], *flags)
    assert doc.read_text() == '再见。再见。你好。'
    run(['Ctrl+a', 'Ctrl+c', 'End', 'Enter', 'Ctrl+v', 'Ctrl+s'], *flags)
    assert doc.read_text() == '再见。再见。你好。\n再见。再见。你好。'

    doc.write_text('你好。你好。')
    run(['Ctrl+h', *'nihao', 'Space', 'Enter', *'zaijian', 'Space', 'Ctrl+Enter'], *flags)
    assert doc.read_text() == '再见。再见。'
    doc.write_text('你好。你好。')
    run(['Ctrl+h', *'nihao', 'Space', 'Enter', *'zaijian', 'Space', 'Ctrl+Enter', 'Ctrl+z'], *flags)
    assert doc.read_text() == '你好。你好。'

    doc.write_text('## 保留标题\n**保留粗体**\n- [ ] 保留待办\n**选中**正文\n末行')
    run(['Shift+Left'], *flags)
    assert {'保留标题','保留粗体','保留待办','选中'} <= labels(checks).keys(), labels(checks)
    run(['Shift+Home','Shift+Up'], *flags)
    assert {'保留标题','保留粗体','保留待办','**选中**正文'} <= labels(checks).keys(), labels(checks)
    for closing in ('）', '】', ')'):
        doc.write_text('- 标记，'+closing)
        run(['Left'], *flags)
        caret=next(e for e in ET.parse(checks).findall('s:rect',ns)
                   if e.get('width')=='2' and e.get('height')=='31')
        comma=int(labels(checks)[doc.read_text()][0])+3*28
        assert comma+14 < int(caret.get('x')) < comma+28
        run(['Left','Ctrl+Space','a','Ctrl+s'], *flags)
        assert doc.read_text()=='- 标记，a'+closing

    markdown = ('# 写作日记\n## 小标题\n##标签\n- 条目\n\t- [ ] 待办\n\t- [x] 完成\n'
                '1. 编号\n> 引文\n**粗体**与*斜体*及~~删除~~、~~~旧句~~~。\n'
                '\t一级缩进\n\t\t二级缩进\n```md\n# 代码示例\n```')
    doc.write_text(markdown)
    run(['Ctrl+b', 'Escape', 'Ctrl+b'], *flags)
    read = labels(checks)
    assert {'阅读预览', '写作日记', '小标题', '##标签', '•', '条目', '待办', '完成', '1.', '编号', '引文', '# 代码示例'} <= read.keys(), read
    assert int(read['二级缩进'][0]) > int(read['一级缩进'][0]) > int(read['写作日记'][0])
    preview_tree = ET.parse(checks)
    nodes={node.text:node.attrib for node in preview_tree.findall('s:text',ns)}
    assert nodes['写作日记']['font-weight'] == nodes['小标题']['font-weight'] == nodes['粗体']['font-weight'] == 'bold'
    assert nodes['斜体']['font-style'] == 'italic'
    assert nodes['删除']['text-decoration'] == nodes['旧句']['text-decoration'] == 'line-through'
    assert len(preview_tree.findall('s:rect[@stroke="black"]',ns)) == 2
    assert '\t' not in checks.read_text()
    run(['Ctrl+Shift+o'], *flags)
    assert {'写作日记', '  小标题'} <= labels(checks).keys() and '##标签' not in labels(checks)
    assert doc.read_text() == markdown

    list_doc=root/'列表.md'
    list_flags=('--file',str(list_doc),*flags)
    for initial, continued in (('- 条目','- '), ('\t9. 条目','\t10. '),
                               ('2) 条目','3) '), ('+ [x] 条目','+ [ ] ')):
        list_doc.write_text(initial)
        run(['Enter','Ctrl+s'], *list_flags)
        assert list_doc.read_text() == initial+'\n'+continued
        run(['Enter','Ctrl+s'], *list_flags)
        assert list_doc.read_text() == initial+'\n\n'
    for initial, key in (('```md\n- 示例','Enter'), ('- 条目','Shift+Enter')):
        list_doc.write_text(initial)
        run([key,'Ctrl+s'], *list_flags)
        assert list_doc.read_text() == initial+'\n'
    compact_tasks='- [  ] 待办\n- [] 兼容待办\n- [X] 完成\n正文'
    list_doc.write_text(compact_tasks)
    for events in ([], ['Ctrl+b']):
        run(events, *list_flags)
        assert len(ET.parse(checks).findall('s:rect[@stroke="black"]',ns))==3
        assert '兼容待办' in labels(checks)
    run(['Up'], *list_flags)
    assert '- [X] 完成' in labels(checks)
    assert list_doc.read_text()==compact_tasks
    run([], *list_flags)
    task_x,task_y=map(int,labels(checks)['兼容待办'])
    assert 32<task_x<=64
    tap_task=f'Tap {38/1448} {(task_y-17)/1072}'
    run([tap_task,'Ctrl+s'], *list_flags)
    assert list_doc.read_text()==compact_tasks.replace('- []', '- [x]')
    run([tap_task,'Ctrl+s'], *list_flags)
    assert list_doc.read_text()==compact_tasks.replace('- []','- [ ]')
    run([tap_task,'Ctrl+z','Ctrl+s'], *list_flags)
    assert list_doc.read_text()==compact_tasks.replace('- []','- [ ]')

    doc.write_text('# 第一章\n正文\n```md\n# 不进大纲\n```\n## 第二节\n结束')
    run(['Ctrl+Shift+o'], *flags)
    assert '文稿大纲' in labels(checks)
    assert '第一章' in labels(checks) and all('不进大纲' not in label for label in labels(checks))
    run(['Ctrl+Shift+o', 'Down', 'Enter', 'Ctrl+Space', *'Note', 'Ctrl+s'], *flags)
    assert 'Note## 第二节' in doc.read_text()
    run(['Ctrl+Shift+s', *'copy', 'Enter'], *flags)
    copy = root / 'copy.md'
    assert copy.read_text() == doc.read_text()
    run(['Ctrl+Shift+s', *'copy', 'Enter'], *flags)
    assert '文件名已存在' in labels(checks) and copy.read_text() == doc.read_text()

    doc.write_text('开头\n续行\n\n第二段')
    run(['Alt+Up', 'Ctrl+s'])
    assert doc.read_text() == '第二段\n\n开头\n续行'
    run(['Ctrl+Shift+c', *'material', 'Enter'])
    assert (root / '素材' / 'material.md').read_text() == '开头\n续行'
    run(['Enter', 'Enter', 'Ctrl+Shift+m', 'Enter', 'Ctrl+s'])
    assert doc.read_text() == '第二段\n\n开头\n续行\n\n开头\n续行'

    prefs = root / 'editor-settings.txt'
    run(['Ctrl+=', 'Ctrl+t', 'Ctrl+]'], '--preferences', str(prefs), *flags)
    assert prefs.read_text().startswith('30 55 1 ')
    run([], '--preferences', str(prefs), *flags)
    typography=ET.parse(checks).findall('s:text',ns)
    assert next(e for e in typography if e.text=='试写').get('font-size')=='28'
    assert next(e for e in typography if e.text=='第二段').get('font-size')=='30'
    menu_sizes=[]
    for size in ('20','64'):
        run(['Ctrl+p'], *flags, '--font-px',size)
        menu_sizes.append({e.text:(e.get('font-size'),e.get('x'),e.get('y'))
                           for e in ET.parse(checks).findall('s:text',ns) if e.text in
                           {'KWriter 菜单','保存文稿','写作统计','使用帮助    Ctrl+/','试写'}})
    assert menu_sizes[0]==menu_sizes[1]
    ui_prefs=root/'interface-settings'
    ui_flags=('--preferences',str(ui_prefs),*flags)
    run([], *ui_flags)
    x,y=map(int,labels(checks)['字号 小'])
    tap_size=f'Tap {(x+8)/1448} {(y-5)/1072}'
    for size,label in ((34,'中'),(40,'大'),(28,'小')):
        switched=run([tap_size], *ui_flags)
        assert 'clean_passes=1 ' in switched.stderr, switched.stderr
        assert '字号 '+label in labels(checks)
        run([], *ui_flags)
        labels_now=ET.parse(checks).findall('s:text',ns)
        assert next(e for e in labels_now if e.text=='试写').get('font-size')==str(size)
        assert next(e for e in labels_now if e.text=='第二段').get('font-size')=='28'
    run(['Ctrl+o'], *ui_flags)
    x,y=map(int,labels(checks)['字号 小'])
    run(['Ctrl+o',f'Tap {(x+8)/1448} {(y-5)/1072}'], *ui_flags)
    assert {'字号 中','写作总览'} <= labels(checks).keys()
    run(['Ctrl+Shift+u'], *ui_flags)
    assert '字号 大' in labels(checks)
    run(['Ctrl+Shift+u'], *ui_flags)
    assert '字号 小' in labels(checks)
    portrait=('--width','1072','--height','1448')
    run([], *ui_flags, *portrait)
    x,y=map(int,labels(checks)['字号 小'])
    tap_portrait=f'Tap {(x+8)/1072} {(y-5)/1448}'
    switched=run([tap_portrait]*2, *ui_flags, *portrait)
    assert 'clean_passes=1 ' in switched.stderr, switched.stderr
    portrait_header=labels(checks)
    assert {'字号 大','试写','84%'} <= portrait_header.keys()
    assert int(portrait_header['字号 大'][0])<int(portrait_header['试写'][0])<int(portrait_header['84%'][0])
    run([tap_portrait], *ui_flags, *portrait)
    assert '字号 小' in labels(checks)
    run(['Ctrl+p',*['Down']*6,'Enter'], *ui_flags)
    assert any(label.startswith('显示与输入') for label in labels(checks))
    assert '界面字号' not in labels(checks)
    result=run(['Ctrl+=']*4+['Wait 1050'], *flags)
    assert 'clean_passes=1 ' in result.stderr, result.stderr
    assert next(e for e in ET.parse(checks).findall('s:text',ns) if e.text=='第二段').get('font-size')=='36'
    assert 'quality_passes=1 ' in result.stderr, result.stderr
    sample=doc.read_text()
    doc.write_text(''.join(f'试写第{i:02}段。\n' for i in range(80)))
    burst=run(["Swipe 0.5 0.25 0.5 0.75"]*6,*flags)
    assert 'clean_passes=1 ' in burst.stderr and int(re.search(r'quality_passes=(\d+)',burst.stderr)[1])<6, burst.stderr
    for mode in ((),('--typewriter',)):
        scrolled=run(['Swipe 0.5 0.25 0.5 0.75'],*mode,*flags)
        assert 'clean_passes=1 ' in scrolled.stderr, scrolled.stderr
        older=labels(checks)
        run(['Swipe 0.5 0.25 0.5 0.75','Swipe 0.5 0.75 0.5 0.25'],*mode,*flags)
        newer=labels(checks)
        assert min(k for k in older if k.startswith('试写第'))<min(k for k in newer if k.startswith('试写第'))
        run(['Swipe 0.5 0.25 0.5 0.75','Ctrl+Space','x'],*mode,*flags)
        assert doc.read_text().endswith('\nx')
        doc.write_text(doc.read_text()[:-1])
    doc.write_text(sample)
    run([*'he'], *flags, '--font-px','44')
    resized_candidates=[e for e in ET.parse(checks).findall('s:text',ns) if re.match(r'^[1-5]\. ',e.text or '')]
    assert resized_candidates and all(e.get('font-size')=='44' for e in resized_candidates)
    draft.unlink()

    run([*'he'], *flags)
    scene=ET.parse(checks)
    candidates=[element for element in scene.findall('s:text',ns) if re.match(r'^[1-5]\. ',element.text or '')]
    assert candidates and all(element.get('fill')=='rgb(0,0,0)' for element in candidates)
    assert any(rect.get('fill')=='rgb(96,96,96)' and rect.get('height')=='2' for rect in scene.findall('s:rect',ns))

    draft.unlink()
    paragraphs='一段正文。\n第二段正文。\n# 独立标题\nEnglish paragraph.'
    doc.write_text(paragraphs)
    run([], *flags)
    comfortable=labels(checks)
    assert comfortable['一段正文。'][0]==comfortable['English paragraph.'][0]
    assert int(comfortable['第二段正文。'][1])-int(comfortable['一段正文。'][1])==46
    run(['Ctrl+p', *(['Down']*6), 'Enter', *(['Down']*8), 'Enter', 'Down', 'Enter'], '--preferences', str(prefs), *flags)
    assert prefs.read_text().split()[-1]=='1'
    compact=labels(checks)
    assert compact['一段正文。'][0]==compact['English paragraph.'][0]
    assert doc.read_text()==paragraphs
    supplied=root/'font.ttf'
    supplied.touch()  # The headless build simulates successful font loading.
    run(['Ctrl+p', *(['Down']*6), 'Enter', *(['Down']*9), 'Enter', 'Enter'], '--root', str(root),'--preferences',str(prefs),*flags)
    assert Path(str(prefs)+'.font').read_text().strip()==str(supplied)
    backup=root/'fallback.ttf'
    backup.touch()
    font_menu=['Ctrl+p', *(['Down']*6), 'Enter', *(['Down']*9), 'Enter']
    run([*font_menu,'Tab','Up','Enter'],'--root',str(root),'--preferences',str(prefs),*flags)
    assert Path(str(prefs)+'.font').read_text().splitlines()==[str(supplied),str(backup)]


    run(['Ctrl+p', *(['Down']*6), 'Enter', *(['Down']*3), 'Enter', '3', '7', 'Enter'], '--preferences', str(prefs), *flags)
    assert prefs.read_text().split()[1]=='37'
    run(['Ctrl+p', *(['Down']*4), 'Enter'], *flags)
    assert '写作总览' in labels(checks) and {'本周','本月','写作统计'} <= labels(checks).keys() and any(label.endswith('年热力图') for label in labels(checks))
    run(['Ctrl+g', 'Up', 'Enter'], *flags)
    assert ET.parse(checks).getroot().get('width') == '1448'
    run(['Ctrl+p', 'Up'], *flags)
    assert any(e.text == '保存并退出    Ctrl+Q' and e.get('fill')=='rgb(255,255,255)'
               for e in ET.parse(checks).findall('s:text', ns))

    run(['Ctrl+Shift+n', *'folder', 'Enter', 'Ctrl+n', *'nested', 'Enter', *'nihao', 'Space', 'Ctrl+s',
         'Ctrl+o', 'Up', 'Enter'], '--file', str(initial), '--library', str(library), *flags)
    assert (library / 'folder' / 'nested.md').read_text()=='你好'
    assert 'folder  /' in labels(checks)
    run(['Ctrl+j'], '--file', str(initial), '--library', str(library), *flags)
    assert not any('份文稿' in label for label in labels(checks))

    doc.write_text('第一行。\n\n结尾。')
    run(['Up','Home','Ctrl+Space','2','0','2','7'], *flags)
    mixed=labels(checks)
    doc.write_text('第一行。\n\n结尾。')
    run([], *flags)
    assert labels(checks)['结尾。']==mixed['结尾。']
    assert mixed['2027'][0]==mixed['第一行。'][0]
    doc.write_text('第一行。\n')
    run([], '--line-focus', *flags)
    empty_caret = next(e for e in ET.parse(checks).findall('s:rect',ns) if e.get('width')=='2' and e.get('height')=='31')
    assert empty_caret.get('x')==labels(checks)['第一行。'][0]
    assert next(e for e in ET.parse(checks).findall('s:text',ns) if e.text=='第一行。').get('fill')=='rgb(153,153,153)'
    run(['"', *'nihao', 'Space', '"', '^', '`', 'Ctrl+.', 'Ctrl+s'])
    assert doc.read_text()=='第一行。\n“你好”……··'

    doc.write_text('')
    long_code = 'hengpingxianshiwanquanshiyichangde'
    run([*long_code], '--width', '480', *flags)
    first_page=labels(checks)
    first_choices=[(label,pos) for label,pos in first_page.items() if re.match(r'^[1-5]\. ',label)]
    assert len(first_choices)==1 and '›' in first_page and not any(label.startswith('PY ') for label in first_page)
    draft.unlink()
    run([*long_code, 'PageDown'], '--width', '480', *flags)
    second_page=labels(checks)
    assert '‹' in second_page and set(pos[1] for label,pos in second_page.items() if re.match(r'^[1-5]\. ',label))
    assert not any(label in second_page for label,_ in first_choices)
    picked=next(label[3:] for label in second_page if label.startswith('1. '))
    draft.unlink()
    run([*long_code, 'PageDown', '1', ',', 'Ctrl+s'], '--width', '480', *flags)
    assert doc.read_text().startswith(picked) and doc.read_text().endswith('，'), (picked,doc.read_text())

    managed=root/'managed'
    managed.mkdir()
    sub=managed/'小说'
    sub.mkdir()
    source=managed/'样稿.md'
    source.write_text('原文')
    recovery=managed/'.样稿.md.native-recovery'
    recovery.write_text('恢复稿')
    (managed/'.样稿.md.native-backup').write_text('备份')
    run(['Down','m','Enter','Space'], '--file',str(managed/'startup.md'),'--library',str(managed),*flags)
    moved=sub/source.name
    assert moved.read_text()=='原文' and not source.exists()
    assert (sub/recovery.name).read_text()=='恢复稿'
    assert (sub/'.样稿.md.native-backup').read_text()=='备份'
    source.write_text('同名')
    run(['Enter','Down','m','Enter','Space'], '--file',str(managed/'startup.md'),'--library',str(managed),*flags)
    assert source.read_text()=='同名' and moved.read_text()=='原文'
    assert '目标已有同名文稿或恢复文件' in labels(checks)
    run(['Down','Delete','Escape'], '--file',str(source),'--library',str(managed),*flags)
    assert source.exists()
    backup=managed/'.样稿.md.native-backup'
    backup.write_text('删除前的备份')
    recovery.write_text('同名')
    run(['Delete','Enter','Escape'], '--file',str(source),'--library',str(managed),*flags)
    trashed=next((managed/'.trash').glob('*/样稿.md'))
    assert trashed.read_text()=='同名' and not source.exists()
    assert trashed.with_name(backup.name).read_text()=='删除前的备份' and not backup.exists()
    assert trashed.with_name(recovery.name).read_text()=='同名' and not recovery.exists()

    from datetime import date, timedelta
    import csv
    power_dir=root/'power'
    power_dir.mkdir()
    diagnostic=('--preferences',str(power_dir/'options'),'--preview',str(stats))
    doc.write_text('')
    run(['Charge 925000','Charge 848000','Ctrl+j'],*diagnostic)
    assert any('净减约 77 mAh' in x and '84%' not in x for x in labels(stats))
    run(['Charge 925000','Full 2000000','Charge 848000','Ctrl+j'],*diagnostic)
    assert any('净减约 77 mAh · 3.9%' in x for x in labels(stats))
    for full, expected in [([], '−77mAh'), (['Full 2000000'],'−3.9%'), (['Full -2000000'],'≈−3.9%')]:
        run(['Charge 925000',*full,'Charge 848000','Ctrl+s'],*diagnostic)
        assert expected in labels(stats) and '84%' not in labels(stats),labels(stats)
    run(['Charge 848000','Full 2000000','Charge 925000','Ctrl+s'],*diagnostic)
    assert '+3.9%' in labels(stats)
    run(['Charge 925000','Charge -1','Ctrl+j'],*diagnostic)
    assert not any('mAh' in key for key in labels(stats))
    cycle=run(['Ctrl+j','Enter'],*diagnostic)
    assert int(re.search(r'render_updates=(\d+)',cycle.stderr)[1])<32,cycle.stderr
    run(['Ctrl+j'],*diagnostic)
    assert '耗电诊断 D' in labels(stats) and not list(power_dir.glob('*.csv'))
    run(['Ctrl+j','d','Enter',*'nihao','Space','Ctrl+s','Battery 82','Ctrl+j','d'],*diagnostic)
    with next(power_dir.glob('*.csv')).open() as log:
        rows=list(csv.DictReader(log))
    assert [r['event'] for r in rows]==['start','stop']
    assert all(None not in r and int(r['probe_us'])>=0 for r in rows)
    assert all(rows[0][key]=='' for key in ('cpu0_avg_khz','cpu0_idle_state_us_entries','wifi_events','bt_wakeup_count','bt_irqs'))
    assert [r['battery_pct'] for r in rows]==['84','82']
    assert rows[-1]['touch_to_request_p95_us']=='' and rows[-1]['touch_keys']=='0'
    assert int(rows[-1]['saves'])==1 and int(rows[-1]['keys'])>=6
    assert int(rows[-1]['candidate_pixels'])>0 and int(rows[-1]['ime_us'])>0
    sample=rows[-1]
    assert sample['wait_samples']=='0' and sample['wait_p95_us']==''
    assert sample['queue_samples']=='0' and sample['queue_p95_us']==''
    assert all(int(sample[k])>=0 for k in ('panel_settles','idle_pixels','wave_fallbacks','du_accepted','gl16_driver_us'))
    assert sample['refresh_policy']=='1' and sample['fixed_row']=='0'
    assert int(sample['key_max_us'])>=int(sample['key_p95_us'])>=int(sample['key_p50_us'])
    for suffix,total in [('count','refreshes'),('pixels','pixels')]:
        assert sum(int(sample[w+'_'+suffix]) for w in ('auto','du','gc16','flash','gl16'))==int(sample[total])
    assert '你好' not in str(rows) and 'nihao' not in str(rows)
    run(['Ctrl+j','d'],*diagnostic)
    assert len(list(power_dir.glob('*.csv')))==2
    touch_log=root/'touch-power'
    touch_log.mkdir()
    run(['Ctrl+j','d','Enter','Disconnect',*['TapTarget key-'+ch for ch in 'nihao'],
         'TapTarget candidate0'],'--preferences',str(touch_log/'options'),'--file',str(root/'log.md'))
    with next(touch_log.glob('*.csv')).open() as log:
        sample=list(csv.DictReader(log))[-1]
    assert sample['touch_keys']=='5' and sample['candidate_taps']=='1' and sample['input_source']=='1'
    assert sample['touch_to_request_samples']=='0' and sample['touch_to_request_p95_us']==''
    assert int(sample['keyboard_pixels'])>0
    modes=root/'count-history' 
    doc.write_text('')
    mode_args=('--count-setting',str(setting),'--preferences',str(modes),'--preview',str(stats))
    Path(str(modes)+'.writing').write_text('KWriterWriting2 0\n2020-01-01 20 9\n')
    run(['Ctrl+Space', *'hello!', 'Ctrl+s','Battery 81','Ctrl+j'],*mode_args)
    assert '累计 10 字' in labels(stats) and any('84% → 81%' in x for x in labels(stats))
    for expected in ('累计 5 字符','累计 6 含标点','累计 10 字'):
        run(['Ctrl+w','Ctrl+j'],*mode_args)
        assert expected in labels(stats),labels(stats)
    writing = root / 'writing-settings'
    history_file = Path(str(writing)+'.writing')
    today = date.today().isoformat()
    yesterday = (date.today()-timedelta(days=1)).isoformat()
    history_file.write_text(f'{yesterday} 121 3901\n')
    doc.write_text('')
    run([*'nihao', 'Space', 'Wait 1200', *'shijie', 'Space', 'Ctrl+s', 'Ctrl+s'], '--preferences', str(writing), *flags)
    history = history_file.read_text().splitlines()
    assert history[0]=='KWriterWriting3 3780'
    assert f'{yesterday} 121 0 0 0' in history and f'{today} 1 4 4 4' in history
    run(['Ctrl+j'], '--preferences', str(writing), *flags)
    week=labels(checks)
    power=next(k for k in week if k.startswith('本次 '))
    assert int(week['本周'][1])==int(week['本月'][1])>int(week[power][1])
    assert int(week['本周'][0])<100 and int(week['本月'][0])>1300
    monday=date.today()-timedelta(days=date.today().weekday())
    dates=[str((monday+timedelta(days=i)).day) for i in range(7)]
    assert [int(week[d][0]) for d in dates]==sorted(int(week[d][0]) for d in dates)
    tap_month='Tap %f %f'%((int(week['本月'][0])+4)/1448,(int(week['本月'][1])-5)/1072)
    run(['Ctrl+j',tap_month], '--preferences', str(writing), *flags)
    assert f'{date.today().year} 年 {date.today().month} 月' in labels(checks)
    run(['Ctrl+j'], '--preferences', str(writing), *flags)
    assert '累计 4 字' in labels(checks) and '1 小时 5 分钟' in labels(checks)
    assert '4 字' not in labels(checks)
    run(['Ctrl+j', 'Right'], '--preferences', str(writing), *flags)
    assert {'累计 4 字', '1 小时 5 分钟'} <= labels(checks).keys()
    assert {'字数', '时长'}.isdisjoint(labels(checks))
    assert history_file.read_text().splitlines()==history

    run(['Ctrl+j','g','1','0','0','Enter'], '--preferences',str(writing), *flags)
    assert any('还差 96 字' in key for key in labels(checks))
    run(['Ctrl+j'], '--preferences',str(writing), *flags)
    assert any('连续 1 天' in key for key in labels(checks))
    run(['Ctrl+j','g','0','Enter'], '--preferences',str(writing), *flags)
    assert not any('还差' in key for key in labels(checks))
    run(['Ctrl+/'], *flags)
    assert any('使用帮助' in label for label in labels(checks))
    run(['Ctrl+p','Up','Up','Enter'], *flags)
    assert any('使用帮助' in label for label in labels(checks))
    last_month=date.today().replace(day=1)-timedelta(days=1)
    month_label=lambda day:f'{day.year} 年 {day.month} 月'
    run(['Ctrl+j','m','Left'], '--preferences', str(writing), *flags)
    monthly = labels(checks)
    assert month_label(last_month) in monthly and '<' in monthly and '>' in monthly
    assert str(last_month.day) in monthly
    arrow_x, arrow_y = map(int, monthly['>'])
    tap_next = f'Tap {(arrow_x+4)/1448} {(arrow_y-5)/1072}'
    run(['Ctrl+j','m','Left',tap_next,'['], '--preferences', str(writing), *flags)
    assert month_label(date.today()) in labels(checks) and '>' not in labels(checks)
    assert str(date.today().year-1)+' 年热力图' in labels(checks) and '下年' in labels(checks)
    # KPW5, the two 6-inch Basic models, and the existing KPW6.
    panels=((1236,1648),(1072,1448),(1272,1696),(1264,1680),(1860,2480),(1980,2640))
    for panel in panels:
        screen_width,screen_height=panel
        geometry=('--width',str(screen_width),'--height',str(screen_height))
        run(['Ctrl+g','Down','Enter','Ctrl+g','Enter'], *geometry, *flags)
        screen=ET.parse(checks).getroot()
        assert (int(screen.get('width')),int(screen.get('height')))==panel
    for screen_width,screen_height in (*panels, *((h,w) for w,h in panels)):
        run(['Ctrl+j','m','['], '--preferences', str(writing), '--width',str(screen_width),
            '--height',str(screen_height), *flags)
        rects=ET.parse(checks).findall('s:rect',ns)
        baseline=next(e for e in rects if e.get('fill')=='rgb(153,153,153)' and e.get('height')=='1')
        cells=[e for e in rects if e.get('fill')=='rgb(238,238,238)'][:-1]  # legend chip is last
        assert int(baseline.get('x'))==min(int(e.get('x')) for e in cells)==32
        assert max(int(e.get('x'))+int(e.get('width')) for e in cells)==screen_width-32
        assert int(baseline.get('width'))==screen_width-64
        assert int(baseline.get('y'))<min(int(e.get('y')) for e in cells)
    doc.write_text('')
    run(['Ctrl+j'], '--preferences', str(writing), '--width','1272','--height','1696', *flags)
    assert any(label.endswith('年热力图') for label in labels(checks))
    doc.write_text('')
    run(['Ctrl+Space', *'Native', 'Ctrl+s'], '--rime-shared', str(root / 'missing-rime'))
    assert doc.read_text()=='Native'

    # KT3 / KT4 startup defaults, using a clean profile per orientation.
    for width, height in ((600, 800), (800, 600)):
        small = root / f'basic-{width}.md'
        image = small.with_suffix('.svg')
        original = '第一段文字。\n' * 1200
        small.write_text(original)
        def basic(events, *extra):
            subprocess.run([str(host), '--headless', '--width', str(width), '--height', str(height),
                            '--file', str(small), '--preview', str(image), '--replay', '-',
                            '--rime-shared', str(shared), '--rime-user', str(root / f'user-{width}'), *extra],
                           input='\n'.join(events)+'\n', capture_output=True, text=True, check=True)
            return {e.text:e.get('font-size') for e in ET.parse(image).findall('s:text',ns)}
        page = basic(['Ctrl+j'])
        assert page['写作统计']=='20' and any(t and t.endswith('年热力图') for t in page)
        assert '保存并退出    Ctrl+Q' in basic(['Ctrl+p'])
        assert basic(['Home'], '--font-px', '36')['第一段文字。']=='36'
        pane = basic(['Up','Up','Home','Ctrl+Shift+Space',*'nihk'])
        assert pane['1. 你好']=='28' and any(t and t.startswith('5. ') for t in pane)
        assert {'菜单','输入法','文稿'} <= pane.keys()
        # The uncommitted preview leaves a recovery draft. Test saving on a fresh copy.
        small = root / f'save-{width}.md'
        small.write_text(original)
        basic(['Up','Up','Home','Ctrl+Shift+Space',*'nihk','1','Ctrl+s'])
        saved = small.read_text()
        assert saved.count('你好')==1 and saved.replace('你好','')==original
    print('Basic 2016/2019 portrait and landscape editor, Rime, menu and statistics PASS')

print('Real Rime: mixed input, Sogou semicolon, Flypy and offline Wubi 86/98 switching, Wubi numeric selection and restored preferences, caret-following five-choice pane, stable body positions, long-document insert, empty draft recovery; statistics month arrows, information bar, focus visibility and persisted count modes; library create/open, menu, rotation, no overwrite and recovery; search, replace, selection, clipboard, outline, preferences, paragraph movement, material cards, Chinese names, styled typography, font chooser and read-only preview')
print(result.stderr.strip())

with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp)
    keys=root/'keys'
    doc=root/'display.md'
    preview=root/'display.svg'
    pref=root/'settings'
    base=[str(host),'--headless','--font-px','28','--width','1072','--height','1448',
          '--file',str(doc),'--preferences',str(pref),'--preview',str(preview),
          '--replay',str(keys),'--rime-shared',str(shared),'--rime-user',str(root/'user')]
    settings=['Ctrl+p']+['Down']*6+['Enter']
    run(settings+['Up','Enter'])
    config=root/'settings.display'
    assert config.read_text().strip()=='1 1 330'
    config.write_text('2 1\n')  # legacy battery profile loads as adaptive
    for policy in (2,0,1):
        run(settings+['Up','Up','Enter'])
        assert config.read_text().strip()==f'{policy} 1 330'
    def panel(events):
        base[base.index("--file")+1]=str(root/f"panel-{len(events)}-{config.read_text().strip()}.md")
        run(events+['n','Wait 60','i','Wait 90'])
        base[base.index("--file")+1]=str(doc)
        pane=next(el for el in ET.parse(preview).findall('s:rect',ns) if el.get('data-id')=='panel')
        rule=ET.parse(preview).find("s:rect[@data-id='dock-rule']",ns)
        if config.read_text().split()[1]=='1':
            assert not pane.get('stroke') and rule.get('y')==pane.get('y')
        else:
            assert pane.get('stroke') and rule is None
        return int(pane.get('x')),int(pane.get('y'))
    assert panel([])==panel(['Enter']*4+['Shift+Space']*35)
    # The dock must stay outside the paragraph, even near the bottom at a large font.
    for width,height,px in [(1072,1448,28),(600,800,28),(800,600,64),(1448,1072,42)]:
        testdoc=root/f'insert-{width}.md'
        testdoc.write_text('甲乙丙丁'*70)
        flags=['--file',str(testdoc),'--width',str(width),'--height',str(height),'--font-px',str(px)]
        def body_and_pane(events):
            run([*['Up']*3,*events],*flags)
            svg=ET.parse(preview)
            body=[int(e.get('y')) for e in svg.findall('s:text',ns) if e.text and e.text[0] in '甲乙丙丁']
            return body,next((e for e in svg.findall('s:rect',ns) if e.get('data-id')=='panel'),None)
        before,_=body_and_pane([])
        after,pane=body_and_pane(['n','i'])
        assert before==after and len(before)>=2,(width,before,after)
        assert all(b-a==(px*14+9)//10 for a,b in zip(before,before[1:])),before
        assert int(pane.get('x'))==10 and max(after)<int(pane.get('y'))
        assert height-110<=int(pane.get('y'))+int(pane.get('height'))<height
    run(settings+['Up','Enter'])
    assert config.read_text().strip()=='1 0 330'
    assert panel([])!=panel(['Enter']*4)
    print('Refresh policy persistence and fixed/following candidate coordinates PASS')
