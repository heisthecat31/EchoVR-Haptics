"""Render the arm tablet as Echo would draw it, from the canvases EchoTablet.dll ships, before testing in game.

    python -B tools/render_tablet.py            (after python -B tools/build_tablet.py)

Canvases come from build/tablet (what build_tablet.py packed) and otherwise the game's own packages; sprites
are cut from the game's BC7 atlases. So rects, colours, sprites, hidden flags, child canvases, masks and text
anchoring are the real data. Only the typeface (Bahnschrift) and runtime text are stand-ins: each scene fills
the slots the game's scripts or EchoTablet.dll would write. Writes build/tablet/renders/*.png and sheet.png.
"""
import os
import re
import struct
import sys
from pathlib import Path

os.environ.setdefault('ECHOVR_GAME', r"C:\Oculus\Games\Software\Software\ready-at-dawn-echo-arena")
HERE = Path(__file__).resolve().parent.parent
sys.path.insert(0, r"J:\EchoVR-Tools-Launcher\Doom-on-EchoVR\EchoVr-Tablet-Probing")
import echovr_pkg as P  # noqa: E402
from echovr_patch import Patcher  # noqa: E402
from canvas_edit import Canvas, u64  # noqa: E402
import texture2ddecoder  # noqa: E402
from PIL import Image, ImageDraw, ImageFont  # noqa: E402

BUILD = HERE / 'build' / 'tablet'
OUT = BUILD / 'renders'
TEXT, PANEL, SPRITE, MASK, CHILD = 1, 2, 3, 4, 7
CV = P.typesym('CUICanvasResource')
TEX, TEX_GPU = 0x4A4C32C49300B8A0, 0xBEAC1969CB7B8861
FONT = r"C:\Windows\Fonts\bahnschrift.ttf"
ROOT, LIST, ENTRY, UA = (P.sym(n) for n in ('ui_ar_mp_tablet', 'ui_ar_lobby_list', 'ui_ar_lobby_list_entry',
                                           'ui_ar_mp_user_actions'))
GEN = dict(l.split('=') for l in (HERE / 'plugin/echotablet/tablet_tab.h').read_text().replace(';', ',').replace(
    'constexpr unsigned ', ',').replace('\n', ',').split(',') if '=' in l and '{' not in l and 'U ' not in l)
K = {k.strip(): int(v) for k, v in GEN.items() if v.strip().isdigit()}

stock = Patcher().stock
canvases, textures = {}, {}


def canvas(sym):
    if sym not in canvases:
        built = BUILD / f'{sym:016x}.canvas'
        data = built.read_bytes() if built.exists() else stock.get(CV, sym)
        canvases[sym] = Canvas(data) if data else None
    return canvases[sym]


def texture(sym):
    if sym not in textures:
        cpu, gpu = stock.get(TEX, sym), stock.get(TEX_GPU, sym)
        img = None
        if cpu and gpu:
            w, h = struct.unpack_from('<2I', cpu, 0xc4)
            fmt = struct.unpack_from('<I', cpu, 0xd8)[0]
            body = gpu[148:]
            decode = {71: texture2ddecoder.decode_bc1, 70: texture2ddecoder.decode_bc1, 72: texture2ddecoder.decode_bc1,
                      77: texture2ddecoder.decode_bc3, 78: texture2ddecoder.decode_bc3,
                      98: texture2ddecoder.decode_bc7, 99: texture2ddecoder.decode_bc7}.get(fmt)
            if decode:
                img = Image.frombytes('RGBA', (w, h), decode(body, w, h), 'raw', 'BGRA')
        textures[sym] = img
    return textures[sym]


def strings(c):
    out = {}
    for i, row in enumerate(c.elements):
        if struct.unpack_from('<I', row, 8)[0] != TEXT:
            continue
        slot, cap = struct.unpack_from('<II', row, 0x90)
        start = struct.unpack_from('<I', c.string_offsets, slot * 4)[0]
        out[i] = bytes(c.text[start:start + cap]).split(b'\0')[0].decode('utf-8', 'replace')
    return out


def clip_box(a, b):
    box = tuple(round(v) for v in (max(a[0], b[0]), max(a[1], b[1]), min(a[2], b[2]), min(a[3], b[3])))
    return box if box[0] < box[2] and box[1] < box[3] else None


