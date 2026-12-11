#!/usr/bin/env python3
# FR : Mesure les lettres des étiquettes des versions US et PAL (EN, FR, DE, IT, ES) et écrit leurs coordonnées pour la page graphique (DEC-129).
"""Letter coordinates for the graphics page of the US and PAL versions of
Dragon Ball Z Budokai (DEC-129), like the measured katakana of the Japanese
version in games/dbz_budokai/dbz_graft.c.

  tools/dbz_latin_glyphs.py US.iso PAL.iso > games/dbz_budokai/dbz_latin_labels.inc

Reads (never writes) the options label archive (#AMT, 70 textures, entry
1697 of DATA_US.AFS, DATA_EN/FR/GE/IT/SP.AFS), cuts the letters of the
labels whose text is known (TEXTS) and writes, for each language, the
letters of the new labels as (texture, columns, rows) of that archive. Only
numbers are written: the pictures are composed in the game's memory at run
time from its own textures. Each label is checked: every letter found,
width at most 200 pixels (160 for the one drawn in a 168-wide texture)."""
import struct
import sys

# texts of the label textures used as letter sources (same font, baseline 24)
TEXTS = {
    'EN': {6: 'Game Options', 7: 'Save/Load', 8: 'Controller', 9: 'Screen', 10: 'Sound', 11: 'EXIT', 12: 'Game Difficulty',
           13: 'COM Level', 14: 'Duel Time', 15: 'Save Game Data', 16: 'Load Game Data', 17: 'Brightness Control', 19: 'Speaker',
           20: 'Music Volume', 21: 'Voice/SFX Volume', 22: 'Quick Start', 23: 'EXIT', 24: 'Very Easy', 25: 'Easy', 26: 'Normal',
           27: 'Hard', 28: 'Very Hard', 29: 'Very Weak', 30: 'Weak', 31: 'Average', 32: 'Strong', 33: 'Very Strong', 39: 'On',
           40: 'Off', 41: 'Language'},
    'FR': {6: 'Options jeu', 8: 'Manette', 9: 'Ecran', 10: 'Son', 11: 'QUITTER', 12: 'Difficulté', 13: 'Niv. COM', 14: 'Temps Duel',
           17: 'Réglage luminosité', 18: 'Réglage Ecran', 19: 'Enceinte', 20: 'Vol. musique', 21: 'Vol. voix/SFX',
           22: 'Démarrage rapide', 23: 'QUITTER', 24: 'Basique', 25: 'Facile', 26: 'Normale', 27: 'Difficile', 28: 'Extrême',
           29: 'Très faible', 30: 'Faible', 31: 'Moyen', 32: 'Fort', 33: 'Très Fort', 39: 'Oui', 40: 'Non', 41: 'Langue'},
    'GE': {6: 'Spielopt.', 7: 'Speichern/Laden', 8: 'Controller', 9: 'Bildschirm', 10: 'Sound', 11: 'ENDE', 12: 'Schwierigkeit',
           13: 'COM Level', 14: 'Du.-Dauer', 17: 'Helligkeit', 19: 'Lautspr.', 20: 'Musiklautst.', 21: 'St./SFX-Lts.',
           22: 'Schnellstart', 23: 'ENDE', 24: 'S. leicht', 25: 'Leicht', 26: 'Normal', 27: 'Schwer', 28: 'S. schwer',
           29: 'S. schw.', 30: 'Schwach', 31: 'Durchsch.', 32: 'Stark', 33: 'Sehr st.', 39: 'An', 40: 'Aus', 41: 'Sprache'},
    'IT': {6: 'Opzioni gioco', 7: 'Salva/Carica', 8: 'Controller', 9: 'Schermo', 10: 'Suono', 11: 'ESCI', 12: 'Liv. difficoltà',
           13: 'Liv. COM', 14: 'Tempo duello', 17: 'Controllo luminosità', 18: 'Posizione icone', 19: 'Altoparlanti',
           20: 'Vol. musica', 22: 'Inizio rapido', 23: 'ESCI', 24: 'Molto fac.', 25: 'Facile', 26: 'Normale', 27: 'Difficile',
           28: 'Molto diff.', 29: 'Molto debole', 30: 'Debole', 31: 'Normale', 32: 'Forte', 33: 'Molto forte', 39: 'Sì',
           40: 'No', 41: 'Lingua'},
    'SP': {6: 'Opcion. juego', 7: 'Guardar/Cargar', 8: 'Mando', 9: 'Pantalla', 10: 'Sonido', 11: 'SALIR', 12: 'Dificult.',
           13: 'Dificult. duelo', 14: 'Tiempo', 17: 'Control de Brillo', 18: 'Posición de los iconos', 19: 'Altavoz',
           20: 'Vol. Música', 21: 'Vol. Voz/SFX', 22: 'Inicio rápido', 23: 'SALIR', 24: 'Muy fácil', 25: 'Fácil', 26: 'Normal',
           27: 'Difícil', 28: 'Muy difícil', 29: 'Muy débil', 30: 'Débil', 31: 'Medio', 32: 'Fuerte', 33: 'Muy fuer.', 39: 'Sí',
           40: 'No', 41: 'Idioma'},
}

