"""Exercise real Rime and the production scene on the desktop."""
import os
import re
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
    run([*'uijp', 'Escape', 'Ctrl+Shift+Space', *'wqiy', '2', *'wqiy', 'Space',
         *'vbg', '1', '7', 'Ctrl+s'], *ime_flags)
    assert ime_doc.read_text() == '世界；en世界仰泳你好7'
    assert any('五笔86' in label for label in labels(ime_preview))
    run([*'gggg', '1', 'Ctrl+s'], *ime_flags)
    assert ime_doc.read_text().endswith('仰泳你好7王')
    run(['Ctrl+Shift+Space', *'nihao', 'Space', 'Ctrl+s'], *ime_flags)
    assert ime_doc.read_text().endswith('仰泳你好7王你好')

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

    markdown = ('#写作日记\n## 小标题\n- 条目\n\t- [ ] 待办\n\t- [x] 完成\n'
                '1. 编号\n> 引文\n**粗体**与*斜体*及~~删除~~、~~~旧句~~~。\n'
                '\t一级缩进\n\t\t二级缩进\n```md\n# 代码示例\n```')
    doc.write_text(markdown)
    run(['Ctrl+b', 'Escape', 'Ctrl+b'], *flags)
    read = labels(checks)
    assert {'阅读预览', '写作日记', '小标题', '•', '条目', '待办', '完成', '1.', '编号', '引文', '# 代码示例'} <= read.keys(), read
    assert int(read['二级缩进'][0]) > int(read['一级缩进'][0]) > int(read['写作日记'][0])
    preview_tree = ET.parse(checks)
    nodes={node.text:node.attrib for node in preview_tree.findall('s:text',ns)}
    assert nodes['写作日记']['font-weight'] == nodes['小标题']['font-weight'] == nodes['粗体']['font-weight'] == 'bold'
    assert nodes['斜体']['font-style'] == 'italic'
    assert nodes['删除']['text-decoration'] == nodes['旧句']['text-decoration'] == 'line-through'
    assert len(preview_tree.findall('s:rect[@stroke="black"]',ns)) == 2
    assert '\t' not in checks.read_text()
    run(['Ctrl+Shift+o'], *flags)
    assert {'写作日记', '  小标题'} <= labels(checks).keys()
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

    run(['Ctrl+p', *(['Down']*6), 'Enter', *(['Down']*3), 'Enter', '3', '7', 'Enter'], '--preferences', str(prefs), *flags)
    assert prefs.read_text().split()[1]=='37'
    run(['Ctrl+p', *(['Down']*4), 'Enter'], *flags)
    assert '写作总览' in labels(checks) and '近 7 天' in labels(checks) and any(label.endswith('年热力图') for label in labels(checks))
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
    writing = root / 'writing-settings'
    history_file = Path(str(writing)+'.writing')
    today = date.today().isoformat()
    yesterday = (date.today()-timedelta(days=1)).isoformat()
    history_file.write_text(f'{yesterday} 121 3901\n')
    doc.write_text('')
    run([*'nihao', 'Space', 'Wait 1200', *'shijie', 'Space', 'Ctrl+s', 'Ctrl+s'], '--preferences', str(writing), *flags)
    history = history_file.read_text().splitlines()
    assert history[0]=='KWriterWriting2 3780'
    assert f'{yesterday} 121 0' in history and f'{today} 1 4' in history
    run(['Ctrl+j'], '--preferences', str(writing), *flags)
    assert '累计 4 字' in labels(checks) and '1 小时 5 分钟' in labels(checks)
    assert '4 字' in labels(checks)
    run(['Ctrl+j', 'Right'], '--preferences', str(writing), *flags)
    assert {'累计 4 字', '1 小时 5 分钟', '4 字'} <= labels(checks).keys()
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
    for panel in ((1236,1648),(1072,1448),(1272,1696)):
        screen_width,screen_height=panel
        geometry=('--width',str(screen_width),'--height',str(screen_height))
        run(['Ctrl+g','Down','Enter','Ctrl+g','Enter'], *geometry, *flags)
        screen=ET.parse(checks).getroot()
        assert (int(screen.get('width')),int(screen.get('height')))==panel
    for screen_width,screen_height in ((1236,1648),(1648,1236),(1072,1448),(1448,1072),(1272,1696),(1696,1272)):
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

print('Real Rime: mixed input, Sogou semicolon, Flypy and offline Wubi 86 switching, Wubi numeric selection and restored preferences, caret-following five-choice pane, stable body positions, long-document insert, empty draft recovery; statistics month arrows, information bar, focus visibility and persisted count modes; library create/open, menu, rotation, no overwrite and recovery; search, replace, selection, clipboard, outline, preferences, paragraph movement, material cards, Chinese names, styled typography, font chooser and read-only preview')
print(result.stderr.strip())