def blit(dst, img, x, y, clip):
    """Alpha-composite img at (x, y) onto dst, cut to clip (all in dst pixels)."""
    x, y = round(x), round(y)
    box = clip_box((x, y, x + img.width, y + img.height), clip)
    if not box:
        return
    part = img.crop((box[0] - x, box[1] - y, box[2] - x, box[3] - y))
    dst.alpha_composite(part, (box[0], box[1]))


def rgba(row, alpha=1.):
    r, g, b, a = struct.unpack_from('<4f', row, 0x78)
    return tuple(min(255, max(0, round(v * 255))) for v in (r, g, b, a * alpha))


def draw(dst, sym, ox, oy, sx, sy, clip, scene, path=()):
    c = canvas(sym)
    if c is None:
        return
    literal = strings(c)
    abs_rect = {}
    clip_of = {}
    for i, row in enumerate(c.elements):
        kind = struct.unpack_from('<I', row, 8)[0]
        visible = not struct.unpack_from('<I', row, 0x10)[0]
        visible = scene.visible(sym, path, i, visible)
        parent = struct.unpack_from('<i', row, 0x5c)[0]
        x0, y0, x1, y1 = struct.unpack_from('<4f', row, 0x34)
        if parent >= 0:
            px, py = abs_rect[parent][:2]
            x0, x1, y0, y1 = x0 + px, x1 + px, y0 + py, y1 + py
            visible = visible and abs_rect[parent][4]
        abs_rect[i] = (x0, y0, x1, y1, visible)
        here = clip_of.get(parent, clip) if parent >= 0 else clip
        X0, Y0, X1, Y1 = ox + x0 * sx, oy + y0 * sy, ox + x1 * sx, oy + y1 * sy
        if kind == MASK:
            clip_of[i] = clip_box(here, (X0, Y0, X1, Y1)) or (0, 0, 0, 0)
        if not visible or X1 - X0 < 1 or Y1 - Y0 < 1:
            continue
        w, h = max(1, round(X1 - X0)), max(1, round(Y1 - Y0))
        if kind == PANEL:
            blit(dst, Image.new('RGBA', (w, h), rgba(row)), X0, Y0, here)
        elif kind == SPRITE:
            atlas = texture(u64(row, 0x88))
            if atlas is None:
                continue
            u0, v0, u1, v1 = scene.uv(sym, path, i, struct.unpack_from('<4f', row, 0x90))
            part = atlas.crop((round(u0 * atlas.width), round(v0 * atlas.height),
                               max(round(u1 * atlas.width), round(u0 * atlas.width) + 1),
                               max(round(v1 * atlas.height), round(v0 * atlas.height) + 1))).resize((w, h), Image.LANCZOS)
            tint = Image.new('RGBA', (w, h), rgba(row))
            from PIL import ImageChops
            blit(dst, ImageChops.multiply(part, tint), X0, Y0, here)
        elif kind == TEXT:
            text = scene.text(sym, path, i, literal.get(i, ''))
            if not text:
                continue
            size = struct.unpack_from('<H', row, 0xa4)[0] * sy
            ax, ay = struct.unpack_from('<2f', row, 0x9c)
            font = ImageFont.truetype(FONT, max(6, round(size * .92)))
            layer = Image.new('RGBA', dst.size, (0, 0, 0, 0))
            anchor = ('l' if ax < .25 else 'r' if ax > .75 else 'm') + ('t' if ay < .25 else 'b' if ay > .75 else 'm')
            ImageDraw.Draw(layer).text((X0 + (X1 - X0) * ax, Y0 + (Y1 - Y0) * ay), text, font=font,
                                       fill=scene.color(sym, path, i, rgba(row)), anchor=anchor)
            box = clip_box(here, (0, 0) + dst.size)
            if box:
                dst.alpha_composite(layer.crop(box), box[:2])
        elif kind == CHILD:
            child = canvas(u64(row, 0x78))
            if child is None:
                continue
            cw, ch = struct.unpack_from('<2I', child.header, 0xc)
            sub = clip_box(here, (X0, Y0, X1, Y1))
            if sub:
                draw(dst, u64(row, 0x78), X0, Y0, (X1 - X0) / cw * 1, (Y1 - Y0) / ch * 1, sub, scene, path + (i,))


