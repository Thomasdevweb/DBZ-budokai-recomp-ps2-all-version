# Diagnostic du jeu (DEC-147)

## Utilisation

- Launcher Qt : Réglages → Avancé → **Diagnostic du jeu** : Désactivé (par défaut), Léger, Complet. Fichiers dans `<projet>/logs/diagnostic/`.
- À la main : `PS2_DEBUG=light` (ou `full`) et `PS2_DEBUG_DIR=<dossier>` (par défaut `./logs`).

| Fichier | Contenu |
|---|---|
| `debug.log` | tous les messages |
| `graphics.log` | moteur de rendu choisi ou en échec, images en retard / noires ; en mode complet, travail du GPU par 10 s |
| `audio.log` | coupures du son (sortie vide) |
| `memory.log` | mémoire du processus toutes les 10 s, données lues sur le disque |
| `performance.log` | images/s et temps d'attente des fils toutes les 10 s |
| `diagnostic_report.json` | résumé écrit à la fin : machine, moteur de rendu, images/s min et moyenne, retards, coupures, pics de mémoire, messages par niveau, messages perdus |
| `crash.log` | seulement après un plantage : faute, module + décalage, 128 derniers messages |
| `live.csv` | une ligne par seconde : images/s, retards, coupures du son, mémoire, CPU du processus, fils (DEC-148) |

Format d'une ligne : `2026-12-17 09:26:15.543 [WARNING] [graphics] ps2_runner.c:894 live_report: …`

## Dans le code

`#include "platform/ps2_debug.h"` puis `PS2_LOG(PS2_LOG_AUDIO, PS2_LOG_WARNING, "…%d", x);`. En mode désactivé, l'appel coûte un test de variable globale. Le formatage se fait dans le fil appelant (≈ 1 µs) ; l'écriture disque dans un fil à part. Ne pas appeler dans une boucle par primitive ou par échantillon : les compteurs par période sont faits pour ça.

## État

| Demandé | État |
|---|---|
| Modes désactivé / léger / complet, réglage du launcher | Testé |
| Niveaux, horodatage, fichier / ligne / fonction, file asynchrone, protection contre le débordement | Testé (`tests/gs/test_debug.c`, 4 fils simultanés) |
| Derniers messages avant un plantage | Testé (Windows, faute réelle ISSUE-141) ; Linux / Android : non exécuté |
| Images/s, retards, images noires, coupures du son, mémoire | Testé (jeu) |
| Erreurs de validation Vulkan / OpenGL / D3D11 dans `graphics.log` | Non commencé (aujourd'hui dans `game.log`, compteur `validation=` en fin de partie) |
| Temps de chargement, latence et fréquence du son, VRAM, température | Non commencé |
| Événements de jeu (scène, personnages, caméra, collisions) | Non commencé : il faut d'abord identifier ces données dans le jeu |
| Fenêtre de diagnostic Android (onglets, graphiques, filtre, export) | En développement (DEC-148) : Java compilé, jamais exécuté |
| Scène en cours dans chaque ligne | Non commencé (même raison) |
