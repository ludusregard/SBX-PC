"""C++ source surgery for cut.py: masking, preprocessor conditionals, constant conditions.

Everything here works on one file's text (LF line ends; cut.py converts CRLF files on the way in and
out). Positions in the masked text are positions in the real text: masking blanks comments, string and
character literals with spaces of the same length (line breaks kept), so the structure can be read
from the mask and the edits made on the real text.
"""
import re

# ---------------------------------------------------------------- masking

RX_RAW_PREFIX = re.compile(r'(?:u8|u|U|L)?R"([^()\\\s]{0,16})\(')


_MASKS = {}


def mask(text):
    """The text with comments and the insides of string and character literals blanked."""
    cached = _MASKS.get(text)
    if cached is not None:
        return cached
    if len(_MASKS) > 6000:
        _MASKS.clear()
    result = _mask(text)
    _MASKS[text] = result
    return result


def _mask(text):
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c == '/' and i + 1 < n and text[i + 1] == '/':
            j = text.find('\n', i)
            j = n if j < 0 else j
            out.append(' ' * (j - i))
            i = j
            continue
        if c == '/' and i + 1 < n and text[i + 1] == '*':
            j = text.find('*/', i + 2)
            j = n if j < 0 else j + 2
            out.append(''.join('\n' if ch == '\n' else ' ' for ch in text[i:j]))
            i = j
            continue
        if c == 'R' or (c in 'uUL' and i + 1 < n and text[i + 1] in 'R8"'):
            m = RX_RAW_PREFIX.match(text, i)
            if m and (i == 0 or not (text[i - 1].isalnum() or text[i - 1] == '_')):
                end_mark = ')' + m.group(1) + '"'
                j = text.find(end_mark, m.end())
                j = n if j < 0 else j + len(end_mark)
                head = m.end() - i
                body = text[m.end():j - len(end_mark)]
                out.append(text[i:m.end()])
                out.append(''.join('\n' if ch == '\n' else ' ' for ch in body))
                out.append(text[j - len(end_mark):j])
                i = j
                del head
                continue
        if c == '"':
            j = i + 1
            while j < n and text[j] != '"' and text[j] != '\n':
                j += 2 if text[j] == '\\' else 1
            j = min(j, n)
            out.append('"' + ' ' * (j - i - 1))
            if j < n and text[j] == '"':
                out.append('"')
                j += 1
            i = j
            continue
        if c == "'":
            # A digit separator (1'000) isn't a literal.
            k = i - 1
            while k >= 0 and (text[k].isalnum() or text[k] in "_'."):
                k -= 1
            if i > 0 and (text[i - 1].isalnum() or text[i - 1] == '_') and text[k + 1].isdigit():
                out.append(c)
                i += 1
                continue
            j = i + 1
            while j < n and text[j] != "'" and text[j] != '\n':
                j += 2 if text[j] == '\\' else 1
            j = min(j, n)
            out.append("'" + ' ' * (j - i - 1))
            if j < n and text[j] == "'":
                out.append("'")
                j += 1
            i = j
            continue
        out.append(c)
        i += 1
    result = ''.join(out)
    assert len(result) == len(text)
    return result


def line_start(text, pos):
    return text.rfind('\n', 0, pos) + 1


def line_end(text, pos):
    j = text.find('\n', pos)
    return len(text) if j < 0 else j


def skip_space(m, pos):
    """The first non-space position at or after pos in the masked text."""
    n = len(m)
    while pos < n and m[pos].isspace():
        pos += 1
    return pos


def back_space(m, pos):
    """The last non-space position before pos (or -1)."""
    pos -= 1
    while pos >= 0 and m[pos].isspace():
        pos -= 1
    return pos


def match_close(m, pos):
    """The position after the bracket matching the one at pos, or -1."""
    opening = m[pos]
    pairs = {'(': ')', '[': ']', '{': '}'}
    depth = 0
    stack = []
    for k in range(pos, len(m)):
        ch = m[k]
        if ch in pairs:
            stack.append(pairs[ch])
            depth += 1
        elif ch in ')]}':
            if not stack or stack[-1] != ch:
                return -1
            stack.pop()
            depth -= 1
            if depth == 0:
                return k + 1
    del opening
    return -1


