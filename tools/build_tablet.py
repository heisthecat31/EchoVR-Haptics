"""The arm tablet for EchoTablet.dll: the left tab as MUSIC (Doom-on-EchoVR's TabletMusic page), the TOOLS page
(personal disc + goalie trainer) and the per-player VOLUME controls: canvases + touch boxes -> one package.

    python -B tools/build_tablet.py

Same tablet surgery as Doom-on-EchoVR's TabletMusic/build_music_tab.py (its canvas tools and reference
inputs are read from that checkout; nothing there is written): a MUSIC navigation tab in the free slot left
of the stock icons, a 942 x 528 page, and touch boxes in the level's CR15ButtonInteractCR table. The six
resources go into one engine package (ETPAK container) that EchoTablet.dll embeds and mounts after
the main package, so they replace the stock tablet canvases while the plugin runs and no game file changes.

Writes plugin/echotablet/tablet_tab.h (element indices and button names for the runtime) and
assets/echotablet.pak (RCDATA 301 of EchoTablet.dll).
"""
import os
import shutil
import struct
import sys
import tempfile
from pathlib import Path

import zstandard

# Stock resources the tools build didn't patch (the user-actions canvas) come from the game's own packages.
os.environ.setdefault('ECHOVR_GAME', r"C:\Oculus\Games\Software\Software\ready-at-dawn-echo-arena")
HERE = Path(__file__).resolve().parent.parent
# Sibling checkouts (override with DOOM_ON_ECHOVR / ECHOVR_MAP_EDITOR): the canvas tools and the authoring helpers.
DOOM = Path(os.environ.get('DOOM_ON_ECHOVR', HERE.parent.parent / 'Doom-on-EchoVR'))
MAP_EDITOR = Path(os.environ.get('ECHOVR_MAP_EDITOR', HERE.parent.parent / 'EchoVR-Map-Editor'))
TABLET = DOOM / 'EchoVr-Tablet-Probing'
sys.path.insert(0, str(TABLET))
sys.path.insert(0, str(MAP_EDITOR / 'echo_editor' / 'vendor' / 'authoring'))
sys.path.insert(0, r"J:\EchoVR-Tools-Launcher\lone_echo_blender\scripts")
import echovr_pkg as P  # noqa: E402
from echovr_patch import ManifestFile  # noqa: E402
from canvas_edit import Canvas, u64  # noqa: E402
from build_tools_tab import empty_canvas, ROOT_CANVAS, NAV_CANVAS, LEVEL, ACTOR, PAGE  # noqa: E402

SOURCE = TABLET / 'build/tools_tab'
MID = '48037dc70b0ecab2'
PACKAGE_NAME = 'echotablet_music_v1'
MUSIC = P.sym('echovr_music_arm_page_v1')
BUTTON = P.sym('music_tab_button_v1')

# Page is 942 x 528 at (28,112) inside the 1024 x 768 root canvas (TabletMusic's layout).
BAR_COUNT = 60
BAR_LEFT, BAR_RIGHT, BAR_TOP, BAR_BOTTOM = 24, 918, 220, 238
VOL_COUNT = 12
VOL_LEFT, VOL_RIGHT, VOL_TOP, VOL_BOTTOM = 286, 656, 464, 492
TITLE_CAP, ARTIST_CAP, LINE_CAP = 128, 128, 64
CHIP_RECT = (24, 10, 330, 76)          # the player chip: tap to switch between playing apps
# Order = MUSIC_COMMANDS in echotablet.cpp: prev, play/pause, next, vol -, vol + (then the chip).
CONTROLS = [('prev',    'PREV',  (24, 292, 286, 428),  'transport', 30),
            ('play',    'PLAY',  (306, 292, 636, 428), 'primary',   40),
            ('next',    'NEXT',  (656, 292, 918, 428), 'transport', 30),
            ('voldown', 'VOL -', (24, 442, 262, 514),  'volume',    26),
            ('volup',   'VOL +', (680, 442, 918, 514), 'volume',    26)]
