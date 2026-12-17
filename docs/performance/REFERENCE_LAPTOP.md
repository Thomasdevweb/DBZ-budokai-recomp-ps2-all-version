# Machine de référence basse consommation — HP Laptop 17-cp0xxx

Relevé du 2026-12-12 sur la machine elle-même (`Win32_*`, journal `runner: hardware scan` du jeu). Toutes les valeurs ci-dessous sont mesurées ; ce qui n'a pas pu l'être est marqué ⚠.

## 1. Configuration détectée

| Élément | Valeur |
|---|---|
| Processeur | AMD Ryzen 3 5300U (Zen 2, « Lucienne »), 4 cœurs / 8 fils, 2,6 GHz de base, L2 2 Mio, L3 4 Mio |
| Vitesse mesurée par le jeu | 91–92 sur un cœur (100 = un cœur du Ryzen 5 5600 de développement) ; tous les fils : 652 (mesure DEC-123) |
| RAM | 8 Go (7 502 Mio visibles), **un seul module** Samsung DDR4-3200 SO-DIMM (emplacement 2) → **simple canal** |
| RAM disponible au repos de la session de mesure | 1,6 à 2,2 Gio (navigateur, Claude, Defender, Explorer ouverts) |
| Mémoire engagée au repos | ≈ 9 Gio sur une limite de 14,3 Gio (fichier d'échange) |
| GPU | AMD Radeon intégrée (Vega, 6 CU, id 0x164C), pilote 31.0.21925.1001 du 20/05/2026 |
| Mémoire vidéo | 512 Mio réservés dans la RAM + mémoire partagée prise sur les 8 Go |
| API graphiques | Vulkan 1.3.260 (148 extensions, **aucune** pour l'accès ordonné aux pixels : `EXT_fragment_shader_interlock=0`, `rasterization_order_attachment_access=0`), Direct3D 11, OpenGL |
| Écran | 1 600 × 900, 60 Hz |
| Stockage | SSD NVMe Intel SSDPEKNU512GZH (660p/670p, QLC), 512 Go |
| Système | Windows 11 Famille 10.0.26300, mode d'alimentation « Utilisation normale » |
| Alimentation pendant les mesures | **secteur**, batterie à 100 % (les mesures DEC-124 du 2026-12-06 étaient sur batterie à 1,8 GHz) |
| Températures | ⚠ non lisibles (`MSAcpi_ThermalZoneTemperature` : accès refusé sans droits administrateur ; aucun outil installé) |

## 2. Limites matérielles qui comptent pour le jeu

1. **Pas d'accès ordonné aux pixels sur le GPU.** Le jeu prend le chemin « sans interlock » (passes par couches, DEC-112 / DEC-123 / DEC-124), coûteux en processeur pour le fil GS. C'est le goulot principal mesuré (§3).
2. **Mémoire en simple canal.** DDR4-3200 sur un canal : ≈ 25,6 Go/s théoriques partagés entre le processeur et le GPU intégré. Ajouter un second module de 8 Go doublerait la bande passante du GPU intégré ; non mesurable ici (un seul module) ⚠.
3. **RAM disponible faible** : avec les programmes habituels ouverts, il reste environ 2 Gio. Tout outil du projet doit raisonner sur la mémoire *disponible*, pas sur les 8 Go.
4. **4 cœurs physiques** : au-delà de 3 à 4 tâches lourdes en parallèle, le gain est faible et la mémoire s'épuise (voir `MEMORY_OPTIMIZATION.md`).

## 3. Où part le temps du jeu (mesuré, intro sans manette, 5 400 VBLANK)

Ligne `runner: live period` toutes les 10 s (DEC-115 ; `ms_per_s` = millisecondes par seconde) :

| VBLANK | Images/s | `ee_wait` | `gs_idle` | `gpu` | Trous du son |
|---|---|---|---|---|---|
| 1 200 (logos, 2D) | 59,9 | 0 | 694 | 211 | 0 |
| 1 800 | 59,9 | 0 | 489 | 386 | 0 |
| 2 400 | 52,4 | 270 | 221 | 566 | 14 |
| 3 000 (scène 3D) | 34,9 | 644 | **7** | 718 | 47 |
| 3 600 | 36,5 | 526 | 86 | 677 | 40 |
| 4 200 | 59,9 | 0 | 220 | 545 | 0 |
| 5 400 | 47,4 | 596 | 18 | 722 | 25 |

Lecture : dans les scènes 3D, le **fil GS ne s'arrête jamais** (`gs_idle` ≈ 0) et passe ≈ 720 ms/s dans les envois au GPU ; le code du jeu (EE) attend ce fil 600 ms/s. Le GPU lui-même est occupé à 55–63 % (moteur 3D, compteur Windows). Le goulot est donc **le travail du fil GS côté processeur pour le chemin sans interlock**, pas le GPU, pas la RAM, pas le disque (pire lecture 0,4 à 11 ms, < 7 Mio par 10 s), pas la recompilation.

Le son ne coupe que lorsque le jeu passe sous 60 VBLANK/s (même constat que DEC-117) : c'est une conséquence du goulot GS, pas un défaut de la sortie audio.

### 3 bis. Mise à jour du 2026-12-17 (DEC-146, DEC-149)

Même intro, fenêtre 1 600 × 900, 16:9, journal de diagnostic éteint, build MSYS2 local :

| VBLANK | Avant DEC-149 (796 × 448) images/s · `gs_idle` · `gpu` | Après DEC-149 (640 × 448) images/s · `gs_idle` · `gpu` |
|---|---|---|
| 1 800 | 59,9 · 450 · 412 | 59,9 · 785 · 136 |
| 3 000 (scène 3D) | 57,9 · 287 · 409 | 60,0 · 695 · 116 |
| 3 600 | 60,0 · 412 · 323 | 60,0 · 705 · 113 |
| Total | 240 images en retard, CPU 66,4 s | 12 images en retard, CPU 53,4 s |

Ensuite DEC-150 (présentation par le rendu SDL « gpu ») : temps processeur moyen 53,4 → 48,2 s sur la même intro, mémoire privée +75 Mio.

Puis DEC-151 (l'image reste sur la carte, présentée par notre rendu Vulkan), passages alternés du même build :

| | Rendu SDL « gpu » (DEC-150) | Présentation directe (DEC-151) |
|---|---|---|
| Temps processeur | 46,8 / 47,5 / 47,3 s | 45,3 / 45,1 / 45,2 s (−4,2 %) |
| Mémoire privée maximale | 414 Mio | 307–308 Mio |
| Mémoire GPU partagée maximale | 175–191 Mio | 98 Mio |
| Images en retard | 13 / 13 / 24 | 10 / 10 / 13 |

Puis DEC-152 (Direct3D 11 et OpenGL, échelle fixe, passages alternés) : Direct3D 11 temps processeur 76,5 / 77,6 → 59,0 / 57,7 s, images/s par période la plus basse 43,4 → 51,9 ; OpenGL 88,2 / 88,5 → 83,8 / 83,9 s, mémoire privée 405 → 377 Mio (OpenGL direct désactivé par défaut, ISSUE-148).

Le dessin natif (DEC-146) avait déjà levé l'essentiel du goulot du tableau précédent ; le reste venait du 16:9 dessiné plus large que la console (image agrandie, DEC-149).

## 4. Mémoire du jeu

| Mesure | Valeur |
|---|---|
| Processus `ps2-game` : pic de mémoire physique | 258 Mio |
| Processus : pic de mémoire privée (engagée) | 358 Mio |
| Mémoire GPU du processus (compteurs Windows) | 122 Mio partagée + 106 Mio dédiée |
| Total attribuable au jeu | ≈ 490 Mio |
| Plafonds des textures HD calculés au lancement (DEC-135) | RAM 401 Mio, GPU 64 Mio |

Le jeu tient largement dans la mémoire disponible. Lors du premier essai, la RAM disponible du système est descendue de 1 969 à 630 Mio alors que le jeu n'en prenait que ≈ 490 : la différence vient des autres programmes (non reproduit aux trois essais suivants : baisse de 200 à 350 Mio).

## 5. Résultats et optimisations

Voir `BENCHMARKS.md` (chiffres), `MEMORY_OPTIMIZATION.md` (recompilation) et `docs/testing/WINDOWS_VALIDATION.md` (ce qui a été réellement essayé).
