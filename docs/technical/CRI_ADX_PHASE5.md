# Jalon 5.8 — Pilote son CRI ADX côté IOP, natif

Date : 2026-11-22. Plateforme : Linux x86-64. Statut : **Testé** pour le protocole (création et échange des objets du pilote). **Bloqué** pour le son : la sortie PSM n'est pas écrite (ISSUE-045). Rien n'est vérifié sur console.

Décision : DEC-020.

## Sources
- `CRI_ADXI.IRX` (sur le disque du jeu), étudié par **analyse statique** : désassemblage hors ligne avec `llvm-objdump`, sections et relocations lues avec `readelf`. Le module garde sa table de symboles, ce qui donne le nom de chaque fonction reproduite. Il n'est jamais chargé ni exécuté, ni par le runtime ni par les tests. Les fichiers extraits restent dans un répertoire temporaire hors du dépôt.
- La bibliothèque EE du jeu (recompilée). Exemples :
  - liaison au serveur (0x12cbf0) ;
  - appel générique `fno + 0x400` (0x12cd38) ;
  - envoi DTX par `sceSifSetDma` (0x12cbc8).

## Architecture du pilote (telle que le module l'organise)
```text
EE : décodeur ADX (code du jeu)  ──RPC 0x7d000000──►  dtx_rpc_func
                                                     ├─ 2 / 3 : DTX_Create / DTX_Destroy
                                                     └─ 0x400 + n : fonction enregistrée n
   SJX   n = 0..3     objets reliant un SJ de l'IOP à l'EE (canal DTX 0)
   IOPRNA n = 8..10   sorties son PSM lisant des SJ (canal DTX 1)
   SJRMT n = 0x20..0x2a  SJ dans la mémoire IOP : SJRBF, SJMEM, SJUNI
fil principal de l'IOP : à chaque VBLANK, IOPRNA_ExecHndl (8 objets), puis DTX_ExecHndl (8 canaux)
```
Le PCM décodé par l'EE arrive dans les SJ de l'IOP par SJX, et PSM le lit dans ces SJ pour le jouer (envoi par `sceSdBlockTrans` sur la console).

## Règles reproduites
Chaque règle vient d'une fonction du module, nommée ici par son symbole. ⚠ = choix de ce projet, non tiré du module.

**Serveur** (`dtx_rpc_func`) : tampon de 256 octets ; les arguments et les résultats sont des mots de ce tampon, renvoyé en réponse. Fonction 2 : `DTX_Create(id, eewk, iopwk, wklen)`. Fonction 3 : `DTX_Destroy`. De 0x400 à 0x43f : fonction enregistrée. Tout autre numéro, ou une fonction non enregistrée, ne fait rien (compté dans `ignored`).

**DTX**
- `DTX_Create` rend 0 dans les cas suivants :
  - `eewk` non aligné sur 64 octets ;
  - `iopwk` non aligné sur 32 octets ;
  - `wklen` non multiple de 64 ;
  - id hors de 0..7 ;
  - canal déjà utilisé.

  Sinon il efface `iopwk` et attend l'EE.
- Les 64 derniers octets du tampon de travail forment un en-tête de fin. Le numéro de séquence en occupe les 4 derniers octets.
- `DTX_ExecHndl`, à chaque passage, en deux temps :
  1. **En attente :** si la séquence écrite par l'EE dans `iopwk` est plus grande que celle de l'IOP (comparaison signée), le rappel de réception traite le tampon et la séquence est reprise.
  2. **Ensuite :** le rappel d'envoi remplit le tampon, la séquence augmente de 1 et le tampon entier est copié vers `eewk` (`sceSifSetDma`). Le canal attend de nouveau.
- `DTX_Destroy` efface tout l'emplacement, rappels compris. Les rappels sont remis par les fonctions « reinit » 0x403 (SJX) et 0x40a (IOPRNA), et sont posés une première fois au démarrage du module.

**SJ** (table de méthodes commune : 3 destroy, 4 uuid, 5 reset, 6 get, 7 unget, 8 put, 9 nombre de données, 10 is_get)

