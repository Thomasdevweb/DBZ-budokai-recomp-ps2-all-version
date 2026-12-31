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
| 4 200 … 4 720 | rond ×4 (le second curseur est déjà sur Krillin ; « droite ×2 », retiré le 2026-12-31, menait à un personnage verrouillé) | Son Goku (Normal) contre Krillin (Normal) |
| 5 000 | rond | premier terrain (牧草地, prairie au moulin) |

Le combat commence à « READY? » vers 5 760, Krillin gagne vers 10 500. Les deux personnages sont joués par le jeu. Plage mesurée : périodes de 10 s finissant entre 6 000 et 10 200 (`tools/profile/live_periods.py LOG --from 6000 --to 10200`).

**Reproductible :** deux passages, 16 captures prises au même VBLANK (`PS2_RUNNER_SNAP_DIR`, toutes les 300 de 5 700 à 10 200) identiques octet pour octet. ⚠ Une capture `PS2_PRESENT_SHOT` (numéro d'image présentée, pas VBLANK) n'est pas comparable d'un réglage à l'autre : le numéro dépend des retards.

**Contrôle automatique (DEC-181) :** `scripts/fight_reference.ps1 -Iso <ISO> -Reference ref.json -Save` avant une modification, puis la même commande sans `-Save` après : empreintes d'une image par seconde et de tout le son.

## Premiers résultats (portable de référence, build MSYS2, Vulkan, 1 600 × 900, 16:9, échelle fixe)

| Mesure | `PS2_NATIVE_VU=1` (défaut) | `PS2_NATIVE_VU=0` |
|---|---|---|
| Temps processeur (passage entier, menus compris) | 158,6 / 156,5 s | 157,2 / 156,5 s |
| Images/s par période de combat | 59,9 partout | 59,9 partout |
| Images en retard dans le combat | 22 / 20 | 29 / 24 |

**Le programme remplacé par DEC-153 (`vu1_002c8064`) ne tourne pas en combat** (0 exécution) : il dessine des scènes de l'intro. D'où aucune différence.

## Où le combat coûte (mesuré le 2026-12-17)

Profil par échantillons (`PS2_RUNNER_SAMPLE`) du passage jusqu'à 10 300 moins celui jusqu'à 5 700 : le combat seul, ≈ 76 s. ⚠ Les échantillons dans `ntdll.dll` sont surtout un biais de l'échantillonneur Windows (un fil qui a tourné un peu puis s'est mis en attente est vu dans l'attente) : ils ne sont pas comptés ci-dessous.

| Fil | Travail mesuré | Détail |
|---|---|---|
| GS (image) | ≈ 17 s | `ps2_gs_write` 3,5 s, primitives (`on_prim`, `layer_for`, `vertex`) 4,1 s, écriture des textures `trx_host_data` **1,6 s**, relectures `resolve` 0,8 s |
| VU1 | ≈ 21 s | `vu1_002b58dc` 9,1 s, `vu1_002c368c` 6,5 s (modèles du combat) |
| EE (jeu) | ≈ 17 s | opérations flottantes imitées (`arith4`, `ps2_vmula`), accès mémoire, son |

**Textures (compteur provisoire, retiré) :** 3,2 Go envoyés en 73 s de combat (≈ 11 textures 8 bits de 256 × 256 renvoyées à chaque image dans la même zone). Les renvois sont nécessaires : entre deux envois identiques au même endroit, d'autres textures ont réécrit la zone (2 % seulement des octets s'y trouvaient déjà). Un envoi sur ≈ 14 oblige à dessiner d'abord les primitives en attente (≈ 7 000 lots forcés en combat, ≈ 1,6 par image).

**Attente de la carte graphique :** le fil GS attend la carte ≈ 340 à 400 ms par seconde (`gpu=` des lignes de période) : chaque lot de dessin (≈ 430 par seconde) attend la fin du précédent avant d'écrire ses tampons (`VkDev::wait_gpu`, un seul jeu de tampons). C'est la plus grosse part du temps du fil GS en combat, devant l'écriture des textures.