def preprocessor_lines(text):
    """Set of line indices that are preprocessor directives (with their continuations)."""
    out = set()
    lines = text.split('\n')
    i = 0
    while i < len(lines):
        if lines[i].lstrip().startswith('#'):
            out.add(i)
            while lines[i].rstrip().endswith('\\') and i + 1 < len(lines):
                i += 1
                out.add(i)
        i += 1
    return out


# ---------------------------------------------------------------- preprocessor conditionals

RX_PP = re.compile(r'^[ \t]*#[ \t]*(if|ifdef|ifndef|elif|else|endif)\b(.*)$')


def pp_value(kind, expr, symbols):
    """True/False when the directive's test depends only on `symbols` ({name: defined?}), else None."""
    expr = re.sub(r'//.*$', '', expr)
    expr = re.sub(r'/\*.*?\*/', '', expr).strip()
    if kind == 'ifdef':
        return symbols.get(expr) if expr in symbols else None
    if kind == 'ifndef':
        return (not symbols[expr]) if expr in symbols else None
    # #if / #elif: defined(X), !defined(X), X, !X, && and || of those.
    names = set(re.findall(r'[A-Za-z_]\w*', expr)) - {'defined'}
    if not names or not names <= set(symbols):
        return None
    py = expr
    py = re.sub(r'defined\s*\(\s*(\w+)\s*\)', lambda m: ' __d_%s ' % m.group(1), py)
    py = re.sub(r'defined\s+(\w+)', lambda m: ' __d_%s ' % m.group(1), py)
    py = py.replace('&&', ' and ').replace('||', ' or ')
    py = re.sub(r'!(?!=)', ' not ', py)
    env = {}
    for s, v in symbols.items():
        env['__d_' + s] = bool(v)
        env[s] = 1 if v else 0
    if not re.fullmatch(r'[\w\s()]*', py.replace(' not ', ' ').replace(' and ', ' ').replace(' or ', ' ')):
        return None
    try:
        return bool(eval(py, {'__builtins__': {}}, env))  # noqa: S307 - the names are checked above
    except Exception:
        return None


def resolve_conditionals(text, symbols):
    """Resolves #if/#ifdef/#ifndef/#elif/#else blocks whose tests depend only on `symbols`.

    Returns (new text, number of directives resolved). Tests on other symbols are kept as they are
    (an #elif left first becomes an #if; an #elif known true after a kept test becomes #else)."""
    lines = text.split('\n')
    out = []
    stack = []  # {'kept', 'done', 'emit'}
    resolved = 0

    def parent_emits():
        return all(f['emit'] for f in stack[:-1])

    i = 0
    while i < len(lines):
        line = lines[i]
        m = RX_PP.match(line)
        if not m:
            if all(f['emit'] for f in stack):
                out.append(line)
            i += 1
            continue
        kind, rest = m.group(1), m.group(2)
        block = [line]
        while block[-1].rstrip().endswith('\\') and i + 1 < len(lines):
            i += 1
            block.append(lines[i])
        test = ' '.join([rest] + block[1:]).replace('\\', ' ')
        i += 1
        if kind in ('if', 'ifdef', 'ifndef'):
            v = pp_value(kind, test, symbols)
            stack.append({'kept': v is None, 'done': v is True, 'emit': v is not False})
            if v is None:
                if parent_emits():
                    out.extend(block)
            else:
                resolved += 1
            continue
        if not stack:
            out.extend(block)
            continue
        f = stack[-1]
        if kind == 'elif':
            v = pp_value('if', test, symbols)
            if v is not None:
                resolved += 1
            if f['done']:
                f['emit'] = False
            elif f['kept']:
                if v is None:
                    f['emit'] = True
                    if parent_emits():
                        out.extend(block)
                elif v:
                    f['emit'] = True
                    f['done'] = True
                    if parent_emits():
                        out.append(re.sub(r'#(\s*)elif\b.*', r'#\1else', block[0]))
                else:
                    f['emit'] = False
            else:
                if v is None:
                    f['kept'] = True
                    f['emit'] = True
                    if parent_emits():
                        out.append(re.sub(r'#(\s*)elif\b', r'#\1if', block[0]))
                        out.extend(block[1:])
                else:
                    f['emit'] = v
                    f['done'] = v
            continue
        if kind == 'else':
            if f['done']:
                f['emit'] = False
            elif f['kept']:
                f['emit'] = True
                if parent_emits():
                    out.extend(block)
            else:
                f['emit'] = True
                f['done'] = True
            continue
        if kind == 'endif':
            stack.pop()
            if f['kept'] and all(g['emit'] for g in stack):
                out.extend(block)
            continue
    return '\n'.join(out), resolved


