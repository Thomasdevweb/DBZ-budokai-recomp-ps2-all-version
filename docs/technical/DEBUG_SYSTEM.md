# Diagnostic du jeu (DEC-147)

## Utilisation

- Launcher Qt : Réglages → Avancé → **Diagnostic du jeu** : Désactivé (par défaut), Léger, Complet. Fichiers dans `<projet>/logs/diagnostic/`.
- À la main : `PS2_DEBUG=light` (ou `full`) et `PS2_DEBUG_DIR=<dossier>` (par défaut `./logs`).

| Fichier | Contenu |
|---|---|
| `debug.log` | tous les messages |
| `graphics.log` | moteur de rendu choisi ou en échec, images en retard / noires ; en mode complet, travail du GPU par 10 s |
| `audio.log` | coupures du son (sortie vide) |
| `memory.log` | mémoire du processus toutes les 10 s, données lues sur le disque ; « privée » = octets privés (Windows), `RssAnon + VmSwap` (Linux, Android) |
| `performance.log` | images/s et temps d'attente des fils toutes les 10 s |
| `diagnostic_report.json` | résumé écrit à la fin : machine, moteur de rendu, images/s min et moyenne, retards, coupures, pics de mémoire, messages par niveau, messages perdus |
| `crash.log` | seulement après un plantage : faute, module + décalage, 128 derniers messages, puis la pile d'appels de chaque fil nommé (`ps2 ee-main`, `ps2 vif-vu1`, `ps2 gs`, `ps2 log writer`, fils de SDL ; Windows x86-64) |
| `crash.dmp` | seulement après un plantage (Windows) : vidage « minidump » (fils, registres, piles, mémoire pointée), pour WinDbg ou Visual Studio |
| `live.csv` | une ligne toutes les 60 images du jeu (1 s à pleine vitesse) : images/s, retards, coupures du son (nombres depuis la ligne précédente ; le panneau Android les ramène à la seconde), mémoire, CPU du processus, fils (DEC-148) |

Noms des fonctions des piles de `crash.log` (nos modules ; les DLL du système et des pilotes restent en « module + décalage ») :

```
python tools/crash_symbols.py logs/crash.log build/laptop/ps2-game.exe <dossier du jeu>/game.dll
```

`PS2_RUNNER_CRASH_TEST=<n>` provoque volontairement une faute dans le fil `ps2 gs` à l'image n, pour vérifier ces rapports.

Format d'une ligne : `2026-12-17 09:26:15.543 [WARNING] [graphics] ps2_runner.c:894 live_report: …`

## Android

- Le lanceur Android passe toujours `PS2_DEBUG=light` et `PS2_DEBUG_DIR=<données>/diagnostic` ; le bouton **DIAG** (en bas au centre) ouvre le panneau (DEC-148). Logcat : `adb logcat -s ps2game ps2diag`.
- Essai sans téléphone (2026-12-17) : émulateur Android x86_64 du SDK (`C:\Users\Beatrice\Android`, téléphone virtuel `dbz_test`). La recompilation sur l'appareil y est impossible (ISSUE-147) : compiler `game.so` sur le PC (Zig x86-64, `-target aarch64-linux-musl -mcpu=generic`, mêmes options que `lc_compile_args` / `lc_link_args`), le déposer avec `image.bin` et `recomp.json` dans `<données>/game` (adb root, propriétaire et contexte SELinux de l'application), puis lancer `GameActivity` avec `am start --esa args … --esa env …`. Utile pour le panneau et les plantages, **pas pour la vitesse** (≈ 4 images/s sous traduction).

## Dans le code

`#include "platform/ps2_debug.h"` puis `PS2_LOG(PS2_LOG_AUDIO, PS2_LOG_WARNING, "…%d", x);`. En mode désactivé, l'appel coûte un test de variable globale. Le formatage se fait dans le fil appelant (≈ 1 µs) ; l'écriture disque dans un fil à part. Ne pas appeler dans une boucle par primitive ou par échantillon : les compteurs par période sont faits pour ça.

## État

| Demandé | État |
|---|---|
| Modes désactivé / léger / complet, réglage du launcher | Testé |
| Niveaux, horodatage, fichier / ligne / fonction, file asynchrone, protection contre le débordement | Testé (`tests/gs/test_debug.c`, 4 fils simultanés) |
| Derniers messages avant un plantage | Testé (Windows, faute réelle ISSUE-141) ; Linux / Android : non exécuté (sur Android, Logcat garde les avertissements et la pile d'appels du système) |
| Piles de tous les fils, `crash.dmp` (ISSUE-148) | Testé (Windows, faute provoquée `PS2_RUNNER_CRASH_TEST`) ; noms des fils aussi sous Linux / Android (non exécuté) |
| Images/s, retards, images noires, coupures du son, mémoire | Testé (jeu) |
| Erreurs de validation Vulkan / OpenGL / D3D11 dans `graphics.log` | Non commencé (aujourd'hui dans `game.log`, compteur `validation=` en fin de partie) |
| Temps de chargement, latence et fréquence du son, VRAM, température | Non commencé |
| Événements de jeu (scène, personnages, caméra, collisions) | Non commencé : il faut d'abord identifier ces données dans le jeu |
| Fenêtre de diagnostic Android (onglets, graphiques, filtre, export) | Testé dans l'émulateur Android 14 x86_64 (DEC-148) ; vrai téléphone : non essayé |
| Scène en cours dans chaque ligne | Non commencé (même raison) |