# the new labels, in the order of P_GFX .. P_DYNAMIC of dbz_graft.c;
# None: drawn capitals (no such letters in that language's textures)
LABELS = {
    'EN': ['Graphics', 'Screen type', 'Frame rate', 'Full screen', 'Video mode', 'HD rendering', 'Driver', 'Filter', 'VSync', None,
           'Dynamic HD'],
    'FR': ['Vidéo', 'Format écran', 'Images/s', 'Ecran entier', 'Taille fenêtre', 'Rendu', 'Moteur', 'Filtre', 'Sync. V',
           None, 'Dynamique'],
    'GE': ['Darstellung', 'Seitenverh.', 'Bildrate', 'Ohne Fenster', 'Fenstergr.', 'HD-Modus', 'Schnittst.', 'Filter',
           None, None, 'Auto-HD'],
    'IT': ['Video', 'Proporzioni', 'Fotogrammi/s', 'Schermo int.', 'Dim. finestra', 'Alta def.', 'Motore', 'Filtro',
           None, None, 'Def. dinamica'],
    'SP': ['Gráficos', 'Proporción', 'Imágenes/s', 'Pant. completa', 'Resolución', 'Alta definición', 'Motor',
           'Filtro', 'Sincro V', None, 'Def. dinámica'],
}
NAMES = ['gfx', 'aspect', 'fps', 'full', 'size', 'render', 'api', 'filter', 'vsync', 'hdr', 'dynamic']
P_API = 6
TOP = 22   # baseline row of a picture (written from texture row 2: baseline 24, as the game's)
H = 28     # rows of a letter: baseline - 22 .. baseline + 5 (accents, descenders)
GAP = 2    # columns between two letters
SPACE = 6  # more columns between two words
DESC = set('gjpqy,;')


