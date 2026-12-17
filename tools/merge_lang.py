"""Merges translations into engine/lang/menu_text.tsv: for each language, a file of
`<key>\t<translation>` lines (keys as in engine/lang/keys.txt), then runs make_lang.py.

    python tools/merge_lang.py <folder with tr_fr.tsv, tr_de.tsv, ...>

A key with no translation in a file keeps the one the TSV had (or none).
"""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KEYS = os.path.join(ROOT, 'engine', 'lang', 'keys.txt')
TSV = os.path.join(ROOT, 'engine', 'lang', 'menu_text.tsv')
LANGS = ['fr', 'de', 'it', 'es', 'nl', 'da', 'sv', 'no', 'fi', 'pt', 'pl', 'ja', 'zh_hans', 'zh_hant', 'th', 'ko']


def main():
    folder = sys.argv[1]
    keys = [l for l in open(KEYS, encoding='utf-8').read().split('\n') if l.strip() and not l.startswith('#')]
    table = {k: [''] * len(LANGS) for k in keys}
    if os.path.exists(TSV):   # what it had, by its header's names (a column added since: empty)
        rows = open(TSV, encoding='utf-8').read().split('\n')
        names = rows[0].split('\t')[1:]
        for line in rows[1:]:
            cells = line.split('\t')
            if len(cells) == 1 + len(names) and cells[0] in table:
                had = dict(zip(names, cells[1:]))
                table[cells[0]] = [had.get(code, '') for code in LANGS]
    for i, code in enumerate(LANGS):
        path = os.path.join(folder, f'tr_{code}.tsv')
        if not os.path.exists(path):
            print(f'{code}: no file')
            continue
        got = 0
        for line in open(path, encoding='utf-8').read().split('\n'):
            if '\t' not in line:
                continue
            key, text = line.split('\t', 1)
            if key in table and text.strip():
                table[key][i] = text.replace('\t', ' ')
                got += 1
        print(f'{code}: {got} of {len(keys)}')
    with open(TSV, 'w', encoding='utf-8', newline='\n') as f:
        f.write('english\t' + '\t'.join(LANGS) + '\n')
        for k in keys:
            f.write(k + '\t' + '\t'.join(table[k]) + '\n')
    subprocess.check_call([sys.executable, os.path.join(ROOT, 'tools', 'make_lang.py')])


if __name__ == '__main__':
    main()