Prochaines cibles pour le combat : ne plus attendre la carte graphique entre deux lots de dessin (plusieurs jeux de tampons) ; puis `vu1_002b58dc` et `vu1_002c368c` (même méthode que DEC-153). **Fait le 2026-12-31 (DEC-182) :** 88 % des exécutions VU1 du passage sont natives.

## Combat en HD à la taille de l'écran (mesuré le 2026-12-17)

Sur le portable de référence, le profil matériel (DEC-122 : Radeon sans *pixel interlock*) limite le jeu à la résolution de la console : 640 × 448, agrandi à l'écran (image pixelisée). Mesure sans cette limite (`PS2_RUNNER_MAX_SCALE=0`, nouveau réglage de test), fenêtre 1 600 × 900, 16:9 : le jeu est dessiné en **1 600 × 900**.

| | Résolution console (défaut du profil) | 1 600 × 900 |
|---|---|---|
| Images/s par période de combat | 59,9 | 17,3 à 18,8 (moyenne 18,0) |
| Attente de la carte par le fil GS | 340 à 400 ms/s | 785 ms/s (carte saturée) |

Temps de la carte par sorte de travail (`PS2_VK_GPU_TIMES=1`, horodatages Vulkan ; tranche de 12 459 lots, surtout du combat, 49,5 s de carte) :

| Travail | Temps |
|---|---|
| Dessin en couches, image agrandie (`draw_hd`) | **33,1 s** |
| Dessin natif (DEC-146), image agrandie, avec la conversion Z → profondeur | 6,4 s |
| Retour de la profondeur vers l'image Z, agrandie | 1,6 s |
| Dessin en couches à la résolution console | 5,7 s |
| Dessin natif à la résolution console, retour Z | 1,4 s |
| Envois, relectures, fin de lot | 1,3 s |

Pourquoi le dessin en couches (sonde provisoire, retirée ; surface des primitives à la résolution console, pendant le combat) : 2,7 Gpx passent par le dessin natif ; **7,9 Gpx sont refusés parce qu'ils sont mélangés (transparence) avec le Z non écrit** (3,1 Gpx avec le test Z GEQUAL, 4,8 Gpx avec un autre test Z) ; 1,2 Gpx sans test Z GEQUAL. Ce sont les effets du combat (auras, éclats, ombres, interface).

Conclusion : pour jouer en HD sur ce portable, il faut dessiner ces primitives mélangées sans le chemin en couches dans l'image agrandie (le mélange du GPU lui-même). Tant que ce n'est pas fait, la limite du profil reste.

### Après DEC-154 (mélange par la carte dans l'image agrandie)

