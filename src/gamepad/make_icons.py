"""Draws the button icons the PC version no longer has, in the style of its surviving A and B. 128x128 TGA."""
import math, os, struct, sys
import cairocffi as c
N = 128
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "mods", "SWSE Gamepad", "icons")

def text(x, s, cx, cy, size, halo, squeeze=1.0):
    x.save(); x.select_font_face("Liberation Sans", c.FONT_SLANT_NORMAL, c.FONT_WEIGHT_BOLD); x.set_font_size(size)
    bx, by, w, h, *_ = x.text_extents(s)
    x.translate(cx, cy); x.scale(squeeze, 1); x.move_to(-bx - w / 2, -by - h / 2); x.text_path(s); x.restore(); p = x.copy_path()
    x.set_line_join(c.LINE_JOIN_ROUND)
    x.new_path(); x.append_path(p); x.set_source_rgba(*halo, .55); x.set_line_width(13); x.stroke()
    x.append_path(p); x.set_source_rgba(*halo, .9); x.set_line_width(8.5); x.stroke()
    x.append_path(p); x.set_source_rgb(0, 0, 0); x.set_line_width(3.5); x.stroke_preserve(); x.fill()

def shade(x, path, base, light, dark):
    """Fill a shape as the originals are: flat color, a bright rim up and left, a soft glint, a dark lower edge."""
    path(); g = c.LinearGradient(20, 10, 108, 118)
    g.add_color_stop_rgb(0, *[min(1, v * 1.18) for v in base]); g.add_color_stop_rgb(.55, *base); g.add_color_stop_rgb(1, *dark)
    x.set_source(g); x.fill()
    x.save(); path(); x.clip()
    path(); g = c.LinearGradient(14, 20, 84, 92)
    g.add_color_stop_rgba(0, *light, 1); g.add_color_stop_rgba(.42, *light, .75); g.add_color_stop_rgba(.75, *light, 0)
    x.set_source(g); x.set_line_width(15); x.stroke()
    g = c.RadialGradient(40, 36, 0, 40, 36, 24)
    g.add_color_stop_rgba(0, 1, 1, 1, .8); g.add_color_stop_rgba(1, 1, 1, 1, 0); x.set_source(g); x.paint(); x.restore()

def ball(x): return lambda: (x.new_path(), x.arc(62, 64, 55, 0, 7))
BALLS = {"a": ((0, .52, 0), (.6, 1, .4), (0, .36, 0), (.45, .75, .35)), "b": ((.56, .14, .09), (1, .68, .58), (.4, .07, .04), (.85, .6, .45)),
         "x": ((.08, .27, .72), (.55, .78, 1), (.03, .13, .46), (.5, .68, .95)), "y": ((.85, .62, .03), (1, .95, .55), (.58, .38, 0), (1, .9, .55))}
GREY = ((.40, .41, .45), (.88, .9, .95), (.2, .2, .23)); HALO = (.74, .76, .8)

def button(x, k):
    base, light, dark, halo = BALLS[k]; shade(x, ball(x), base, light, dark); text(x, k.upper(), 62, 64, 82, halo, 1.06)
def rounded(x, l, t, r, b, tl, tr, br, bl):
    x.new_path(); q = math.pi / 2
    x.arc(l + tl, t + tl, tl, 2 * q, 3 * q); x.arc(r - tr, t + tr, tr, 3 * q, 4 * q); x.arc(r - br, b - br, br, 0, q); x.arc(l + bl, b - bl, bl, q, 2 * q); x.close_path()
def plate(x, path, s, cy, size):
    path(); x.set_source_rgb(.06, .06, .07); x.set_line_width(7); x.stroke(); shade(x, path, *GREY); text(x, s, 64, cy, size, HALO, .95)
def trigger(x, s):     # tall, one shoulder swept like the real thing
    l = s[0] == "L"; plate(x, lambda: rounded(x, 10, 8, 118, 120, *((62, 26) if l else (26, 62)), 16, 16), s, 70, 56)
