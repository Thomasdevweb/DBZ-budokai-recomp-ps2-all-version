# Audit du moteur PC — 2026-12-31

Branche `devtest`, commit `2e351df`. Audit seul : aucun fichier du moteur modifié. Les chiffres et lignes de code ci-dessous sont ceux d'avant les corrections.

**Suivi :** tâches 1.1, 1.2, 1.3, 2.1 et 2.2 faites le 2026-12-31 (DEC-173). 1.1 reste à confirmer par la CI Windows. 1.2 : mémoire GPU en jeu et processeur par fil non ajoutés. 2.2 : taille console au lieu de proportions gardées, qui auraient coûté plus cher.

**Suite, 2026-12-31 :** tâches 2.5, 3.1, 3.2, 3.3 et 3.4 faites (DEC-174 à DEC-177). À confirmer par la CI : Direct3D 11 et lanceur Qt.

**Fin de ce qui se fait sur ce PC, 2026-12-31 :** tâches 2.3, 2.4, 3.5 et priorité 4, point 1, faites (DEC-178 à DEC-181). L'hypothèse du §5 est tranchée : les versions Europe et États-Unis n'utilisaient pas le programme natif ; corrigé. Correction de la ligne ci-dessus : la CI ne compile ni le lanceur Qt, ni Direct3D 11 (outils absents), ils restent à vérifier. Restent : 3.6 (vrais PC modestes, matériel à trouver), A8 et le reste de 1.2 (diagnostic seulement), puis le dessin natif des combats (priorité 4, point 2).

**Priorité 4, point 2, commencée le 2026-12-31 :** calcul des modèles des combats en natif (DEC-182). Copie des textures accélérée (DEC-183). Lots de dessins allégés (DEC-184). Modèles envoyés directement au rendu (DEC-185). Reste la transformation des sommets par la carte, gain possible limité.

Niveaux de preuve : **confirmé** (mesuré ou lu dans le code), **probable** (déduit de mesures), **hypothèse** (à vérifier).

## 1. Résumé

1. Le premier cran d'échelle au-dessus de la taille console (640×448) change de méthode de rendu. En combat, le temps GPU augmente de 62 % d'un coup ; environ 90 % de cette hausse vient des copies d'images, dont la source principale probable est `catch_up_gpu`. **Confirmé** pour les copies.
2. Le son n'est pas touché par l'échelle elle-même : il coupe quand le jeu passe sous 60 images/s, quelle qu'en soit la cause. **Confirmé.**
3. Sur ce PC (Ryzen 5 5600, RTX 5060), le défaut signalé « vers 5 % » **n'a pas été reproduit** en Vulkan à 45, 100 et 105 % : 60 images/s, même limité à 2 fils du processeur (45 et 100 %). Il est reproduit à 400 % : 48 images/s, 27 coupures par période.
4. Une machine déjà proche de sa limite bascule donc probablement au premier cran. **Probable** : aucun PC modeste n'était disponible.

## 2. Problème prioritaire : l'échelle

### A. Symptôme
Son haché et défauts d'image dès que l'échelle augmente. Le PC, l'écran, l'API et la version concernés ne sont pas connus.

### B. Preuves
Combat scripté COM contre COM, ISO japonaise, fenêtre 1600×900, Vulkan **sans interlock** (cas des petits GPU), essais faits un par un, sans capture d'écran. Le jeu est limité à 2 fils du même cœur. « Occupé » = 1000 − `gs_idle`, période finissant au VBLANK 6600.

| Échelle | Taille dessinée | Images/s | Fil GS occupé (ms/s) | Attente GPU (ms/s) | GPU, essai entier | dont copies | Coupures |
|---|---|---|---|---|---|---|---|
| 40 % | 640×448 | 60,0 | 409 | 37 | 3,63 s | 0,03 s | 0 |
| 45 % | 720×448 | 59,9 | 530 | 109 | 5,87 s | 2,04 s | 1 |
| 100 % | 1600×900 | 60,0 | 583 | 155 | 9,96 s | 2,29 s | 1 |

L'essai à 45 % a été fait deux fois, avec le même résultat (attente GPU 109 et 108 ms/s). Avec tous les cœurs, le fil GS passe de 315 à 462 ms/s entre 40 et 45 %.

Charge GPU réelle, 400 % (6400×3600), menus, tous les cœurs :

| Rendu | Images/s | Coupures par période | Limite indiquée par le moteur |
|---|---|---|---|
| sans interlock | 48,3 | 27 | `gpu` |
| avec interlock | 45,7 | 35 | `gpu` |

