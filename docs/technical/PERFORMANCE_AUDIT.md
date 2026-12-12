# Audit de performance — 2026-12-05

Statut : **En développement**. Ce document rassemble les mesures de référence. Il sert de base de comparaison pour chaque optimisation : une optimisation n'est retenue que si elle améliore ces chiffres sans changer les images (sommes par image identiques) ni le son.

## 1. Banc de mesure (DEC-117)

- Variables du runner :
  - `PS2_RUNNER_BENCH=1` (ou un fichier qui reçoit chaque écart en µs) écrit à la fin une ligne `runner: bench pictures= seconds= avg_fps= low1_fps= low01_fps= min_fps= frame_ms_avg= p99_ms= max_ms= over25ms= over50ms=`. Le « 1 % low » est la moyenne des 1 % d'écarts les plus longs, convertie en images par seconde ; même calcul pour le « 0,1 % low ».
  - Ligne `runner: process cpu_user_s= cpu_sys_s= max_rss_mib=` (`getrusage` ; pas sous Windows).
  - Toutes les `PS2_RUNNER_STATS_EVERY` VBLANK : `runner: live period … | ms_per_s ee_wait vif_idle gs_idle gpu | sound_gaps=` (DEC-114, DEC-115).
  - Au démarrage, la ligne `ps2_gpu (Vulkan): api … extensions …` indique la version Vulkan et la présence des extensions d'accès ordonné aux pixels.
- Script de référence (hors dépôt) : `~/.cache/ps2-bench/bench.sh NOM RENDU ECHELLE [VBLANK]`.
  - Partie cadencée de 14 400 VBLANK (4 min) : intro, écran titre, menus, puis combat Gohan contre Vegeta à partir d'environ 3 min. Touches scriptées, carte mémoire de test.
  - Son actif ; GPU mesuré par `nvidia-smi` toutes les 0,5 s.
  - `GPU_PRESENT=1` : présentation par le GPU NVIDIA (sans cette variable, le pilote vidéo `offscreen` de SDL présente avec llvmpipe, sur le processeur).
  - `LVP=1` : rendu par lavapipe (Vulkan exécuté par le processeur).
- Machine : Ryzen 5 5600 (6 cœurs / 12 fils), 60 Go, RTX 5060 8 Go (pilote 595.99), Linux (Wayland). Aucun autre GPU matériel n'est présent : AMD, Intel, Adreno et Mali ne sont **pas mesurables ici** ⚠.

## 2. Pièges de mesure constatés