def bumper(x, s):      # wide and low
    l = s[0] == "L"; plate(x, lambda: rounded(x, 5, 30, 123, 98, *((40, 14) if l else (14, 40)), 14, 14), s, 65, 54)
def stick(x, s):       # a thumbstick from above: a ring, and the cap
    x.new_path(); x.arc(64, 64, 58, 0, 7); x.set_source_rgb(.06, .06, .07); x.fill()
    x.new_path(); x.arc(64, 64, 52, 0, 7); x.set_source_rgb(.27, .27, .3); x.fill()
    x.new_path(); x.arc(64, 64, 45, 0, 7); x.set_source_rgb(.09, .09, .1); x.fill()
    shade(x, lambda: (x.new_path(), x.arc(64, 64, 41, 0, 7)), *GREY); text(x, s, 64, 64, 58, HALO)
def dpad(x, _):
    def cross():
        a, b, r = 8, 44, 7; pts = [(b, a), (128 - b, a), (128 - b, b), (128 - a, b), (128 - a, 128 - b), (128 - b, 128 - b), (128 - b, 128 - a), (b, 128 - a), (b, 128 - b), (a, 128 - b), (a, b), (b, b)]
        x.new_path(); [x.line_to(*p) for p in pts]; x.close_path()
    x.set_line_join(c.LINE_JOIN_ROUND); cross(); x.set_source_rgb(.06, .06, .07); x.set_line_width(9); x.stroke(); shade(x, cross, *GREY)
    x.set_source_rgb(.05, .05, .06)
    for k in range(4):
        x.save(); x.translate(64, 64); x.rotate(k * math.pi / 2); x.move_to(0, -47); x.line_to(10, -32); x.line_to(-10, -32); x.close_path(); x.fill(); x.restore()

ICONS = {"a": (button, "a"), "b": (button, "b"), "x": (button, "x"), "y": (button, "y"), "rb": (bumper, "RB"), "lb": (bumper, "LB"),
         "lt": (trigger, "LT"), "rt": (trigger, "RT"), "ls": (stick, "L"), "rs": (stick, "R"), "dpad": (dpad, "")}

def render(name):
    s = c.ImageSurface(c.FORMAT_ARGB32, N, N); x = c.Context(s); f, a = ICONS[name]; f(x, a); s.flush(); return bytes(s.get_data())