Autres machines (journaux et mesures antérieurs) :
- Galaxy S24 Ultra, 855 s : 1 769 coupures ; corrélation entre images/s et coupures : −0,99.
- Portable Ryzen 5300U, combat (DEC-158) : 40,9 images/s à 50 %, 30,5 à 75 %, 22,7 à 100 %.

### C. Causes

| # | Cause | Niveau | Code |
|---|---|---|---|
| C1 | Tout facteur différent de 1 active le rendu agrandi (images doubles, copies, remises à niveau) | Confirmé | `ps2_gpu.cpp:316` `hd_on` |
| C2 | La remise à la taille console se fait par une région de copie par ligne, puis une par colonne (jusqu'à 448 + 640). 1 810 fois dans l'essai ; coût presque indépendant de l'échelle | Confirmé pour le code et le total des copies ; la part exacte de cette fonction reste à isoler | `ps2_gpu.cpp:2221` `catch_up_gpu` |
| C3 | À chaque lot, comparaison octet par octet des pages de 8 Ko pour savoir si elles ont changé : 4,6 % du fil GS | Confirmé, secondaire | `ps2_gpu.cpp:2023` `record_refresh` |
| C4 | AUTO respecte la limite du profil matériel, un pourcentage choisi ne la respecte pas : passer d'AUTO à une valeur manuelle peut multiplier les pixels | Confirmé | `ps2_live.c:224` |
| C5 | Un seul fil exécute le jeu et mixe le son. S'il attend le rendu, la réserve de 80 ms se vide, puis le son s'arrête jusqu'à ce qu'elle se reforme | Confirmé | `ps2_runner.c:1160`, `ps2_audio.c:50` |

Enchaînement : échelle → rendu agrandi → fil GS et GPU plus chargés → le jeu attend → moins de 60 images/s → réserve de son vide.

### Défauts d'image
- **Confirmé :** le minimum 640×448 est appliqué à chaque côté séparément. À 45 % on dessine 720×448, soit ×1,125 en largeur et ×1 en hauteur. En 16:9 les deux facteurs diffèrent toujours (pixels de la console non carrés) : c'est surtout un coût inutile, pas une déformation.
- **Confirmé (DEC-159) :** à une échelle non entière, la remise à la taille console choisit un pixel sans filtrage ; les contours peuvent différer.
- **Confirmé :** changer l'échelle en jeu détruit les grandes images, après 20 images d'attente.
- **Hypothèse :** ces points expliquent les défauts signalés. Les captures de menu et de combat à 40, 45, 100 et 105 % ne montrent pas de défaut évident ; une capture ou une vidéo est nécessaire.

### D. Ce qui a été écarté
- **Taille des tampons audio et conversions :** aucune dépendance à l'échelle ; 0 échantillon perdu dans les essais.
- **VSync :** désactivée pendant les essais ; son effet n'a pas été mesuré.
- **Résultats retirés :** une première série montrait 46 images/s à 45 % sur 2 fils et 53 images/s à 105 %. Elle était fausse : `memcmp` lente du compilateur Zig utilisé pour ce banc, essais simultanés, et captures d'écran qui forcent une relecture par le PCIe (DEC-151).

### E. Limites
- Banc compilé avec Zig, pas avec le MSYS2 des versions publiées. Sortie son factice : 5 coupures environ par essai à toutes les échelles, origine non établie.
- L'essai isolé à 105 % utilisait encore la `memcmp` lente ; il tenait malgré tout 60 images/s.
- Limiter à 2 fils d'un Ryzen moderne ne reproduit pas un vieux double cœur.
- Non mesurés : changement d'échelle en pleine partie, OpenGL et Direct3D 11 à une échelle différente de 1, vrai périphérique audio, Linux.

## 3. Autres anomalies

| # | Anomalie | Niveau | Origine | Effet |
|---|---|---|---|---|
| A1 | `ps2_runner.c` utilise `timespec_get` sans `#include <time.h>` : échec de compilation avec Zig pour Windows. Avec MSYS2 : inconnu, la CI n'a pas tourné sur ce commit | Confirmé (Zig) | `ps2_runner.c:639`, introduit par `2e351df` | Version Windows peut-être impossible à construire |
| A2 | Un Vulkan logiciel est accepté avant un OpenGL ou un Direct3D 11 matériel | Confirmé dans le code | `ps2_gpu_vk.cpp:2836`, `ps2_runner.c:1660` | Jeu injouable sur un vieux GPU sans pilote Vulkan |
| A3 | Le rendu réellement utilisé n'est indiqué que dans le journal | Confirmé | `ps2_runner.c:1774` | Lenteur incompréhensible pour le joueur |
| A4 | Le lanceur SDL refuse les versions Europe et USA, que le moteur et le lanceur Qt acceptent ; la CI Windows ne livre que le lanceur SDL | Confirmé | `launcher_core.c:52`, `ps2_launcher.c:865` | Versions jouables refusées |
| A5 | SHA-256 seulement informatif ; empreintes connues pour SLPS-25174 seulement | Confirmé | `IsoManager.cpp:187` | Une copie modifiée est acceptée |
| A6 | Échec d'écriture des réglages silencieux et jamais réessayé | Confirmé | `ps2_live.c:321` | Réglages perdus |
| A7 | Retours de SDL ignorés pour le son | Confirmé | `ps2_audio.c:62` | Panne audio invisible |
| A8 | Compteurs lus par un fil pendant qu'un autre les écrit | Confirmé | `ps2_runner.c:944` | Diagnostic seulement |
| A9 | File des textures agrandies sans limite en octets | Confirmé | `ps2_gpu.cpp:1495` | Risque de pic mémoire avec un pack HD |
| A10 | Budget RAM des textures réduit de toute la part GPU autorisée, même inutilisée | Confirmé | `ps2_hwprofile.c:350` | Moins de textures HD en mémoire partagée |
| A11 | Pas de version de secours pour la compilation `-march=native` dans le lanceur Qt | Confirmé | DEC-119, lanceur SDL seulement | Échec possible sur certains processeurs |

Diagnostics manquants : remplissage et latence du son, pertes par période, attentes `sync_vif` et anneau plein, vitesse réelle du jeu, mémoire GPU en jeu, processeur par fil.

## 4. Matériel

| Profil | État |
|---|---|
| Ryzen 5 5600 + RTX 5060, 64 Go | Testé réellement |
| Ryzen 5300U, Vega intégrée, 8 Go | Testé antérieurement, sans refaire les mesures |
| 2 fils de processeur | Simulé |
| Double cœur ancien, 2 ou 4 Go, GPU Intel, processeur sans AVX, Steam Deck | **Jamais mesuré** |

- Minimum actuel : Vulkan 1.1, OpenGL 4.3 ou Direct3D 11 (niveau 11_0). Sans cela, le rendu par processeur est environ 3 fois trop lent (ISSUE-086).
- Mémoire du jeu : 200 à 490 Mio sans pack HD selon la plateforme ; l'édition de liens au premier lancement prend 649 Mio. 4 Go : probable. 2 Go : hypothèse.
- Vulkan reste l'API principale ; OpenGL et Direct3D 11 restent des solutions de repli matérielles. Aucune mesure ne justifie d'en changer.

## 5. Dépendances PS2

Aucun interpréteur ni traducteur dynamique d'instructions. En revanche, plusieurs parties reproduisent le fonctionnement du matériel à l'exécution, ce qui est en tension avec la règle « aucune émulation » (CLAUDE.md §2, DEC-145).

| Dépendance | Fichiers | État | Remplacement visé | Risque |
|---|---|---|---|---|
| Code du jeu (EE) | `ee/`, `ir/`, `c_emitter.cpp` | Recompilé en natif | Conservé | Faible |
| Calcul flottant, VU0 | `ps2_fpu.c`, `ps2_vu0.c` | Modèle PS2 en C | Flottants natifs là où c'est prouvé identique | Élevé |
| VU1 | `ps2_vu1.c`, `vu_recomp.cpp` | 92 programmes traduits | Dessin natif des combats (`vu1_002b58dc`, `vu1_002c368c`) | Élevé |
| VIF, DMA, GIF | `ps2_hw.c`, `ps2_vif.c`, `ps2_pipe.c` | **Reproduit** | Supprimé avec le dessin natif | Élevé |
| GS | `ps2_gs*.c`, `ps2_gpu*.cpp` | **Reproduit** sur GPU | Rendu natif par type de dessin | Très élevé |
| SPU2 (voix) | `ps2_hsyn.c` | **Reproduit** | Mixeur natif | Moyen |
| Services IOP, disque, manette, carte mémoire | `ps2_iop*.c`, `ps2_mcard.c` | Services natifs, interface PS2 | Appels directs | Moyen |
| Noyau, threads, timers | `ps2_kernel.c`, `ps2_timer.c` | Natifs, interface PS2 | En dernier | Élevé |
| Vidéo (IPU, SFD) | absent | Inutile pour Budokai 1 | À faire pour 2 et 3 | Inconnu |

Le programme VU1 déjà natif est reconnu par son nom, sans empreinte (`ps2_runner.c:1622`) : un mauvais choix sur les versions Europe ou USA reste une **hypothèse** à tester.

## 6. Jeux

| Jeu | État |
|---|---|
| Budokai 1 Japon | Jouable, base de tous les essais de cet audit |
| Budokai 1 Europe, USA | Pris en charge par le moteur ; non relancé ici |
| Budokai 2 et 3 | Non reconstruits ; à présenter « non pris en charge » |

Les ISO sont ouvertes en lecture seule.

## 7. Plan de correction proposé

### Priorité 1 — réparer et mesurer

| Tâche | Fichiers | Difficulté | Risques | Dépend de | Tests | Résultat attendu |
|---|---|---|---|---|---|---|
| **1.1** Compilation Windows (A1) | `ps2_runner.c` | Très faible | Aucun connu | — | CI Windows | Construction réussie |
| **1.2** Mesures manquantes du §3 | `ps2_runner.c`, `ps2_audio.*`, `ps2_pipe.c` | Faible | Surcoût léger | — | Même combat avec et sans | Chaque ralentissement a une cause affichée |
| **1.3** Banc réutilisable : échelles, un essai à la fois ; corriger les appuis du combat | `scripts/bench_game.ps1` | Faible | Aucun | — | Deux passages identiques | Comparaisons fiables |

### Priorité 2 — échelle et son

| Tâche | Fichiers | Difficulté | Risques | Dépend de | Tests | Résultat attendu |
|---|---|---|---|---|---|---|
| **2.1** Remise à la taille console en une seule passe GPU (C2) | `ps2_gpu.cpp`, rendu Vulkan (seul à utiliser cette reprise) | Moyenne | Pixel différent au bord | 1.3 | Images identiques, GPU à 40 et 45 % | Copies de 2,04 s à moins de 0,3 s (objectif, non prouvé) |
| **2.2** Même facteur sur les deux axes au minimum | `ps2_live.c` | Faible | Taille un peu différente | — | Tests de tailles, 25 à 400 % | Proportions gardées |
| **2.3** Avertir quand le pourcentage dépasse le profil (C4) | `ps2_live.c`, menu | Faible | Choix du joueur à respecter | — | Profils simulés | Pas de saut involontaire |
| **2.4** Suivi des pages par compteur au lieu de comparaison (C3) | `ps2_gpu.cpp` | Moyenne | Page oubliée = image fausse | 1.3 | Mode de contrôle comparant les deux | Environ −4 % du fil GS |
| **2.5** Son : étirement léger quand la réserve baisse (C5) | `ps2_audio.c` | Moyenne | Artefacts, latence | 1.2 | Charge à 55, 50 et 45 images/s | Pas de coupure lors d'une baisse légère |

2.5 atténue le symptôme et ne remplace pas 2.1. La vitesse du jeu ne sera jamais modifiée.

### Priorité 3 — PC modestes et lanceur

| Tâche | Fichiers | Difficulté | Risques | Dépend de | Tests | Résultat attendu |
|---|---|---|---|---|---|---|
| **3.1** GPU matériel avant Vulkan logiciel (A2) | `ps2_gpu_vk.cpp`, `ps2_runner.c` | Faible | Ordre des replis | — | PC avec lavapipe | Bon GPU choisi |
| **3.2** Rendu et profil visibles (A3) | `ps2_runner.c`, lanceurs | Faible | Aucun | 3.1 | Chaque repli forcé | Le joueur est averti |
| **3.3** Même liste de jeux dans les deux lanceurs (A4) | `launcher_core.c`, `ps2_launcher.c`, CI | Moyenne | Sauvegardes par région | — | ISO Japon, Europe, USA | Mêmes jeux acceptés |
| **3.4** Base SHA-256 et refus des ISO inconnues (A5) | `IsoManager.cpp`, `games.json` | Moyenne | Refuser une copie valide | 3.3 | ISO connues, copie altérée | Identification sûre |
| **3.5** Erreurs signalées, file bornée, budget, secours Qt (A6, A7, A9 à A11) | voir §3 | Faible à moyenne | Faibles | — | Pannes simulées | Plus d'échec silencieux |
| **3.6** Essais sur vrais PC modestes | — | Matériel à trouver | — | 2.x | Même combat | Configuration minimale prouvée |

### Priorité 4 — réduire les dépendances PS2
1. Références image et son des combats, empreinte des programmes VU1.
2. Dessin natif des combats (VU1, VIF, GIF, GS ensemble) : plus gros gain attendu, plus gros risque.
3. Sauvegardes, puis manettes.
4. Son en un seul bloc.
5. Disque et services IOP, puis noyau et calcul flottant.
6. Budokai 2 et 3 : rapport du recompilateur, puis décision.

## 8. Ordre conseillé

1.1 → 1.3 → 1.2 → 2.1 → 2.2 → nouvelle mesure, puis décider de la suite sur ces chiffres.
