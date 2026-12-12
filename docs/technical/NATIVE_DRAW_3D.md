# Dessin natif des modèles 3D (DEC-145) — analyse de départ

Date : 2026-12-12. Statut : **En développement** (analyse ; aucun code de dessin natif écrit). Machine : portable de référence (`docs/performance/REFERENCE_LAPTOP.md`).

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

## 4. Le microprogramme

`vu1_002c8064` : environ 600 paires d'instructions (`ps2-vurecomp … --list`), 54 `lq`, 44 `sq`, 8 `clipw` (découpage contre le volume de vue), 7 `div`, 4 `xgkick`, sous-programmes (`bal` × 22). Il faut en tirer la formule exacte : transformation, éclairage (normale), coordonnées de texture, découpage, type de primitive et registres GIF écrits.

## 5. Étapes suivantes

1. Lire le microprogramme et écrire sa spécification : entrées (les 30 qw de constantes, le lot), calculs, sortie GIF.
2. Écrire un décodeur natif du maillage et un vérificateur : pour un lot réel, comparer les sommets que produirait le shader aux paquets GIF que le microprogramme produit aujourd'hui (même entrée, même sortie, nombre par nombre).
3. Dessin natif : maillages en tampons de sommets (gardés tant que leur mémoire ne change pas), texture et palette décodées une fois, shader de sommets équivalent, mélange fixe du GPU.
4. Brancher à la place des balises du programme 0x2c8050 ; comparer les images avec le chemin actuel ; mesurer.
5. Supprimer le chemin PS2 de ces dessins une fois vérifié ; passer aux autres programmes de la table.

Limites ⚠ : l'objet dessiné (personnages, décor ?) n'est pas encore identifié ; les `⚠` ci-dessus sont des lectures à confirmer.
