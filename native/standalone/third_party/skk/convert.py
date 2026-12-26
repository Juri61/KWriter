"""Convert SKK-JISYO.L into a sorted, plain UTF-8 kana-to-kanji table."""
import hashlib
from pathlib import Path
import re
import sys

src = Path(sys.argv[1]).read_bytes()
text = src.decode('euc_jp')
dest = Path(__file__).parent
table = {}
for line in text.splitlines():
    key, _, entries = line.partition(' /')
    if not re.fullmatch('[ぁ-ゖー]+[a-z]?', key):
        continue
    for item in entries.split('/'):
        word = item.partition(';')[0]
        if re.fullmatch('[ぁ-ゖァ-ヺー一-鿿々〇ヶ]+', word) and re.search('[一-鿿]', word):
            table.setdefault(key, {})[word] = None
with (dest / 'kanji.tsv').open('w', encoding='utf-8') as out:
    for key, words in sorted(table.items()):
        print(key, *words, sep='\t', file=out)
header = '\n'.join(text.split(';; okuri-ari entries.')[0].splitlines())
(dest / 'NOTICE.txt').write_text(
    'SKK-JISYO.L, https://github.com/skk-dev/dict\n'
    'Original SHA256 ' + hashlib.sha256(src).hexdigest() + '\n'
    'Modified by KWriter, 2026-12-26. Converted to sorted UTF-8 TSV, retaining\n'
    'kana readings with kanji candidates and removing annotations and duplicates.\n'
    'Distributed under GPL v3 under the later-version option. See LICENSES/GPL-3.0.txt.\n\n'
    + header + '\n', encoding='utf-8')
print(len(table), sum(map(len, table.values())))
