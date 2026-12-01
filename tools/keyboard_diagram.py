#!/usr/bin/env python3
"""The README's keyboard diagram: the OP-1 Field with its 24 keys coloured by drum zone.

    python3 tools/keyboard_diagram.py thumbs/keyboard.svg

The unit is open-field's own line drawing of the OP-1 Field (the symbol `unit-drawing` in
ref/open-field/builder/index.html, MIT licence), taken as it is, its colours made plain. Over it: the white keys'
inner shapes and the round black keys filled with their zone's colour (the knob colours of the drawing), each white
key's letter, a dot on each drum's home key, and the zones bracketed and named below. The zones are the engine's
(dsp/or_engine.cpp, `keys`): semitones 0-5 FM, 6-10 kick, 11-15 skin, 16-23 hat, from the bottom F.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PAGE = os.path.join(ROOT, "ref", "open-field", "builder", "index.html")

# name, (white key colour, black key colour, letter colour), semitones
ZONES = [("FM", ("#3C6087", "#2B4766", "#FFFFFF"), range(0, 6)),
         ("kick", ("#8A653C", "#634728", "#FFFFFF"), range(6, 11)),
         ("skin", ("#A2A4A6", "#717375", "#111111"), range(11, 16)),
         ("hat", ("#E52817", "#A81C10", "#FFFFFF"), range(16, 24))]
HOME = {0, 6, 11, 18}
WHITES = [("F", 0), ("G", 2), ("A", 4), ("B", 6), ("C", 7), ("D", 9), ("E", 11),
          ("F", 12), ("G", 14), ("A", 16), ("B", 18), ("C", 19), ("D", 21), ("E", 23)]
BLACKS = [1, 3, 5, 8, 10, 13, 15, 17, 20, 22]          # b1 to b10, left to right
BLACK_X = [225.6, 277.7, 329.7, 434.0, 486.2, 590.4, 642.5, 694.5, 798.8, 850.8]
INK = "#111111"
MONO = "font-family=\"Consolas, 'SF Mono', Menlo, monospace\""


def zone(semi):
    for z in ZONES:
        if semi in z[2]:
            return z


def unit_drawing():
    html = open(PAGE, encoding="utf-8").read()
    m = re.search(r'<symbol id="unit-drawing" viewBox="0 0 1000 348">\n?(.*?)</symbol>', html, re.S)
    if not m:
        sys.exit("keyboard_diagram: no unit-drawing in %s" % PAGE)
    body = re.sub(r"var\(--[a-z-]+, (#[0-9a-fA-F]{6})\)", r"\1", m.group(1))   # the page's theme colours, made plain
    if "var(" in body:
        sys.exit("keyboard_diagram: a colour of the drawing is left to the page")
    return body


def colour_keys(body):
    for i, (_, semi) in enumerate(WHITES):                  # a white key: its inner rounded shape
        fill = zone(semi)[1][0]
        pat = r'(<g class="key" data-name="w%d"><rect [^>]*/><rect )' % (i + 1)
        body, n = re.subn(pat, r'\1fill="%s" ' % fill, body)
        if n != 1:
            sys.exit("keyboard_diagram: white key %d not found" % (i + 1))
    for i, semi in enumerate(BLACKS):                       # a black key: its circle
        fill = zone(semi)[1][1]
        pat = r'(<g class="key dark" data-name="b%d"><circle [^>]*?fill=")#[0-9a-fA-F]{6}' % (i + 1)
        body, n = re.subn(pat, r"\g<1>%s" % fill, body)
        if n != 1:
            sys.exit("keyboard_diagram: black key %d not found" % (i + 1))
    return body


def white_x(i):
    return 174.8 + 52.1 * i                                 # w1's left edge, and the drawing's key pitch


def svg():
    o = ['<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1000 440" width="1000" height="440">',
         "<!-- The OP-1 Field line drawing is open-field's (github.com/LaP0573/open-field, builder/index.html, MIT). -->",
         '<rect width="1000" height="440" fill="#FFFFFF"/>',
         colour_keys(unit_drawing())]
    for i, (letter, semi) in enumerate(WHITES):             # letters low on each white key; home keys dotted
        ink = zone(semi)[1][2]
        cx = white_x(i) + 24.85
        o.append('<text x="%.1f" y="311" font-size="15" font-weight="700" fill="%s" text-anchor="middle" %s>%s</text>' % (cx, ink, MONO, letter))
        if semi in HOME:
            o.append('<circle cx="%.1f" cy="252" r="3.4" fill="%s"/>' % (cx, ink))
    spans = {}
    for i, (_, semi) in enumerate(WHITES):
        spans.setdefault(zone(semi)[0], [i, i])[1] = i
    for name, (key_fill, dark_fill, _), _ in ZONES:         # the zones, bracketed under the keyboard
        fill = dark_fill if name == "skin" else key_fill     # the light grey, darkened to read on white
        a, b = spans[name]
        x0, x1 = white_x(a) + 3, white_x(b) + 49.7 - 3
        o.append('<path d="M%.1f 358 v10 H%.1f v-10" fill="none" stroke="%s" stroke-width="3" stroke-linejoin="round"/>' % (x0, x1, fill))
        o.append('<text x="%.1f" y="394" font-size="20" font-weight="700" fill="%s" text-anchor="middle" %s>%s</text>' % ((x0 + x1) / 2, fill, MONO, name))
    o.append('<circle cx="178" cy="424" r="3.4" fill="%s"/>' % INK)
    o.append('<text x="188" y="428.5" font-size="13" fill="%s" %s>the knobs\' own sound. The octave keys transpose the kit; '
             'the zones stay put.</text>' % (INK, MONO))
    o.append("</svg>")
    return "\n".join(o) + "\n"


if __name__ == "__main__":
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "thumbs", "keyboard.svg")
    open(path, "w", newline="\n").write(svg())
    print("wrote", path)