# --- per-player VOLUME: the player page (ui_ar_mp_user_actions, actor UA_ACTOR, 1024 x 768) gets a VOLUME
# option tile in the first grid slot the game leaves free (a copy per slot; the runtime shows one). Pressed, the page's own option grid turns into the volume controls: the stock tiles
# are hidden and ours, built from the page's own tile, icon and label elements, take their slots. The title
# bar (the player) stays. Everything is in that one canvas, so it draws with Echo's own atlas and fonts.
UA_CANVAS = P.sym('ui_ar_mp_user_actions')
UA_ACTOR = 0xbedd89349a5c23f1
UA_SLOT_BUTTONS = [0x2755735736742790 + i for i in range(8)]   # the stock option touch boxes, slots 0..7
VOLUME_STEPS = 20                        # 10% per step, 0..200%
# (key, stock slot, action label, state label, icon sprite name)
VOLUME_TILES = [('down',  0, 'QUIETER', '-10%', 0x233f428d38db6487),
                ('up',    3, 'LOUDER',  '+10%', 'unmute')]   # (BACK leaves volume mode)
VOLUME_METER = (335, 318, 687, 340)       # between QUIETER and LOUDER, under the level
vat_dy = [0.0]                            # how far build_volume moved the controls down (the touch boxes follow)
STOCK_NAMES = ([f'button_{n}_{p}' for n in range(8) for p in ('bg', 'sprite')] +
               [f'option_{n}_{p}' for n in range(8) for p in ('highlight', 'highlight_fg', 'action_label', 'state_label')])
T = dict(background=(.018, .055, .075), chip=(.080, .280, .340), transport=(.060, .215, .275),
         primary=(.095, .620, .700), volume=(.050, .170, .220), track=(.038, .125, .160), dim=(.640, .830, .870),
         bar=((.200, .950, .850), (.350, .650, 1.00)), vol=((.250, .900, .700), (.300, .700, .950)))


def mix(a, b, t):
    return tuple(a[i] + (b[i] - a[i]) * t for i in range(3)) + (1.,)