class Scene:
    """What the game's scripts and EchoTablet.dll would have set: shown elements and runtime text."""
    def __init__(self, name, caption, top, shown=None, hidden=None, texts=None, colors=None, uvs=None):
        self.name, self.caption, self.top, self.uvs = name, caption, top, uvs or {}
        self.shown, self.hidden = shown or set(), hidden or set()
        self.texts, self.colors = texts or {}, colors or {}

    def key(self, sym, path, i):
        return [(sym, path, i), (sym, i)]

    def visible(self, sym, path, i, default):
        for k in self.key(sym, path, i):
            if k in self.hidden:
                return False
            if k in self.shown:
                return True
        return default

    def text(self, sym, path, i, default):
        for k in self.key(sym, path, i):
            if k in self.texts:
                return self.texts[k]
        return default

    def uv(self, sym, path, i, default):
        for k in self.key(sym, path, i):
            if k in self.uvs:
                return self.uvs[k]
        return default

    def color(self, sym, path, i, default):
        for k in self.key(sym, path, i):
            if k in self.colors:
                return self.colors[k]
        return default


def render(scene):
    img = Image.new('RGBA', (1024, 768), (8, 10, 14, 255))
    draw(img, scene.top, 0, 0, 1, 1, (0, 0, 1024, 768), scene)
    return img


