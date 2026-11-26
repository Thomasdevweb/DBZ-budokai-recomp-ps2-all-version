# MODMIDI — analyse statique (préparation du jalon 5.39)

Date : 2026-11-26. Statut : **Testé** — le chemin MIDI est réécrit en C dans `engine/runtime/ps2_iop_midi.c` (jalon 5.39, DEC-054, demande « Tout le chemin MIDI »). Analyse faite d'abord à la demande de l'utilisateur (« Analyse d'abord »). La partie « Song » (exports 7 à 13) reste non commencée : AMSOUND ne l'utilise pas.

Rien n'est vérifié sur console. Les points marqués ⚠ ne sont pas établis.

## Source et méthode
- `MODMIDI.IRX` (« Midi_Sequencer_Module », étiquette `PsIImodmidi 2400`), module CSL de Sony sur le disque du jeu. Il n'a **pas de table de symboles**.
- Méthode : désassemblage hors ligne (`llvm-objdump`). Le module n'est jamais chargé ni exécuté.
- Les numéros d'export sont lus dans sa table d'export (`.text` 0x33c0) et nommés d'après les talons d'import d'AMSOUND, qui a ses symboles.
- Le module fait 0x3500 octets de code, contre 0x2980 pour MODSESQ.
- Les adresses ci-dessous sont des décalages dans `.text` de MODMIDI.

## Exports
| N° | Adresse | Nom (talon AMSOUND) | Utilisé par AMSOUND |
|---|---|---|---|
| 4 | 0x140 | `sceMidi_Init` | `amMidiSetup` |
| 5 | 0x560 | `sceMidi_ATick` | tic de 240 Hz |
| 6 | 0x3a8 | `sceMidi_Load` | 0x12 |
| 14 | 0x1a5c | `sceMidi_SelectMidi` | 0x12, 0x13 |
| 15 | 0x18d4 | `sceMidi_MidiPlaySwitch` | 0x13, 0x14, fins de séquence |
| 16 | 0x1c00 | `sceMidi_MidiSetLocation` | 0x12, 0x13 |
| 18 | 0x1e64 | `sceMidi_MidiVolumeChange` | 0x15 |
| 19 | 0x1f78 | `sceMidi_MidiSetAbsoluteTempo` | 0x16 |
| 7-13, 17, 20-24 | 0x2c38… 0x327c, 0x1d74, 0x1fdc… 0x2158 | sans talon dans AMSOUND | non |

Les exports 7 à 13 et 20 à 24 forment la partie « Song » (fonctions 0x21a8 à 0x33b4 : `playSong`, `songRepeat`, `searchPlay`). AMSOUND ne les importe pas.

## Format des données (chargées par la fonction 0x12)
Même enveloppe que les séquences d'effets (DEC-052). Les mots sont petit-boutistes, et les étiquettes des blocs sont lues comme des mots dont les octets sont inversés.
- en-tête `SCEI` `Vers` ; à +8, le décalage du bloc `SCEI` `Sequ` ;
- `Sequ` +0x10 : décalage du bloc `Song` (−1 = aucun ; un mauvais en-tête est ignoré) ;
- `Sequ` +0x14 : décalage du bloc `Midi` (**obligatoire**, sinon `Load` échoue) ;
- `Midi` : +0xc numéro de bloc maximal ; +0x10 + 4 × n : décalage du bloc n (depuis `Midi`) ;
- bloc : +0 décalage des données MIDI (depuis le bloc), +4 résolution (u16, pas par noire) ;
  - si +6 = 1, +8 ≠ 0 et le décalage des données est ≥ 0xc, il y a une table (pointeur B +0xc) utilisée par le statut Ax ;
- données MIDI **compressées** (0xf88) :
  - délai à longueur variable, puis l'événement ;
  - statut implicite (« running status ») ; une erreur s'il n'y en a pas (fin de séquence) ;
  - **8x n'a qu'un octet de donnée** (la note, sans vélocité) ;
  - 9x, Bx, Ex en ont deux ; Cx et Dx un ;
  - Ax passe par la table du bloc (sans table : deux octets) ;
  - **si le bit 7 du dernier octet de donnée est mis, aucun délai ne suit** : l'événement suivant a lieu au même instant ;
  - FF : méta (longueur variable). 0x51 = tempo (24 bits, la longueur doit être 3). 0x2F = fin (bit 4 des drapeaux). Les autres sont sautés. Un rappel optionnel est possible (env +0x3c) ;
  - F0 : SysEx, copié vers les ports de env +0x30 (rappel optionnel env +0x44) ; F7 : sauté ;
  - autre statut ≥ 0xF0 : fin.

## État et règles
- **Contexte** (passé par AMSOUND, `_am_midi_ctx` 0x15290) :
  - +4 → table des environnements `{n, ptr}` (entrée 2 × id + 1) ;
  - +8 → table des flux de sortie `{n, ptr}` : un seul flux, 0x15530, de 0x408 octets.
- **Environnement** env :
  - +4 : bloc choisi (−1 aucun) ; +8 : temps courant en pas MIDI ;
  - +0xc : drapeaux (1 chargé, 2 en lecture, 4 fini, 8, 0x100 song) ;
  - +0x10 + 2 × canal : masque des ports de chaque canal (AMSOUND : 1 << id) ; +0x30 : masque des ports SysEx ;
  - +0x34/+0x3c/+0x44/+0x4c : rappels (filtre de message, méta, SysEx, boucle). AMSOUND les met à 0.
- **Bloc de lecture** B = env + 0x54 :
  - +0x10 début des données ; +0x14 lecture ; +0x18 instant du prochain événement ; +0x1c reste ; +0x20 pas ;
  - +0x24 résolution ; +0x28 tempo (µs par noire) ; +0x2c facteur de tempo (0x100 = 1) ;
  - +0x30 statut implicite ; +0x31 « sans délai » ; +0x32 volume général ; +0x33/+0x34 NRPN ;
  - +0x36 canaux utilisés ; +0x38 + c volume ; +0x48 + c second volume ;
  - +0x58 + 12c état du canal : programme, banque, modulation, souffle, portamento, volume, panoramique, expression, sustain, portamento on/off, pitch bend ;
  - +0x174 : 8 boucles.
- **Temps** : chaque tic ajoute 0x1047 × 128 au reste (`sceMidi_Init(ctx, 0x1047)`). Un pas MIDI vaut `((tempo << 7) / résolution << 8) / facteur` (0x958 ; divisions entières). À 500 000 µs et 480 pas par noire : 133 333, soit 4 pas MIDI par tic.
- **Tic** (0x1580) : tant que des événements sont dus, ils sont envoyés. Quand les pas avancent, le temps courant augmente. À la fin de la séquence, la lecture s'arrête (bit 2 effacé) et, pour chaque canal utilisé, `Bc 40 00` puis `Bc 7B 00` (pédale relâchée, toutes notes coupées, 0x14cc).
- **Sortie** (`sendChMsg`, 0xdb4) : les **octets MIDI bruts** (2 ou 3), sans en-tête, vont dans le flux de chaque port du masque du canal. Un message qui ne tient pas (pos + n + 8 > taille) est perdu (« sendChMsg Buffer OverRun »). C'est différent de MODSESQ, qui ajoute l'en-tête `fe 01 id`.
- **Contrôleurs mémorisés** (table de 0x36a8) : 0, 1, 2, 5, 7, 0x0A, 0x0B, 0x40, 0x41.
  - 7 est recalculé : volume × second volume × volume général >> 14, borné à 0x7F, et le bit 7 est gardé ;
  - 0x20 choisit le port du canal ; 0x06, 0x26, 0x62 et 0x63 servent aux boucles NRPN (0x664) ;
  - tous les contrôleurs sont envoyés.
- **`SelectMidi(ctx, id, n)`** :
  - arrête la lecture, efface les bits 2 et 4, met le bloc à −1 ;
  - refuse si rien n'est chargé ou si n dépasse le maximum ;
  - sinon : boucles effacées, tempo 500 000, facteur 0x100, remise à zéro (0x19a4 : état des canaux « inconnu » 0xFF, volumes 0x7F), calcul du pas, lecture du premier délai, bloc = n.
- **`MidiSetLocation(ctx, id, t)`** : revient au début si t est avant le temps courant. Il avance ensuite **sans rien envoyer** (flux NULL) jusqu'à t, mais l'état des canaux suit. Il répond −1 si la séquence finit avant t.
- **`MidiPlaySwitch(ctx, id, 1)`** :
  - refuse si (drapeaux & 5) ≠ 1 ou si aucun bloc n'est choisi ;
  - sinon renvoie l'état connu des 16 canaux (0x1630 : banque, programme, contrôleurs, volume, pitch bend ; les valeurs 0xFF ne sont pas envoyées) et met le bit 2.
- **`MidiPlaySwitch(ctx, id, 0)`** : coupe les canaux utilisés (0x14cc) si la lecture est en cours.
- **`MidiVolumeChange(ctx, id, c, v)`** : volume d'un canal, ou des 16 pour c = 0xFF (bit 7 de v → 0x7F). Il renvoie le contrôleur 7 si la lecture est en cours.
- **`MidiSetAbsoluteTempo(ctx, id, bpm)`** : tempo = 60 000 000 / (bpm & 0xFF). Un bpm nul est une division par zéro dans le module.

## Côté AMSOUND
- **0x12 `amMidiSetSq`** `{id, -, -, données}` :
  - libère les données précédentes, garde les nouvelles, puis `Load` (résultat ignoré) ;
  - flux et masques : les 16 canaux et le SysEx vers le port id ;
  - `SelectMidi(id, 0)` puis `SetLocation(id, 0)` ; répond NULL.
- **0x13 `amMidiPlaySq`** `{id}` :
  - répond 0 si un transfert BD vise un des ports de la séquence ;
  - sinon `SelectMidi(0)`, `SetLocation(0)`, `PlaySwitch(1)` : si ça échoue, répond 0 ; si ça réussit, marque la séquence comme jouée et répond 1.
- **Fin** (`amMidiCheckSqEnd`, à chaque tic) : une séquence marquée qui ne joue plus reçoit `PlaySwitch(0)` et sa marque est effacée.
- **0x15 et 0x16** passent par `VolumeChange` et `SetAbsoluteTempo` (pas encore lus en détail ⚠).
- Les flux MIDI vont à MODHSYN (synthé), qui n'existe pas encore chez nous (ISSUE-061). Comme pour MODSESQ, ils seraient comptés puis vidés à chaque tic ⚠.

## Les données du jeu (disque, `USR/DATA_JP.AFS`)
Un script de contrôle hors dépôt (`midiscan.py`, dans le répertoire temporaire de la session) applique les règles ci-dessus à tous les blocs `Midi` du disque :
- **119 séquences** (164 blocs `Sequ`, dont 45 de séquences d'effets) ; **aucun bloc `Song`** ;
- un seul bloc par séquence, 480 pas par noire, aucune table Ax ;
- **les 119 se décodent jusqu'à `ff 2f`**, sans erreur : cela confirme la lecture du format ;
- 6 194 événements, dont 2 651 « sans délai » ;
- statuts : 0x80 (1 291), 0x90 (1 291), 0xB0 (1 878), 0xC0 (732), 0xE0 (764) ;
- contrôleurs : 7 (1 100) et 0x0A (778) seulement ;
- métas : tempo 0x51 (119) et fin 0x2F (119) ;
- **aucun SysEx, aucune boucle NRPN, aucun Ax, aucune autre méta.**

⚠ Rien ne prouve que le jeu n'envoie que ces données-là. C'est très probable : ce sont tous les blocs `Midi` du disque.

## Ce qu'il faudrait écrire (estimation)
1. `Load`, `SelectMidi`, `SetLocation`, `PlaySwitch`, le tic et l'interpréteur (0xf88) pour les statuts 8x à Ex, les métas, F0 et F7, ainsi que `sendChMsg`. C'est la partie que le jeu utilise. Son ampleur est proche de MODSESQ.
2. AMSOUND 0x12, 0x13, la fin des séquences, puis 0x15 et 0x16 quand le jeu les atteindra.
3. Les parties que le jeu n'utilise pas :
   - les **boucles NRPN** (0x664, avec rappel et table de 8 boucles ; la fin de 0x8fc–0x958 n'est pas encore lue) ;
   - la **table Ax** ;
   - la partie **Song**.

   Proposition : **faute visible** si on les rencontre, plutôt qu'une réécriture non testable sur les données du jeu.
4. Tests : données synthétiques (comme J4) qui couvrent chaque règle, et un test sur les 119 séquences du disque. Ce dernier vérifierait que chacune se joue jusqu'à `ff 2f` avec l'interpréteur natif (test ISO, comme `game-boot`).

Aucun son ne sortira encore : les messages iront dans les flux, comme pour MODSESQ, jusqu'à ce que MODHSYN (synthé) soit écrit (ISSUE-061).

## Ce qui a été écrit (jalon 5.39, DEC-054)
L'utilisateur a choisi « Tout le chemin MIDI ». Les points 1 et 2 ci-dessus sont écrits, ainsi que les boucles NRPN et la table Ax du point 3 (la partie **Song** reste non commencée).
- **Boucles NRPN :** la fin de 0x8fc–0x958 a été lue. La fin d'une boucle saute au début enregistré, autant de fois que le compteur fixé au premier passage (0 = sans fin). Il n'y a pas de saut pendant `SetLocation`. Le rappel env +0x4c n'est jamais posé par AMSOUND.
- **Tests :**
  - données synthétiques pour chaque règle (scénario J5 de `iop`) ;
  - les 119 séquences du disque jouées jusqu'à `ff 2f` par un programme ponctuel hors du dépôt. Les 5 956 messages de canal envoyés égalent les statuts du décodage statique.

  Le test ISO permanent proposé au point 4 n'est pas écrit ⚠.