# ---------------------------------------------------------------- conditions

class Expr:
    """A parsed condition: kind 'or', 'and', 'not', 'atom', 'const'; text is the source text."""

    def __init__(self, kind, text, parts=(), value=None, paren=False):
        self.kind, self.text, self.parts, self.value, self.paren = kind, text, list(parts), value, paren


def split_top(s, sep):
    """Splits s at top-level occurrences of sep ('||' or '&&')."""
    parts, depth, cur, i = [], 0, 0, 0
    while i < len(s):
        ch = s[i]
        if ch in '([{':
            depth += 1
        elif ch in ')]}':
            depth -= 1
        elif depth == 0 and s.startswith(sep, i):
            parts.append(s[cur:i])
            i += len(sep)
            cur = i
            continue
        i += 1
    parts.append(s[cur:])
    return parts


def has_top(s, what):
    """Whether s has, outside brackets, '?', ',' or an assignment ('=' not part of ==, !=, <=, >=)."""
    depth = 0
    for k, ch in enumerate(s):
        if ch in '([{':
            depth += 1
        elif ch in ')]}':
            depth -= 1
        elif depth == 0:
            if what == 'assign':
                if ch == '=' and (k == 0 or s[k - 1] not in '=!<>+-*/%&|^') and (k + 1 >= len(s) or s[k + 1] != '='):
                    return True
            elif ch == what:
                return True
    return False


def parse_condition(real, masked=None):
    """Parses a condition (its real text; masked the same with literals blanked)."""
    masked = real if masked is None else masked
    s_real, s_mask = real.strip(), masked.strip()
    lead = len(masked) - len(masked.lstrip())
    s_real = real[lead:lead + len(s_mask)]
    if not s_mask:
        return Expr('atom', s_real)
    # ?:, commas and assignments make the whole thing opaque.
    if has_top(s_mask, '?') or has_top(s_mask, ',') or has_top(s_mask, 'assign'):
        return Expr('atom', s_real)
    for sep, kind in (('||', 'or'), ('&&', 'and')):
        parts_m = split_top(s_mask, sep)
        if len(parts_m) > 1:
            parts, at = [], 0
            for pm in parts_m:
                parts.append(parse_condition(s_real[at:at + len(pm)], pm))
                at += len(pm) + len(sep)
            return Expr(kind, s_real, parts)
    if s_mask.startswith('!') and not s_mask.startswith('!='):
        inner = parse_condition(s_real[1:], s_mask[1:])
        return Expr('not', s_real, [inner])
    if s_mask.startswith('(') and match_close(s_mask, 0) == len(s_mask):
        inner = parse_condition(s_real[1:-1], s_mask[1:-1])
        inner.paren = True
        return inner
    if s_mask in ('true', 'false'):
        return Expr('const', s_real, value=(s_mask == 'true'))
    return Expr('atom', s_real)


def evaluate(e, atom_value):
    """Simplifies e: returns Expr (const when known). atom_value(text) -> True/False/None."""
    if e.kind == 'const':
        return e
    if e.kind == 'atom':
        v = atom_value(e.text.strip())
        return Expr('const', e.text, value=v) if v is not None else e
    if e.kind == 'not':
        inner = evaluate(e.parts[0], atom_value)
        if inner.kind == 'const':
            return Expr('const', e.text, value=not inner.value)
        if inner is e.parts[0]:
            return e
        return Expr('not', None, [inner], paren=e.paren)
    parts = [evaluate(p, atom_value) for p in e.parts]
    absorbing = e.kind == 'or'   # True absorbs an or, False an and
    kept = []
    for p in parts:
        if p.kind == 'const':
            if p.value == absorbing:
                return Expr('const', e.text, value=absorbing)
            continue
        kept.append(p)
    if not kept:
        return Expr('const', e.text, value=not absorbing)
    if len(kept) == 1:
        k = kept[0]
        if len(parts) == 1:
            return e
        return k if k.kind != 'or' and k.kind != 'and' else Expr(k.kind, k.text if k.text is not None else None,
                                                                   k.parts, paren=True)
    if len(kept) == len(parts) and all(a is b for a, b in zip(kept, e.parts)):
        return e
    return Expr(e.kind, None, kept, paren=e.paren)


