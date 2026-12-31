# Plan de migration native (un composant à la fois)

Règles : DEC-145 (appels natifs au niveau du jeu, pas de système PS2 recréé ; code remplacé supprimé une fois vérifié ; branches de secours). Pour chaque composant : analyse → remplacement → tests → comparaison avec l'ancien → bascule → validation → suppression de l'ancien → régression → documentation. Le choix ancien / natif pendant le développement : `config/native_migration.json` (lu par le jeu, §3).

| Ordre | Composant PS2 | Remplacement | État |
|---|---|---|---|
| 1 | GS : dessin en couches | test de profondeur du GPU (DEC-146) | **Testé** ; ancien chemin gardé pour les primitives transparentes |
| 2 | VU1 `vu1_002c8064`, `vu1_002b58dc`, `vu1_002c368c` + VIF + GIF des modèles | sommets calculés en C (vérifiés), puis maillages / textures sur le GPU | **Testé** : les trois programmes remplacés par du code natif (DEC-153, DEC-182), actif par défaut ; reste le dessin GPU des maillages (`technical/NATIVE_DRAW_3D.md`) |
| 3 | Carte mémoire (image de 8 Mo + MCSERV) | dossier de sauvegardes, appels de la bibliothèque du jeu remplacés | Non commencé |
| 4 | Manette (PADMAN / SIO2) | lecture directe des entrées natives | Non commencé |
| 5 | Son (IOP SDR / AMSOUND / SPU2) | moteur audio natif déjà en partie (HSYN) ; supprimer le passage RPC | Non commencé |
| 6 | Disque (CDVD) | lecture directe des fichiers de l'ISO | Non commencé |
| 7 | Noyau EE (threads, interruptions) | fils et synchronisation natifs | Non commencé (le plus risqué, en dernier) |

Ce qui reste conservé : lecteurs ISO / ELF, décodeurs des formats du jeu, recompilateur.