def build():
    tools = ManifestFile((SOURCE / 'manifests' / MID).read_bytes())

    def resource(t, n):
        a = tools.A[tools.index[t, n]]
        pkg, offset, size, _ = tools.C[a[2] & 0xffffffff]
        path = SOURCE / 'packages' / f'{MID}_{pkg}'
        if not path.exists():               # an unpatched stock resource: the game's own package
            path = P.ROOT / 'packages' / f'{MID}_{pkg}'
        frame = path.read_bytes()[offset:offset + size]
        return zstandard.ZstdDecompressor().decompress(frame)[a[2] >> 32:][:a[3]]

    cv = P.typesym('CUICanvasResource')
    bt = P.typesym('CR15ButtonInteractCR')
    root = Canvas(resource(cv, ROOT_CANVAS))
    nav = Canvas(resource(cv, NAV_CANVAS))
    donor = Canvas(resource(cv, PAGE))
    assert len(root.elements) == 10 and len(nav.elements) == 10
    old_root = [bytes(r) for r in root.elements]
    old_nav = [bytes(r) for r in nav.elements]
    tabrect = (18, 662, 142, 751)          # clear of the leftmost stock icon (hit box at x=170)
    nav.label(donor.elements[1], 'music_tab_label_v1', 'MUSIC', tabrect, 26)

    page = empty_canvas(donor.serialize(), 942, 528)
    struct.pack_into('<Q', page.header, 0, MUSIC)

    def panel(name, rect, color):
        i = page.append(donor.elements[0], name, rect)
        struct.pack_into('<4f', page.elements[i], 0x78, *color)
        return i

    def label(name, text, rect, size, capacity=0, color=None, anchor=.5):
        i = page.label(donor.elements[1], name, text, rect, size, capacity=capacity)
        if color:
            struct.pack_into('<4f', page.elements[i], 0x78, *color)
        struct.pack_into('<f', page.elements[i], 0x9c, anchor)   # text anchor X (canvas_edit notes)
        return i

    def meter(prefix, left, right, top, bottom, count, ramp, gap=2, hidden=True):
        first = len(page.elements)
        pitch = (right - left) / count
        for i in range(count):
            x = left + i * pitch
            k = panel(f'{prefix}_{i:02}_v1', (x, top, x + pitch - gap, bottom), mix(ramp[0], ramp[1], i / max(1, count - 1)))
            if hidden:
                struct.pack_into('<I', page.elements[k], 0x10, 1)
        return first

    at = {}
    panel('music_page_background_v1', (0, 0, 942, 528), T['background'] + (1.,))
    meter('music_accent', 0, 942, 0, 7, 48, T['bar'], gap=0, hidden=False)
    panel('music_source_background_v1', CHIP_RECT, T['chip'] + (1.,))
    at['SOURCE_TEXT'] = label('music_source_label_v1', 'NO PLAYER', CHIP_RECT, 26, LINE_CAP)
    at['TITLE_TEXT'] = label('music_title_label_v1', 'NOTHING PLAYING', (24, 94, 918, 160), 46, TITLE_CAP)
    at['ARTIST_TEXT'] = label('music_artist_label_v1', '', (24, 164, 918, 204), 28, ARTIST_CAP, T['dim'] + (1.,))
    panel('music_progress_track_v1', (BAR_LEFT, BAR_TOP, BAR_RIGHT, BAR_BOTTOM), T['track'] + (1.,))
    at['ELAPSED_TEXT'] = label('music_elapsed_label_v1', '', (24, 246, 320, 278), 22, LINE_CAP, T['dim'] + (1.,), anchor=0.)
    at['TOTAL_TEXT'] = label('music_total_label_v1', '', (622, 246, 918, 278), 22, LINE_CAP, T['dim'] + (1.,), anchor=1.)
    panel('music_volume_track_v1', (VOL_LEFT, VOL_TOP, VOL_RIGHT, VOL_BOTTOM), T['track'] + (1.,))
    for key, text, rect, role, size in CONTROLS:
        panel(f'music_{key}_background_v1', rect, T[role] + (1.,))
        index = label(f'music_{key}_label_v1', text, rect, size, LINE_CAP)
        if key == 'play':
            at['PLAY_TEXT'] = index
    at['BAR_FIRST'] = meter('music_progress', BAR_LEFT, BAR_RIGHT, BAR_TOP, BAR_BOTTOM, BAR_COUNT, T['bar'], gap=1)
    at['VOL_FIRST'] = meter('music_volume', VOL_LEFT, VOL_RIGHT, VOL_TOP, VOL_BOTTOM, VOL_COUNT, T['vol'])

    tpage = Canvas(resource(cv, PAGE))                     # the TOOLS page as Doom-on-EchoVR built it
    assert len(tpage.elements) == 8

    child = root.append(root.elements[7], 'music_page_child_v1', (28, 112, 970, 640), hidden=True)
    struct.pack_into('<Q', root.elements[child], 0x78, MUSIC)
    struct.pack_into('<2I', page.header, 0x2c, 3072, 4608)   # the music/Doom page's proven draw budget
    struct.pack_into('<2I', root.header, 0x2c, 264, 396)
    struct.pack_into('<2I', nav.header, 0x2c, 576, 864)
    for canvas in (root, nav, page):
        fit_header(canvas)                                  # (only ever raises the counts)
        canvas.validate()
    assert [bytes(r) for r in root.elements[:10]] == old_root
    assert [bytes(r) for r in nav.elements[:10]] == old_nav

    ua, vat = build_volume(resource(cv, UA_CANVAS), donor)

    original = resource(bt, LEVEL)
    stride, rows = P.parse_cr(original)
    assert stride == 296
    source = next(r for r in rows if u64(r, 8) == ACTOR and u64(r, 0) == 0x275876572b742791)
    for row in rows:
        if u64(row, 8) != ACTOR or not 0x275876572b742791 <= u64(row, 0) <= 0x275876572b742794:
            continue
        x, y = struct.unpack_from('<2f', row, 0x80)
        w, h = struct.unpack_from('<2f', row, 0x9c)
        s = 1024 / .3
        r = ((x - w) * s, (-y - h) * s, (x + w) * s, (-y + h) * s)
        assert tabrect[2] <= r[0] or tabrect[0] >= r[2] or tabrect[3] <= r[1] or tabrect[1] >= r[3], ('overlaps a stock tab', r)
    s = .3 / 1024

    def hitbox(name, rect, offset):
        row = bytearray(source)
        struct.pack_into('<Q', row, 0, P.sym(name))
        x0, y0, x1, y1 = rect
        if offset:
            x0 += 28; x1 += 28; y0 += 112; y1 += 112
        struct.pack_into('<2f', row, 0x80, (x0 + x1) / 2 * s, -(y0 + y1) / 2 * s)
        struct.pack_into('<2f', row, 0x9c, (x1 - x0) / 2 * s, (y1 - y0) / 2 * s)
        rows.append(bytes(row))

    hitbox('music_tab_button_v1', tabrect, False)
    for key, _, rect, _, _ in CONTROLS:
        hitbox(f'music_{key}_button_v1', rect, True)
    hitbox('music_source_button_v1', CHIP_RECT, True)

    # The player page's touch boxes are on its own actor, in its own 1024 x 768 canvas (same 0.3 m tablet).
    def ua_hitbox(name, like, rect=None):
        """A touch box cloned from a stock one (same Z, rotation, press feedback); its place, or rect's."""
        row = bytearray(next(r for r in rows if u64(r, 8) == UA_ACTOR and u64(r, 0) == like))
        struct.pack_into('<Q', row, 0, P.sym(name))
        if rect:
            x0, y0, x1, y1 = rect
            struct.pack_into('<2f', row, 0x80, (x0 + x1) / 2 * s, -(y0 + y1) / 2 * s)
            struct.pack_into('<2f', row, 0x9c, (x1 - x0) / 2 * s, (y1 - y0) / 2 * s)
        rows.append(bytes(row))

    # Each on its tile's own rect: the stock box for slot 7 isn't over slot 7's tile (it sits on slot 5).
    tile = lambda slot: struct.unpack_from('<4f', next(r for r in ua.elements if u64(r, 0) == P.sym(f'button_{slot}_bg')), 0x34)
    for slot in range(8):                       # VOLUME in each grid slot
        ua_hitbox(f'volume_open_{slot}_button_v1', UA_SLOT_BUTTONS[slot], tile(slot))
    for key, slot, _, _, _ in VOLUME_TILES:                # on the volume tiles, where build_volume centred them
        x0, y0, x1, y1 = tile(slot)
        ua_hitbox(f'volume_{key}_button_v1', UA_SLOT_BUTTONS[slot], (x0, y0 + vat_dy[0], x1, y1 + vat_dy[0]))
    from canvas_edit import descriptor
    header = bytearray(original[:56])
    descriptor(header, 0, len(rows), stride)
    buttons = bytes(header) + b''.join(rows)
    assert buttons[56:len(original)] == original[56:]      # every stock row byte-identical

    resources = {(cv, ROOT_CANVAS): root.serialize(), (cv, NAV_CANVAS): nav.serialize(),
                 (cv, PAGE): tpage.serialize(), (bt, LEVEL): buttons, (cv, MUSIC): page.serialize(),
                 (cv, UA_CANVAS): ua.serialize()}
    package(resources)

    # Every canvas the package ships, for tools/render_tablet.py.
    shots = HERE / 'build' / 'tablet'
    if shots.exists():
        for old in shots.glob('*.canvas'):
            old.unlink()
    shots.mkdir(parents=True, exist_ok=True)
    for (t, n), data in resources.items():
        if t == cv:
            (shots / f'{n:016x}.canvas').write_bytes(data)

    gen = HERE / 'plugin' / 'echotablet' / 'tablet_tab.h'
    gen.parent.mkdir(parents=True, exist_ok=True)
    lines = ['// Generated by tools/build_tablet.py',
             f'constexpr U MUSIC_TAB=0x{BUTTON:016x}, MUSIC_MARKER=0x{P.sym("music_page_background_v1"):016x};',
             f'constexpr U TABLET_PACKAGE=0x{int(P.sym(PACKAGE_NAME)):016x};',
             f'constexpr unsigned MUSIC_ELEMENTS={len(page.elements)};',
             'constexpr unsigned ' + ','.join(f'MUSIC_{k}={v}' for k, v in sorted(at.items())) + ';',
             f'constexpr unsigned MUSIC_BAR_COUNT={BAR_COUNT},MUSIC_VOL_COUNT={VOL_COUNT};',
             f'constexpr unsigned MUSIC_TITLE_CAP={TITLE_CAP},MUSIC_ARTIST_CAP={ARTIST_CAP},MUSIC_LINE_CAP={LINE_CAP};',
             f'constexpr unsigned TOOLS_ELEMENTS={len(tpage.elements)};',
             '// Order matches MUSIC_COMMANDS in echotablet.cpp: prev, play/pause, next, vol -, vol +, player chip.',
             'constexpr U MUSIC_BUTTONS[]={' + ','.join(f'0x{P.sym(f"music_{key}_button_v1"):016x}'
                                                       for key, _, _, _, _ in CONTROLS)
             + f',0x{P.sym("music_source_button_v1"):016x}' + '};',
             '// Per-player volume: the player page (ui_ar_mp_user_actions) and the volume controls in its option grid.',
             f'constexpr U UA_ACTOR=0x{UA_ACTOR:016x}, UA_MARKER=0x{P.sym("bgpanel"):016x};',
             '// VOLUME in grid slot 0..7, and the stock option boxes of those slots',
             'constexpr U VOLUME_OPENS[]={' + ','.join(f'0x{P.sym(f"volume_open_{n}_button_v1"):016x}' for n in range(8)) + '};',
             'constexpr U UA_SLOT_BUTTONS[]={' + ','.join(f'0x{b:016x}' for b in UA_SLOT_BUTTONS) + '};',
             f'constexpr unsigned UA_ELEMENTS={len(ua.elements)};',
             'constexpr unsigned ' + ','.join(f'{k}={v}' for k, v in sorted(vat.items()) if k != 'UA_HIDE') + ';',
             'constexpr unsigned UA_HIDE[]={' + ','.join(map(str, vat['UA_HIDE'])) + '};',
             f'constexpr unsigned VOLUME_STEPS={VOLUME_STEPS};',
             '// Order matches the VOLUME_* button actions in echotablet.cpp: down, up.',
             'constexpr U VOLUME_BUTTONS[]={' + ','.join(f'0x{P.sym(f"volume_{key}_button_v1"):016x}'
                                                        for key, _, _, _, _ in VOLUME_TILES) + '};']
    gen.write_text('\n'.join(lines) + '\n', newline='\n')
    print(f'MUSIC tab: {len(page.elements)} page elements, {len(CONTROLS) + 2} touch boxes, stock tabs and buttons '
          f'kept -> {gen}')