def render(e, top=True):
    if e.kind == 'const':
        return 'true' if e.value else 'false'
    if e.text is not None and e.kind != 'not' or (e.kind == 'not' and e.text is not None):
        t = e.text.strip()
        return '(' + t + ')' if e.paren and not top else t
    if e.kind == 'not':
        inner = e.parts[0]
        s = render(inner, top=False)
        if inner.kind in ('or', 'and') and not s.startswith('('):
            s = '(' + s + ')'
        return '!' + s
    sep = ' || ' if e.kind == 'or' else ' && '
    s = sep.join(render(p, top=False) if p.kind != e.kind else render(p, top=True) for p in e.parts)
    return '(' + s + ')' if (not top) else s


# ---------------------------------------------------------------- statements

KEYWORD_BODY = ('for', 'while', 'switch')
RX_WORD = re.compile(r'[A-Za-z_]\w*')


def word_at(m, pos, word):
    return (m.startswith(word, pos) and (pos == 0 or not (m[pos - 1].isalnum() or m[pos - 1] == '_'))
            and (pos + len(word) >= len(m) or not (m[pos + len(word)].isalnum() or m[pos + len(word)] == '_')))


def stmt_end(m, pos):
    """The end (exclusive) of the statement starting at pos in the masked text, or -1."""
    pos = skip_space(m, pos)
    if pos >= len(m):
        return -1
    if m[pos] == '{':
        return match_close(m, pos)
    if word_at(m, pos, 'if'):
        p = skip_space(m, pos + 2)
        if m.startswith('constexpr', p):
            p = skip_space(m, p + 9)
        if p >= len(m) or m[p] != '(':
            return -1
        q = match_close(m, p)
        if q < 0:
            return -1
        e = stmt_end(m, q)
        if e < 0:
            return -1
        a = skip_space(m, e)
        if word_at(m, a, 'else'):
            return stmt_end(m, a + 4)
        return e
    for kw in KEYWORD_BODY:
        if word_at(m, pos, kw):
            p = skip_space(m, pos + len(kw))
            if p >= len(m) or m[p] != '(':
                return -1
            q = match_close(m, p)
            return -1 if q < 0 else stmt_end(m, q)
    if word_at(m, pos, 'do'):
        e = stmt_end(m, pos + 2)
        if e < 0:
            return -1
        a = skip_space(m, e)
        if not word_at(m, a, 'while'):
            return -1
        p = skip_space(m, a + 5)
        q = match_close(m, p)
        if q < 0:
            return -1
        s = skip_space(m, q)
        return s + 1 if s < len(m) and m[s] == ';' else -1
    depth = 0
    for k in range(pos, len(m)):
        ch = m[k]
        if ch in '([{':
            depth += 1
        elif ch in ')]}':
            depth -= 1
            if depth < 0:
                return -1
        elif ch == ';' and depth == 0:
            return k + 1
    return -1


class IfStmt:
    pass


def parse_if(m, p):
    """The parts of the if statement whose keyword is at p, or None."""
    s = IfStmt()
    s.start = p
    q = skip_space(m, p + 2)
    if m.startswith('constexpr', q):
        return None
    if q >= len(m) or m[q] != '(':
        return None
    s.cond_open = q
    s.cond_close = match_close(m, q)
    if s.cond_close < 0:
        return None
    s.then_start = skip_space(m, s.cond_close)
    s.then_end = stmt_end(m, s.then_start)
    if s.then_end < 0:
        return None
    a = skip_space(m, s.then_end)
    s.else_kw = None
    s.else_start = s.else_end = None
    s.end = s.then_end
    if word_at(m, a, 'else'):
        s.else_kw = a
        s.else_start = skip_space(m, a + 4)
        s.else_end = stmt_end(m, s.else_start)
        if s.else_end < 0:
            return None
        s.end = s.else_end
    b = back_space(m, p)
    s.after_else = b >= 3 and word_at(m, b - 3, 'else')
    s.else_of = b - 3 if s.after_else else None
    return s


RX_DECL = re.compile(r'^(?!(?:return|if|else|for|while|do|switch|case|default|break|continue|goto|delete|throw|using|'
                     r'typedef|co_return)\b)(?:(?:const|static|constexpr|volatile|thread_local|unsigned|signed)\s+)*'
                     r'(?:[A-Za-z_][\w:]*)(?:\s*<[^;{}]*>)?(?:\s*::\s*\w+)*[\s*&]+(?:const\s+)?([A-Za-z_]\w*)\s*(?:=|\(|\{|;|\[)')


