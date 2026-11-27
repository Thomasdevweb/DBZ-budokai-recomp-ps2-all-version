# Jalon 5.15 — Entrées de l'hôte vers la DualShock 2

Date : 2026-11-23. Plateforme : Linux x86-64, SDL 3.4.2. Décision : DEC-027.

| Partie | Statut |
|---|---|
| Table de correspondance clavier / manette de l'hôte → DualShock 2 (`engine/input/ps2_input.{h,c}`, sans SDL) | **Testé** (`input`) |
| Lecture SDL3 des manettes : ouverture, branchement à chaud, boutons, axes, gâchettes, vibrations (`engine/platform/ps2_host_input.{h,c}`) | **Testé** avec une manette virtuelle SDL (`host-input`) ; pas de manette physique testée |
| Lecture SDL3 du clavier | **Implémenté**, non testé : SDL ne met à jour le clavier que pour une fenêtre qui a le focus. Depuis le jalon 5.16, la fenêtre en direct (`-DPS2_RUNNER_WINDOW`) reçoit ces événements à chaque VBLANK (DEC-028). Aucun essai avec un vrai clavier |
| Branchement dans le pilote de manettes (`Ps2Iop.pad_input`, une fois par VBLANK de PADMAN) et dans le runner (`-DPS2_RUNNER_INPUT`) | **Testé** (`iop`, scénario N) ; le jeu n'atteint pas encore de VBLANK de PADMAN, il n'a donc jamais lu une entrée |
| Bouton ANALOG de la DualShock 2, remappage par fichier ou interface, profils par jeu, plusieurs joueurs | **Non commencé** |

## Chaîne
```text
SDL3 (clavier, 1re manette)        ps2_host_input_sample  ->  Ps2HostState (sans SDL)
Ps2HostState + Ps2InputMap         ps2_input_apply        ->  Ps2Ds2Input (boutons, sticks, pressions)
PADMAN natif, à chaque VBLANK      Ps2Iop.pad_input(port, Ps2Ds2*)   avant les interrogations
moteurs de la DualShock 2          ps2_input_rumble -> ps2_host_input_rumble -> SDL_RumbleGamepad
```
- L'appel `pad_input` a lieu une fois par VBLANK du pilote, avant ses interrogations. Il ne vise que les ports où une DualShock 2 est branchée, c'est-à-dire le port 0.
- La trame de ce VBLANK contient donc l'entrée lue juste avant. Les moteurs lus sont ceux de l'interrogation précédente, avec un VBLANK de retard.
- Le rappel est gardé lors d'un redémarrage de l'IOP.
- La simulation n'attend jamais l'hôte : un échantillon est pris quand le jeu en a besoin, au rythme des VBLANK invités (CLAUDE.md §13).

## Règles
- **Boutons** : un bouton de la DualShock 2 est enfoncé si sa touche, son bouton de manette ou sa gâchette (au-delà du seuil) l'est. Les boutons de manette sont ignorés si aucune manette n'est ouverte.
- **Pressions** : 0xff pour une touche ou un bouton numérique, valeur de la gâchette ≫ 7 pour L2 / R2, la plus grande source l'emporte, 0 au relâchement. Ordre des octets : celui de `ps2_ds2.h`.
- **Sticks** : axe −32768..32767 → (v + 32768) ≫ 8, soit 0x00..0xff, avec 0x80 au centre ; haut et gauche valent 0x00, comme sur la DualShock 2. Pas de zone morte : c'est le jeu qui l'applique, comme avec une vraie manette ⚠. Les touches de stick donnent la déviation complète et l'emportent sur l'axe ; deux directions opposées donnent le centre.
- **Vibrations** :
  - gros moteur (basse fréquence) = valeur × 257 ;
  - petit moteur (haute fréquence) = 0xffff s'il tourne ;
  - envoyé à chaque changement, et renouvelé toutes les 500 ms pour 1 s tant qu'un moteur tourne ;
  - force 0 pour arrêter.
- **Manettes** : la première manette trouvée est utilisée. Si elle est débranchée, une autre est ouverte dès qu'elle apparaît. Les manettes sont lues même sans fenêtre au premier plan.
- Les événements manette et joystick sont retirés de la file, pour qu'un programme sans fenêtre ne la remplisse pas. Les événements de fenêtre et de clavier restent à `ps2_window_poll`.