def afs_entry(iso, afs, idx):
    f = open(iso, 'rb')

    def sec(n, c=1):
        f.seek(n * 2048)
        return f.read(2048 * c)

    def find(lba, size):
        d = sec(lba, (size + 2047) // 2048)
        i = 0
        while i < len(d):
            n = d[i]
            if n == 0:
                i = (i // 2048 + 1) * 2048
                continue
            e = d[i:i + n]
            lb, sz = struct.unpack_from('<I', e, 2)[0], struct.unpack_from('<I', e, 10)[0]
            name = e[33:33 + e[32]].decode('latin1').split(';')[0].upper()
            if e[25] & 2 and name not in ('\x00', '\x01'):
                r = find(lb, sz)
                if r is not None:
                    return r
            elif name == afs:
                return lb
            i += n
        return None

    root = sec(16)[156:190]
    lb = find(struct.unpack_from('<I', root, 2)[0], struct.unpack_from('<I', root, 10)[0])
    if lb is None:
        sys.exit('%s: %s not found' % (iso, afs))
    f.seek(lb * 2048 + 8 + 8 * idx)
    off, ln = struct.unpack('<II', f.read(8))
    f.seek(lb * 2048 + off)
    blob = f.read(ln)
    if blob[:4] != b'#AMT' or struct.unpack_from('<I', blob, 0x10)[0] != 70:
        sys.exit('%s %s entry %d: not the label archive' % (iso, afs, idx))
    return blob


class Archive:
    def __init__(self, blob):
        self.b = blob

    def tex(self, i):
        b = self.b
        e = struct.unpack_from('<I', b, 0x20 + 4 * i)[0]
        w, h = struct.unpack_from('<HH', b, e + 0x10)
        d = struct.unpack_from('<I', b, e + 0x14)[0] + 0x20
        raw = b[d:d + w * h // 2]
        px = [[(raw[(y * w + x) // 2] >> 4) if (y * w + x) & 1 else (raw[(y * w + x) // 2] & 15) for x in range(w)] for y in range(h)]
        return w, h, px, raw


def fnv(data):
    h = 0xcbf29ce484222325
    for c in data:
        h = ((h ^ c) * 0x100000001b3) & 0xffffffffffffffff
    return h


def blobs(w, h, px, want, th=3):
    cols = [max(px[y][x] for y in range(h)) >= th for x in range(w)]
    out, x = [], 0
    while x < w:
        if cols[x]:
            s = x
            while x < w and cols[x]:
                x += 1
            out.append([s, x, True])  # clean: blank columns on both sides
        x += 1
    ink = lambda x: sum(1 for y in range(h) if px[y][x] >= th)
    while len(out) < want:
        k = max(range(len(out)), key=lambda k: out[k][1] - out[k][0])
        a, b, _ = out[k]
        if b - a < 14:
            break
        m = min(range(a + 4, b - 4), key=ink)
        out[k:k + 1] = [[a, m, False], [m + 1, b, False]]
    return out


def letters(arc, i, text):
    w, h, px, _ = arc.tex(i)
    words = text.split(' ')
    chars = ''.join(words)
    bl = blobs(w, h, px, len(chars))
    groups = []
    if len(bl) == len(chars):
        k = 0
        for wd in words:
            groups.append((wd, bl[k:k + len(wd)]))
            k += len(wd)
    elif len(words) > 1 and len(bl) >= len(words):
        gaps = sorted(range(len(bl) - 1), key=lambda k: bl[k + 1][0] - bl[k][1], reverse=True)[:len(words) - 1]
        cut = [0] + sorted(k + 1 for k in gaps) + [len(bl)]
        for wd, a0, a1 in zip(words, cut, cut[1:]):
            if a1 - a0 == len(wd):
                groups.append((wd, bl[a0:a1]))
    out = []
    for wd, bb in groups:
        for ch, (a, b, clean) in zip(wd, bb):
            rows = [y for y in range(h) if max(px[y][a:b]) >= 3]
            out.append((ch, a, b, rows[0], rows[-1], clean))
    return out, h


def inventory(arc, lang):
    inv = {}
    for i, t in TEXTS[lang].items():
        L, h = letters(arc, i, t)
        bottoms = [bo for ch, a, b, to, bo, cl in L if ch.isalnum() and ch not in DESC]
        if not bottoms:
            continue
        base = max(set(bottoms), key=bottoms.count)
        if abs(base - 24) > 1 or base - TOP < 0 or base - TOP + H > h:
            continue
        for ch, a, b, to, bo, clean in L:
            inv.setdefault(ch, []).append((not clean, -(b - a), i, a, b, base))
    return {ch: sorted(v)[0] for ch, v in inv.items()}


def text_box(arc, i):
    """the whole text of a texture as one letter (On / Off and their translations)"""
    w, h, px, _ = arc.tex(i)
    cols = [x for x in range(w) if max(px[y][x] for y in range(h)) >= 3]
    return i, cols[0], cols[-1] + 1, 24 - TOP


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    us, pal = sys.argv[1:]
    archives = [('EN', Archive(afs_entry(us, 'DATA_US.AFS', 1697)))]
    pal_en = Archive(afs_entry(pal, 'DATA_EN.AFS', 1697))
    for lang in ('FR', 'GE', 'IT', 'SP'):
        archives.append((lang, Archive(afs_entry(pal, 'DATA_%s.AFS' % lang, 1697))))
    out = ['/* FR : Coordonnées des lettres des étiquettes US et PAL, écrites par tools/dbz_latin_glyphs.py (DEC-129). */',
           '/* Written by tools/dbz_latin_glyphs.py from the label archives of the US',
           ' * and PAL discs (DEC-129): (texture, columns x0..x1, first row, rows) of',
           ' * each letter of the new labels; no picture of the game. Included by',
           ' * dbz_graft.c. */', '']
    fonts, errors = [], []
    for lang, arc in archives:
        inv = inventory(arc, lang)
        ids = [fnv(arc.tex(17)[3])]
        if lang == 'EN':
            ids.append(fnv(pal_en.tex(17)[3]))
        labels = []
        for k, text in enumerate(LABELS[lang]):
            if text is None:
                labels.append(None)
                continue
            seq, width, gap = [], 0, 0
            for ch in text:
                if ch == ' ':
                    gap += SPACE
                    continue
                if ch not in inv:
                    errors.append('%s: no letter %r for %r' % (lang, ch, text))
                    continue
                _, _, i, a, b, base = inv[ch]
                g = GAP + gap if seq else 0
                seq.append((i, a, b, base - TOP, g, ch))
                width += g + (b - a)
                gap = 0
            limit = 160 if k == P_API else 200
            print('%s %-18s %3d' % (lang, text, width), file=sys.stderr)
            if width > limit:
                errors.append('%s: %r is %d pixels wide (at most %d)' % (lang, text, width, limit))
            name = 'lat_%s_%s' % (lang.lower(), NAMES[k])
            out.append('static const LatinLetter %s[] = { /* %s, %d pixels */' % (name, text, width))
            out.append('    ' + ', '.join('{%d, %d, %d, %d, %d}' % s[:5] for s in seq) + '};')
            labels.append((name, len(seq)))
        on, off = text_box(arc, 39), text_box(arc, 40)
        fonts.append((lang, ids, labels, on, off))
    out.append('')
    out.append('static const LatinFont latin_fonts[] = {')
    for lang, ids, labels, on, off in fonts:
        for fid in sorted(set(ids)):
            lab = ', '.join('{%s, %d}' % l if l else '{NULL, 0}' for l in labels)
            out.append('    {"%s", 0x%016xull, {%s},' % (lang, fid, lab))
            out.append('     {%d, %d, %d, %d}, {%d, %d, %d, %d}},' % (on + off))
    out.append('};')
    if errors:
        sys.exit('\n'.join(errors))
    print('\n'.join(out))


if __name__ == '__main__':
    main()
