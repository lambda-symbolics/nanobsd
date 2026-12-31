#!/usr/bin/env python3
"""A script that routes the font sizes and the corner radii of Nyxt styles
through the theme.

The script rewrites the lass properties inside the theme:themed-css and
theme:with-theme forms of the given Lisp files:

    :font-size "11px"  ->  :font-size ,theme:small-font-size
    :font-size "12px"  ->  :font-size ,theme:ui-font-size
    :font-size "13px"  ->  :font-size ,theme:ui-font-size
    :font-size "17px"  ->  :font-size ,theme:body-font-size
    :font-size "24px"  ->  :font-size ,theme:heading-font-size
    :font-size "37px"  ->  :font-size ,theme:title-font-size
    :border-radius "7px" -> :border-radius ,(theme:corner-radius theme:theme "7px")

The :nstyle tag of Nyxt counts as a themed form.  The corner properties, such
as :border-top-left-radius, are handled like :border-radius.  A radius of "0"
is left alone.  The quote of the enclosing lass rule becomes a backquote.
Properties outside of a themed form and rules inside an outer quoted form are
reported and left alone, because they need a change by hand.

Usage: theme-convert.py [-n] FILE...   (-n reports without writing)
"""

import re
import sys

FONT_SLOTS = {
    "11px": "small-font-size",
    "12px": "ui-font-size",
    "13px": "ui-font-size",
    "17px": "body-font-size",
    "24px": "heading-font-size",
    "37px": "title-font-size",
}

TARGET = re.compile(
    r':font-size "(\d+px)"'
    r'|:(border(?:-(?:top|bottom)-(?:left|right))?-radius) "([^"]*)"')

THEMED_HEADS = {"theme:themed-css", "themed-css", "theme:with-theme", ":nstyle",
                "with-theme"}


def scan(text):
    """Return the code positions of TEXT with the open paren stack of each.

    The result maps every position outside of strings and comments to a
    tuple of (position, prefix, head) entries, one for each open paren."""
    stacks = {}
    stack = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c == '"':
            i += 1
            while i < n and text[i] != '"':
                i += 2 if text[i] == '\\' else 1
            i += 1
            continue
        if c == ';':
            while i < n and text[i] != '\n':
                i += 1
            continue
        if text.startswith('#|', i):
            end = text.find('|#', i + 2)
            i = n if end < 0 else end + 2
            continue
        if text.startswith('#\\', i):
            i += 3
            while i < n and (text[i].isalnum() or text[i] == '-'):
                i += 1
            continue
        if c == '|':
            end = text.find('|', i + 1)
            i = n if end < 0 else end + 1
            continue
        stacks[i] = tuple(stack)
        if c == '(':
            j = i - 1
            prefix = ''
            while j >= 0 and text[j] in "'`,@#":
                prefix = text[j] + prefix
                j -= 1
            head = re.match(r'[^\s()]*', text[i + 1:]).group(0)
            stack.append((i, prefix, head))
        elif c == ')':
            if stack:
                stack.pop()
        i += 1
    return stacks


def convert(text, path, report):
    """Return TEXT with the font sizes and the radii converted, and the count.

    The places that need a change by hand are appended to REPORT."""
    stacks = scan(text)
    edits = []          # (start, end, replacement)
    backquotes = set()  # positions of quotes that become backquotes
    for m in TARGET.finditer(text):
        line = text.count('\n', 0, m.start()) + 1
        stack = stacks.get(m.start())
        if stack is None:
            continue    # inside a string or a comment
        if m.group(1):
            slot = FONT_SLOTS.get(m.group(1))
            if slot is None:
                report.append(f"{path}:{line}: no slot for {m.group(0)}")
                continue
            new = f":font-size ,theme:{slot}"
        else:
            prop, value = m.group(2), m.group(3)
            if value == "0":
                continue
            new = f':{prop} ,(theme:corner-radius theme:theme "{value}")'
        if not any(head in THEMED_HEADS for _, _, head in stack):
            report.append(f"{path}:{line}: outside a themed form: {m.group(0)}")
            continue
        quoted = [(pos, prefix) for pos, prefix, _ in stack
                  if prefix.endswith("'") or prefix.endswith('`')]
        if not quoted:
            report.append(f"{path}:{line}: not in a quoted rule: {m.group(0)}")
            continue
        inner_pos, inner_prefix = quoted[-1]
        outer = [p for p, pre in quoted[:-1] if pre.endswith("'")]
        if outer:
            report.append(f"{path}:{line}: rule inside a quoted form: {m.group(0)}")
            continue
        if inner_prefix.endswith("'"):
            backquotes.add(inner_pos - 1)
        edits.append((m.start(), m.end(), new))
    for pos in backquotes:
        edits.append((pos, pos + 1, '`'))
    for start, end, new in sorted(edits, reverse=True):
        text = text[:start] + new + text[end:]
    return text, len(edits) - len(backquotes)


def main(argv):
    dry = argv[:1] == ['-n']
    files = argv[1:] if dry else argv
    report = []
    total = 0
    for path in files:
        with open(path) as f:
            text = f.read()
        new, count = convert(text, path, report)
        total += count
        if count and not dry:
            with open(path, 'w') as f:
                f.write(new)
        if count:
            print(f"{path}: {count} converted")
    for line in report:
        print("CHECK " + line)
    print(f"{total} converted, {len(report)} to check")


if __name__ == '__main__':
    main(sys.argv[1:])
