# Jalon 5.10 — Pilote SDR (accès à distance à LIBSD) côté IOP, natif

Date : 2026-11-22. Plateforme : Linux x86-64. Décision : DEC-022.

| Partie | Statut |
|---|---|
| Serveur 0x80000701, démarrage, aiguillage, commandes traitées par le module lui-même | **Testé** |
| 22 services LIBSD (commandes 0x8000-0x8170) | **Non commencé** (une faute visible signale leur appel) |

Rien n'est vérifié sur console.

## Sources
- `SDRDRV.IRX` (« SDR driver version 4.0.1 (C) SCEI », sur le disque du jeu), étudié par **analyse statique** : désassemblage hors ligne avec `llvm-objdump`, table d'import lue comme données. Le module n'a **pas** de table de symboles. Il n'est jamais chargé ni exécuté. Les fichiers extraits restent dans un répertoire temporaire hors du dépôt.
- Les fonctions LIBSD qu'il appelle sont désignées par leur numéro d'export (4 à 27). Leurs noms viennent de deux sources :
  - neuf d'entre eux (5, 6, 7, 9, 11, 17, 19, 23, 25) sont vérifiés : `AMSOUND.IRX` importe les mêmes exports et garde leurs noms dans sa table de symboles ;
  - les autres viennent de la liste publique des exports de LIBSD ⚠. Ils ne servent qu'aux messages : le comportement reproduit ne dépend pas des noms.
- La bibliothèque EE du jeu, recompilée :
  - `sceSdRemoteInit` (0x10bca8) lie le serveur ;
  - `sceSdRemote` (0x10bde8) recopie la commande et 5 arguments dans un tampon, envoie 0x40 octets, reçoit 0x10 octets (0x40 pour 0x8140) et rend le mot 0 de la réponse.

## Règles reproduites
**Démarrage** (`start`, 0x0)
- Enregistre la bibliothèque `sdr_driver`.
- Priorités par défaut : fil principal 0x18, fil de rappel 0x18.
- Argument `thpri=MAIN[,RAPPEL]` :
  - une valeur hors de 9..0x7b affiche « invalid priority » et prend 0x18 ;
  - si la priorité du rappel est plus haute que celle du fil principal (nombre plus petit), elle est ramenée à celle du fil principal.

**Serveur** (fonction 0x410)
- Le mot de réponse est remis à 0, puis la commande est aiguillée sur `cmd & 0xfff0`.
- La réponse est toujours la zone de résultat du module (16 octets, 0x40 pour `GetEffectAttr`), dont le mot 0 porte le résultat.

| Commande | Effet dans le module | Runtime |
|---|---|---|
| 0x8000-0x8100, 0x8130-0x8170 | une fonction LIBSD, avec les mots ou demi-mots du tampon ; le résultat va dans le mot 0. Les bits bas de 0x8130 / 0x8140 donnent le cœur. 0x8160 et 0x8170 installent des gestionnaires d'interruption qui renvoient les événements à l'EE | faute « LIBSD service not implemented yet », fonction = commande |
| 0x8110, 0x8120 | aucune entrée : « unknown command » | rien, réponse 0, compté dans `unknown` |
| 0x8f10 | priorités des fils (mots 1 et 2) : −0x193 hors de 9..0x7b ; sinon rappel ramené au fil principal s'il est plus haut, puis `ChangeThreadPriority` | priorités notées, même résultat |
| 0x9000-0x90f0 | commande utilisateur : table de 16 fonctions, vidée au démarrage, remplie seulement par d'autres modules IOP par les exports du pilote ; entrée vide, donc réponse 0 | rien, réponse 0, compté dans `user` |
| 0xe620 | crée le fil de rappel, qui renvoie les événements à l'EE | compté dans `cb_threads` ⚠ |
| autre | « unknown command » | rien, réponse 0, compté dans `unknown` |

**Choix de ce projet** ⚠
- Tampon du serveur : 0x40 octets, ce qu'envoie toujours la bibliothèque EE. Le tampon du module est plus grand, mais sa taille exacte n'est pas établie.
- Le fil de rappel n'est pas reproduit. Il attend des événements de LIBSD qui ne peuvent pas encore arriver, puisque les gestionnaires (0x8160, 0x8170) ne sont pas encore écrits.

## Non implémenté
Les 22 services LIBSD. Ce sont les paramètres et adresses des voix et des cœurs, les transferts vers la mémoire SPU2, les effets et les conversions note ↔ hauteur. Les écrire suppose un modèle natif du son (voix ADPCM, enveloppes, mémoire SPU2), partagé avec AMSOUND (ISSUE-046) et PSM (ISSUE-045). Ce sera un jalon audio.

## Tests
| Test | Contenu | Résultat |
|---|---|---|
| `iop`, scénario K (7 cas) | `LoadModule` de `SDRDRV.IRX` avec arguments (`thpri=40,30`, `thpri=200`, `thpri=9,123`, `thpri=8,7`), liaison, 0x8f10 (valeur acceptée, refusée, rappel ramené, bits bas ignorés), commandes utilisateur, 0xe620, commandes inconnues (dont le trou 0x8110), redémarrage de l'IOP qui retire le pilote ; fautes pour un service LIBSD (avec et sans cœur dans les bits bas) et pour une liaison sans le module | 752/752 au total |
| `game-boot` (ISO) | SLPS-25174 : voir ci-dessous | frontière figée |

Mutations : 15 erreurs volontaires dans `ps2_iop_sdr.c` et `ps2_iop.c`. Elles portent sur le module natif, le serveur sans le module, le redémarrage, les arguments, les bornes des priorités (8 et 124), le rappel ramené au démarrage et par 0x8f10, la priorité refusée, le second nombre de `thpri=`, les bits bas de la commande, le service LIBSD accepté, le trou 0x8110, la plage des commandes utilisateur et le compte des commandes inconnues. **15/15 détectées** par `iop` dès le premier passage.

## Le jeu (SLPS-25174)
Le jeu charge SDRDRV sans argument (priorités 24/24). Il lie son serveur, mais **ne lui envoie aucune commande pendant le démarrage**. Il charge ensuite `MCMAN.IRX` et `MCSERV.IRX` (cartes mémoire, sans symboles) et s'arrête à la liaison au serveur **0x80000400** de MCSERV : `iop fault at pc=00101da4 addr=80000400` (ISSUE-048).