| Type | Pool | Lignes | Règles |
|---|---|---|---|
| SJRBF | 256 | 0 libre, 1 données | anneau de `size` octets plus `xtr` octets supplémentaires après la fin. `GetChunk` donne `min(compte, size − position + xtr, n)` octets contigus ; les positions bouclent modulo `size`. `PutChunk(1)` recopie le début de l'anneau (avant `xtr`) dans la zone supplémentaire, et ce qui dépasse la fin vers le début. `PutChunk(0)` ajoute de la place sans toucher aux positions. `UngetChunk` n'accepte que le bloc qui vient d'être pris. |
| SJMEM | 32 | 1 seulement | source mémoire lue une fois. `PutChunk` ne fait rien. `UngetChunk` recule la position, sans passer sous 0. |
| SJUNI | 64 | 0 à 3 | listes de nœuds de 16 octets `{suivant, —, ptr, len}` pris dans le tampon de travail, `wksize / 16` nœuds. Mode 1 : blocs contigus fusionnés, bloc trop grand coupé (`SJ_SplitChunk`), `IsGetChunk` vrai si longueur ≥ n. Autres modes : aucune fusion ni coupure, `IsGetChunk` vrai si longueur = n. `UngetChunk` remet en tête. Plus de nœud libre : erreur. |

Une ligne invalide ou un nœud manquant appelle la fonction d'erreur du SJ (code −3), comptée dans `sj_errors`. Les uuid de type (16 octets chacun) sont ceux de `.rodata` du module.

**SJX** (32 objets)
- 0x400 crée un objet : mots `{obj EE, SJ, mode, id EE}`. Mode 1 : ligne 0 ; sinon ligne 1.
- 0x401 le détruit.
- 0x402 fixe son étiquette (16 bits).
- Réception : enregistrements de 16 octets `{type, ligne, —, objet, ptr, len}` ; seul le type 0 est traité, par `PutChunk(ligne)`.
- Envoi : pour chaque objet, tous les blocs disponibles de sa ligne, sous la forme `{0, ligne, étiquette, id EE, ptr, len}`. Au plus 128 enregistrements par échange. Le module ne vérifie pas qu'ils tiennent dans le tampon de travail, et ce projet ne le fait pas non plus.

**IOPRNA** (8 objets)
- 0x408 : `PSM_Create(core, nch, sj[])`.
  - Le cœur doit valoir 0 ou 1, et aucun SJ ne doit être NULL ; sinon le module s'arrête, et le runtime donne une faute.
  - Au plus 2 canaux : l'objet du module n'a pas de place pour plus.
  - PSM crée aussi un SJRBF de 0x400 octets **par canal** (anneau de sa fente de conversion), qui occupe une place du pool. Jusqu'à 5.27, ce projet n'en créait qu'un : corrigé au jalon 5.28.
  - 48 000 Hz par défaut.
- 0x409 : destruction (son SJRBF est libéré aussi).
- Réception, commandes de 16 bits :
  - 0 Start, 1 Stop, 2 Start ou Stop selon l'argument ;
  - 3 nombre de canaux, 4 fréquence ;
  - 5 volume (mot +12), pour chaque canal ;
  - 8 drapeau « vider » ;
  - 6 et 7 sans effet.
- Envoi : aucun enregistrement.
- `IOPRNA_ExecHndl` : tant que le drapeau « vider » vaut 1, toutes les données des SJ de l'objet sont rendues à la ligne libre.

**Démarrage** (`start`) : arguments `thpri=N` (priorité du fil, 0x27 par défaut) et `spucore=0|1` (cœur SPU2 ; toute autre valeur est ignorée).

**Choix de ce projet** ⚠
- Poignées : adresses d'une zone IOP réservée par le runtime (`ps2_iop_static`). Leur contenu n'est pas utilisé.
- Fil principal : un passage par incrément du compteur VBLANK du noyau EE, au point d'événement suivant.
- Les verrous entre fils IOP n'existent pas : chaque appel s'exécute d'un bloc.

## Non implémenté
- Conversion de fréquence RCV autre que 48 000 → 48 000 Hz (×2, ×3, ×4, sur- et sous-échantillonnage, décimation) : `PSM_Start` avec une autre fréquence donne une faute `iop` (« PSM_Start: sampling rate other than 48000 Hz »), ISSUE-070.
- Envoi réel au SPU2 (`sceSdBlockTrans`) : remplacé par la sortie de l'hôte (voir « Sortie PSM »).
- `dtx_create_rmt` et `dtx_destroy_rmt` (appels RPC de l'IOP vers l'EE) : ce code est mort dans le module, car il n'importe pas `sceSifBindRpc` et personne ne les appelle.

## Sortie PSM (jalon 5.28, DEC-041)
Organisation lue dans le module (`PSM_Init`, `PSMOUT_*`, `PSMMIX_*`, `PSMSLT_*`, `RCV_*`) :
- `PSM_Init` (au démarrage du module) crée PSMOUT et PSMMIX pour les deux cœurs : tampon de 0x1000 octets, 8 blocs de 256 échantillons, gauche et droite alternés. Seule la sortie du cœur `spucore` est démarrée (`sceSdBlockTrans` mode 0x10, en boucle) ; BVOL vaut 0x7fff.
- À chaque interruption de demi-tampon (512 échantillons à 48 kHz, soit 3 145 728 cycles EE) :
  1. `PSMOUT_ExecHndl` rend à la ligne libre les blocs de la moitié jouée ;
  2. `psm_trans_cb` exécute `PSMSLT_ExecServer` : chaque fente démarrée convertit (RCV) les données du SJ du jeu vers son SJRBF de 0x400 octets ;
  3. puis `PSMMIX_ExecHndl` : si la sortie gauche a au moins 0x400 octets libres, deux appels à `trans_blk2`.
