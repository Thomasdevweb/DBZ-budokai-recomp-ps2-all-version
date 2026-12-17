# Banc d'essai de combat (2026-12-17)

Un combat réel rejoué à l'identique, sans joueur, pour mesurer le jeu là où il travaille le plus.

## Parcours

`scripts/bench_game.ps1 -Iso <ISO> -Fight` pose ces appuis sur la manette 1 (`PS2_RUNNER_PRESS`, VBLANK du jeu) :

| VBLANK | Touche | Écran |
|---|---|---|
| 1 300 | START | passe l'intro |
| 1 900 | START | écran titre |
| 2 200, 2 260 | haut, rond | « ニューゲーム » (nouvelle partie) |
| 2 400 | rond | « いいえ » : pas de données sur la carte mémoire (le banc ne dépend pas de la sauvegarde) |
| 3 050, 3 150 | droite, rond | menu principal → « 対戦 » (versus) |
| 3 700 … 3 900 | bas ×3, rond | « COM vs COM » |
| 4 200 … 4 720 | rond, droite ×2, rond, rond, rond | Son Goku (Normal) contre Krillin (Normal) |
| 5 000 | rond | premier terrain (牧草地, prairie au moulin) |

Le combat commence à « READY? » vers 5 760, Krillin gagne vers 10 500. Les deux personnages sont joués par le jeu. Plage mesurée : périodes de 10 s finissant entre 6 000 et 10 200 (`tools/profile/live_periods.py LOG --from 6000 --to 10200`).

**Reproductible :** deux passages, 16 captures prises au même VBLANK (`PS2_RUNNER_SNAP_DIR`, toutes les 300 de 5 700 à 10 200) identiques octet pour octet. ⚠ Une capture `PS2_PRESENT_SHOT` (numéro d'image présentée, pas VBLANK) n'est pas comparable d'un réglage à l'autre : le numéro dépend des retards.

## Premiers résultats (portable de référence, build MSYS2, Vulkan, 1 600 × 900, 16:9, échelle fixe)

| Mesure | `PS2_NATIVE_VU=1` (défaut) | `PS2_NATIVE_VU=0` |
|---|---|---|
| Temps processeur (passage entier, menus compris) | 158,6 / 156,5 s | 157,2 / 156,5 s |
| Images/s par période de combat | 59,9 partout | 59,9 partout |
| Images en retard dans le combat | 22 / 20 | 29 / 24 |

**Le programme remplacé par DEC-153 (`vu1_002c8064`) ne tourne pas en combat** (0 exécution) : il dessine des scènes de l'intro. D'où aucune différence.

Profil par échantillons du même passage (`PS2_RUNNER_SAMPLE`, `PS2_RUNNER_GS_SOURCES=1`, 193 s de processeur) :

| Fil | Ce qui coûte |
|---|---|
| GS (le plus chargé : 170 à 270 ms d'attente par seconde en combat, près de la saturation) | envois de textures par le VIF (`path2`, `trx_host_data`, `ps2_gs_write`) : 52 % du temps de traitement GS du passage (454 M quadwords) ; puis les primitives des modèles (`on_prim`, `layer_for`) |
| VU1 | `vu1_002b58dc` (≈ 9,5 s) et `vu1_002c368c` (≈ 7,0 s) : les programmes des modèles du combat ; `vu1_002bc8dc` (0,5 s) |
| EE (jeu) | code du jeu, opérations flottantes imitées (`arith4`, `ps2_vmula`), son (`ps2_hsyn_render_to`) |

Prochaines cibles pour le combat : les envois de textures sur le fil GS, puis `vu1_002b58dc` et `vu1_002c368c` (même méthode que DEC-153).