def declared_names(m, start, end):
    """Names declared by the top-level statements of the block m[start:end] (its braces excluded)."""
    names = set()
    pos = start
    while True:
        pos = skip_space(m, pos)
        if pos >= end:
            break
        e = stmt_end(m, pos)
        if e < 0 or e > end:
            break
        stmt = m[pos:e]
        dm = RX_DECL.match(stmt)
        if dm:
            names.add(dm.group(1))
        # Structured bindings.
        bm = re.match(r'^(?:const\s+)?auto\s*&*\s*\[([^\]]*)\]', stmt)
        if bm:
            names.update(n.strip() for n in bm.group(1).split(','))
        pos = e
    return names


def enclosing_block(m, pos):
    """(open, close) of the innermost {...} around pos, or (0, len(m))."""
    depth = 0
    for k in range(pos - 1, -1, -1):
        ch = m[k]
        if ch == '}':
            depth += 1
        elif ch == '{':
            if depth == 0:
                close = match_close(m, k)
                return k, (close if close > 0 else len(m))
            depth -= 1
    return 0, len(m)


def whole_lines(text, start, end):
    """(line start, end after the newline) if text[start:end] is alone on its lines, else None."""
    ls = line_start(text, start)
    if text[ls:start].strip():
        return None
    le = line_end(text, end)
    if text[end:le].strip():
        return None
    return ls, min(le + 1, len(text))


def attached_comment_start(text, ls):
    """Start of the // comment lines directly above line start ls (same block, no blank line between)."""
    k = ls
    while k > 0:
        prev_start = line_start(text, k - 1)
        prev = text[prev_start:k - 1]
        if prev.strip().startswith('//') and not prev.strip().startswith('// ---'):
            k = prev_start
            continue
        break
    return k


def dedent_block(text, open_pos, close_pos, indent):
    """The inside of the block {..} at text[open_pos:close_pos], moved out one level (2 spaces), or None
    when the braces aren't on lines of their own."""
    after_open = line_end(text, open_pos)
    if text[open_pos + 1:after_open].strip():
        return None
    close_brace = close_pos - 1
    if text[line_start(text, close_brace):close_brace].strip():
        return None
    inner = text[after_open + 1:line_start(text, close_brace)]
    lines = inner.split('\n')
    if lines and lines[-1] == '':
        lines = lines[:-1]
    out = []
    deeper = indent + '  '
    for line in lines:
        if line.startswith(deeper):
            out.append(line[2:])
        else:
            out.append(line)
    return '\n'.join(out) + ('\n' if out else '')


RX_DECL_COND = re.compile(r'^(?:const\s+)?[A-Za-z_][\w:]*(?:\s*\*\s*|\s+)[A-Za-z_]\w*\s*=\s*((?:\w+::)*\w+\s*\(\s*\))$')


def ends_in_return(m, start, end):
    """Whether the last top-level statement of m[start:end] is a return."""
    pos, last = start, None
    while True:
        pos = skip_space(m, pos)
        if pos >= end:
            break
        e = stmt_end(m, pos)
        if e < 0 or e > end:
            return False
        last = pos
        pos = e
    return last is not None and word_at(m, last, 'return')