- `trans_blk2` : chaque entrée qui a un morceau contigu de 0x200 octets est mélangée (volume 255 tel quel, 128 >> 1, 64 >> 2, 0 rien, sinon (s·v) >> 8), puis écrêtée à ±0x7fff ; les morceaux sont rendus comme place.
- RCV à fréquence égale : copie, au plus 0x200 échantillons par appel, rien en dessous de 0x20.
- `PSM_Create` : par canal une fente, un tampon PSMTBF et un SJRBF ; `SetMix(spucore)` pour les entrées, `SetNumChan(nch)`, volume 0xff, 48 000 Hz. `PSM_SetVol` : en stéréo (2 canaux) le canal c va à la sortie c seulement, sinon aux deux. `SetNumChan` est refusé pendant la lecture ou au-delà de nch. `PSM_Start` démarre les fentes c < numchan.

Réécriture native (`ps2_iop_cri.c`) :
- `ps2_iop_cri_audio` déclenche les demi-tampons sur l'horloge de l'EE invitée (`next_half`, période 3 145 728 cycles). Elle est appelée à chaque appel et à chaque passage du pilote ; le son suit donc le temps du jeu, jamais plus vite.
- La moitié jouée est envoyée au crochet `audio_out` de l'IOP (trames stéréo 16 bits), multipliée par le volume général du cœur réglé par AMSOUND (fonction 0x1d, mode fixe : valeur 15 bits signée × 2, d'après psx-spx ⚠ ; plein volume avant le premier réglage et en mode balayage ⚠).
- Hôte : `engine/platform/ps2_audio.{h,c}` (SDL3, 48 000 Hz, S16 stéréo) ; au-delà de 200 ms en file, les trames sont jetées et comptées. Le runner écrit aussi un WAV (`PS2_RUNNER_WAV`).
- Latence reproduite : 3 demi-tampons entre l'arrivée des données et leur sortie.

| Test | Contenu | Résultat |
|---|---|---|
| `iop-cri` (`tests/kernel/test_iop_cri.c`) | serveur et boucle appelés directement. SJRBF : zone supplémentaire, recopies, positions, Unget refusé, ligne invalide, réutilisation. SJMEM. SJUNI : fusion, coupure, tête, épuisement des nœuds, mode 0. DTX : alignements, id, séquences, attente de l'EE, destruction et reinit. SJX : lignes, étiquette, 128 enregistrements, pool. IOPRNA : commandes, vidage, faute au démarrage hors 48 kHz, pool, SJ de PSM. PSM (5.28) : période, silence initial, entrées et volumes stéréo/mono, démarrage des fentes, latence de 3 demi-tampons, place rendue au SJ du jeu, volumes 255/128/64 et au-delà de 255, épuisement, moins de 0x20 échantillons, moins d'un bloc, arrêt, destruction, rattrapage d'un appel tardif, écrêtage, volume général (absent, réglé, balayage). Arguments du module, numéros ignorés | 615/615 |
| `iop` (scénarios H et I) | `LoadModule` de `CRI_ADXI.IRX` avec arguments par SIF RPC, liaison au serveur, appels, passages par VBLANK ; redémarrage de l'IOP qui retire le pilote ; liaison refusée sans le module | 322/322 au total |
| `game-boot` (ISO) | SLPS-25174 : voir ci-dessous | frontière figée |