def sprite_uvs(c):
    out = {}
    for k in range(len(c.atlas) // 24):
        sym, *uv = struct.unpack_from('<Q4f', c.atlas, k * 24)
        out.setdefault(sym, tuple(uv))
    return out


def player_page(name, volume=None):
    """The player page (ui_ar_mp_user_actions) the way the lobby list opens it, with EchoTablet's additions.

    The six stock options and their icons are what the game's script would show for a lobby member."""
    ua = canvas(UA)
    names = {u64(r, 0): i for i, r in enumerate(ua.elements)}
    uvs = sprite_uvs(ua)
    shown, texts, uv = set(), {(UA, K['UA_TITLE']): name}, {}
    options = [('MUTE', 'OFF', 'mute'), ('GHOST', 'OFF', 'ghost'), ('ADD FRIEND', '', 'add_friend'),
               ('INVITE', '', 'invite'), ('KICK', '', 'votekick'), ('BLOCK', '', 'cancel_button')]
    for n, (action, state, icon) in enumerate(options):
        shown.add((UA, names[P.sym(f'option_{n}_action_label')]))
        texts[(UA, names[P.sym(f'option_{n}_action_label')])] = action
        uv[(UA, names[P.sym(f'button_{n}_sprite')])] = uvs[P.sym(icon)]
        if state:
            shown.add((UA, names[P.sym(f'option_{n}_state_label')]))
            texts[(UA, names[P.sym(f'option_{n}_state_label')])] = state
    hidden = {(UA, names[P.sym(f'button_{n}_{p}')]) for n in range(len(options), 8) for p in ('bg', 'sprite')}
    # VOLUME in the first slot the game leaves free (here slot 6: a lobby member has six options)
    shown |= {(UA, K['UA_OPEN_FIRST'] + 3 * len(options) + k) for k in range(3)}
    if volume is not None:
        # what EchoTablet.dll does in volume mode: the stock grid hidden, ours shown in its slots
        hide = [int(v) for v in re.search(r'UA_HIDE\[\]=\{([^}]*)\}', (HERE / 'plugin/echotablet/tablet_tab.h').read_text()).group(1).split(',')]
        hidden = {(UA, i) for i in hide}
        shown = {(UA, i) for i in range(K['VOL_FIRST'], K['VOL_LAST'] + 1)}
        texts[(UA, K['VOL_LEVEL_TEXT'])] = f'{volume}%'
        lit = volume // 10
        for i in range(K['VOLUME_STEPS']):
            key = (UA, K['VOL_METER_FIRST'] + i)
            if i >= lit:
                shown.discard(key)
                hidden.add(key)
    return shown, hidden, texts, uv


def scenes():
    out = []
    # 1. stock lobby list (tablet page 2), for reference: the list child of the root, five entries
    root = canvas(ROOT)
    rnames = {u64(r, 0): i for i, r in enumerate(root.elements)}
    shown = {(ROOT, rnames[P.sym('list')]), (ROOT, rnames[P.sym('ui_ar_tablet_bg_mp')])}
    hidden = {(ROOT, rnames[P.sym('entry_playerstat')])}
    # the title bar's colour and text are set by the game's script at runtime: stand-ins here
    lab = rnames[P.sym('ui_ar_tablet_label')]
    label_sym = u64(root.elements[lab], 0x78)
    texts = {(label_sym, (lab,), 1): 'LOBBY'}
    hidden.add((label_sym, (lab,), 0))
    entry = canvas(ENTRY)
    en = {u64(r, 0): i for i, r in enumerate(entry.elements)}
    players = [('ORANGEJUICE', 'ORANGE TEAM'), ('BLUEBERRY_99', 'BLUE TEAM'), ('NOVA', 'BLUE TEAM'),
               ('KESTREL', 'ORANGE TEAM'), ('SPECTRE', 'SPECTATOR')]
    li = rnames[P.sym('list')]
    for n, (p, team) in enumerate(players):
        path = (li, n)
        texts[(ENTRY, path, en[P.sym('title')])] = p
        texts[(ENTRY, path, en[P.sym('description')])] = team
    for nm in ('new_bg', 'new_standard_trim_tl', 'new_standard_trim_tr', 'new_standard_trim_bl',
               'new_standard_trim_br', 'new_icon', 'selection', 'user_icons_1', 'user_icons_2', 'user_icons_3'):
        hidden.add((ENTRY, en[P.sym(nm)]))
    out.append(Scene('1_lobby_list', 'Page 2, the lobby list (stock, unchanged): tap a player', ROOT, shown, hidden, texts))
    # 2. the player page with the new VOLUME option
    s, h, t, u = player_page('BLUEBERRY_99')
    out.append(Scene('2_player_page', 'The player page: VOLUME as an option tile in the free slot', UA, s, h, t, uvs=u))
    # 3. volume mode, 80%
    s, h, t, u = player_page('BLUEBERRY_99', volume=80)
    out.append(Scene('3_volume_80', 'VOLUME pressed: the grid becomes the volume controls (80%)', UA, s, h, t, uvs=u))
    s, h, t, u = player_page('BLUEBERRY_99', volume=150)
    out.append(Scene('4_volume_150', 'LOUDER up to 150%', UA, s, h, t, uvs=u))
    # 5, 6. the TOOLS and MUSIC pages, as EchoTablet.dll draws them
    for name, caption, child in (('5_tools', 'TOOLS: goalie trainer, personal disc', 7),
                                 ('6_music', 'MUSIC: the playing app, track, progress, transport and volume', 10)):
        shown = {(ROOT, child), (ROOT, 8), (ROOT, 9)}
        hidden = {(ROOT, 0), (ROOT, 1), (ROOT, 3), (ROOT, 17 - child)}
        texts = {(ROOT, 9): 'MUSIC' if child == 10 else 'TOOLS'}
        music = u64(root.elements[10], 0x78)
        page = u64(root.elements[7], 0x78)
        texts.update({(page, 4): 'GOALIE TRAINER: OFF', (page, 6): 'PERSONAL DISC: ON',
                      (page, 7): 'ARENA ONLY | 60 SECOND SESSIONS'})
        texts.update({(music, K['MUSIC_SOURCE_TEXT']): 'SPOTIFY', (music, K['MUSIC_TITLE_TEXT']): 'MIDNIGHT CITY',
                      (music, K['MUSIC_ARTIST_TEXT']): 'M83', (music, K['MUSIC_PLAY_TEXT']): 'PAUSE',
                      (music, K['MUSIC_ELAPSED_TEXT']): '1:23', (music, K['MUSIC_TOTAL_TEXT']): '4:03'})
        shown |= {(music, K['MUSIC_BAR_FIRST'] + i) for i in range(21)}
        shown |= {(music, K['MUSIC_VOL_FIRST'] + i) for i in range(8)}
        out.append(Scene(name, caption, ROOT, shown, hidden, texts))
    return out


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    shots = []
    for scene in scenes():
        img = render(scene)
        img.convert('RGB').save(OUT / f'{scene.name}.png')
        shots.append((scene, img))
        print('Wrote', OUT / f'{scene.name}.png')
    # one sheet: two per row, captions above
    cols, w, h, pad, cap = 2, 1024, 768, 24, 44
    rows = (len(shots) + cols - 1) // cols
    sheet = Image.new('RGB', (cols * (w + pad) + pad, rows * (h + cap + pad) + pad), (21, 24, 28))
    d = ImageDraw.Draw(sheet)
    font = ImageFont.truetype(FONT, 26)
    for n, (scene, img) in enumerate(shots):
        x, y = pad + (n % cols) * (w + pad), pad + (n // cols) * (h + cap + pad)
        d.text((x, y + 4), f'{n + 1}. {scene.caption}', font=font, fill=(200, 210, 220))
        sheet.paste(img.convert('RGB'), (x, y + cap))
    sheet.save(OUT / 'sheet.png')
    print('Wrote', OUT / 'sheet.png')


if __name__ == '__main__':
    main()