def fold_if(text, m, s, value, new_cond, log, decl=None):
    """The edit (start, end, replacement) for the if statement s whose condition is now `value`
    (True/False) or the simplified text new_cond (value None)."""
    if value is None:
        return (s.cond_open + 1, s.cond_close - 1, new_cond)
    ls = line_start(text, s.start)
    indent = text[ls:s.start] if not text[ls:s.start].strip() else ''
    if value:
        taken = (s.then_start, s.then_end)
    else:
        taken = (s.else_start, s.else_end) if s.else_kw is not None else None
    if s.after_else:
        # `else if (...)`: the chain goes on from the else.
        start = back_space(m, s.else_of) + 1
        if taken is None:
            return (start, s.end, '')
        return (start, s.end, ' else ' + text[taken[0]:taken[1]])
    if taken is None:
        wl = whole_lines(text, s.start, s.end)
        if wl:
            start = attached_comment_start(text, wl[0])
            return (start, wl[1], '')
        return (s.start, s.end, '')
    t0, t1 = taken
    wl = whole_lines(text, s.start, s.end)
    if m[t0] == '{':
        if wl and indent is not None:
            # Out of its braces when nothing it declares is named elsewhere in the enclosing block.
            names = declared_names(m, t0 + 1, t1 - 1)
            bo, bc = enclosing_block(m, s.start)
            outside = m[bo:s.start] + m[s.end:bc]
            # A branch that ends in a return makes the rest of the enclosing block unreachable: it
            # goes with the if (unless labels or preprocessor lines make that unsafe).
            if ends_in_return(m, t0 + 1, t1 - 1) and bc - 1 > s.end:
                rest = m[s.end:bc - 1]
                if rest.strip() and not re.search(r'\b(case|default)\b|^\s*\w+\s*:(?!:)|#', rest, re.M):
                    close_line = line_start(text, bc - 1)
                    if not text[close_line:bc - 1].strip() and close_line > wl[1]:
                        log.append('  (and the %d unreachable lines after it)' % text[wl[1]:close_line].count('\n'))
                        wl = (wl[0], close_line)
                        outside = m[bo:s.start]
            clash = [n for n in names if re.search(r'\b%s\b' % re.escape(n), outside)]
            if decl is not None:
                names.add(re.match(r'.*?(\w+)\s*=', decl).group(1))
                clash = [n for n in names if re.search(r'\b%s\b' % re.escape(n), outside)]
            inner = dedent_block(text, t0, t1, indent)
            # A taken else-branch's braces are dedented the same way.
            if inner is not None and not clash:
                return (wl[0], wl[1], (indent + decl + ';\n' if decl else '') + inner)
            if decl is not None:
                inner_raw = text[line_end(text, t0) + 1:line_start(text, t1 - 1)]
                return (wl[0], wl[1], indent + '{\n' + indent + '  ' + decl + ';\n' + inner_raw + indent + '}\n')
            body = text[t0:t1]
            if s.else_kw is not None and not value:
                # The else block's lines are indented as the if's: fine as they are.
                pass
            return (wl[0], wl[1], indent + body + '\n')
        return (s.start, s.end, text[t0:t1])
    stmt = text[t0:t1].strip()
    if wl:
        if m[t0:t1].lstrip().startswith('if') and stmt.startswith('if'):
            return (wl[0], wl[1], indent + stmt + '\n')
        return (wl[0], wl[1], indent + stmt + '\n')
    return (s.start, s.end, stmt)


def code_positions(text, m):
    """Positions of `if` keywords outside preprocessor lines."""
    pp_lines = preprocessor_lines(text)
    line_no = 0
    out = []
    next_nl = text.find('\n')
    for mm in re.finditer(r'\bif\b', m):
        p = mm.start()
        while next_nl != -1 and next_nl < p:
            line_no += 1
            next_nl = text.find('\n', next_nl + 1)
        if line_no in pp_lines:
            continue
        b = back_space(m, p)
        if b >= 0 and m[b] == '#':
            continue
        out.append(p)
    return out


def fold_conditions(text, atom_value, log, where='', in_macro=False):
    """Folds every if whose condition atom_value makes constant (or simpler) until nothing changes.
    Returns the new text and the number of edits."""
    total = 0
    for _ in range(200):
        m = mask(text)
        positions = [mm.start() for mm in re.finditer(r'\bif\b', m)] if in_macro else code_positions(text, m)
        edits = []
        covered = -1
        for p in positions:
            if p < covered:
                continue
            s = parse_if(m, p)
            if s is None:
                continue
            cond_real = text[s.cond_open + 1:s.cond_close - 1]
            cond_mask = m[s.cond_open + 1:s.cond_close - 1]
            e = parse_condition(cond_real, cond_mask)
            r = evaluate(e, atom_value)
            decl = None
            dm = RX_DECL_COND.match(cond_mask.strip())
            if r.kind == 'atom' and dm and atom_value(dm.group(1).strip()) is True \
                    and s.else_kw is None and m[s.then_start] == '{':
                decl = cond_real.strip()
                r = Expr('const', cond_real, value=True)
            if r.kind == 'const':
                edit = fold_if(text, m, s, r.value, None, log, decl)
                log.append('%s:%d: if (%s) -> %s' % (where, text.count('\n', 0, p) + 1,
                                                    ' '.join(cond_real.split()), 'true' if r.value else 'false'))
                edits.append(edit)
                covered = s.end
            elif r is not e:
                new = render(r)
                log.append('%s:%d: if (%s) -> if (%s)' % (where, text.count('\n', 0, p) + 1,
                                                         ' '.join(cond_real.split()), new))
                edits.append((s.cond_open + 1, s.cond_close - 1, new))
                covered = s.cond_close
        if not edits:
            break
        edits.sort()
        for a, b, rep in reversed(edits):
            text = text[:a] + rep + text[b:]
        total += len(edits)
    return text, total


