import sys
# Repairs C++ string literals that a shell heredoc split with real newlines:
# a real newline inside a string literal becomes "\n". Tokenizes properly
# (escapes, char literals, comments, raw strings left alone).
# usage: fix_nl.py file [first_line last_line]  -- optionally first undo bad joins
# (every literal "\n" in those lines turned back into a real newline).
p = sys.argv[1]
text = open(p, encoding='utf-8').read()
if len(sys.argv) > 3:
    a, b = int(sys.argv[2]), int(sys.argv[3])
    lines = text.split('\n')
    for k in range(a - 1, b):
        lines[k] = lines[k].replace('\\n', '\n')
    text = '\n'.join(lines)
out = []
i, n = 0, len(text)
state = None  # None, '"', "'", '//', '/*'
while i < n:
    c = text[i]
    if state is None:
        if c == 'R' and text.startswith('R"', i):   # raw string: copy to its end
            j = text.index('(', i)
            delim = ')' + text[i + 2:j] + '"'
            k = text.index(delim, j) + len(delim)
            out.append(text[i:k]); i = k; continue
        if c in '"\'':
            state = c
        elif text.startswith('//', i):
            state = '//'
        elif text.startswith('/*', i):
            state = '/*'
        out.append(c); i += 1; continue
    if state in '"\'':
        if c == '\\':
            out.append(text[i:i + 2]); i += 2; continue
        if c == '\n':
            out.append('\\n'); i += 1; continue
        if c == state:
            state = None
        out.append(c); i += 1; continue
    if state == '//':
        if c == '\n':
            state = None
        out.append(c); i += 1; continue
    if state == '/*':
        if text.startswith('*/', i):
            out.append('*/'); i += 2; state = None; continue
        out.append(c); i += 1; continue
open(p, 'w', encoding='utf-8').write(''.join(out))
