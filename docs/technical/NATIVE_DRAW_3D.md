# Dessin natif des modèles 3D (DEC-145) — analyse de départ

Date : 2026-12-12, mis à jour le 2026-12-17. Statut : **En développement**. Étapes 1 et 2 faites ; trois programmes entiers (sommets, rejet, découpage, paquets) tournent en natif par défaut, dont les deux du combat (DEC-153, DEC-182, §4 quinquies et sexies) ; le dessin GPU des maillages (étape 3) n'est pas commencé. Machine : portable de référence (`docs/performance/REFERENCE_LAPTOP.md`).

But : remplacer le chemin PS2 des modèles 3D (EE → DMA → VIF1 → microprogramme VU1 → paquets GIF → GS imité → couches ordonnées) par un dessin direct sur le GPU : maillages gardés dans des tampons de sommets, transformation et éclairage dans un shader, mélange par les états du GPU, quelques gros appels par image. Le chemin PS2 de ces objets sera supprimé une fois le dessin natif vérifié (branche de secours `backup/avant-natif-2026-12-12`).

## 1. Choix de la cible : `vu1_002c8064`

`PS2_RUNNER_GS_SOURCES=1` (intro de 90 s) : ce microprogramme est la plus grosse source de primitives (9,7 M sur 90 s, 3,7 % du fil GS). Les scènes 3D envoient au GPU 500 000 à 650 000 appels de dessin par 10 s (`NATIVE_ARCHITECTURE.md` §3 bis).

## 2. Comment le jeu le fait tourner (mesuré)

Outil : `PS2_DMA_TRACE=<adresse>` (`engine/runtime/ps2_hw.c`) affiche les balises DMA du canal 1 qui suivent les 300 premiers appels (`call`) vers l'adresse.

Table des programmes de dessin dans l'exécutable, à 0x307ca0 : des balises DMA `call` (0x50000000, adresse) par paires (programme commun, programme particulier), par blocs de 0x80 octets. `vu1_002c8064` est appelé par la balise vers 0x2c8050 (en-tête VIF `MPG` de 302 quadwords juste avant le code). Le code d'initialisation `f_00147bf0` passe 0x307b50 à `f_0014f320` (file de tâches générique) ; la fonction qui lit la table n'est pas encore trouvée ⚠.

Un dessin, dans la liste construite à chaque image (tampon vers 0x613xxx) :

| Balise | Contenu |
|---|---|
| `call 0x2c8050` | chargement du microprogramme (302 qw) |
| `ref` 30 qw (≈ 0x6139xx) | constantes de l'objet (matrices, lumières ⚠ à confirmer) |
| `call` → `cnt 5` + `ref 66 qw` | palette (256 couleurs, 1 Kio ⚠) |
| `call` → `cnt 5` + `ref 4 098 qw` + `cnt 2` | texture de 64 Kio (256 × 256 en 8 bits ⚠), renvoyée à chaque dessin |
| `call` (19 qw) | réglages du GS ⚠ |
| `call` → `ret N qw` | **le maillage**, statique en mémoire (ex. 0xae9100, 683 qw) |

Sur les 300 premiers dessins : 10 maillages différents (209 à 2 023 qw), 2 textures.

## 3. Format d'un maillage (lu dans la mémoire du jeu)

Après la balise `ret` : des lots VIF `UNPACK V4-32` (flottants, adresse relative au double tampon), le premier suivi de `MSCAL 0x8`, les suivants de `MSCNT`. Chaque lot :