def remove_after_return(text, log, where=''):
    """Removes statements after a top-level `return ...;` up to the end of its block (code the
    folding made unreachable). Leaves blocks with labels, case labels or preprocessor lines alone."""
    count = 0
    for _ in range(200):
        m = mask(text)
        pp_lines = preprocessor_lines(text)
        done = False
        for mm in re.finditer(r'\breturn\b', m):
            p = mm.start()
            if text.count('\n', 0, p) in pp_lines:
                continue
            b = back_space(m, p)
            if b < 0 or m[b] not in ';{}':
                continue
            e = stmt_end(m, p)
            if e < 0:
                continue
            bo, bc = enclosing_block(m, p)
            close = bc - 1
            rest = m[e:close]
            if not rest.strip():
                continue
            if re.search(r'\b(case|default)\b|^\s*\w+\s*:(?!:)|#', rest, re.M):
                continue
            # Only whole statements: everything up to the block's closing brace.
            le = line_end(text, e)
            if text[e:le].strip() and not text[e:le].strip().startswith('//'):
                continue
            start = le + 1
            end = line_start(text, close)
            if start >= end:
                continue
            removed = text[start:end]
            log.append('%s:%d: unreachable after return, removed %d lines' % (where, text.count('\n', 0, start) + 1,
                                                                            removed.count('\n')))
            text = text[:start] + text[end:]
            count += 1
            done = True
            break
        if not done:
            break
    return text, count


# ---------------------------------------------------------------- functions at namespace scope

RX_NS_OPEN = re.compile(r'(?:\bnamespace(?:\s+[\w:]+)?|\bextern\s+"C")\s*$')
RX_QUALIFIERS = re.compile(r'(?:\s*(?:const|noexcept|override|final|&|&&|->\s*[\w:<>,*&\s]+?))*\s*$')


def namespace_functions(text, m):
    """[(name, start, end)] of the function definitions at namespace scope (not in a class), start at
    their attached comment, end after their closing line. Skips extern "C" functions, GUEST_FUNC /
    REX_FUNC adapters, member definitions (Class::Name) and operators."""
    import bisect
    out = []
    pp = preprocessor_lines(text)
    newlines = [k for k, ch in enumerate(text) if ch == '\n']

    def line_of(pos):
        return bisect.bisect_left(newlines, pos)

    i, n = 0, len(m)
    stack = []  # 'ns' or 'skip'
    while i < n:
        ch = m[i]
        if ch == '{':
            b = back_space(m, i)
            ls = line_start(m, i)
            head = m[max(0, i - 200):i]
            if RX_NS_OPEN.search(head):
                stack.append('ns')
                i += 1
                continue
            close = match_close(m, i)
            if close < 0:
                return out
            if b >= 0 and all(s == 'ns' for s in stack):
                # A function body: `) [qualifiers] {`
                pe = b
                while pe >= 0 and m[pe] != ')':
                    # Trailing qualifiers: const, noexcept, override, final.
                    w = pe
                    while w >= 0 and (m[w].isalnum() or m[w] == '_'):
                        w -= 1
                    if m[w + 1:pe + 1] in ('const', 'noexcept', 'override', 'final') and w < pe:
                        pe = back_space(m, w + 1)
                        continue
                    break
                pre = m
                if pe >= 0 and pre[pe] == ')' and line_of(i) not in pp:
                    # Its '(' and the name before it.
                    depth = 0
                    po = -1
                    for k2 in range(pe, -1, -1):
                        if m[k2] == ')':
                            depth += 1
                        elif m[k2] == '(':
                            depth -= 1
                            if depth == 0:
                                po = k2
                                break
                    if po > 0:
                        e = back_space(m, po)
                        s0 = e
                        while s0 >= 0 and (m[s0].isalnum() or m[s0] == '_'):
                            s0 -= 1
                        name = m[s0 + 1:e + 1]
                        # The signature's first line: back to a line ending in ; } { or a blank line.
                        sig = line_start(m, s0 + 1)
                        while sig > 0:
                            prev_end = sig - 1
                            prev_start = line_start(m, prev_end)
                            prev = m[prev_start:prev_end].rstrip()
                            if not prev or prev.endswith((';', '}', '{', ':')) or \
                                    line_of(prev_start) in pp:
                                break
                            sig = prev_start
                        signature = m[sig:i]
                        qualified = s0 >= 1 and m[s0 - 1:s0 + 1].endswith(':') and m[s0] == ':'
                        if (name and not name[0].isdigit() and name not in ('if', 'for', 'while', 'switch', 'main')
                                and 'operator' not in signature and 'extern "C"' not in signature
                                and not re.search(r'\b(?:REX|GUEST)_FUNC\b|\bSBX_\w+\(', signature)
                                and not qualified and '[' not in m[s0 - 1:s0 + 1]):
                            start = attached_comment_start(text, sig)
                            le = line_end(text, close - 1)
                            end = min(le + 1, n) if not text[close:le].strip() else close
                            out.append((name, start, end))
            i = close
            continue
        if ch == '}':
            if stack:
                stack.pop()
            i += 1
            continue
        i += 1
    return out


