#!/usr/bin/env python3
# FR : Mesure les lettres des étiquettes d'options de Budokai 2 et 3 et écrit leurs coordonnées pour la page graphique (DEC-193).
"""Letter coordinates for the graphics page of Dragon Ball Z Budokai 2 and 3
(DEC-193), like tools/dbz_latin_glyphs.py for the first game.

  tools/dbz23_glyphs.py DISC.iso .. > games/dbz_budokai/dbz23_letters.inc

Reads (never writes) the options label archive (#AMT) of every language of
the discs given, cuts the letters of the labels whose text is known (TEXTS)
and writes where each letter is: texture, columns, baseline row. Only numbers
are written: the pictures are composed in the game's memory at run time from
its own textures. A label of the page whose letters are not all found is
reported; the page then draws it in capitals."""
import os
import struct
import sys

# DATA_xxx.AFS of the disc -> language; entry of the label archive
GAMES = {
    2: {'UK': 'EN', 'FR': 'FR', 'DU': 'GE', 'IT': 'IT', 'SP': 'SP', 'JP': 'JP'},
    3: {'ENG': 'EN', 'FRA': 'FR', 'GER': 'GE', 'ITA': 'IT', 'SPN': 'SP', 'JPN': 'JP'},
}
SIZES = {2: {28: (224, 32), 50: (304, 32), 55: (136, 32), 58: (56, 32)}, 3: {18: (144, 640), 24: (184, 320), 36: (96, 160), 37: (176, 64)}}
ID_TEX = {2: 50, 3: 24}