- **Présentation logicielle.** Avec `SDL_VIDEO_DRIVER=offscreen` seul, SDL affiche avec llvmpipe (12 fils à environ 19 % chacun). Vulkan semblait alors consommer 3,6 fois plus de processeur qu'OpenGL et prendre du retard en combat : c'était un effet du banc de test, pas du jeu. Toutes les références ci-dessous utilisent `GPU_PRESENT=1`.
- **Périphérique son factice.** Le pilote `dummy` de SDL consomme 48 200 à 48 500 échantillons/s au lieu de 48 000, d'où environ 2 trous toutes les 10 s. Sur la vraie sortie (PipeWire, silence joué, 3 min) : 47 991 à 48 000 échantillons/s, file stable entre 4 000 et 4 800 échantillons, **0 trou**. Les compteurs `sound_gaps` du banc ne valent donc que comparés entre eux.
- La production de son du jeu est exacte : 48 000 échantillons par seconde PS2 (demi-tampons de 512 échantillons cadencés sur l'horloge EE).

## 3. Références (4 min, fenêtre 1920 × 1080, image 4:3)

| Chemin | Résolution | FPS moy. | 1 % low | 0,1 % low | > 25 ms | CPU (s) | RSS max | VRAM max | GPU moy. |
|---|---|---|---|---|---|---|---|---|---|
| Vulkan + interlock (NVIDIA) | native 1440 × 1080 | 59,89 | 53,07 | 29,91 | 6 | 165 | 405 Mio | 430 Mio | 21 % |
| OpenGL (NVIDIA) | native 1440 × 1080 | 59,89 | 51,60 | 26,04 | 8 | 199 | 384 Mio | 466 Mio | 22 % |
| Vulkan + interlock (NVIDIA) | console | 59,89 | 52,99 | 28,51 | 6 | — ¹ | 426 Mio | 329 Mio | 5 % |
| **Vulkan sans interlock** (chemin des téléphones, NVIDIA) | native 1440 × 1080 | **33,45** | **12,42** | 11,60 | **7 041** | 330 | 422 Mio | 563 Mio | 39 % |
| lavapipe (GPU très faible) | console | 7,61 | 2,15 | 1,88 | 13 201 | 20 846 | 357 Mio | — | — |

¹ Mesure faite avant la correction du banc (présentation llvmpipe).

- VRAM : mémoire totale du GPU, bureau compris (≈ 277 Mio au repos).
- Les 6 images de plus de 50 ms des chemins rapides sont les 6 premières images après le démarrage (création des pipelines et textures du GPU), pas des lectures du disque : pire lecture 2,6 ms (DEC-121).

## 3 bis. Limite d'images (DEC-120)

| Réglage `fps` | Durée | Images/s montrées | 1 % low | VBLANK/s (vitesse du jeu) | CPU |
|---|---|---|---|---|---|
| auto (hors écran : aucune limite) | 4 min | 59,89 | 53,00 | 59,9 | 161 s |
| 45 | 1 min | 44,88 | 25,93 ² | 59,9 | 22,4 s |
| 30 | 1 min | 29,87 | 21,43 ² | 59,9 | 21,3 s |

² La première minute contient les chargements de l'intro (pire 117 ms) ; ces chiffres ne se comparent qu'entre eux.

## 3 ter. Machines faibles (DEC-122, DEC-123)

Processeurs réduits par `taskset` (Ryzen 5 5600, RTX 5060 avec interlock, 4 min) :

| Cœurs / fils | Résolution | FPS moy. | 1 % low | Trous du son | CPU |
|---|---|---|---|---|---|
| 1 / 2 | native 1440 × 1080 | 59,72 | 48,73 | 42 | 190 s |
| 1 / 2 | console | 59,89 | 53,58 | 29 | 172 s |
| 2 / 4 | native | 59,89 | 53,05 | 49 | 171 s |
| 2 / 4 | console | 59,89 | 54,37 | 48 | 153 s |
| 2 / 2 | native | 59,89 | 52,77 | 34 | 143 s |

Sans interlock, résolution de la console (RTX 5060) :

| Version | FPS moy. | 1 % low | > 25 ms | Trous du son | CPU |
|---|---|---|---|---|---|
| avant DEC-123 | 58,02 | 37,46 | 90 | 144 | 205 s |
| DEC-123 première version | 54,02 | 30,59 | — | — | 253 s |
| DEC-123 | **59,89** | **51,38** | 6 | 44 | 187 s |

PC portable Windows 11 réel (Ryzen 3 5300U, 4 cœurs / 8 fils, Radeon intégrée, **sans interlock**), mesure du processeur : cœur 93, tous 652 (bureau : 99 à 112 et 770 à 870). Rendus Vulkan et Direct3D 11 : tests du GS identiques au pixel près (486 vérifications chacun).

| Version, conditions | Résolution | FPS moy. | 1 % low | Trous du son |
|---|---|---|---|---|
| b730a75, hors écran | native 1200 × 900 | 10,18 | 3,98 | 2 124 |
| profil DEC-122, fenêtre | console | 26,35 | 11,31 | — |
| DEC-123 première version, fenêtre | console | 26,23 | 10,04 | 1 307 |
| **DEC-123**, fenêtre | console | **33,92** | **15,23** | 1 052 |

Avec DEC-123, en combat : le fil GS ne s'arrête jamais (`gs_idle` 4 ms/s). Il passe environ 350 ms/s à envoyer au GPU et le reste à traiter les commandes sur le processeur. Le cœur mesuré au démarrage du jeu ne vaut que 56 (93 au repos) : le portable ralentit sous charge. **Cause trouvée le 2026-12-06 : il était sur batterie** (17 %, en décharge, processeur à 1 789 MHz sur 2 600) pendant toutes les mesures ci-dessous.

| Version (DEC-124, DEC-125), conditions | Parcours | FPS moy. | 1 % low | Trous du son |
|---|---|---|---|---|
| couches triées, fenêtre | combat | 39,99 | 20,83 | — |
| + envoi sans attente | combat | 41,77 | 21,86 | — |
| + relectures ciblées | combat | 41,28 | 21,08 | — |
| même version, sans sommes d'image | cinématique 5 400 VBLANK | 56,95 | 26,33 | 45 |
| Direct3D 11 avec ROV | cinématique | 52,39 | 19,28 | 86 |
| envoi par lots de 512 primitives | cinématique | 57,05 | 26,11 | 43 |

Profil de la cinématique (DEC-124, Vulkan) : travail du fil GS = `layer_for` 31 %, `on_prim` 12 %, `ps2_gs_display_field` 11 %, `resolve` 8 %, copies 7 % ; il attend aussi le GPU (`vkWaitForFences`). Le fil EE alloue et libère un tampon GPU à chaque image dans la présentation SDL Vulkan (`SDL_UpdateTexture`, environ 9 % de son travail). Le fil VU est occupé à moitié. Dans les scènes 3D lentes (VBLANK 2 100 à 3 300) : `gs_idle` 150 à 220 ms/s, GPU 230 ms/s. DEC-125 retire la recopie de l'image affichée (non mesuré sur le portable).

DEC-126 (RTX 5060 forcée sans interlock, cinématique sans cadence, empreintes par mots de 64 bits) : couches 13,4 s, tuiles 12,7 s ; échantillons du fil GS 8 628 → 5 396 (`on_prim` 4 220 → 1 091). Portable non mesuré (hors réseau).

## 4. Constats

1. **Le chemin sans interlock est le goulot principal sur téléphone.** Confirmé par le journal du Galaxy S24 Ultra (`Adreno (TM) 750 (no pixel interlock)`). Même sur une RTX 5060, il tombe à 20 à 40 images/s dans les menus et en combat. Le fil GS n'est jamais inactif (`gs_idle=0`) et passe 400 à 490 ms par seconde dans les envois au GPU (passes et barrières de DEC-042 / DEC-112). Le reste est le traitement des commandes sur le processeur.
2. **Piste :** `VK_EXT_rasterization_order_attachment_access` (ou sa version ARM) donne un accès ordonné aux pixels par « input attachment », en une seule passe, et elle est faite pour les GPU à tuiles. lavapipe l'a ; la RTX 5060 non. Sa présence sur l'Adreno 750 n'est **pas encore connue** ⚠ : le journal du téléphone l'indiquera (ligne `ps2_gpu (Vulkan): api`).
3. **Chaque image fait un aller-retour GPU → mémoire centrale → GPU** : lecture de l'image (`ps2_gs_display_field`), puis envoi à la fenêtre SDL (`SDL_UpdateTexture`). Coût non chiffré à part ; à mesurer avant de changer.
4. Sur PC, avec interlock, ni Vulkan ni OpenGL ne prennent de retard. Vulkan consomme environ 17 % de processeur de moins qu'OpenGL. Le GPU est utilisé à environ 21 %.
5. Son sur PC : aucun trou sur la vraie sortie tant que les images sont à l'heure. Les trous apparaissent dès que le jeu passe sous 60 VBLANK/s (chemin sans interlock : 356 ; lavapipe : 123).

## 4 bis. Textures (DEC-132, 2026-12-11)

Mesures de l'équipe (rapports `~/.cache/ps2-bench/team/report-01` à `05`, hors dépôt), 4 min, Vulkan, RTX 5060, résolution native 1440 × 1080, pilote son factice :

| Version | Pack | 1 % low | 0,1 % low | Pire (ms) | > 25 / > 50 ms | CPU (s) | RSS (Mio) |
|---|---|---|---|---|---|---|---|
| départ | aucun | 50,61 | 23,61 | 55 | 12 / 5 | 145 | 449 |
| DEC-132 étapes 1-2 | aucun | 53,05 | 29,55 | 57 ¹ | 6 / 5 ¹ | 144 | 388 |
| départ | HD x4 | 37,92 | 12,98 | 159 | 35 / 12 | 232 | 16 167 |
| DEC-132 étapes 1-2 | HD x4 | 46,56 | 22,75 | 63 | 22 / 6 | 228 | 15 612 |

¹ Images du démarrage (création des pipelines).

Profil du fil GS en combat avec le pack : ~93 % du surcoût est le nommage (`ps2_texpack_hash`, `ps2_gs_read_row`, `ps2_texpack_decode`, `ps2_texpack_hash_rect`). Budgets de préchargement réduits sans ordre d'usage : 1 / 2 / 4 Gio → 209 / 195 / 190 images montrées avec les textures d'origine sur 4 min (8 avec le budget complet).

## 4 ter. DBZ Studio : décodage vidéo (DEC-142, 2026-12-12)

Outil seulement (le jeu n'est pas concerné). Ryzen de la machine de développement, construction RelWithDebInfo, un fil :

| Vidéo | Images | Temps | Images/s |
|---|---|---|---|
| Budokai 3 `OPENING.SFD` (512 × 448) | 2 823 | 13,7 s | 207 |
| Budokai 3 `ENDING00.SFD` (224 × 224) | 6 930 | 6,2 s | 1 121 |
| Budokai 2 `MOVIE_EU.SFD` (512 × 512) | 2 350 | 14,0 s | 167 |

Soit 5 à 7 fois le temps réel (30 ou 25 images/s). Avant le passage au tampon tournant (pl_mpeg recopiait le reste du flux à chaque image) : 136 à 154 images/s en 512 × 448. Export PNG à la taille d'origine de `ENDING00` (6 930 images + WAV) : 29 s, plusieurs fils.

## 4 quater. Portable de référence sur secteur (2026-12-12)

Mesures sur secteur, machine décrite dans `docs/performance/REFERENCE_LAPTOP.md`, chiffres dans `docs/performance/BENCHMARKS.md` (intro 5 400 VBLANK : 49,4 images/s, 1 % low 19,2 ; rendu par tuiles sans gain) et mémoire de la recompilation dans `docs/performance/MEMORY_OPTIMIZATION.md` (DEC-144).

## 5. Non mesuré ⚠

- Versions US et PAL (DEC-128) : vitesse jamais mesurée (seulement des parties hors écran sans cadence) ; la version PAL affiche 50 images par seconde.

- Plafonds mémoire des textures HD (DEC-135) : effet sur la fluidité avec le pack HD non mesuré (mesure du 2026-12-12 faussée : un autre programme occupait le GPU à 95 %). Avec le pack sur la RTX 5060 : cache de textures plafonné à 11 271 Mio (20 % des 56 381 Mio disponibles), mémoire du processus 12 038 Mio.
- Steam Deck (pas d'appareil).
- GPU Intel, Mali, Adreno (hors journal du téléphone) ; AMD : un seul GPU intégré.
- Vraie fenêtre avec VSync sur l'écran : les mesures se font hors écran pour ne pas déranger le bureau.