def fit_header(c):
    """Header counts the engine sizes per-instance buffers from, recomputed for the edited canvas.

    +0x28: texture-backed elements (sprites, masks, kind 8): the instance's texture list (+0x2d8) is allocated
    at this size and can't grow (growing it writes through a null allocator: the crash at 0x1414f4bb9).
    +0x2c/+0x30: the draw budget, 4 vertices / 6 indices per quad; a quad per sprite or panel and per glyph
    of text capacity. Every stock canvas checks out against both (ui_ar_mp_user_actions: 40; 616 quads)."""
    kinds = [struct.unpack_from('<I', r, 8)[0] for r in c.elements]
    textures = sum(k in (3, 4, 8) for k in kinds)
    quads = sum(k in (2, 3) for k in kinds) + len(c.text)
    old = struct.unpack_from('<3I', c.header, 0x28)
    struct.pack_into('<I', c.header, 0x28, max(old[0], textures))
    struct.pack_into('<2I', c.header, 0x2c, max(old[1], 4 * quads), max(old[2], 6 * quads))


def build_volume(ua_data, donor):
    """The player page with a VOLUME tile per grid slot and, hidden, the volume controls in its option grid."""
    ua = Canvas(ua_data)
    assert len(ua.elements) == 59, 'unexpected player page layout'
    old = [bytes(r) for r in ua.elements]
    names = {u64(r, 0): i for i, r in enumerate(ua.elements)}
    idx = lambda n: names[P.sym(n)]
    sprites = {}
    for k in range(len(ua.atlas) // 24):
        sym, *uv = struct.unpack_from('<Q4f', ua.atlas, k * 24)
        sprites.setdefault(sym, uv)
    sprite_uv = lambda name: sprites[name if isinstance(name, int) else P.sym(name)]
    vat = {'UA_TITLE': idx('title')}
    # the stock option grid (tiles, icons, highlights, labels): hidden in volume mode, put back after
    hide = [i for i, r in enumerate(ua.elements) if (lambda n: n.startswith(('button_', 'option_')))(
        next((k for k in STOCK_NAMES if P.sym(k) == u64(r, 0)), ''))]

    def text(template, name, value, rect, size=None, anchor=None, capacity=LINE_CAP):
        t = ua.elements[template]
        i = ua.label(t, name, value, rect, size or struct.unpack_from('<H', t, 0xa4)[0], hidden=True, capacity=capacity)
        ua.elements[i][0x78:0x88] = t[0x78:0x88]                 # the stock label colour, not label()'s white
        ua.elements[i][0x9c:0xa4] = t[0x9c:0xa4] if anchor is None else struct.pack('<2f', *anchor)
        return i

    def sprite(template, name, rect, uv=None, parent=-1):
        i = ua.append(ua.elements[template], name, rect, parent=parent, hidden=True)
        if uv:
            struct.pack_into('<4f', ua.elements[i], 0x90, *uv)
        return i

    # VOLUME as an option: in each slot a tile, its icon and its action label, built from that slot's own.
    # Each is 3 elements from UA_OPEN_FIRST + 3 * slot: tile, icon, label.
    vat['UA_OPEN_FIRST'] = len(ua.elements)
    for slot in range(8):
        bg, fg, al = idx(f'button_{slot}_bg'), idx(f'button_{slot}_sprite'), idx(f'option_{slot}_action_label')
        tile = sprite(bg, f'volume_open_{slot}_tile_v1', struct.unpack_from('<4f', ua.elements[bg], 0x34))
        sprite(fg, f'volume_open_{slot}_icon_v1', struct.unpack_from('<4f', ua.elements[fg], 0x34), sprite_uv('unmute'),
               parent=tile)
        text(al, f'volume_open_{slot}_label_v1', 'VOLUME', struct.unpack_from('<4f', ua.elements[al], 0x34))
        assert len(ua.elements) == vat['UA_OPEN_FIRST'] + 3 * (slot + 1)

    # the controls: from here to the end, all shown together in volume mode
    vat['VOL_FIRST'] = len(ua.elements)
    for key, slot, action, state, icon in VOLUME_TILES:
        bg, fg = idx(f'button_{slot}_bg'), idx(f'button_{slot}_sprite')
        tile = sprite(bg, f'volume_{key}_tile_v1', struct.unpack_from('<4f', ua.elements[bg], 0x34))
        rect = struct.unpack_from('<4f', ua.elements[fg], 0x34)
        vat[f'VOL_{key.upper()}_ICON'] = sprite(fg, f'volume_{key}_icon_v1', rect, sprite_uv(icon), parent=tile)
        al = idx(f'option_{slot}_action_label')
        vat[f'VOL_{key.upper()}_ACTION'] = text(al, f'volume_{key}_action_v1', action,
                                                struct.unpack_from('<4f', ua.elements[al], 0x34))
        st = idx(f'option_{slot}_state_label')
        vat[f'VOL_{key.upper()}_STATE'] = text(st, f'volume_{key}_state_v1', state,
                                               struct.unpack_from('<4f', ua.elements[st], 0x34), capacity=16)
    # the level between QUIETER and LOUDER: "VOLUME" as an action label, the level in the title's style
    vat['VOL_HEADING'] = text(idx('option_1_action_label'), 'volume_heading_v1', 'VOLUME', (319, 147, 703, 190),
                              anchor=(.5, .5))
    vat['VOL_LEVEL_TEXT'] = text(idx('title'), 'volume_level_v1', '100%', (319, 196, 703, 300), size=96,
                                 anchor=(.5, .5), capacity=16)
    tile_color = struct.unpack_from('<4f', ua.elements[idx('button_0_bg')], 0x78)
    label_color = struct.unpack_from('<4f', ua.elements[idx('option_0_action_label')], 0x78)
    left, top, right, bottom = VOLUME_METER

    def bar(name, rect, color):
        i = ua.append(donor.elements[0], name, rect, hidden=True)
        struct.pack_into('<4f', ua.elements[i], 0x78, *color)
        return i

    bar('volume_meter_track_v1', (left - 4, top - 4, right + 4, bottom + 4), (.06, .07, .08, 1.))
    pitch = (right - left) / VOLUME_STEPS
    vat['VOL_METER_FIRST'] = len(ua.elements)
    for i in range(VOLUME_STEPS):
        x = left + i * pitch
        bar(f'volume_step_{i:02}_v1', (x, top, x + pitch - 3, bottom),
            tuple(tile_color[:3]) + (1.,) if i < VOLUME_STEPS // 2 else (.93, .62, .20, 1.))
    x = left + pitch * VOLUME_STEPS / 2 - 1.5                     # 100%: the stock level
    bar('volume_tick_100_v1', (x - 1, top - 10, x + 1, bottom + 10), tuple(label_color[:3]) + (1.,))
    vat['VOL_LAST'] = len(ua.elements) - 1
    # The controls were laid out on the grid's top row; centre them in the whole grid (top row's labels down to
    # the bottom row's state labels). Children (the icons) move with their tiles.
    rect = lambda n: struct.unpack_from('<4f', ua.elements[idx(n)], 0x34)
    top = min(rect('option_0_action_label')[1], rect('button_0_bg')[1])
    row_bottom = max(rect('option_0_state_label')[3], rect('button_0_bg')[3])
    grid_bottom = max(rect('option_4_state_label')[3], rect('button_4_bg')[3])
    dy = (grid_bottom - row_bottom) / 2
    for i in range(vat['VOL_FIRST'], vat['VOL_LAST'] + 1):
        if struct.unpack_from('<i', ua.elements[i], 0x5c)[0] < 0:
            x0, y0, x1, y1 = struct.unpack_from('<4f', ua.elements[i], 0x34)
            struct.pack_into('<4f', ua.elements[i], 0x34, x0, y0 + dy, x1, y1 + dy)
    vat_dy[0] = dy
    fit_header(ua)
    ua.validate()
    assert [bytes(r) for r in ua.elements[:59]] == old
    assert len(hide) == len(STOCK_NAMES) == 48 and vat['UA_TITLE'] not in hide
    vat['UA_HIDE'] = hide
    return ua, vat


def package(resources):
    """The six resources as one engine package (the ETPAK container the runtime unpacks)."""
    import rad_archive_tool
    h = int(P.sym(PACKAGE_NAME))
    work = Path(tempfile.mkdtemp(prefix='etpack'))
    stage = work / 'stage' / f'0x{h:016X}'
    for (t, n), data in resources.items():
        d = stage / f'0x{t:016X}'
        d.mkdir(parents=True, exist_ok=True)
        (d / f'0x{n:016X}.bin').write_bytes(data)
    rad_archive_tool.repack_archive(str(work / 'stage'), str(work / 'datadir'), None)
    win10 = work / 'datadir' / 'rad15' / 'win10'
    files = []
    for sub in ('manifests', 'packages'):
        for p in sorted((win10 / sub).iterdir()):
            stem, _, part = p.name.partition('_')
            files.append((sub, f'{int(stem, 16):016x}' + (f'_{part}' if part else ''), p))
    out = HERE / 'assets' / 'echotablet.pak'
    out.parent.mkdir(parents=True, exist_ok=True)
    with open(out, 'wb') as o:
        o.write(b'ETPAK\x02\0\0' + struct.pack('<QQI', h, 0, len(files)))
        for sub, name, p in files:
            nm = f'{sub}/{name}'.encode()
            o.write(struct.pack('<H', len(nm)) + nm + struct.pack('<Q', p.stat().st_size))
        o.write(struct.pack('<I', len(resources)) + b''.join(struct.pack('<QQ', t, n) for t, n in resources))
        for _, _, p in files:
            o.write(p.read_bytes())
    shutil.rmtree(work, ignore_errors=True)
    print(f'{out}: package {PACKAGE_NAME} = {h:016x}, {len(resources)} resources, {out.stat().st_size} bytes')


if __name__ == '__main__':
    build()