def straight(px):      # cairo's color is multiplied by alpha; the game's is not
    o = bytearray(px)
    for i in range(0, len(o), 4):
        a = o[i + 3]
        if a: o[i:i + 3] = bytes(min(255, (v * 255 + a // 2) // a) for v in o[i:i + 3])
    return bytes(o)

# The Steam Controller (2026): glossy black plastic, light grey letters, L1 and L2 instead of LB and LT.
INK = (.93, .94, .96)
def glossy(x, path, l=.055, t=.115):
    """Black plastic on a dark game picture: a pale line around it, or it disappears."""
    x.set_line_join(c.LINE_JOIN_ROUND)
    path(); x.set_source_rgba(.02, .02, .03, .9); x.set_line_width(12); x.stroke()
    path(); x.set_source_rgb(.70, .73, .78); x.set_line_width(7); x.stroke()
    path(); g = c.LinearGradient(0, 8, 0, 120); g.add_color_stop_rgb(0, .25, .26, .29); g.add_color_stop_rgb(.5, t, t, t + .015); g.add_color_stop_rgb(1, l, l, l + .01)
    x.set_source(g); x.fill()
    x.save(); path(); x.clip()                                  # the shine: a soft band across the top
    x.new_path(); x.save(); x.translate(64, 12); x.scale(1.5, 1); x.arc(0, 0, 40, 0, 7); x.restore()
    g = c.LinearGradient(0, 8, 0, 54); g.add_color_stop_rgba(0, 1, 1, 1, .34); g.add_color_stop_rgba(1, 1, 1, 1, .03); x.set_source(g); x.fill(); x.restore()
def ink(x, s, cy, size, cx=64, squeeze=1.0):
    x.save(); x.select_font_face("Liberation Sans", c.FONT_SLANT_NORMAL, c.FONT_WEIGHT_BOLD); x.set_font_size(size)
    bx, by, w, h, *_ = x.text_extents(s)
    x.translate(cx, cy); x.scale(squeeze, 1); x.move_to(-bx - w / 2, -by - h / 2); x.text_path(s); x.restore()
    x.set_line_join(c.LINE_JOIN_ROUND); x.set_source_rgba(0, 0, 0, .75); x.set_line_width(7); x.stroke_preserve(); x.set_source_rgb(*INK); x.fill()
def s_button(x, s): glossy(x, lambda: (x.new_path(), x.arc(64, 64, 52, 0, 7))); ink(x, s, 64, 76)
def s_trigger(x, s): l = s[0] == "L"; glossy(x, lambda: rounded(x, 13, 10, 115, 118, *((58, 26) if l else (26, 58)), 18, 18)); ink(x, s, 72, 58)
def s_bumper(x, s): l = s[0] == "L"; glossy(x, lambda: rounded(x, 8, 30, 120, 98, *((40, 14) if l else (14, 40)), 16, 16)); ink(x, s, 65, 54)
def s_stick(x, s):
    glossy(x, lambda: (x.new_path(), x.arc(64, 64, 55, 0, 7)))
    x.new_path(); x.arc(64, 64, 41, 0, 7); g = c.RadialGradient(56, 50, 4, 64, 64, 42); g.add_color_stop_rgb(0, .34, .35, .38); g.add_color_stop_rgb(1, .15, .15, .17)
    x.set_source(g); x.fill_preserve(); x.set_source_rgb(.52, .54, .58); x.set_line_width(3); x.stroke(); ink(x, s, 64, 54)
def s_dpad(x, _):
    def cross():
        a, b, r = 10, 45, 8; e = 128 - a; f = 128 - b; q = math.pi / 2; x.new_path()
        x.arc(b + r, a + r, r, 2 * q, 3 * q); x.arc(f - r, a + r, r, 3 * q, 4 * q); x.line_to(f, b); x.arc(e - r, b + r, r, 3 * q, 4 * q); x.arc(e - r, f - r, r, 0, q); x.line_to(f, f)
        x.arc(f - r, e - r, r, 0, q); x.arc(b + r, e - r, r, q, 2 * q); x.line_to(b, f); x.arc(a + r, f - r, r, q, 2 * q); x.arc(a + r, b + r, r, 2 * q, 3 * q); x.line_to(b, b); x.close_path()
    glossy(x, cross); x.set_source_rgb(*INK)
    for k in range(4):
        x.save(); x.translate(64, 64); x.rotate(k * math.pi / 2); x.move_to(0, -44); x.line_to(9, -30); x.line_to(-9, -30); x.close_path(); x.fill(); x.restore()
ICONS.update({"steam/" + k: v for k, v in {"a": (s_button, "A"), "b": (s_button, "B"), "x": (s_button, "X"), "y": (s_button, "Y"), "rb": (s_bumper, "R1"), "lb": (s_bumper, "L1"),
         "lt": (s_trigger, "L2"), "rt": (s_trigger, "R2"), "ls": (s_stick, "L"), "rs": (s_stick, "R"), "dpad": (s_dpad, "")}.items()})

if __name__ == "__main__":
    os.makedirs(os.path.join(OUT, "steam"), exist_ok=True)
    for k in ICONS:    # TGA type 2, 32 bit BGRA, top row first
        open(os.path.join(OUT, k + ".tga"), "wb").write(struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, N, N, 32, 0x28) + straight(render(k)))