Même combat, 1 600 × 900, `PS2_RUNNER_MAX_SCALE=0` : **20,0 images/s** de moyenne (19,0 à 21,0 par période) au lieu de 18,0 ; 1,27 M de primitives prises par le mélange de la carte. Temps de la carte sur la fin du combat (19 496 lots) : mélange par la carte 27,6 s, dessin en couches agrandi 22,2 s, dessin natif agrandi 8,4 s, retour Z agrandi 2,4 s, dessin en couches console 9,1 s. Le mélange par la carte coûte presque autant que le dessin en couches qu'il remplace. Ce qui coûte, c'est le travail par pixel (lecture des textures dans la mémoire du GS reconstruite, à la taille de l'écran), pas l'ordre des primitives.

Décision de l'utilisateur (2026-12-17) : le portable garde la résolution de la console par défaut ; la HD est mise de côté.

### Essais du 2026-12-17 (soir) : textures et profondeur — sans gain, non gardés

Même combat, 1 600 × 900, `PS2_RUNNER_MAX_SCALE=0`, Radeon du portable (moyenne des images/s pendant le combat ; référence avec DEC-154 : 20,0) :

| Essai | Images/s | Ce que ça montre |
|---|---|---|
| Sonde : texture remplacée par une constante (image fausse, mesure seule) | 23,0 | décoder les textures dans la mémoire du GS coûte environ 17 % du temps de la carte, pas plus |
| Z gardé dans la profondeur de la carte, converti seulement à la demande | 19,3 | le jeu alterne sans cesse dessin natif et dessin en couches sur le même Z : 28 512 conversions vers la profondeur, 38 364 retours, presque autant qu'avant |
| Idem, avec les effets mélangés de l'image HD testés (et écrits) par la profondeur | 20,2 | il reste 51 338 conversions et 47 873 retours : ce sont surtout les dessins en couches qui écrivent le Z (24 870 retours) ou le lisent (19 996) |

Conclusion : ni les textures ni les conversions du Z ne sont, seules, la cause. Le temps va dans le grand nombre de petits rendus séparés par des barrières (environ 74 000 lots, chacun avec une passe à la résolution console et une passe HD), et dans les 15 221 relectures de l'image vers la mémoire locale (8,3 Gio). Code des deux derniers essais retiré (non commité). Prochaine étape : mesurer avec un profileur GPU où la carte attend, avant de changer la méthode.

### Où va le temps de la carte en HD (2026-12-17, nuit)

Radeon GPU Profiler refuse la Radeon du portable (Vega, « GPU not supported » : RDNA seulement) ; Radeon GPU Analyzer n'a rien produit pour nos pipelines. Mesures faites avec nos horodatages (`PS2_VK_GPU_TIMES=1`), même combat, sans la limite du profil :

| Essai | Images/s | Temps de la carte (tout le parcours) |
|---|---|---|
| 1 600 × 900 (référence, DEC-154) | 20,0 | 259 s |
| 960 × 540 | 31,2 | 153 s |
| 1 600 × 900, sonde : shaders réduits à une couleur fixe (image fausse) | 40,0 | 101 s |

- Le temps de l'image agrandie suit le nombre de pixels : environ 111 s par million de pixels, plus 52 s fixes ; en 1 600 × 900, les trois quarts sont du travail par pixel.
- Ce travail est surtout celui du shader : un shader unique qui fait tout le GS pour chaque pixel (lecture de la primitive dans un tampon, texture décodée dans la copie de la mémoire du GS, test alpha, lecture-écriture de l'image en mémoire de stockage). Le réduire à rien fait passer de 20 à 40 images/s ; le dessin en couches de l'image agrandie en est le plus gros morceau (94 → 18 s).
- Même sans travail dans le shader, il reste 40 images/s : les passes, barrières, conversions du Z (18 s) et attentes de la carte restent à réduire ensuite.

Conclusion : pour la HD à la taille de l'écran, il faut des shaders légers (textures décodées une fois dans de vraies textures lues par la carte, paramètres de la primitive passés avec les sommets, une variante par sorte de dessin) pour la plupart des primitives, puis moins de passes.

### Après DEC-155 (textures décodées une fois, shader léger du dessin natif)

Même combat, 1 600 × 900, `PS2_RUNNER_MAX_SCALE=0`, `PS2_VK_GPU_TIMES=1` :

| Essai | Images/s | Primitives au shader léger | Décodages | Dessin natif agrandi |
|---|---|---|---|---|
| Référence DEC-154 | 20,0 | — | — | 41,8 s |
| Cache sans vérification du contenu | 19,7 | 0,28 M | 430 | 41,8 s |
| Cache vérifié par le contenu, filtrage de la carte | 20,2 | 48,8 M | 101 | 32,9 s |
| Cache vérifié par le contenu, lecture exacte (gardé) | 20,0 | 48,8 M | 101 | 35,3 s |

- Le jeu renvoie ses textures dans la mémoire du GS à chaque image : se fier aux pages « écrites » faisait tout décoder sans cesse. Vérifié par le contenu, tout le combat n'a besoin que de 101 décodages.
- La lecture exacte coûte 2,4 s de plus que le filtrage de la carte, mais l'image est identique au bit près (le filtrage de la carte donnait quelques pixels faux au seuil du test alpha).
- Les images/s ne bougent pas : il reste le dessin en couches agrandi (94 s) et le mélange par la carte (64 s), qui décodent encore les textures pour chaque pixel. Étape suivante : le même cache pour ces deux chemins.

### Après DEC-155 étape 2 (textures décodées dans tous les dessins)

Même combat, 1 600 × 900 : **21,6 images/s** de moyenne (20,7 au plus bas) au lieu de 20,0. Temps de la carte : 253 → 234 s (dessin en couches agrandi 94 → 84 s, mélange par la carte 64 → 58 s, dessin natif agrandi 35 s, couches console 28 → 26 s, retour Z agrandi 12 s). 51,1 M de primitives sur 55,6 M lisent une texture décodée ; 945 décodages pour tout le parcours. Image identique au bit près.

La sonde « texture constante » donnait 23 images/s : le décodage des textures est presque entièrement retiré. Pour aller plus loin en HD, il faut maintenant réduire le travail par pixel du dessin en couches (lecture-écriture de l'image en mémoire de stockage, barrières entre couches) et les conversions du Z.

### Après DEC-156 (palettes 32 bits au mélange de la carte)

Même combat, 1 600 × 900 : **22,1 images/s** (21,5 au plus bas). 3,15 M de primitives au mélange par la carte (1,27 M avant) ; rendus en couches agrandis 176 209 → 55 796. Temps de la carte 228 s : couches agrandies 66 s, mélange 70 s, natif agrandi 35 s, couches console 26 s, retour Z agrandi 12 s. Moins de rendus et de barrières n'a presque rien changé : le temps suit le nombre de pixels dessinés par les effets.

### Après DEC-157 (filtre bilinéaire en une lecture groupée)

Même combat, 1 600 × 900 : **22,9 images/s** (21,9 au plus bas). Temps de la carte 221 s : mélange agrandi 66 s, couches agrandies 64 s, natif agrandi 35 s, couches console 25 s, retour Z agrandi 12 s. Sondes : une texture constante donnerait 29 images/s, un filtre « plus proche » partout 24 ; le reste est le coût des pixels des effets et du dessin natif agrandi.

### Coût des effets agrandis : essais (2026-12-18, rien de gardé)

Même combat, 1 600 × 900, portable de référence, après DEC-157 (référence : 22,9 images/s, temps de la carte 221 s).

Surfaces dessinées (compteur temporaire, millions de pixels console, boîtes englobantes, combat court) : natif 2 041 (27,2 M primitives, 32 s), mélange par la carte 3 698 (1,9 M, 35 s), couches 3 982 (0,21 M, 50 s). Les effets sont peu nombreux mais très grands.

Registres des shaders, lus par le pilote (`VK_KHR_pipeline_executable_properties`, sonde temporaire) : 51 à 58 registres vectoriels par pixel, soit 4 vagues par unité au lieu de 10.

| Essai (combat complet) | Images/s | Temps de la carte | Exact |
|---|---|---|---|
| Référence DEC-157 | 22,9 | 221 s | oui |
| Variante légère des shaders (sans décodage de la mémoire locale, sans packs : 40 registres au lieu de 51) pour les primitives à texture décodée ou sans texture | 22,6 | 220 s (couches 64 → 57 s, mélange et natif inchangés) | oui |
| La même, fragments d'une vague traités primitive par primitive (fiche de la primitive en registres scalaires) | 22,6 | 218 s | oui |
| Division entière du shader remplacée par une estimation flottante corrigée | 22,2 | 228 s | oui |
| Test de découpe par multiplications au lieu de divisions | 22,7 | 222 s | oui |

Sondes (combat court, 8 000 VBLANK, image fausse, référence ≈ 22,5) : profondeur non écrite par le shader natif (la carte peut écarter tôt les pixels cachés) 22,4 ; divisions entières remplacées par des divisions flottantes non corrigées 23,4 ; numéro de primitive pris sur le premier pixel de chaque vague 25,1 (trompeur : aux bords, des pixels sont calculés avec une autre primitive et font moins de travail).

Conclusion : ni le nombre de registres, ni la lecture de la fiche de la primitive, ni les divisions, ni le rejet précoce de profondeur ne limitent le mélange et le dessin natif agrandis sur cette carte. Le temps suit la surface des effets en 1 600 × 900 ; pour aller nettement plus loin, il faut dessiner moins de pixels (pas un shader plus court).

Leçon d'outillage : filtrer la sortie de construction avec `grep "rror:"` laisse passer les lignes `ERROR:` de glslang ; une construction arrêtée laissait d'anciens exécutables de test, et des résultats incohérents. Ne lancer les tests que si la construction réussit.


### DEC-158 : « Scale de résolution » (2026-12-18)

Même combat, fenêtre 1 600 × 900 en 16:9, `render_scale` dans `display.ini` :

| Scale | Taille dessinée | Images/s (min) | Temps de la carte |
|---|---|---|---|
| 50 % | 800 × 450 | 40,9 (39,9) | 91 s (couches console 25 s, couches agrandies 16 s, natif agrandi 11 s) |
| 75 % | 1 200 × 675 | 30,5 (29,7) | 148 s |
| 100 % | 1 600 × 900 | 22,7 (22,0) | 222 s |

### DEC-159 : tampons affichés dessinés à la grande taille seulement (2026-12-18)

Même combat, fenêtre 1 600 × 900, 100 % :

| | Images/s (min) | Temps de la carte |
|---|---|---|
| Avant | 22,7 (22,0) | 222 s (dessin console 33 s, relectures 15 221 / 8 323 Mio) |
| DEC-159 | 24,7 (24,1) | 198 s (dessin console 0, rattrapages 4 930 : copies 4,5 s ; relectures 4 933 / 2 697 Mio) |

Restent : couches agrandies 67 s, dessin agrandi 62 s, natif agrandi 38 s, Z agrandi 16 s.

### DEC-160 : copie locale sur la carte, fond net (2026-12-18)

Même combat, fenêtre 1 600 × 900, 100 % :

| | Images/s (min) | Temps de la carte |
|---|---|---|
| DEC-159 | 24,7 (24,1) | 198 s (relectures 4 933 / 2 697 Mio) |
| Copie sur la carte, lue à la taille console | 24,4 | 200 s |
| + copie lue à la grande taille (dessin en couches) | 22,1 | 218 s (dessin agrandi 108 s) |
| + mélange agrandi (`draw_hd_blend`) | 22,8 | 211 s |
| + envois au bloc près, blocs écrits en partie, textures au bloc près (DEC-160) | 23,2 (22,6) | 212 s (relectures 4 531 / 2 477 Mio) |

La relecture restante (une par image) vient d'une texture 8 bits qui lit 8 lignes de la copie.

### DEC-161 : textures lues sans relecture, conversion sur la carte (2026-12-18)

Même combat, fenêtre 1 600 × 900, 100 % :

| | Images/s (min) | Temps de la carte |
|---|---|---|
| DEC-160 | 23,2 (22,6) | 212 s (relectures 4 531 / 2 477 Mio) |
| DEC-161 | 24,1 (23,5) | 209 s (relectures 7 / 3 Mio ; 306 748 blocs mis dans la mémoire locale de la carte) |

### Budget d'une image en combat HD et sondes de la transparence (2026-12-18)

Même combat, fenêtre 1 600 × 900, 100 %, après DEC-161. Le fil GS attend la carte 77 % du temps : la carte limite. Temps de carte par image de combat (≈ 31 ms ; 60 images/s demandent 16,7 ms) : transparence agrandie ≈ 16 ms (≈ 7 rendus), dessin en couches agrandi ≈ 6 ms, dessin natif agrandi ≈ 4 ms, retour du Z ≈ 2 ms, copies ≈ 1,7 ms, envois et fin ≈ 1,2 ms.

| Sonde (image fausse, mesure seule) | Images/s | Transparence agrandie (tout le parcours) |
|---|---|---|
| Référence DEC-161 | 23,3 à 24,1 | 75 à 81 s |
| Shader de transparence réduit à une couleur fixe | 31,8 | 28 s |
| Texture fixe dans la transparence (le reste du shader gardé) | 30,6 | 37 s |

- Dans la transparence : lecture des textures ≈ 38 s, reste du shader ≈ 9 s, pixels et mémoire ≈ 28 s.
- Essai non gardé : divisions de la lecture de la copie HD faites une fois par pixel au lieu de quatre (aucun gain, 81 s ; le compilateur le faisait déjà).
- D'un passage à l'autre, les temps varient d'environ 10 % (chaleur du portable) : comparer des écarts plus grands que ça.