Mutations PSM (5.28) : 22 erreurs volontaires dans la chaîne PSM de `ps2_iop_cri.c`. Le premier passage en laissait survivre 9 ; les tests ont été complétés (volume au-delà de 255, volume 64, morceau de moins d'un bloc, volume général absent et en balayage, période et rattrapage). **19/22 détectées** par `iop-cri`. Les 3 restantes sont équivalentes :
- `(s·128) >> 8` vaut exactement `s >> 1` ;
- l'anneau de 0x400 octets ne laisse jamais plus de 0x200 échantillons, donc le plafond n'est jamais atteint ;
- la sortie gauche a toujours au moins deux blocs libres après la libération d'une moitié, donc la condition de place est toujours vraie en régime établi.

Mutations : 32 erreurs volontaires, une à la fois, dans `ps2_iop_cri.c` (SJRBF, SJMEM, SJUNI, DTX, SJX, IOPRNA, ordre de la boucle, arguments) et `ps2_iop.c` (module natif, redémarrage, passages par VBLANK). **32/32 détectées** : 29 par `iop-cri`, 3 par `iop`. Le premier passage en laissait survivre 3 : le blocage à 0 de l'Unget SJMEM, l'alignement de `eewk` (testé seulement à +8), et le pilote gardé après un redémarrage de l'IOP. Les tests vérifient maintenant ces trois cas.

## Le jeu (SLPS-25174)
Avec le pilote natif, le jeu exécute ainsi toute l'initialisation de la bibliothèque CRI ADX :
- 40 appels au serveur ;
- 20 SJ, 16 objets SJX, 4 sorties IOPRNA (aucune démarrée) et 2 canaux DTX ;
- aucune erreur.

Aucun VBLANK n'a lieu entre le chargement du module et la frontière suivante : les échanges DTX ne sont donc pas encore exercés par le jeu, seulement par les tests.

Le jeu charge ensuite les modules son de Sony (SDRDRV, MODHSYN, MODSESQ, MODSEIN, MODMIDI) et son propre `AMSOUND.IRX`. Il s'arrête à la liaison au serveur 0x11 d'AMSOUND (`amRpcServer`, d'après la table de symboles du module) : `iop fault at pc=00101da4 addr=00000011` (ISSUE-046).

**Depuis 5.28 (DEC-041)**, la sortie PSM est native :
- Le jeu démarre la sortie `rna0`, en mono à 48 000 Hz, volume 255, après 1 150 VBLANK. Il n'atteint plus aucun service non écrit.
- `game-boot` s'arrête donc à 1 500 VBLANK et fige l'état atteint. Le test a été rejoué deux fois avec les mêmes valeurs (exécution déterministe) :
  - 2 334 demi-tampons ;
  - 9 336 blocs mélangés ;
  - 241 614 trames non nulles ;
  - crête 28 303 ;
  - 24 SJ.
- Exécution de 6 000 VBLANK (100 s de jeu, `-O2`, sans fenêtre) :
  - aucune faute ;
  - 16 730 secteurs lus ;
  - 7 766 016 octets ADX passés par la fente ;
  - 9 372 demi-tampons.
- Le WAV produit est muet jusqu'à 19 s, puis la musique est continue de 19 à 99 s : crête ≈ 27 000 chaque seconde, aucune seconde muette.
- Écoute humaine encore à faire ⚠.

**Test visible** : `python3 -I scripts/play_game.py --vblanks 6000 [--wav fichier.wav]` laisse la fenêtre ouverte pendant toute la durée, au rythme du temps réel et avec le son. À la fin, il affiche les compteurs. La ligne `runner: audio … dropped=N underruns=N` dit si le son a sauté :
- `underruns` : la file de l'hôte s'est vidée, parce que le jeu a pris du retard sur le temps réel ;
- `dropped` : des trames ont été jetées au-delà de 200 ms de file.

Premier test visible (2026-11-25, 6 000 VBLANK, module `-O2`, **sans rendu des primitives** : à ce moment-là, `play_game.py` sans `--vk` n'attachait aucun moteur de rendu, et seules les images transférées s'affichaient ; Vulkan est le défaut depuis) : aucune faute, `dropped=0`.
- Sans tampon d'avance : `underruns=1468`. Chaque demi-tampon de 10,7 ms était joué dès son arrivée, si bien que le moindre écart de cadence vidait le périphérique.
- Avec 60 ms d'avance avant de jouer, et de nouveau après chaque trou (`PS2_AUDIO_LEAD_MS`) : `underruns=105`.
- Les trous restants accompagnent les retards du jeu sur le temps réel (`runner: live … resyncs=159`, phase GS lourde, ISSUE-068). Aucun tampon ne peut les couvrir : ils disparaîtront quand le jeu tiendra le temps réel (ISSUE-071).

## Versions 8.92 (Budokai 2) et 9.19 (Budokai 3), DEC-187

La version est lue dans le `CRI_ADXI.IRX` du disque au chargement. À partir de la 8 : serveur 0x90000200, jusqu'à 16 IOPRNA au lieu de 8, panoramique par canal, enregistrements 9 et 10, fonctions 0x40a et 0x40c. Les fonctions 0x40b, 0x40d, 0x40e et 0x40f donnent une faute : les jeux ne les ont pas appelées. Les règles viennent du module 8.92 ; la 9.19 est traitée de la même façon ⚠. Test `iop-cri` : 758 vérifications.