| Quadword | Contenu |
|---|---|
| 0 | en-tête : mot 0 = 1 (⚠ sens inconnu), mot 1 = nombre de sommets (22 ou 23) |
| 1 + 3i | position x, y, z, 1 (espace de l'objet) |
| 2 + 3i | normale x, y, z, 1 |
| 3 + 3i | coordonnées de texture s, t, 1, 0 |

Les sommets successifs sont voisins : bandes de triangles ⚠ (à confirmer par la sortie GIF du microprogramme).

## 4. Le microprogramme : spécification (étape 1)

Lu dans le code de `vu1_002c8064` (`ps2-vurecomp … --list`). Mémoire de données VU1 en quadwords ; une matrice = 4 colonnes, appliquée dans l'ordre du programme `((c0·x + c1·y) + c2·z) + c3·w`.

| Quadwords | Contenu |
|---|---|
| 0..3 | A : objet → monde |
| 4..7 | D : directions des lumières (une ligne par lumière) |
| 8..11 | B : monde → écran ; à l'installation (`MSCAL 0`, 0x1128), C = B·A est rangée en 44..47 |
| 12..15 | E : monde → espace de découpage (bande de garde) |
| 16..19 | couleurs des lumières 0, 1, 2 (w mis à 0) et ambiante (w mis à 1) |
| 20..23 | F : espace de découpage → écran (sommets créés par le découpage), copiée en 36..39 |
| 48, 50 | modèle de balise GIF (PRIM) ; 50.y bit 3 : ombrage de Gouraud pour le découpage |
| 51 → 73 | couleur du matériau |
| 54 → 66 | limite de couleur |

Lot (`MSCAL 8`, puis `MSCNT`) à l'adresse TOP : mot 0 bit 0 = bande (1) ou liste (0) ; mot 1 = nombre de sommets. Pour chaque sommet (position p, normale n, coordonnées u) :

- c = C·p ; q = 1 / c.w ;
- l = max(N·n, 0), avec N = D·A (3 colonnes) et la colonne w = (0, 0, 0, 1) ;
- couleur = min(M73 × (L·l), M66), tronquée en entiers ;
- sortie à TOP + 0xcd : balise GIF (NLOOP = nombre ; liste : EOP ; bande : EOP dans une 2ᵉ balise après les sommets), puis par sommet ST = u·q, RGBAQ = couleur, XYZ2 = tronc(c·q·16) ;
- tous les 3 sommets (liste) ou à chaque sommet (bande), le triangle est testé contre la bande de garde (`clipw` avec E·A) : entièrement dehors d'un côté → ADC (non dessiné) ; à cheval → découpé contre 6 plans et envoyé en paquet séparé (0x618, 0xd90), l'original marqué ADC. Le GPU fait lui-même ce découpage.

## 4 bis. Calcul natif comparé au microprogramme (étape 2)

`games/dbz_budokai/dbz_draw3d.c` : `dbz_draw3d_object` (constantes), `dbz_draw3d_batch` (sommets), en flottants du PC. `PS2_DRAW3D_CHECK=1` compare, après chaque exécution du microprogramme, le résultat natif au paquet GIF qu'il a écrit.

Intro complète (5 400 VBLANK), portable de référence, build locale :

| Mesure | Résultat |
|---|---|
| Lots / sommets comparés | 940 000 / 15 546 638 |
| Derrière l'œil (w ≤ 0) ou hors de la plage du GS : non comparés (le GPU les découpe) | 104 291 / 54 182 |
| Position à l'écran | 1 % des sommets à 1/16 de pixel, 15 à 2/16, aucun au-delà |
| Couleur | 149 sommets à 1 unité près, aucun au-delà |
| Coordonnées de texture | écart relatif ≤ 4,75·10⁻⁵ |
| Profondeur | 25 628 sommets à plus de 16 unités, au pire 992 ⚠ (ordre de grandeur des valeurs non relevé) |

Les écarts viennent de l'arrondi : flottants IEEE du PC contre flottants PS2 imités pour le microprogramme. Ils sont sous le pixel et sous une unité de couleur.

## 4 ter. Pourquoi l'étape 3 demande un nouveau chemin GPU

Le moteur de rendu actuel (`engine/graphics/shaders/gs_draw.frag`) refait dans le shader ce que fait la puce graphique PS2 : lecture de la texture dans une copie de la mémoire du GS avec sa palette, test de profondeur et mélange en relisant l'image (`imageLoad` / `imageStore` sur des images r32ui). Sans « pixel interlock » sur ce GPU, deux triangles qui se recouvrent doivent aller dans des appels séparés : ce sont les centaines de couches par image. Envoyer les sommets natifs dans ce même chemin ne changerait rien au coût.

Le dessin natif doit donc avoir :
1. un tampon de profondeur matériel et le mélange matériel du GPU (ordre garanti par l'API, pas de couches) ;
2. les textures du jeu décodées une fois (8 bits + palette → RGBA8) et gardées tant que leur mémoire ne change pas ;
3. les maillages en tampons de sommets, la transformation et l'éclairage du §4 dans le shader de sommets ;
4. le passage entre ce dessin et l'image du GS : la même image de couleur, et la profondeur convertie au début et à la fin d'une suite de dessins natifs.

## 4 quinquies. Le programme entier en natif (DEC-153)

Lu dans le code (`ps2-vurecomp … --list`) : entrée des lots 0x40 (`MSCAL 8`) ; le bit 0 de l'en-tête choisit le chemin liste (balise 48, fin à 0x288) ou bande (balise 49, fin à 0x500) ; une exécution s'arrête une paire après le bit E, donc `MSCNT` reprend à 0x298 (liste) ou 0x510 (bande) **sans relire la topologie**. Balises relevées dans le jeu : 48 triangle, 49 bande, 50 éventail (IIP, TME, PACKED, ST / RGBAQ / XYZ2) ; 50.y bit 3 = couleurs interpolées dans les morceaux découpés.

Par sommet, en plus du §4 : g = (E·A)·p (registres vf13..16). Une fenêtre des trois derniers sommets compte ceux hors de la bande de garde (|g.xyz| > |g.w|) ; un triangle (tous les 3 sommets d'une liste, avec le compteur vi13 qui continue d'un lot à l'autre ; chaque sommet d'une bande dès le 3ᵉ) est testé si l'un d'eux est dehors : les trois du même côté d'un plan → ADC sur son dernier sommet ; sinon découpage Sutherland-Hodgman contre z−, z+, x−, x+, y−, y+ (t = |da / (db − da)|, couleur et coordonnées interpolées linéairement), puis : balise 74 seule (remet PRIM), éventail (balise 155, sommets passés par F = 36..39), balise 72 (EOP, trois NOP) ; ADC sur le triangle d'origine. Le paquet du lot part à la fin.

`dbz_draw3d_run` refait tout cela ; `PS2_NATIVE_VU=check` compare ses paquets à ceux du programme (résultats dans DEC-153).

`vu1_002c8064` ne tourne pas en combat ; les modèles du combat passent par `vu1_002b58dc` et `vu1_002c368c` (§4 sexies).

## 4 sexies. Les deux programmes du combat (DEC-182)

Lus en entier : même programme que `vu1_002c8064` (mêmes entrées, même découpage, mêmes paquets), avec ces différences :

| | `002c8064` | `002b58dc` | `002c368c` |
|---|---|---|---|
| Rôle dans le combat mesuré | aucun (intro) | 18,5 M de primitives | 3,6 M de primitives |
| 2ᵉ quadword du sommet | normale | normale | couleur |
| Couleur | lumières, limite 54 → 66 | pareil | couleur × matériau (51 → 73), sans limite |
| Brouillard | non | oui | oui |
| Reprise `MSCNT` (liste / bande) | 0x298 / 0x510 | 0x2b8 / 0x540 | 0x270 / 0x4c8 |

Brouillard : constantes au quadword 52, copiées en 70 : (plus grand, plus petit, facteur, fin). F = max(min((fin − w) × facteur, plus grand), plus petit), rangé dans les bits 4 à 11 du dernier mot du sommet (XYZF2), aussi pour les morceaux découpés. Un sommet marqué « non dessiné » garde son brouillard.

Les 92 programmes de dessin du jeu sont identiques octet pour octet dans les versions Japon, Europe et États-Unis ; seules les adresses changent.

Prochain de la même famille : `vu1_002bc8dc` (position seule, couleur unie, paquets de 2 registres ; 1,3 M de primitives dans le combat).

## 5. Étapes suivantes

1. Lire le microprogramme et écrire sa spécification : entrées (les 30 qw de constantes, le lot), calculs, sortie GIF.
2. Écrire un décodeur natif du maillage et un vérificateur : pour un lot réel, comparer les sommets que produirait le shader aux paquets GIF que le microprogramme produit aujourd'hui (même entrée, même sortie, nombre par nombre).
3. (Après DEC-153.) Dessin natif : maillages en tampons de sommets (gardés tant que leur mémoire ne change pas), texture et palette décodées une fois, shader de sommets équivalent, mélange fixe du GPU.
4. Brancher à la place des balises du programme 0x2c8050 ; comparer les images avec le chemin actuel ; mesurer.
5. Supprimer le chemin PS2 de ces dessins une fois vérifié ; passer aux autres programmes de la table.

Limites ⚠ : l'objet dessiné (personnages, décor ?) n'est pas encore identifié ; les `⚠` ci-dessus sont des lectures à confirmer.