# the first game's labels are one per texture, the third one's 32 rows apart
# in three textures. Words: '' = not used; '@' words: the value ON / OFF.
NUM2 = {57: '30', 58: '45', 59: '60', 60: '99'}
NUM3 = ['60', '90', '120', '180', '']
TEXTS2 = {
    'EN': ({28: 'Game Difficulty', 29: 'COM Level', 30: 'Duel Time', 41: 'Save game data', 42: 'Load game data', 50: 'Brightness Control',
            51: 'Screen Adjust', 52: 'Speaker', 53: 'Music Volume', 54: 'Voice/SFX Volume'},
           {31: 'Very Easy', 32: 'Easy', 33: 'Normal', 34: 'Hard', 35: 'Very Hard', 36: 'Very Weak', 37: 'Weak', 38: 'Average', 39: 'Strong',
            40: 'Very Strong', 55: 'Stereo', 56: 'Mono'}),
    'FR': ({28: 'Difficulté', 29: 'Niv. COM', 30: 'Temps Duel', 41: 'Sauvegarder les données', 42: 'Charger les données',
            50: 'Réglage luminosité', 51: 'Réglage Ecran', 52: 'Enceinte', 53: 'Vol. musique', 54: 'Vol. voix/SFX'},
           {31: 'Basique', 32: 'Facile', 33: 'Normale', 34: 'Difficile', 35: 'Extrême', 36: 'Très faible', 37: 'Faible', 38: 'Moyen', 39: 'Fort', 40: 'Très Fort', 55: 'Stéréo', 56: 'Mono'}),
    'GE': ({28: 'Schwierigkeit', 29: 'COM Level', 30: 'Duell-Dauer', 41: 'Spieldaten speichern', 42: 'Spieldaten laden', 50: 'Helligkeit',
            51: 'Bildschirmposition', 52: 'Lautspr.', 53: 'Musiklautst.', 54: 'St./SFX-Lts.'},
           {31: 'Sehr leicht', 32: 'Leicht', 33: 'Normal', 34: 'Schwer', 35: 'Sehr schwer', 36: 'Sehr schwach', 37: 'Schwach', 39: 'Stark',
            40: 'Sehr stark', 55: 'Stereo', 56: 'Mono'}),
    'IT': ({28: 'Liv. difficoltà', 29: 'Liv. COM', 30: 'Tempo duello', 41: 'Salvare i dati di gioco', 42: 'Caricare i dati di gioco',
            50: 'Controllo luminosità', 51: 'Posizione schermo', 52: 'Altoparlanti', 53: 'Vol. musica', 54: 'Volume voce/effetti'},
           {31: 'Molto fac.', 32: 'Facile', 33: 'Normale', 34: 'Difficile', 36: 'Molto debole', 37: 'Debole', 39: 'Forte', 40: 'Molto forte',
            55: 'Stereo', 56: 'Mono'}),
    'SP': ({28: 'Dificult.', 29: 'Dificult. duelo', 30: 'Tiempo', 41: 'Guardar datos de juego', 42: 'Cargar datos de juego',
            50: 'Control de Brillo', 51: 'Posición de los iconos', 52: 'Altavoz', 53: 'Vol. Música', 54: 'Vol. Voz/SFX'},
           {31: 'Muy fácil', 32: 'Fácil', 33: 'Normal', 34: 'Difícil', 36: 'Muy débil', 37: 'Débil', 38: 'Medio', 39: 'Fuerte', 55: 'Estéreo',
            56: 'Mono'}),
    'JP': ({28: 'ゲーム難易度', 41: 'ゲームデータセーブ', 42: 'ゲームデータロード', 50: '明度調整', 51: 'レイアウト変更', 52: 'スピーカー',
            53: 'BGMボリューム', 54: 'ボイス・SEボリューム'}, {55: 'ステレオ', 56: 'モノラル'}),
}
ONOFF2 = (48, 49)
# the options list (other colour, a little smaller): letters the labels lack
TABS2 = {
    'EN': ['Game Options', 'Save/Load', 'Controller', 'Screen', 'Sound', 'Language', 'Exit', 'Exit'],
    'FR': ['Options jeu', 'Sauvegarder/Charger', 'Manette', 'Ecran', 'Son', 'Langue', 'QUITTER', 'QUITTER'],
    'GE': ['Spielopt.', 'Speichern/Laden', 'Controller', 'Bildschirm', 'Sound', 'Sprache', 'ENDE', 'ENDE'],
    'IT': ['Opzioni gioco', 'Salva/Carica', 'Controller', 'Schermo', 'Suono', 'Lingua', 'ESCI', 'ESCI'],
    'SP': ['Opcion. juego', 'Guardar/Cargar', 'Mando', 'Pantalla', 'Sonido', 'Idioma', 'SALIR', 'SALIR'],
    'JP': ['ゲームオプション', 'セーブ・ロード', 'コントローラ設定', '画面設定', 'サウンド設定', '言語設定', 'EXIT', 'Exit'],
}
TABS3 = {
    'EN': ['Game Options', 'Save/Load', 'Controller', 'Screen', 'Sound', 'Language', 'EXIT'],
    'FR': ['Options jeu', 'Sauv./Charger', 'Manette', 'Ecran', 'Son', 'Langue', 'QUITTER'],
    'GE': ['Spieloptionen', 'Speichern/Laden', 'Controller', 'Bildschirm', 'Sound', 'Sprache', 'ENDE'],
    'IT': ['Opzioni gioco', 'Salva/Carica', 'Controller', 'Schermo', 'Suono', 'Lingua', 'ESCI'],
    'SP': ['Opciones juego', 'Guardar/cargar', 'Mando', 'Pantalla', 'Sonido', 'Idioma', 'SALIR'],
    'JP': ['ゲームオプション', 'セーブ・ロード', 'コントローラ設定', '画面設定', 'サウンド設定', 'EXIT', 'EXIT'],
}
# the third game: (texture, first row, texts)
TEXTS3 = {
    'EN': (['Game Difficulty', 'COM Level', 'Duel Time', 'Default', 'Speaker', 'Music Volume', 'Voice/SFX Volume', 'Brightness Control', 'Screen Adjust', ''],
           ['Config.', 'Vibration'], ['Very Easy', 'Easy', 'Normal', 'Hard', 'Very Hard', '', '', '', 'Very Weak', 'Weak', 'Average', 'Strong', 'Very Strong'],
           ['Stereo', 'Mono']),
    'FR': (['Difficulté', 'Niv. CPU', 'Temps Duel', 'Par défaut', 'Haut parleur', 'Volume musique', 'Vol voix/SFX', '', 'Réglage Ecran', 'Mode affich.'],
           ['Config.', 'Vibration'], ['Très facile', 'Facile', 'Normale', 'Difficile', 'Extrême', '', '', '', 'Très faible', 'Faible', 'Moyen', 'Fort', 'Très Fort'],
           ['Stéréo', 'Mono']),
    'GE': (['Schwierigkeit', 'COM-Level', 'Duell-Dauer', 'Standard', 'Lautsprecher', 'Musik', 'Stimmen/SFX', 'Helligkeit', 'Bildschirmposition', 'Anzeigemodus'],
           ['Konfig.', 'Vibration'], ['Sehr leicht', 'Leicht', 'Normal', 'Schwer', 'Sehr schwer', '', '', '', '', 'Schwach', 'Durchschnitt', 'Stark', 'Sehr stark'],
           ['Stereo', 'Mono']),
    'IT': (['Liv. difficoltà', 'Liv. CPU', 'Tempo duello', 'PREDEFINITO', 'Altoparlante', 'Volume musica', 'Vol voce/SFX', '', 'Posizione schermo', 'Mod. video'],
           ['Config.', 'Vibrazione'], ['Molto fac.', 'Facile', 'Normale', 'Difficile', 'Molto diff.', '', '', '', '', 'Debole', 'Normale', 'Forte', 'Molto forte'],
           ['Stereo', 'Mono']),
    'SP': (['Dificultad', 'Dific. CPU', 'Tiempo duelo', 'Predeterminado', 'Altavoz', 'Vol. música', 'Vol. voz/SFX', 'Control de brillo', 'Ajuste pantalla', 'Modo pant.'],
           ['Configurac.', 'Vibración'], ['Muy fácil', 'Fácil', 'Normal', 'Difícil', 'Muy difícil', '', '', '', 'Muy débil', 'Débil', 'Normal', 'Fuerte', 'Muy fuerte'],
           ['Estéreo', 'Mono']),
    'JP': (['ゲーム難易度', '', '', 'デフォルト', 'スピーカー', 'BGMボリューム', 'ボイス・SEボリューム', '明度調整', 'レイアウト変更', '表示モード設定'],
           ['コントローラタイプ', 'バイブレーション'], ['', '', '', '', '', '', '', '', '', '', '', '', ''], ['ステレオ', 'モノラル']),
}
# the page's texts, in the order of the rows (G_ASPECT ..), then its name in
# the Screen list. Capitals only: drawn (the same words as in the first game)
LABELS = {
    'EN': ['Screen type', 'Frame rate', 'Full screen', 'Video mode', 'SCALE', 'Dynamic', 'Filter', 'V SYNC', 'HDR', 'Driver', 'Graphics'],
    'FR': ['Format écran', 'Images/s', 'Ecran entier', 'Fenêtre', 'SCALE', 'Dynamique', 'Filtre', 'V SYNC', 'HDR', 'Moteur', 'Vidéo'],
    'GE': ['Seitenverh.', 'Bildrate', 'Ohne Fenster', 'Fenstergr.', 'SCALE', 'DYNAMIC', 'Filter', 'V SYNC', 'HDR', 'Schnittst.', 'Darstellung'],
    'IT': ['Proporzioni', 'Fotogrammi', 'Schermo int.', 'Finestra', 'SCALE', 'Dinamico', 'Filtro', 'V SYNC', 'HDR', 'Motore', 'Video'],
    'SP': ['Proporción', 'Imágenes/s', 'Pant. completa', 'Ventana', 'SCALE', 'Dinámico', 'Filtro', 'V SYNC', 'HDR', 'Motor', 'Gráficos'],
    'JP': ['画面タイプ', 'フレームレート', 'フル画面', 'ウインドウ', 'SCALE', 'DYNAMIC', 'フィルター', 'V SYNC', 'HDR', 'API', '表示モード設定'],
}
LABELS2 = {'JP': {10: '画面モード'}}  # Budokai 2 has no 表示
DESC = set('gjpqyç,;Q')
SKIP = set('・')  # not cut