def remove_unused_functions(texts, before_counts, protected=()):
    """Removes namespace-scope functions the cut left uncalled: their name now appears only in their
    own definitions and declarations, and appeared elsewhere before. texts {rel: text} (changed in
    place). Returns [(rel, name, lines)]."""
    removed = []
    masks, words, fdefs = {}, {}, {}
    dirty = set(texts)
    for _ in range(20):
        for rel in dirty:
            masks[rel] = mask(texts[rel])
            words[rel] = set(RX_WORD.findall(masks[rel]))
            fdefs[rel] = namespace_functions(texts[rel], masks[rel])
        dirty = set()
        counts = collections_counter(masks)
        defs = []
        for rel in texts:
            for name, a, b in fdefs[rel]:
                defs.append((rel, name, a, b))
        by_name = {}
        for rel, name, a, b in defs:
            by_name.setdefault(name, []).append((rel, a, b))
        victims = []
        for name, places in by_name.items():
            if name in protected:
                continue
            own = 0
            for rel, a, b in places:
                own += len(re.findall(r'\b%s\b' % re.escape(name), masks[rel][a:b]))
            decls = []
            total = counts.get(name, 0)
            if total > own + 4 * len(places) + 8:
                continue  # plainly still used: skip the declaration search
            rx_decl = re.compile(r'[ \t]*(?:(?:static|inline|extern|constexpr|\[\[\w+\]\])\s+)*(?:const\s+)?'
                                 r'(?!(?:return|throw|else|case|delete|new|goto|co_return|using)\b)[A-Za-z_][\w:]*(?:<[^;{}()]*>)?(?:\s*[*&]+\s*|\s+)%s\s*\([^;{}]*\)\s*'
                                 r'(?:const\s*)?(?:noexcept\s*)?;' % re.escape(name))
            rx_name = re.compile(r'\b%s\s*\(' % re.escape(name))
            for rel, mk in masks.items():
                if name not in words[rel]:
                    continue
                for u in rx_name.finditer(mk):
                    if any(r2 == rel and a <= u.start() < b for r2, a, b in places):
                        continue
                    ls = line_start(mk, u.start())
                    d = rx_decl.match(mk, ls)
                    if not d or d.end() < u.start():
                        continue
                    le = line_end(mk, d.end())
                    if mk[d.end():le].strip():
                        continue
                    decls.append((rel, ls, min(le + 1, len(mk))))
                    own += 1
            total = counts.get(name, 0)
            if total > own:
                continue
            if before_counts.get(name, 0) <= own:
                continue  # unused before the cut too: not the cut's to remove
            victims.append((name, places, decls))
        if not victims:
            break
        edits = {}
        for name, places, decls in victims:
            for rel, a, b in places:
                edits.setdefault(rel, []).append((a, b, name))
            for rel, a, b in decls:
                a = attached_comment_start(texts[rel], a)
                edits.setdefault(rel, []).append((a, b, name))
        for rel, es in edits.items():
            t = texts[rel]
            last = None
            for a, b, name in sorted(es, reverse=True):
                if last is not None and b > last:
                    continue
                removed.append((rel, name, t[a:b].count('\n'), t.count('\n', 0, a) + 1))
                t = t[:a] + t[b:]
                last = a
            texts[rel] = t
            dirty.add(rel)
    return removed


def collections_counter(masks):
    counts = {}
    for mk in masks.values():
        for w in RX_WORD.findall(mk):
            counts[w] = counts.get(w, 0) + 1
    return counts
