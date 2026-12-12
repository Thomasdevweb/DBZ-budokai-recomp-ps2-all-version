# Mémoire de la recompilation — audit du 2026-12-12

Statut : **Implémenté** (C testé ; partie Qt écrite mais non compilée sur la machine de référence, Qt 6 absent, voir §5).
Machine : portable de référence (`REFERENCE_LAPTOP.md`), 8 Go en un seul module, secteur branché.

## 1. Symptôme signalé

Pendant la recompilation lancée par le launcher Qt, la mémoire disponible passe d'environ 2,4 Go à 500 Mo.

## 2. Mesures (outil : `Get-Process` + compteur `AvailableMBytes`, échantillon toutes les 250 ms)

Toolchain du paquet installé (`zig cc -std=c11 -O2 -march=native -ffp-contract=off`), sources générées du projet SLPS-25174.

| Opération | Durée | Pic mémoire physique (WS) | Pic mémoire engagée (privée) | Mémoire disponible du système |
|---|---|---|---|---|
| Traduction `ps2-recomp` (ISO de 4 481 Mio) | 1,6 s | 136 Mio | 150 Mio | 2 002 → 1 831 Mio |
| Compilation de `module.2.c` seule (2,4 Mo de C) | 29,0 s | 439 Mio | 657 Mio | 2 011 → 1 803 Mio |
| Compilation de `vu1.0.c` seule (2 Mo de C) | 32,2 s | 349 Mio | 562 Mio | 2 219 → 1 904 Mio |
| 3 compilations en même temps (`module.0..2.c`) | 32,1 s | 799 Mio (somme) | 1 430 Mio (somme) | 2 218 → 1 591 Mio ; engagée 9 042 → 10 476 Mio |
| 7 compilations en même temps (réglage automatique d'avant) | **non mesuré** | — | — | — |

La mesure à 7 tâches n'a pas été lancée : elle pousse volontairement la machine au bord de la saturation. Extrapolation à partir des lignes ci-dessus (à confirmer par une mesure de l'utilisateur) : 7 × 270 à 440 Mio ≈ 1,9 à 3 Gio de mémoire physique, ce qui correspond à la chute de 2,4 Go à 500 Mo observée.

## 3. Responsable identifié

- **Pas l'ISO** : `ps2-recomp` lit le disque par secteurs (pic 136 Mio pour une ISO de 4,4 Gio). Aucun chargement complet du disque, aucune correction nécessaire.
- **Pas le launcher Qt lui-même** : il ne garde pas les sources en mémoire, il lance des processus.
- **Le nombre de compilateurs simultanés** : le réglage automatique `performance/threads = 0` donnait `QThread::idealThreadCount() - 1` = **7** processus `zig cc` sur un processeur 4 cœurs / 8 fils, chacun montant à ~440 Mio (et ~660 Mio engagés). Le lanceur SDL faisait pareil (8 tâches).
- Le parallélisme au-delà de 3 ou 4 n'apporte presque rien ici : 3 unités en parallèle prennent 32 s, une seule 29 s ; le processeur n'a que 4 cœurs physiques.

## 4. Correction (algorithme d'admission, pas de fonctionnalité retirée)

`launcher/launcher_core.c` (commun aux deux launchers, testé par `tests/launcher`) :

- `lc_ram_avail_mib()` : mémoire disponible (Windows `GlobalMemoryStatusEx.ullAvailPhys`, Linux / Android `MemAvailable`).
- `lc_jobs_for_memory(cpu, dispo, 450, 768)` : nombre de compilations au départ = ⌊(disponible − 768 Mio de réserve) / 450 Mio⌋, entre 1 et le nombre donné par le processeur. Sur le portable (≈ 2,2 Gio disponibles) : **3 au lieu de 7**. Sur une machine de 60 Go : inchangé.
- `lc_memory_allows_job()` : garde dynamique. Une compilation de plus ne démarre que s'il reste réserve + 450 Mio ; la première démarre toujours (pas de blocage). Si un autre programme prend de la mémoire pendant la compilation, les suivantes attendent au lieu de saturer la machine. L'attente est écrite dans `build.log`.

Utilisation :

- launcher Qt : `pipelineOptionsFrom` (réglage automatique seulement : un nombre choisi par l'utilisateur ou une limite mémoire explicite restent respectés), `ProcessRunner::setMemoryGuard` dans l'étape de compilation ;
- launcher SDL (`ps2_launcher.c`) : même calcul au départ et même garde.

Autre correction : `performance/lowPriority` n'avait aucun effet sous Windows (seulement `nice` sous Linux). Les compilateurs sont maintenant lancés en `BELOW_NORMAL_PRIORITY_CLASS`, le bureau reste réactif.

Déjà en place et vérifié : compilation incrémentale (empreinte SHA-256 de chaque unité + compilateur + processeur + version, `units.json`) ; une reconstruction sans changement recompile 0 unité (journal du 2026-12-11 : « 0 unité(s) recompilée(s), 28 réutilisée(s) ») ; édition de liens seulement si une unité a changé.

## 5. Validation

| Vérification | Résultat |
|---|---|
| `tests/launcher` (GCC 15 UCRT64, Windows) | 179 vérifications, 0 échec (dont 12 nouvelles : calcul, garde, lecture réelle de la mémoire) |
| Launcher Qt compilé et lancé avec le correctif | **non fait** : Qt 6 n'est pas installé sur le portable ⚠ |
| Recompilation complète avec le correctif, mesurée | **non fait** (dépend de la ligne précédente) ⚠ |

## 6. Pistes non retenues

- Baisser `-O2` en `-O1` : réduirait la mémoire des compilateurs mais ralentirait le jeu ; refusé (le jeu passe avant le temps de compilation).
- Découper les sources en plus de 16 parties : pic par unité plus bas, mais plus de processus et un temps total plus long ; à mesurer avant d'en décider.