def iso_files(f):
    def walk(lba, size):
        f.seek(lba * 2048)
        d = f.read(size)
        i = 0
        while i < len(d):
            n = d[i]
            if n == 0:
                i = (i // 2048 + 1) * 2048
                continue
            e = d[i:i + n]
            lb, sz = struct.unpack_from('<I', e, 2)[0], struct.unpack_from('<I', e, 10)[0]
            name = e[33:33 + e[32]].decode('latin1').split(';')[0].upper()
            if e[25] & 2:
                if name not in ('\0', '\1'):
                    yield from walk(lb, sz)
            else:
                yield name, lb * 2048
            i += n

    f.seek(16 * 2048)
    root = f.read(2048)[156:190]
    return list(walk(struct.unpack_from('<I', root, 2)[0], struct.unpack_from('<I', root, 10)[0]))


class Archive:
    def __init__(self, blob):
        self.b = blob
        self.n = struct.unpack_from('<I', blob, 0x10)[0]

    def entry(self, i):
        b = self.b
        return struct.unpack_from('<I', b, struct.unpack_from('<I', b, 0x14)[0] + 4 * i)[0]

    def size(self, i):
        return struct.unpack_from('<HH', self.b, self.entry(i) + 0x10)

    def tex(self, i):
        b, e = self.b, self.entry(i)
        w, h = self.size(i)
        if struct.unpack_from('<I', b, e + 8)[0] != 0x14:
            sys.exit('texture %d: not 4-bit' % i)
        d, c = struct.unpack_from('<I', b, e + 0x14)[0] + 0x20, struct.unpack_from('<I', b, e + 0x24)[0] + 0x20
        raw = b[d:d + w * h // 2]
        px = [[(raw[(y * w + x) // 2] >> 4) if (y * w + x) & 1 else (raw[(y * w + x) // 2] & 15) for x in range(w)] for y in range(h)]
        return w, h, px, [tuple(b[c + 4 * k:c + 4 * k + 4]) for k in range(16)], raw


def archives(path):
    """(game, language, archive) of every label archive of the disc"""
    with open(path, 'rb') as f:
        for name, off in iso_files(f):
            for game, langs in GAMES.items():
                key = name[5:-4] if name.startswith('DATA_') and name.endswith('.AFS') else ''
                if key not in langs:
                    continue
                f.seek(off)
                h = f.read(8)
                if h[:3] != b'AFS':
                    continue
                n = struct.unpack_from('<I', h, 4)[0]
                for a, s in list(struct.iter_unpack('<II', f.read(8 * n))):
                    f.seek(off + a)
                    h = f.read(4096)
                    if h[:4] != b'#AMT' or not 50 <= struct.unpack_from('<I', h, 0x10)[0] <= 70:
                        continue
                    f.seek(off + a)
                    arc = Archive(f.read(s))
                    try:
                        good = all(arc.size(i) == z for i, z in SIZES[game].items())
                    except struct.error:
                        good = False
                    if good:
                        yield game, langs[key], arc
                        break


def fnv(data):
    h = 0xcbf29ce484222325
    for c in data:
        h = ((h ^ c) * 0x100000001b3) & 0xffffffffffffffff
    return h


def fill(c, kind):
    """how much a colour is the letter's own (neither its dark outline nor the light one around it)"""
    if c[3] < 0x40:
        return 0
    return max(0, {'grey': c[1] - 0x28, 'green': c[1] - c[2], 'cyan': c[1] - c[0]}[kind])


def fill_map(px, pal, kd, y0, rows):
    """fill() of each pixel. The light outline of the third game has stray
    pixels of the letters' colour: those next to it are not counted"""
    f = [fill(c, kd) for c in pal]
    light = [kd != 'grey' and (c[3] < 0x60 or min(c[:3]) > 0xa8) for c in pal]
    w, out = len(px[0]), []
    for y in range(y0, min(len(px), y0 + rows)):
        r = []
        for x in range(w):
            v = f[px[y][x]]
            if v and any(0 <= yy < len(px) and 0 <= xx < w and light[px[yy][xx]] for xx, yy in ((x - 1, y), (x + 1, y), (x, y - 1), (x, y + 1))):
                v = 0
            r.append(v)
        out.append(r)
    return out


NARROW, THIN, WIDE = "iIl.,'!1:", 'ftrj-/()', 'mMwW'


def split(m, text, cjk):
    """columns of each character of text in the fill map m: a character may be
    several pieces, or touch the next one. The cuts are those with the least
    ink, near the usual widths (least squares)"""
    w, top = len(m[0]), max(map(max, m))
    th = top * 0.34
    col = [max(r[x] for r in m) for x in range(w)]
    used = [x for x in range(w) if col[x] >= th]
    if not used:
        return []
    chars = text.replace(' ', '') if cjk else text
    n, x0, x1 = len(chars), used[0], used[-1] + 1
    if cjk:
        want = [0.45 if ch == '・' else 0.8 if ord(ch) < 0x2000 or ch in 'ョュィッァェォ' else 1.0 for ch in chars]
        ink = [sum(r[x] for r in m) / top if x < w else 0 for x in range(w + 1)]
        lo, hi, near, cut = 0.6, 1.45, 10.0, 4.0
    else:
        want = [0.5 if ch in NARROW or ch == ' ' else 0.8 if ch in THIN else 1.5 if ch in WIDE else 1.2 if ch.isupper() else 1.0 for ch in chars]
        # a cut through a stroke is dear even where the column has little ink
        ink = [col[x] / top + sum(r[x] for r in m) / top / 8 if x < w and col[x] >= th else 0 for x in range(w + 1)]
        lo, hi, near, cut = 0.5, 1.6, 4.0, 6.0
    em = (x1 - x0) / sum(want)
    best = {x0: (0.0, [])}
    for k in range(n):
        nxt = {}
        for a, (cost, g) in best.items():
            e = want[k] * em
            ends = [x1] if k == n - 1 else range(max(a + 2, int(a + lo * e)), min(x1, int(a + hi * e) + 1) + 1)
            for b in ends:
                if b <= a:
                    continue
                c = cost + ((b - a - e) / em * near) ** 2 + (0 if b == x1 else cut * ink[b])
                if chars[k] == ' ':
                    c += 6 * sum(col[x] >= th for x in range(a, b))
                if b not in nxt or nxt[b][0] > c:
                    nxt[b] = (c, g + [(a, b)])
        best = nxt
    out = []
    for a, b in best.get(x1, (0, []))[1]:
        cols = [x for x in range(a, b) if col[x] >= th]
        clean = (a == x0 or col[a] < th or col[a - 1] < th) and (b == x1 or col[b] < th or col[b - 1] < th)
        out.append((cols[0], cols[-1] + 1, clean) if cols else (a, b, False))
    return [(ch, o) for ch, o in zip(chars, out) if ch != ' ']


def letters(arc, i, y0, rows, text, kind):
    w, h, px, pal, _ = arc.tex(i)
    m = fill_map(px, pal, kind, y0, rows)
    top = max(map(max, m))
    cjk = any(ord(ch) > 0x2000 for ch in text)
    got = split(m, text, cjk)
    out = []
    for ch, (a, b, clean) in got:
        r = [y for y in range(len(m)) if max(m[y][a:b]) >= top * 0.5]
        out.append([ch, a, b, r[0] if r else 0, r[-1] if r else 0, clean])
    if cjk:
        base = max((o[4] for o in out), default=0)
    else:
        bot = [o[4] for o in out if o[0].isalnum() and o[0] not in DESC]
        base = max(set(bot), key=bot.count) if bot else 0
    caps = sorted(base - o[3] + 1 for o in out if cjk or o[0].isupper() or o[0].isdigit()) or [0]
    cap = caps[len(caps) // 2]
    return [(o[0], i, o[1], o[2], y0 + base, cap, o[5]) for o in out], bool(out)


def inventory(lines, arc, game, lang, what):
    """the best picture of each character: of the first lines that have it"""
    out, size = {}, 0
    for part in lines:
        inv = {}
        for i, y0, rows, text in part:
            if not text:
                continue
            L, ok = letters(arc, i, y0, rows, text, kind(game, i))
            if not ok:
                print('B%d %s %s: %r not cut' % (game, lang, what, text), file=sys.stderr)
            for ch, t, a, b, base, cap, clean in L:
                if ch not in SKIP:
                    inv.setdefault(ch, []).append((not clean, b - a, t, a, b, base, cap))
        if not size:
            caps = sorted(x[6] for v in inv.values() for x in v)
            size = caps[len(caps) // 2]
        for ch, v in inv.items():
            if ch in out:
                continue
            good = sorted((x for x in v if not x[0]), key=lambda x: x[1]) or sorted(v, key=lambda x: x[1])
            out[ch] = good[len(good) // 2] if len(good) > 2 else good[-1]
    return out, size


def kind(game, i):
    return 'grey' if game == 2 else 'green' if i in (24, 37) else 'cyan'


def box(arc, game, i, y0, rows):
    w, h, px, pal, _ = arc.tex(i)
    m = fill_map(px, pal, kind(game, i), y0, rows)
    top = max(map(max, m))
    cols = [x for x in range(w) if max(r[x] for r in m) >= top * 0.34]
    r = [y for y in range(rows) if max(m[y]) >= top * 0.5]
    return (False, 0, i, cols[0], cols[-1] + 1, y0 + r[-1], r[-1] - r[0] + 1)


def fonts(game, lang, arc):
    if game == 2:
        lab, val = TEXTS2[lang]
        lab = [(i, 0, 32, t) for i, t in lab.items()]
        val = [(i, 0, 32, t) for i, t in {**val, **NUM2}.items()]
        tab = [(19 + k, 0, 32, t) for k, t in enumerate(TABS2[lang])]
        onoff = [box(arc, 2, i, 0, 24) for i in ONOFF2]
    else:
        a, b, v, s = TEXTS3[lang]
        lab = [(24, 32 * k, 32, t) for k, t in enumerate(a)] + [(37, 32 * k, 32, t) for k, t in enumerate(b)]
        val = [(18, 32 * k, 32, t) for k, t in enumerate(v + NUM3 + s)]
        tab = [(51, 40 * k, 40, t) for k, t in enumerate(TABS3[lang])]
        onoff = [box(arc, 3, 36, 32 * k, 32) for k in (3, 4)]
    il, sl = inventory([lab, val, tab], arc, game, lang, 'labels')
    iv, sv = inventory([val, lab, tab], arc, game, lang, 'values')
    for inv in (il, iv):
        if 'フ' not in inv and 'プ' in inv:
            inv['フ'] = inv['プ'][:6] + (inv['プ'][6] | 0x80,)
        if 'ィ' not in inv and 'イ' in inv:
            inv['ィ'] = inv['イ'][:6] + (inv['イ'][6] | 0x40,)
    if lang == 'JP':
        for inv in (il, iv):  # that of EXIT touches the X: drawn, as the letters next to it
            inv.pop('I', None)
    iv['\1'], iv['\2'] = onoff
    return il, sl, iv, sv


def texts(game, lang):
    return [LABELS2.get(lang, {}).get(k, t) if game == 2 else t for k, t in enumerate(LABELS[lang])]


def main():
    keep = os.environ.get('DBZ23_KEEP')  # a directory: the archives are written there, for tests
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    done, out, table = {}, [], []
    for path in sys.argv[1:]:
        for game, lang, arc in archives(path):
            key = fnv(arc.tex(ID_TEX[game])[4])
            if key in done:
                continue
            done[key] = 1
            if keep:
                with open(os.path.join(keep, 'b%d_%s.amt' % (game, lang)), 'wb') as f:
                    f.write(arc.b)
            il, sl, iv, sv = fonts(game, lang, arc)
            name = 'g%d_%s%s' % (game, lang.lower(), '' if not any(t[0] == (game, lang) for t in table) else '_%d' % len(done))
            for what, inv in (('l', il), ('v', iv)):
                s = ['{0x%x, %d, %d, %d, %d, %d}' % (ord(ch), v[2], v[3], v[4], v[5], v[6]) for ch, v in sorted(inv.items())]
                out.append('static const Letter23 %s_%s[] = {' % (name, what))
                out += ['    ' + ', '.join(s[k:k + 6]) + ',' for k in range(0, len(s), 6)]
                out.append('};')
            table.append(((game, lang), key, name, sl, sv))
            drawn = []
            for t in texts(game, lang):
                miss = sorted(set(t) - set(il) - {' '})
                if miss:
                    drawn.append('%r (no %s)' % (t, ''.join(miss)))
            print('Budokai %d %s: %d letters, %d for the values; drawn: %s' % (game, lang, len(il), len(iv), ', '.join(drawn) or 'none'), file=sys.stderr)
    print('/* FR : Coordonnées des lettres des étiquettes d\'options de Budokai 2 et 3, écrites par tools/dbz23_glyphs.py (DEC-193). */')
    print('/* Written by tools/dbz23_glyphs.py from the label archives of the discs:')
    print(' * (character, texture, columns x0..x1, baseline row, capital height: + 0x80 without the mark')
    print(' * at its top right, + 0x40 small) of each letter; no')
    print(' * picture of the game. Included by dbz23_graft.c. */\n')
    print('\n'.join(out))
    print('\nstatic const Font23 fonts23[] = {')
    for (game, lang), key, name, sl, sv in table:
        print('    {%d, "%s", 0x%016xull, %s_l, sizeof %s_l / sizeof %s_l[0], %s_v, sizeof %s_v / sizeof %s_v[0],\n     %d, %d,' % (game, lang, key, name, name, name, name, name, name, sl, sv))
        print('     {%s}},' % ', '.join('"%s"' % t for t in texts(game, lang)))
    print('};')


if __name__ == '__main__':
    main()