## Correspondance par défaut (choix de ce projet, modifiable par `Ps2InputMap`)
| DualShock 2 | Manette (disposition par position) | Clavier |
|---|---|---|
| × / ○ / □ / △ | bas / droite / gauche / haut | X / C / Z / S |
| Croix directionnelle | croix directionnelle | flèches |
| L1 / R1 | gâchettes hautes | Q / E |
| L2 / R2 | gâchettes analogiques (seuil 0x2000, un quart de la course ⚠) | 1 / 3 |
| SELECT / START | Back / Start | Retour arrière / Entrée |
| L3 / R3 | clic des sticks | F / G |
| Stick gauche / droit | sticks | I J K L / pavé numérique 8 4 2 6 |

- La disposition « par position » reproduit celle de la DualShock 2 : le bouton du bas est ×, quelle que soit l'étiquette de la manette de l'hôte.
- Les touches sont des codes d'usage USB HID. SDL les utilise comme codes de touche physiques : la correspondance est donc la même quelle que soit la disposition du clavier (AZERTY compris). Sur un clavier AZERTY, les touches physiques « Z » et « Q » de la table sont celles marquées W et A.

## Tests
| Test | Contenu | Résultat |
|---|---|---|
| `input` | chaque bouton par touche et par bouton de manette, sans manette ouverte, gâchettes (seuil, pression, plusieurs sources), conversion des axes, touches de stick (priorité, centre), table modifiée, entrées hors bornes, vibrations | 1008/1008 |
| `host-input` | manette virtuelle SDL : absente, ouverte, boutons, axes et gâchettes, chaîne complète jusqu'à `Ps2Ds2Input`, vibrations (envoi au changement seulement, arrêt), débranchement puis rebranchement, clavier vide sans fenêtre | 31/31 |
| `iop`, scénario N | rappel `pad_input` : un appel par VBLANK, port 0 seulement, entrée présente dans la trame du même VBLANK, moteurs vus un VBLANK plus tard, rappel gardé au redémarrage de l'IOP | 1584/1584 au total |

**Mutations** : 25 erreurs volontaires dans `ps2_input.c`, `ps2_host_input.c` et `ps2_iop_pad.c`.
- Au premier passage, 23 ont été détectées.
- Survivant « touche hors bornes » : le test a été rendu plus précis.
- Survivant « durée nulle à l'arrêt » : il était équivalent, car une force nulle arrête les moteurs quelle que soit la durée. Le code a été simplifié.
- Résultat : **24/24 détectées**.

## Dans le jeu
Le runner construit avec `-DPS2_RUNNER_INPUT` (et SDL3) installe le rappel. Avec SLPS-25174, on obtient `runner: input samples=0`. Le jeu s'arrête sur la fonction 3 d'AMSOUND (ISSUE-053) avant le premier VBLANK de PADMAN : il n'a encore lu aucune entrée.

## Limites
- **Clavier** : il faut la fenêtre en direct au premier plan (runner `-DPS2_RUNNER_WINDOW -DPS2_RUNNER_INPUT`, `LIVE_PHASE5.md`). Ce n'est pas vérifié automatiquement.
- **Bouton ANALOG** : non reproduit. Le jeu choisit lui-même le mode, avec ou sans verrou.
- **Une seule manette** sur le port 0 ; le port 1 reste vide (DEC-025). Depuis DEC-069, toutes les manettes branchées sont ouvertes et la dernière utilisée pilote le port 0 (et vibre).
- **Manettes reconnues** (DEC-069) : celles de SDL3 (Xbox, DualShock 3 / 4, DualSense, Switch, GameCube), puis la base SDL_GameControllerDB fournie (`bin/gamecontrollerdb.txt`) et celle du joueur (`<données>/gamecontrollerdb.txt`, variables `PS2_RUNNER_PAD_DB` et `PS2_RUNNER_PAD_DB_USER`), puis une disposition d'adaptateur PlayStation supposée (`ps2_input_guess_mapping`) ⚠ non vérifiée sur de vrais adaptateurs.
- **Pas de fichier de configuration** : le remappage, les profils et l'interface relèvent de la phase 9 et du launcher.
