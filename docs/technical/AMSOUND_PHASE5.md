# Jalon 5.9 — Pilote son AMSOUND côté IOP, natif (initialisation)

Date : 2026-11-22. Plateforme : Linux x86-64. Décision : DEC-021.

| Partie | Statut |
|---|---|
| Serveur 0x11 et `amInitModules` | **Testé** |
| Fonction 3 `amHsynSetSpuMap` (carte des banques en mémoire SPU2) et valeurs par défaut posées par `amHsynSetup` | **Testé** (jalon 5.17) |
| Fonction 0x22 `amHsynSetEffectAttr` (réverbération des deux cœurs) | **Testé** pour l'état enregistré (jalon 5.17). Aucun effet sonore produit, car il n'y a pas encore de modèle SPU2 |
| Fonctions 0x17 à 0x1b : banques HD/BD, transfert du BD vers la mémoire SPU2 par les deux tampons, tic de 240 Hz | **Testé** (jalon 5.20, `iop` scénario J2, `game-boot`, mutations 24/24). Les échantillons sont copiés dans une mémoire SPU2 native ; MODHSYN n'est pas reproduit, la banque est seulement enregistrée |
| Fonctions 4 et 5 : `amSesqReadySq` et `amSesqSetSq` (données de séquences d'effets) | **Testé** (jalon 5.21, `iop` scénario J3, `game-boot`, mutations 16/17, 1 équivalente). Depuis le jalon 5.37, la fonction 5 appelle le `Load` natif de MODSESQ |
| Fonction 0x1d `amHsynSetMasterVolume` (volume général des deux cœurs) | **Testé** pour l'état enregistré (jalon 5.22, `iop` scénario J3, mutations 5/5) ; aucun son produit |
| Fonctions 0x21 `amHsynSoundOff` et 0x14 `amMidiStopSq` | **Testé** pour l'état enregistré (jalons 5.26 et 5.27) |
| Fonction 0x1f `amHsynSetVolume` (volume d'un port HSYN) | **Testé** pour l'état enregistré (jalon 5.29, `iop` scénario J3, `game-boot` avec START pressé, mutations 11/12, 1 équivalente) |
| Fonction 8 `amSesqStopSq` (arrêt d'une séquence d'effets ou d'un groupe) | **Testé** pour l'état enregistré (jalon 5.30, `iop` scénario J3, `game-boot` avec START pressé, mutations 17/17) |
| Fonction 0x0f `amSeinNoteOn` (note d'effet SEIN) | **Testé** pour l'état enregistré (jalon 5.33, `iop` scénario J3, `game-boot` avec START pressé, mutations 20/21, 1 équivalente) ; aucun son produit |
| Fonctions 9 `amSesqSetVolume` et 0x0a `amSesqGetVolume` (volume d'un groupe de séquences d'effets) | **Testé** pour l'état enregistré (jalon 5.36, `iop` scénario J3, `game-boot` avec START pressé, mutations 19/19 après ajout d'un test) ; MODSESQ ne reçoit rien |
| Fonction 7 `amSesqPlaySq` et séquenceur MODSESQ natif (chargement, emplacements, lecture, arrêt, fin, interpréteur à 240 Hz) | **Testé** pour les enregistrements produits (jalon 5.37, `iop` scénario J4, `game-boot` avec START pressé, mutations 58/60, 2 équivalentes) ; les enregistrements ne vont à aucun synthé, donc aucun son |
| Fonction 0x11 `amMidiReadySq` (bloc des données MIDI) | **Testé** (jalon 5.38, `iop` scénario J3, `game-boot` avec START pressé, mutations 16/16 après ajout d'un test) |
| 14 autres numéros de fonction (1 à 0x22) | **Non commencé** (une faute visible signale leur appel) |
| Son | **Non commencé** |

Rien n'est vérifié sur console.

## Sources
- `AMSOUND.IRX`, pilote son propre au jeu, sur son disque. Il est étudié par **analyse statique** : désassemblage hors ligne avec `llvm-objdump`, table de répartition lue dans `.rodata` avec ses relocations. Le module garde sa table de symboles, ce qui donne le nom de chaque fonction. Il n'est jamais chargé ni exécuté. Les fichiers extraits restent dans un répertoire temporaire hors du dépôt.
- Le code EE du jeu, recompilé :
  - 0x151a78 : liaison au serveur 0x11, puis appel de la fonction 1 ;
  - de 0x151b70 à 0x1532d4 : 26 sites d'appel, qui utilisent 25 fonctions différentes.

## Architecture du module
```text
EE (code du jeu)  ──RPC 0x11──►  amRpcServer(fno, buf, size)  =  table[fno](buf, size)
                                 table de 0x23 entrées (.rodata 0x4380), entrée 0 vide
                                 ├─ 0x01         amInitModules
                                 ├─ 0x02-0x03    HSYN : état, carte SPU
                                 ├─ 0x04-0x0e    SESQ : séquences d'effets (préparer, jouer, arrêter, volume, panoramique, échelle de temps)
                                 ├─ 0x0f-0x10    SEIN : note d'effet, hauteur
                                 ├─ 0x11-0x16    MIDI : séquences de musique (préparer, jouer, arrêter, volume, tempo)
                                 └─ 0x17-0x22    HSYN : banques HD/BD (préparer, transfert), sortie, volumes, extinction, effets
fil « amSoundATick » réveillé par un minuteur matériel de 4 167 µs (240 Hz) une fois l'initialisation faite :
   sceSEIn_ATick, sceMidi_ATick, sceSESq_ATick, sceHSyn_ATick, fins de séquence, transfert des voix
```
AMSOUND s'appuie sur les modules son CSL de Sony chargés avant lui : MODHSYN (synthé), MODSESQ, MODMIDI et MODSEIN. Ces modules utilisent à leur tour LIBSD (SPU2). Les modules de Sony n'ont pas de table de symboles. Leurs services sont visibles à travers les appels qu'AMSOUND leur fait (`sceHSyn_Load`, `sceSESq_SelectSeq`, `sceMidi_MidiPlaySwitch`, etc.).

## Règles reproduites
- **Démarrage** (`start`, `amStartThread`) : le fil du serveur enregistre le serveur 0x11, avec un tampon de 256 octets (`_am_snd_argbuf`). Le module ne lit aucun argument.
- **Répartition** (`amRpcServer`) : la fonction de la table est appelée avec le tampon et la taille. Sa valeur de retour est l'adresse de la réponse.
  - L'entrée 0 est vide : le module affiche « SND: Illegal request #0 » et répond NULL. Le runtime ne fait rien et compte l'appel dans `illegal`.
  - Le module ne vérifie pas les bornes : un numéro ≥ 0x23 lit hors de la table (dans les chaînes de `.rodata`) et saute à une adresse sans signification. Le runtime donne une faute.
  - Les entrées 0x0d et 0x0e désignent toutes deux `amSesqSetTimeScale`. `amSesqGetTimeScale` n'est donc pas joignable.
- **Fonction 1** (`amInitModules`) :
  - Elle prépare les contextes de SESQ, SEIN, MIDI et HSYN.
  - Elle appelle ensuite `amHsynSetup`, `amSeinSetup`, `amSesqSetup` et `amMidiSetup` (`sceXxx_Init` des modules CSL). Leurs échecs sont seulement affichés.
  - Elle met enfin `_am_snd_init` à 1, ce qui autorise le fil à 240 Hz.
  - Elle répond NULL. Rien de cela n'est visible de l'EE tant que d'autres fonctions ne sont pas appelées.
  - Le runtime note l'initialisation.
- **Code mort** : `amInitSPU2` (réglages des cœurs SPU2) n'est appelée par personne.

**Choix de ce projet** ⚠
- Une réponse attendue (taille de réponse non nulle) d'une fonction qui répond NULL donne une faute. Ce que fait alors la bibliothèque SIF de Sony n'est pas établi.
- Le fil à 240 Hz n'est pas reproduit. Sans banque ni séquence chargée, il n'a aucun effet visible.

## Non implémenté
Les 33 autres fonctions, dont les 24 autres que le jeu utilise, donnent une faute `iop` (« AMSOUND: function not implemented yet », numéro de fonction). Il y a une faute par fonction pas encore écrite, parce que chacune s'appuie sur un service CSL qu'il faut d'abord réécrire :
- **banques HD/BD et transfert des échantillons vers la mémoire SPU2** (0x17 à 0x1b) : c'est la machine d'état de chargement du jeu, à 0x151b70. Elle envoie les BD par blocs de 0x8000 octets.
- **séquences SESQ et MIDI** (0x04 à 0x16) : leur fin est lue par le jeu. Il faut un séquenceur qui suit le temps des événements, sans quoi le statut serait inventé.
- **synthé et sortie son** (HSYN, notes SEIN) : mélange des voix ADPCM, enveloppes, effets, sortie audio de l'hôte.

ISSUE-046 suit ces fonctions.

## Tests
| Test | Contenu | Résultat |
|---|---|---|
| `iop`, scénario J (5 cas) | `LoadModule` d'`AMSOUND.IRX` par SIF RPC (module natif), liaison au serveur 0x11, entrée 0 sans effet, `amInitModules`, redémarrage de l'IOP qui retire le pilote ; fautes pour une fonction pas encore écrite, un numéro hors de la table, une réponse attendue de NULL, une liaison sans le module | 484/484 au total |
| `game-boot` (ISO) | SLPS-25174 : voir ci-dessous | frontière figée |

Mutations : 9 erreurs volontaires dans `ps2_iop_am.c`, `ps2_iop_am.h` et `ps2_iop.c` (module natif, serveur sans le module, redémarrage, réponse NULL, numéro hors de la table, taille de la table, entrée 0, initialisation, fonction pas encore écrite). **9/9 détectées** par `iop`. Le premier passage en laissait survivre une : la taille de la table. Le test utilisait la constante du runtime ; il utilise maintenant 0x23, la taille lue dans le module, et vérifie le message de la faute.

## Le jeu (SLPS-25174)
Le jeu lie le serveur 0x11 et appelle `amInitModules` : `am calls=1 init=1 illegal=0`. Il lie ensuite le serveur RPC IOP **0x80000701**, celui de `SDRDRV.IRX` (« SDR driver version 4.0.1 », pilote Sony qui donne à l'EE un accès à distance à LIBSD, donc au SPU2). Il s'arrête là : `iop fault at pc=00101da4 addr=80000701` (ISSUE-047).

SDRDRV n'a pas de table de symboles. Il importe 22 fonctions de LIBSD (numéros 4 à 27). Le reproduire revient à reprendre en C les services de LIBSD que le jeu demande depuis l'EE (paramètres des voix, adresses, transferts vers la mémoire SPU2, effets).

## Jalon 5.17 — fonctions 3 et 0x22
Date : 2026-11-23. Décision : DEC-029. Les deux fonctions sont appelées par le jeu avec rmode 0 (sans attente de réponse) et répondent NULL.

**`amInitModules` → `amHsynSetup`** (une fois `sceHSyn_Init` réussi) :
- elle pose la carte par défaut `_am_hsyn_spu_adrs[i] = 0x5010 + i × 0x1cff8` pour les 16 banques et `_am_hsyn_spu_adrs[16] = 0x1cff80` (sens exact : fin de zone ⚠) ;
- elle vide `_am_hsyn_hd_adrs` ;
- ses autres effets sont internes à MODHSYN et ne sont pas reproduits : tampon d'état des voix, 12 voix d'effets (`sceHSyn_SESetMaxVoices`), variables de `$gp`.

**Fonction 3, `amHsynSetSpuMap(buf)`** :
- `_am_hsyn_spu_adrs[i] = ((u32*)buf)[i] + 0x5010` pour i < 16 ; l'entrée 16 est gardée ;
- ni la taille ni l'indicateur d'initialisation ne sont vérifiés ;
- la carte sert aux transferts de banques (fonctions 0x17 à 0x1b), qui ne sont pas encore écrits.

**Fonction 0x22, `amHsynSetEffectAttr(buf)`** :
- buf a la disposition de `sceSdEffectAttr`, avec un masque de cœurs dans le mot 0 : {u32 cœurs, u32 mode, u16 profondeur G, u16 profondeur D, u32 délai, u32 retour} ;
- le module écrit `mode | 0x100` dans buf ;
- pour chaque cœur 0 et 1 dont le bit est mis (décalage arithmétique du masque), il écrit `buf->core = cœur`, puis appelle `sceHSyn_SetEffectAttr(buf)` et `sceSdClearEffectWorkArea(cœur, 1, mode)` ;
- dans tous les cas, il appelle ensuite `sceSdSetParam(0x800, 0xff0)` et `sceSdSetParam(0x801, 0xfcc)`. Le nom probable du paramètre est `SD_P_MMIX` ⚠, non vérifié.
- Le runtime reproduit les écritures dans buf et enregistre ce qui est demandé pour chaque cœur. **Aucune réverbération n'est produite** : ce qu'en fait MODHSYN (module sans symboles) et le SPU2 relève du futur modèle son.

**Ce que le jeu envoie** (SLPS-25174, `game-boot`) :
- banques 0, 1, 2, 3, 4 et 15 aux adresses 0, 0x28000, 0xa0000, 0x100000, 0x160000 et 0x28000 (plus 0x5010) ; les autres banques à 0 ;
- réverbération des deux cœurs en mode 3, profondeur 0x50a / 0x50a, délai 0, retour 0.

Tests : `iop` scénario J (valeurs par défaut lues dans le code du module ; carte de 16 mots avec dépassement d'entier, 17e mot non lu ; masques 2, 1, 0, 0xfffffffe et 3 ; écriture dans buf). Mutations (fonctions 3 et 0x22, `iFlushCache`, règle d'analyse) : 18/20 détectées. Les 2 restantes sont équivalentes : un décalage logique du masque à la place du décalage arithmétique, car seuls les bits 0 et 1 sont lus (le code teste maintenant ces bits directement) ; et `beq rs, rs` accepté pour tout registre, qui est lui aussi toujours pris et ne change rien sur le jeu.


## Jalon 5.20 — banques HD/BD (fonctions 0x17 à 0x1b)
Date : 2026-11-23. Décision : DEC-032.

**Sources.** Le désassemblage d'`AMSOUND.IRX` (symboles du module) et le code EE du jeu :
- 0x152140 : chargeur de banque. Il appelle 0x17 avec 16 octets et attend 16 octets de réponse ;
- 0x151b70 : automate appelé à chaque image. Il appelle 0x19, envoie des blocs de 0x8000 octets par `sceSifSetDma` (0x10bd50), puis appelle 0x1a ;
- 0x1522d0 : appel de 0x1b.

**Variables du module reprises** (`$gp` = 0xc540) : `_am_hsyn_voice_trans` (banque en transfert, −1 sinon), `_am_hsyn_r_buffer`, `_am_hsyn_data[2]`, `_am_hsyn_buffer[2]` (deux tampons de 0x8000 octets alloués par `amHsynInitModuleContext`), `_am_hsyn_trans_size`, `_am_hsyn_size`, `_am_hsyn_hd_trans`, et la réponse `_am_hsyn_ret`.

**Fonctions :**
- **0x17 `amHsynReadyHdBd({banque, taille HD})`** : si un BD est en transfert, réponse {−1}. Sinon `sceHSyn_AllSoundOff(banque)`, allocation de la HD sur le tas IOP (l'ancienne est libérée), réponse {HD, tampon 0, tampon 1} : l'EE y écrit la HD et le premier bloc du BD.
- **0x18 `amHsynSetHdBd({banque, …, taille BD (+8), …, HD (+0x14)})`** : réponse {0} si un transfert tourne. Sinon le tampon 0 part vers l'adresse SPU2 de la banque (min(taille, 0x8000), comparaison signée comme dans le module) et la réponse vaut {1}.
- **0x19 `amHsynCheckTransBd`** : {−1} sans transfert, sinon le numéro du tampon en cours d'envoi.
- **0x1a `amHsynSetTransBd({tampon, taille})`** : l'EE déclare un tampon rempli ; réponse {0}. Un numéro autre que 0 ou 1 écrirait hors de la table du module : faute.
- **0x1b `amHsynAssignHdBd({source, destination})`** : `sceHSyn_AllSoundOff(dest)`, puis `sceHSyn_Load(dest, BD de la source, HD de la source)` ; la HD est celle donnée à 0x18 si la source est en transfert. Pas de réponse.
- **Tic (`amSoundATick` → `amHsynVoiceTrans`)**, toutes les 4 167 µs : le bloc envoyé est terminé, son tampon est libéré ; si d'autres blocs restent et que l'EE a rempli l'autre tampon, celui-ci part ; après le dernier bloc, la banque est donnée à MODHSYN (`sceHSyn_Load`) et le transfert se termine.

**Modèle natif :**
- `sceSdVoiceTrans` copie les octets de la mémoire IOP vers une mémoire SPU2 native de 2 Mio (`Ps2IopAm.spu_ram`). La copie est immédiate ⚠ : la durée du DMA SPU2 n'est pas modélisée. Une copie hors des 2 Mio donne une faute.
- Les tics ne tournent pas sur un thread : ceux qui sont dus depuis le dernier appel sont rejoués avant chaque appel RPC, à partir de l'horloge invitée. Le résultat est le même, car l'EE ne voit l'état que par ces appels. Les tics sans effet sont comptés en bloc.
- `sceHSyn_Load` est **enregistré** (banque, adresse du BD, adresse de la HD) et répond 0 (succès) ⚠ : MODHSYN n'a pas de symboles et le son n'est pas encore produit.
- Le placement « par le haut » d'`AllocSysMemory(1, …)` n'est pas reproduit ⚠ : les tampons viennent du tas IOP commun.

**Tests :** `iop` scénario J2 (7 cas) : allocation des tampons, réponse de 0x17 et libération de l'ancienne HD, refus quand un transfert tourne (0x17, 0x18), BD de 3 blocs envoyé au fil des tics (attente de l'EE, dernier bloc de 0x4000 octets, rien d'écrit au-delà), banque donnée à MODHSYN avec la HD de 0x17, tics sans effet comptés, 0x1b depuis une banque chargée et depuis la banque en transfert ; fautes pour le tampon 2, la banque 16 (0x17 et 0x1b), un BD qui dépasse la mémoire SPU2 d'un octet, une taille de BD négative et une fonction pas encore écrite. Cas limites : BD de exactement deux blocs (pas de troisième bloc vide), BD qui finit exactement à la fin des 2 Mio.

**Mutations** (`ps2_iop_am.c` et tas IOP) : 24/24 détectées par `iop`. Le premier passage en laissait survivre 4, qui étaient de vrais trous de test : BD de taille multiple de 0x8000, comparaison signée de la taille dans 0x18, limite exacte de la mémoire SPU2, nombre de blocs du tas après la libération de l'ancienne HD. Les cas ont été ajoutés.

**Le jeu (SLPS-25174) :** il prépare la banque 0, puis envoie son BD de 0x26000 octets en 5 blocs (155 648 octets dans la mémoire SPU2 native, à partir de 0x5010) ; la banque est donnée à MODHSYN avec sa HD (en-tête `IECSsreV` / `IECSdaeH`). Une vérification ponctuelle a comparé les octets copiés à l'ISO : ils sont identiques à 0x26000 octets lus à l'offset 0xedb6c800 du fichier image. Le jeu s'arrêtait ensuite, après 71 VBLANK, sur la fonction 4 `amSesqReadySq` (séquences d'effets, ISSUE-060, voir 5.21).

## Jalon 5.21 — séquences d'effets (fonctions 4 et 5)
Date : 2026-11-23. Décision : DEC-033.

**Sources.** Le désassemblage d'`AMSOUND.IRX` (`amSesqInitModuleContext`, `amSesqReadySq` 0xc24, `amSesqSetSq` 0xd8c, `amSesqStopAll` 0x1c54, `amSesqSetVolume`) et le code EE du jeu :
- 0x151ff0 : il appelle la fonction 4 avec {groupe, taille, adresse EE des données} et attend la réponse. {−1} veut dire « plus tard » : la fonction rend −2 ;
- 0x151b70 (automate par image, état 1) : il envoie les données par blocs de 0x8000 octets au plus vers l'adresse IOP rendue (`sceSifSetDma`), puis appelle la fonction 5 **sans attente** avec {groupe, taille, source EE, adresse IOP}.

**Tables du module :** `_am_sesq_env`, 7 groupes de 0x13c8 octets (+4 volume, +5 panoramique, +6 échelle de temps, +0xc groupe, +0x10 32 entrées de 2 octets) ; `_am_sesq_in_bfctx`, 7 entrées de 16 octets (+4 données du groupe) ; `_am_sesq_ret`, la réponse.

**Fonctions :**
- **4 `amSesqReadySq({groupe, taille})`** : si un BD est en transfert, réponse {−1}. Sinon `amSesqStopAll(groupe)`, puis `AllocSysMemory(0, taille, 0)`, env +0xc = groupe, les 32 octets « port » à 0xff ; réponse {adresse}. Le bloc précédent n'est pas libéré ici : c'est le travail de la fonction 5.
- **5 `amSesqSetSq({groupe, …, …, données})`** : les données précédentes du groupe sont libérées (`FreeSysMemory`), les nouvelles gardées, puis `sceSESq_Load(ctx, groupe)` ; volume 0x7f, panoramique 0x40, échelle de temps 1 000. Pas de réponse.
- Le module ne vérifie le groupe dans aucune des deux fonctions : un groupe ≥ 7 écrirait hors des tables. Le runtime donne une faute.

**Modèle natif :**
- `amSesqStopAll` coupe les séquences du groupe qui jouent. Aucune ne peut jouer tant que `amSesqPlaySq` (fonction 7) n'est pas écrite : il n'y a donc rien à arrêter. L'appel est seulement compté.
- `sceSESq_Load` est **enregistré** (groupe, adresse des données). MODSESQ n'a pas de symboles et le séquenceur n'est pas encore écrit (ISSUE-061).
- Le bloc vient du tas IOP commun. Si `AllocSysMemory` échoue, la réponse vaut 0, comme dans le module. Le comportement pour une taille nulle n'est pas connu ⚠ : le tas rend 0.

**Tests :** `iop` scénario J3 (4 cas, 2 585 vérifications pour `iop`) :
- bloc alloué et ports remis à 0xff pour ce groupe seulement ;
- second appel sans libération du premier bloc ;
- données attachées par la fonction 5 avec les valeurs par défaut ;
- libération des données précédentes au second appel ;
- refus pendant un transfert de BD, sans allocation ni remise à zéro ;
- fautes pour le groupe 7 (fonctions 4 et 5) et pour la fonction 0x1d.

**Mutations :** 16/17 détectées par `iop`. La survivante est équivalente : la réponse de la fonction 4 écrite dans le tampon de réponse de HSYN. Le module a deux tampons, mais l'IOP envoie la réponse à l'EE dès la fin de l'appel, donc le partage ne se voit pas.

**Le jeu (SLPS-25174) :**
- il prépare le groupe 0 (bloc IOP 0x1529e0) ;
- il y envoie ses données de séquence : un bloc Sony `IECSsreV` / `IECSuqeS`, retrouvé dans l'ISO à 0xedb93000, juste après la HD de la banque 0 (vérification ponctuelle, pas un test automatique) ;
- il les donne à MODSESQ, puis donne la banque 0 à la banque 9 (fonction 0x1b) ;
- il lit 30 requêtes, soit 505 secteurs, et tourne 94 VBLANK sur des images noires ;
- il s'arrête sur la fonction 0x1d `amHsynSetMasterVolume` (ISSUE-062).

**Correction :** au jalon 5.20, le commentaire de `game-boot` comptait la fonction 4 parmi les appels sans attente. Les sites d'appel du jeu montrent que c'est la fonction 0x18 (mode 3) ; la fonction 4 attend sa réponse (mode 0).

## Jalon 5.22 — volume général (fonction 0x1d)
Date : 2026-11-23. Décision : DEC-034.

- **Module** (`amHsynSetMasterVolume`, 0x2a84) : il lit un mot de 16 bits v dans buf, puis appelle `sceSdSetParam` avec v pour 0x980, 0xa80, 0x981 et 0xa81, et répond NULL. D'après la numérotation des paramètres de LIBSD (lue comme documentation, ⚠ non vérifiée), ce sont les volumes généraux gauche et droit (MVOLL, MVOLR) des cœurs 0 et 1.
- **Jeu** : fonction 0x152f… de l'EE, appel à 0x153068. Il calcule v à partir d'un flottant (mode du volume dans les bits 12 et plus), envoie 2 octets et appelle sans attente (mode 3).
- **Modèle natif** : les quatre valeurs sont enregistrées dans `Ps2IopAm.master_vol[cœur][côté]` pour le futur mélangeur. Aucun son n'est produit (ISSUE-061).
- **Tests** : `iop` scénario J3 (5 cas, 2 643 vérifications pour `iop`) : seule la moitié basse du mot est lue ; les deux côtés des deux cœurs prennent la valeur ; une réponse demandée donne la faute « réponse NULL », comme le module qui répond NULL.
- **Mutations** : 5/5 détectées. Le premier passage en laissait survivre une : une réponse non NULL. C'était un trou de test, comblé par le dernier cas.
- **Le jeu (SLPS-25174)** : il règle deux fois le volume général à 0x3fff, puis fait son **premier appel à la carte mémoire**, la fonction 1 de MCSERV, qui n'est pas écrite (ISSUE-063). Le stockage des cartes sur le PC est une décision à prendre avec l'utilisateur (`MC_PHASE5.md`).


## Jalon 5.26 — coupure des notes (fonction 0x21)
Date : 2026-11-23. Décision : DEC-038.

- **Module** (`amHsynSoundOff`, 0x2ca0) : il lit un entier signé `port` dans buf et répond NULL.
  - port −1 : `sceHSyn_SEAllNoteOff(&_am_hsyn_ctx, i)` pour i = 0 à 14, puis `sceHSyn_AllNoteOff(&_am_hsyn_ctx, 15)` ;
  - port < 15 (signé) : `sceHSyn_SEAllNoteOff(ctx, port)` ; sinon `sceHSyn_AllNoteOff(ctx, port)`.
- **MODHSYN** (exports 12 et 20, lus dans `MODHSYN.IRX`) : les deux passent par la recherche de port 0x1b74, qui accepte le port si 2 × port + 1 < le nombre d'entrées de la table du contexte (comparaison non signée). `amHsynInitModuleContext` donne 0x20 entrées : 16 ports (0-8 : flux SESQ, 9-14 : SEIN ⚠ rôle exact non établi, 15 : MIDI). Un autre port renvoie −1 sans effet. `sceHSyn_SEAllNoteOff` vérifie en plus un bit de mode du port (env +2, bit 0), non suivi ici ⚠.
- **Modèle natif** : compteurs par port (`se_note_offs[0..14]`, `all_note_offs` pour le port 15), appels et ports refusés. Aucune voix ne sonne encore (ISSUE-061) : il n'y a rien à couper ; l'état est prêt pour le futur synthétiseur.
- **Tests** : `iop` scénario J3, 6 cas : −1 (16 ports), 0, 14, 15, 16, −2, 0x80000000 ; une réponse demandée donne la faute « réponse NULL ».
- **Mutations** : 9/9 détectées (`iop`).
- **Le jeu (SLPS-25174)** : après la baisse du volume général jusqu'à 1, il appelle `amSoundOff(-1)` sans attente (les 16 ports), puis la **fonction 0x14, `amMidiStopSq`** (0x37a0, arrêt d'une séquence MIDI par MODMIDI), pas encore écrite (ISSUE-069). Toujours 1 141 VBLANK.

## Jalon 5.27 — arrêt des séquences MIDI (fonction 0x14)
Date : 2026-11-23. Décision : DEC-040.

- **Module** (`amMidiStopSq`, 0x37a0, et `amMidiStopAll`, 0x3b04) : voir DEC-040. Requête `{id, off}`, réponse NULL. Un drapeau d'un octet (`_am_midi_sqid_num`) indique si la séquence MIDI 0 joue ; l'arrêt n'appelle MODMIDI (`sceMidi_MidiPlaySwitch`) que dans ce cas. Ensuite, coupure des notes : port 15 pour id −1, port id si off ≠ 0.
- **Modèle natif** : `midi_playing`, remis à 0 par la fonction 1 ; compteurs d'arrêts et d'appels à MODMIDI. La coupure des notes passe par la même fonction que 0x21.
- **Tests** : `iop` scénario J3, 8 cas : id −1 (buf[0] réécrit à 15 dans le tampon IOP, port 15), id 0 avec et sans off, avec et sans séquence en cours, remise à 0 par `amInitModules` ; fautes pour un id 1 et pour une réponse demandée.
- **Mutations** : 12/12 détectées (`iop`).
- **Le jeu (SLPS-25174)** : il arrête deux fois la séquence MIDI 0 (rien ne joue : pas d'appel à MODMIDI), en coupant chaque fois le port 0. Il coupe encore tous les ports (0x21), remet le volume général à 0x3fff et lit 160 secteurs de plus. Son flux CRI ADX reçoit ses 8 premiers enregistrements, puis le jeu **démarre la sortie son ADX** : arrêt sur `PSM_Start` (fonction 0x402 du serveur DTX de CRI), sortie son non écrite (ISSUE-045). 1 150 VBLANK ; la dernière image est presque noire (fondu).

## Jalon 5.29 — volume d'un port HSYN (fonction 0x1f)
Date : 2026-11-25. Décision : DEC-043.

- **Module** (`amHsynSetVolume`, 0x2b5c) : requête `{int port, —, u16 vol à +8}`, réponse NULL.
  - port −1 : `sceHSyn_SetVolume(&_am_hsyn_ctx, i, vol)` pour i = 0 à 15 (les 16 ports, le port 15 compris) ;
  - sinon : `sceHSyn_SetVolume(ctx, port, vol)`.
  - Le résultat est ignoré.
- **MODHSYN** (export 10, 0x1bc4, lu dans `MODHSYN.IRX`, sans symboles) : recherche du port par 0x1b74, puis écriture du volume (16 bits) au début de l'environnement du port (entrée + 0x14). Réponse 0, ou −1 sans effet pour un port refusé.
- **Recherche de port 0x1b74, relue** : l'index 2 × port + 1 est calculé sur 32 bits. Le port p et le port p + 0x80000000 désignent donc le même port. Le jalon 5.26 traitait 0x80000000 comme refusé : c'est corrigé, par une fonction commune `hsyn_port`, aussi pour 0x21. Avec 0x8000000f, `amHsynSoundOff` demande une coupure « SE » du port 15 : elle est comptée dans `se_note_offs[15]`.
- **Modèle natif** : `port_vol[16]`, masque `port_vol_set`, compteurs d'appels et de ports refusés. Aucune voix ne sonne encore (ISSUE-061).
- **Tests** : `iop` scénario J3 :
  - −1 (16 ports, seule la moitié basse du mot est lue), ports 3, 15, 0x80000002 (port 2), 16 et −2 refusés ;
  - pour 0x21 : 0x80000000, 0x8000000f, 0x7fffffff ;
  - une réponse demandée donne la faute « réponse NULL ».
- **Mutations** : 11/12 détectées. La survivante remplace `i < 0x20` par `i <= 0x20` ; elle est équivalente, car 2 × port + 1 est toujours impair.
- **Entrées scriptées** : le runner accepte `PS2_RUNNER_PRESS=bouton@vblank[+n],…` (appuis maintenus n VBLANK, 6 par défaut, sur le port 0). Cela rend reproductible un chemin qui demande le joueur.
- **Le jeu (SLPS-25174)** : sans appui, le jeu ne demande jamais 0x1f. L'utilisateur l'a atteint en jouant dans la fenêtre. Avec START pressé à 1 300 VBLANK, le jeu règle le volume du port 15 (MIDI) à 0x100, puis s'arrête sur la **fonction 8, `amSesqStopSq`** (arrêt d'une séquence d'effets), après 1 401 VBLANK (ISSUE-073). Même chemin avec ou sans rendu des primitives, exécution déterministe ; figé dans `game-boot` (deuxième exécution).

## Jalon 5.30 — arrêt des séquences d'effets (fonction 8)
Date : 2026-11-25. Décision : DEC-044.

- **Module** (`amSesqStopSq`, 0x1458) : requête `{grp, seq, off}`, réponse NULL.
  - grp −1 : `amSesqStopAll(i)` pour les groupes 0 à 6, puis `amHsynSoundOff` pour les ports 0 à 8. Le module écrit chaque port dans buf[0], qui reste donc à 8 dans le tampon du serveur.
  - seq < 0 : `amSesqStopAll(grp)`. Si off ≠ 0 : coupure du port grp (buf[0] vaut grp), puis de chaque port de la table du groupe (32 octets, env + 0x11 + 2i, 0xff = aucun) qui n'est pas encore coupé, en écrivant le port dans buf[0]. Le masque « déjà coupé » est un entier testé et posé par `srav` / `sllv`, donc seuls les 5 bits bas du port comptent (34 compte comme 2).
  - seq ≥ 0 : `sceSESq_SeqPlaySwitch(ctx, grp, seq, 0)` si `sceSESq_SeqIsInPlay(ctx, grp, seq)` ; pas de coupure de notes.
  - grp n'est pas vérifié : 7 et au-delà liraient après `_am_sesq_env` (faute « sequence group »).
- **Modèle natif** : compteurs d'appels, d'arrêts de séquence et d'arrêts de groupe ; les coupures passent par `hsyn_sound_off` (fonction 0x21). Aucune séquence ne joue encore, car la fonction 7 (`amSesqPlaySq`) n'est pas écrite : `SeqIsInPlay` vaut 0. Les tables de ports sont remplies par la fonction 6, pas écrite non plus : elles restent à 0xff dans le jeu.
- **Tests** : `iop` scénario J3 :
  - −1 (7 groupes, ports 0-8, buf[0] = 8) ;
  - groupe sans coupure (off 0) ;
  - groupe avec table de ports : doublons, port du groupe, 34 (= 2), 40 (coupure demandée puis refusée par MODHSYN), dernier port écrit dans buf[0] ;
  - une séquence (rien ne joue) ;
  - fautes : groupe 7, réponse demandée sur les deux chemins.
- **Mutations** : 17/17 détectées. Le premier passage en laissait survivre une : une réponse non NULL sur le chemin des coupures, que seul l'autre chemin testait. Le cas a été ajouté.
- **Le jeu (SLPS-25174)**, avec START pressé à 1 300 VBLANK :
  - il arrête deux fois son groupe d'effets 0, en coupant ses notes ;
  - il s'arrête après 1 438 VBLANK sur la **fonction 1 du serveur de commandes S de cdvdfsv** (0x80000593) : `sceCdReadClock` d'après la numérotation de ps2sdk ⚠, la lecture de l'horloge de la console (ISSUE-074).


## Jalon 5.33 — note d'effet SEIN (fonction 0x0f)

Date : 2026-11-26. Décision : DEC-048 (demande de l'utilisateur : « oui »).

**Analyse statique** (`AMSOUND.IRX` 0x3d44 `amSeinNoteOn`, `MODSEIN.IRX` exports 7 et 8, sans table de symboles) :
- Tampon reçu, sept mots : `port`, `id`, `b8`, `b12`, `vel`, `ext`, `mod` (noms de ce projet ⚠ ; seuls leurs usages sont établis).
- Message : `0xa0 | (b8 & 0x7f) << 8 | (b12 & 0x7f) << 16 | (vel & 0x7f) << 24`.
- Octets supplémentaires : 0 si le mot `vel` entier vaut 0 ; sinon `ext` si `mod` < 0 ; sinon `ext | (mod & 0x7f) << 8 | (mod & 0x3f80) << 9`.
- `sceSEIn_PutMsg` (MODSEIN, export 7) refuse un statut autre que 0xA0 (jamais le cas ici). Il passe les 4 octets du message et les 3 premiers octets supplémentaires à l'export 8.
- L'export 8 refuse un port ≥ 6 (comparaison non signée) et un flux plein. Sinon il ajoute 13 octets au flux du port : `fe 01`, l'`id` sur 4 octets, puis les 7 octets.
- AMSOUND ignore le résultat et répond NULL.
- Le flux SEIN du port n (`_am_sein_stream`, 6 × 0x408 octets) est l'entrée du port HSYN 9 + n (`amHsynInitModuleContext`). `sceSEIn_ATick` de MODSEIN ne fait rien : c'est MODHSYN qui lit ces flux ⚠ (pas encore étudié).

**Choix de ce projet** :
- Le message de chaque port est enregistré : nombre de messages, dernier `id`, 7 derniers octets. Un port refusé est compté. Aucun son n'est produit (ISSUE-061).
- Le remplissage du flux (0x408 octets) n'est pas reproduit, car il dépend de la lecture par MODHSYN ⚠.

**Tests** (`iop`, scénario J3) :
- message et octets supplémentaires, avec `mod` positif, `mod` négatif, `vel` = 0x100 et `vel` = 0 ;
- ports 2 et 5 ;
- ports 6 et −1 refusés ;
- une réponse demandée donne une faute.

Mutations : 20/21 détectées. La seule survivante remplace `mod >= 0` par `mod > 0` ; elle est équivalente, puisque `mod` = 0 n'ajoute aucun bit.

**Le jeu**, avec START pressé à 1 300 VBLANK :
- 5 notes : 4 sur le port 0, dont la dernière avec `vel` = 0, et 1 sur le port 2 (message `a0 00 42 7f`, octets supplémentaires `40 00 00`).
- Le jeu s'arrêtait ensuite après 2 779 VBLANK sur une écriture de VIF1_STAT (0x10003c00, ISSUE-078). Depuis le jalon 5.34, il va jusqu'à la fonction 0x0a (`amSesqGetVolume`, ISSUE-080), après 2 780 VBLANK.

## Jalon 5.36 — volume d'un groupe de séquences d'effets (fonctions 9 et 0x0a)

Le volume d'un groupe est l'octet env +4 de `_am_sesq_env` (7 groupes de 0x13c8 octets). La fonction 5 le met à 0x7f ; avant elle, il vaut 0 (`.bss`).

- **`amSesqGetVolume`** (0x185c) : requête `{grp}`. Le module lit l'octet (`lbu`), l'écrit comme mot dans `_am_sesq_ret` et renvoie ce tampon.
- **`amSesqSetVolume`** (0x172c) : requête `{grp, -, u16 vol à +8}`. L'octet bas de `vol` (`sh` puis `lbu`) va dans env +4 du groupe, ou des 7 groupes pour `grp` = −1. Le module ne transmet rien à MODSESQ. Il répond NULL.
- Le module ne vérifie `grp` dans aucune des deux fonctions : au-delà de 6 (ou en dessous de 0, sauf −1 pour la fonction 9), il lit ou écrit hors de la table. Chez nous, c'est une faute visible.

Tests (`iop` scénario J3) :
- volume 0 avant la fonction 5, puis 0x7f ;
- octet bas seul, lu sans signe ;
- −1 pour tous les groupes, un groupe seul sans toucher aux autres ;
- fautes pour les groupes 7, −1 (fonction 0x0a), 7 et −2 (fonction 9), et pour une réponse demandée à la fonction 9 (un groupe ou tous).

Mutations : 9/9 pour 0x0a. Pour la fonction 9, 9/10 au premier passage : la réponse sur la branche −1 n'était pas testée. Le cas ajouté la détecte, soit 10/10.

**Le jeu**, avec START pressé à 1 300 VBLANK : il lit une fois le volume d'un groupe, puis le règle une fois. Les groupes 0 à 4 restent à 0x7f et les groupes 5 et 6 à 0. Il s'arrête ensuite, toujours après 2 780 VBLANK, sur la **fonction 7, `amSesqPlaySq`** (lancement d'une séquence d'effets, ISSUE-081). Résultats identiques avec et sans fils.

## Jalon 5.37 — lancement d'une séquence d'effets (fonction 7) et MODSESQ natif

AMSOUND confie les séquences d'effets à **MODSESQ** (« SE_Sequencer_Module », sans symboles). Ses exports 4 à 13 sont nommés par les talons d'import d'AMSOUND : 4 `Init`, 5 `ATick`, 6 `Load`, 7 `SelectSeq`, 8 `UnselectSeq`, 9 `SeqPlaySwitch`, 10 `SeqGetStatus`, 11 `SeqIsInPlay`, 12 et 13 (non utilisés par le jeu). Le module est réécrit en C dans `engine/runtime/ps2_iop_sesq.c` (DEC-052). Les adresses ci-dessous sont des décalages dans `.text` de MODSESQ.

**Format des données** (chargées par la fonction 5, mots petit-boutistes) :
- en-tête `SCEI` `Vers` ; à +8, le décalage du bloc `SCEI` `Sequ` ;
- `Sequ` +0x18 : décalage du bloc `Sesq` (obligatoire) ; `Sequ` +0x1c : décalage du bloc `Sesg` (−1 = aucun ; un mauvais en-tête est ignoré) ;
- `Sesq` : +0xc numéro de jeu maximal, +0x10 décalage de la table des jeux, +0x14/+0x15/+0x16 volume, panoramique, échelle de temps (16 bits) du bloc ;
- jeu S : +0 numéro de séquence maximal, +4 décalage de la table des séquences, +8/+9/+0xa volume, panoramique, échelle de temps ;
- séquence Q : +0 décalage des messages, +4/+5/+6 volume, panoramique, échelle de temps, +8 identifiant ;
- un décalage −1 dans une table, ou un numéro au-delà du maximum, fait échouer `SelectSeq`.

**Règles reproduites**
- `SelectSeq` (0x21f8) : premier emplacement libre parmi 32, en tourniquet à partir du dernier choisi + 1. Ce dernier est une seule variable pour tous les groupes (valeur initiale 0x1f). L'emplacement reçoit les valeurs du jeu et de la séquence, revient au premier message et lit le premier délai.
- **Temps** : chaque tic de 240 Hz ajoute 0x1047 × 128 au reste de l'emplacement. Un pas vaut 128 000 000 / t, où t est le produit des échelles de temps (deux de l'emplacement, jeu, séquence, bloc, groupe), chacune divisée par 1 000. À l'échelle 1 000, un pas = 1 ms. Une échelle nulle est une division par zéro dans le module : faute.
- **Messages** (0xd2c) : délai à longueur variable (7 bits par octet), puis un statut.
  - 9x/Ax : note, vélocité recalculée, panoramique recalculé ; 7 octets.
  - Bx : le troisième octet choisit l'une des 0x23 entrées de la table de 0x2a88 ; les numéros inconnus terminent la séquence.
  - Cx : sous-commandes 0x00, 0x10–0x13, 0x1f, 0x20, 0x30, 0x31, 0x7f. 0x1f envoie `Cx 1f` à chaque emplacement du groupe qui joue la séquence désignée.
  - `ff` : fin normale (bit 4 du statut). 8x, Dx, Ex, ou un octet sans bit 7 : fin sans `ff`, puis `c0 1f` (coupure).
- **Vélocité** : min(0x7f, v × volume du groupe × volume du bloc / 16 129 × deux volumes de l'emplacement / 16 129).
- **Panoramique** : somme signée de 5 octets − 0x100, bornée à ±0x7f.
- **Sortie** : enregistrement `fe 01`, puis l'identifiant (ou `port, groupe, emplacement, f1` s'il vaut −1), puis le message. Il est ajouté au flux du port du jeu (9 flux de 0x408 octets) et abandonné s'il ne tient pas (« sendChMsg Buffer OverRun »).
- `SeqPlaySwitch` (0x1e24) : 1 lance (relance depuis le début si la séquence est finie ; le bit 8 libère l'emplacement à la fin) ; 0 arrête avec une coupure si elle joue ; 2 coupe toujours, puis arrête.
- **`amSesqPlaySq`** (AMSOUND 0x1110), requête `{grp, jeu, séquence (octet à +8)}` :
  - le port est celui du groupe, ou celui de la première paire dont le jeu est égal (comparaison de mots), sauf si son port vaut 0xff ;
  - −1 si un transfert BD vise ce port ou si le groupe a déjà 16 séquences ;
  - sinon `SelectSeq` puis `SeqPlaySwitch(1)`. Si le lancement échoue, `UnselectSeq` et réponse NULL. Si tout réussit, la réponse est l'emplacement, qui est rangé dans `_am_sesq_sqid`.
- **`amSesqCheckSqEnd`** (à chaque tic) : une séquence finie, ou qui ne joue plus, est désélectionnée et retirée.
- **`StopAll`** (fonctions 4 et 8) arrête chaque séquence qui joue.

**Choix de ce projet** ⚠
- Les flux de sortie sont vidés à la fin de chaque tic : on suppose que MODHSYN les lit dans le même tic (non confirmé).
- Un emplacement ≥ 32, un message de plus de 16 octets ou un groupe hors de la table sont indéfinis dans le module : faute visible.

**Tests** (`iop`, scénario J4, avec des données synthétiques : jeu 0 avec 3 séquences, jeu 2 avec 2 séquences, bloc `Sesg`) :
- refus (port en transfert BD, 16 séquences, jeu ou séquence absents) ;
- notes avec vélocité et panoramique, délais, messages Bx et Cx, fin par `ff` et fin sans `ff` ;
- arrêt d'un groupe, tourniquet, ports des paires ;
- rechargement (échelle de temps du bloc, bloc `Sesg` gardé ou ignoré) ;
- volumes et panoramiques du groupe, du jeu et de la séquence, avec leurs bornes ; Bx 6 et 7 ; Cx 10 ;
- `SeqPlaySwitch` 0, 2 et 1 avec le bit 8 ; relance d'une séquence finie ; refus pendant la lecture ;
- reste du temps égal à un nombre entier de pas ; débordement d'un flux, à un octet près ;
- poignée dont l'emplacement a été libéré ;
- fautes : échelle de temps nulle, groupe 7, adresse hors de la mémoire IOP, emplacement 32.

Résultat : 5 620 vérifications sans échec.

Mutations : 60 erreurs volontaires dans `ps2_iop_sesq.c` et la fonction 7.
- Premier passage : 27/60 détectées. Les tests ne couvraient que le jeu 0, avec les volumes et panoramiques par défaut.
- Après ajout du jeu 2 et des cas ci-dessus : **58/60**.
- Les 2 restantes sont équivalentes :
  - la quatrième échelle de temps de l'emplacement vaut toujours 1 000 (aucune fonction du jeu ne la change) ;
  - `SeqPlaySwitch(1)` ne peut pas échouer juste après `SelectSeq`, donc la réponse NULL de la fonction 7 n'est pas joignable.

**Le jeu**, avec START pressé à 1 300 VBLANK :
- il joue **253 séquences d'effets** ; chacune se termine par son `ff` et donne un enregistrement sur le port 1 ;
- aucun refus, aucune coupure, aucun statut inconnu, aucun débordement ;
- il lit puis règle le volume d'un groupe 253 fois ;
- il va jusqu'à **6 145 VBLANK** (2 780 avant) et s'arrête sur la **fonction 0x11, `amMidiReadySq`** (ISSUE-082) ;
- deux lectures GS → EE sortent de l'espace 2048 × 2048 ; le jeu n'utilise pas ces données (ISSUE-083) ;
- résultats identiques avec et sans fils, image comprise.

## Jalon 5.38 — bloc des données MIDI (fonction 0x11)

- **`amMidiReadySq`** (0x32e8), requête `{id, taille}` :
  - pendant un transfert BD (`_am_hsyn_voice_trans` ≠ −1), elle écrit −1 dans `_am_midi_ret` et le renvoie, sans rien faire d'autre ;
  - sinon, `amMidiStopAll(id)` (0x3b04) : si l'octet `_am_midi_sqid_num[id]` n'est pas nul, `sceMidi_MidiPlaySwitch(ctx, id, 0)` puis l'octet est remis à 0 ;
  - puis `AllocSysMemory(0, taille, 0)` : l'adresse (0 si la mémoire manque) va dans `_am_midi_ret`. L'EE y envoie ses données MIDI. Le bloc précédent n'est pas libéré ici (la fonction 0x12 le libère).
- Les tables MIDI du module n'ont qu'une entrée (boucles bornées à 1). Un `id` autre que 0 lit hors de `_am_midi_sqid_num` : c'est une faute chez nous (un `id` −1 aussi, contrairement à la fonction 0x14 qui le traite à part).
- `amMidiStopAll` est maintenant une fonction commune à 0x11 et 0x14.

Tests (`iop` scénario J3) :
- arrêt de la séquence en cours, adresse dans `_am_midi_ret` (distinct de `_am_sesq_ret`) ;
- second bloc sans libération du premier ;
- refus pendant un transfert BD, sans arrêt ni contrôle de l'`id` ;
- fautes pour les `id` 1 et −1.

Résultat : 5 732 vérifications sans échec. Mutations : 15/16 au premier passage (le tampon de la réponse de refus n'était pas vérifié), puis **16/16**.

**Le jeu**, avec START pressé : il obtient un bloc, puis s'arrête juste après, toujours à 6 145 VBLANK, sur la **fonction 0x12, `amMidiSetSq`** (ISSUE-084). Entre les deux appels, l'EE envoie ses données MIDI.
- `amMidiSetSq` (0x33a8), requête `{id, -, -, données (+0xc)}` : elle libère les données précédentes, garde les nouvelles, appelle `sceMidi_Load(ctx, id)` (résultat ignoré), règle les flux de sortie du contexte MIDI (0x15300 + 0x228 × id ; flux 0x15530 + 0x408 × id), puis `sceMidi_SelectMidi(ctx, id, 0)` et `sceMidi_MidiSetLocation(ctx, id, 0)`. Elle répond NULL.
- Il faudra donc réécrire MODMIDI en C, comme MODSESQ (DEC-052).

## Jalon 5.39 — séquenceur MIDI MODMIDI natif (fonctions 0x12, 0x13, 0x15, 0x16)

Demande de l'utilisateur : « Tout le chemin MIDI » (DEC-054). L'analyse est dans `MODMIDI_ANALYSIS.md`.

- **`engine/runtime/ps2_iop_midi.c`** réécrit en C le chemin MIDI de MODMIDI :
  - les exports Init, ATick, Load, SelectMidi, PlaySwitch, SetLocation, VolumeChange et 17 (second volume) ;
  - les cinq fonctions de tempo (19 à 24) ;
  - l'interpréteur avec la table Ax, les boucles NRPN, F0/F7 et les métas 2f/51 ;
  - les « notes off » de fin et le renvoi de l'état des canaux.

  La partie « Song » n'est pas écrite : AMSOUND ne l'importe pas.
- **AMSOUND :**
  - **0x12 `amMidiSetSq`** : libère le bloc précédent (même s'il est identique), garde les nouvelles données et les charge. Il dirige ensuite tous les canaux et le SysEx vers le flux de la séquence, sélectionne le bloc 0 et se place à l'instant 0.
  - **0x13 `amMidiPlaySq`** : répond {0} pendant un transfert BD sur un port des canaux. Sinon il revient au bloc 0 à l'instant 0 et appelle PlaySwitch(1) : {1} et l'octet « en lecture » posé, ou {0}.
  - **0x15 `amMidiSetVolume`** : volume d'un canal (−1 : tous) ; −1 en `id` vise la séquence 0.
  - **0x16 `amMidiSetTempo`** : seulement si l'octet « en lecture » est posé ; il n'est pas effacé par 0x12.
  - **`amMidiCheckSqEnd`** et le tic MIDI, à leur place dans le tic de 240 Hz : MIDI, SESQ, fin MIDI, fin SESQ, transfert de voix.
  - `amMidiStopAll` (0x11, 0x14) appelle le vrai PlaySwitch(0).
- **Fautes visibles :**
  - neuvième boucle ;
  - division du bloc, tempo relatif ou BPM nul ;
  - pas MIDI nul au tic ;
  - `id` ≠ 0 pour 0x12 et 0x13, ou ≠ 0 et −1 pour 0x16.

Tests (`iop` scénario J5, 6 909 vérifications) :
- six blocs synthétiques : tous les types d'événements, la table Ax, une boucle répétée deux fois, une boucle sans fin, des fins anormales et neuf débuts de boucle ;
- SetLocation en avant, en arrière et au-delà de la fin ;
- le renvoi de l'état, les volumes, les tempos et les débordements du flux (messages et SysEx, à l'octet près) ;
- le chargement (chaque étiquette), les fonctions d'AMSOUND et la fin de séquence vue au tic ;
- huit cas de faute.

Mutations : **92/96**. Les 4 restantes sont équivalentes :
- l'effacement de « sans délai » est toujours réécrit avant d'être lu ;
- le Midi absent mène de toute façon à une étiquette fausse ;
- SetLocation(0) juste après la sélection ne fait rien ;
- le canal −1 devient 0xff dans les deux cas.

**Disque :** un programme ponctuel, hors du dépôt, joue les 119 séquences MIDI de `DATA_JP.AFS` au rythme du tic. Les 119 vont jusqu'à `ff 2f`, sans faute ni débordement : 80 minutes au total, 185 s pour la plus longue. Les 5 956 messages de canal envoyés égalent les statuts du décodage statique.

**Le jeu**, avec START pressé : il franchit la fonction 0x12 (données chargées, bloc 0 sélectionné) et n'atteint plus de service non écrit avant 7 000 VBLANK. Il ne lance aucune séquence MIDI (pas de 0x13) avant cette limite, ni avant 12 000 VBLANK. `game-boot` arrête maintenant la seconde exécution à 7 000 VBLANK.

Aucun son MIDI : les messages vont dans un flux enregistré, que MODHSYN (non écrit, ISSUE-061) lirait.

## Jalon 5.40 — bruitages : MODHSYN (ports d'effets) et voix SPU2 natifs

Demande de l'utilisateur : les bruitages des combats et des effets spéciaux manquaient (DEC-065). Jusqu'ici, les enregistrements de MODSESQ et de MODSEIN étaient seulement comptés : aucun synthétiseur ne les lisait (ISSUE-061).

**Analyse statique de MODHSYN.IRX** (lu comme données, sans symboles ; adresses du module) :
- **Ports :** `amHsynSetup` met les ports 0 à 14 en mode effets (env +2 = env +3 = 1) et le port 15 en mode MIDI. `sceHSyn_Load(ctx, port, bd, hd, 0)` remplit l'enregistrement 0 du port : le numéro de banque d'AMSOUND est le port HSYN. Entrées : 0-8 = sorties de MODSESQ, 9-14 = flux SEIN, 15 = MIDI.
- **Tic (0x182c, 0x173c) :** chaque port est lu dans l'ordre et son flux est vidé (confirmé). Un enregistrement est `fe 01 id message`.
- **Message (0x2764) :**
  - 9x : note (d0 timbre, d1 note, vélocité, d3 pan, d4 | d5 << 7) ;
  - Ax de vélocité 0 : note-off (0x713c), sinon note ;
  - Bx : contrôleurs (table 0xb490) ;
  - Cx 1f : coupure par identifiant (0x7564) ; Cx 1e : coupure par identifiant sous masque (0x76e0) ⚠.
- **Note en mode Setb (0x7f84) :**
  - set = Setb + offs[canal] ; timbre = Setb + set.offs[d0] ;
  - entrée = timbre + *(u32)timbre + (d1 − bas) × pas ;
  - échantillon = Vagi + Vagi.offs[entrée +0]. Les décalages du Vagi partent du bloc Vagi, pas du début du HD : une première version les prenait depuis le HD et lisait de fausses fréquences (0x20 au lieu de 0x3aa).
- **Hauteur (0x52b0, 0x43e8) :** k = ((fréquence << 16) × 0x057619F1) >> 42, puis hauteur = (Note2Pitch(note, 0, note, 0) × k) >> 16. Les entrées n'ont pas de décalage de note : on prend Note2Pitch = 0x1000 ⚠ (LIBSD non lu). Si la valeur 14 bits de la note n'est pas nulle, elle devient la hauteur elle-même (v +0x10 n'a pas le bit 0x400).
- **Volume (0x5414, 0x484c, 0x4644) :** v +0x16 = entrée +3 × courbe(vélocité). La courbe 0 est l'identité (fonction 0x8f04, vélocité 0 comptée 1). Ensuite × 0x80 × 0x80 >> 14 (canal), × volume du port >> 8, × pan >> 7, limité à 0x3fff ; phase inversée : −valeur & 0x7fff.
- **Pan (0x5b7c, 0x4b14) :** pan de l'entrée (+4) + pan de la note (0x80 : aucun, sinon − 0x40, borné à ±0x3f), replié aux bords (la phase s'inverse). Côté opposé : (0x3f − |p|) × 128 / 63.
- **Voix (0x6b3c, 0x8674, 0x86d0) :** cœur demandé par entrée +0xd (bits 4-5), sinon celui qui a le plus de voix libres. Sans voix libre, une voix de priorité au plus égale est volée : relâchée d'abord, puis la plus basse priorité, puis la plus ancienne ⚠ (simplifié : la limite de 12 voix d'effets ne sert qu'à choisir parmi les voix MIDI, absentes ici).
- **Ce que le jeu utilise vraiment** (relevé sur les 45 banques Setb du disque, 2 081 entrées) :
  - un seul set et un seul timbre par banque, pas de 0x32 ;
  - courbe de vélocité 0 ; pas de groupe exclusif (+7 = 0) ; LFO coupés (+0x31 = 0) ; aucun décalage aléatoire ;
  - ADSR toujours 0x80ff / 0x5fc0 ; mix 0x0f ou 0x03 ; priorité 10 ;
  - fréquences 4 000 à 16 000 Hz.

  Le reste n'est donc pas écrit, mais compté (`unsupported`).

**SPU2 réécrit à partir de psx-spx** (documentation) dans `engine/runtime/ps2_hsyn.c` :
- ADPCM : décalages 13-15 traités comme 9, filtres 0-4 ;
- drapeaux de boucle (début, fin, répétition ; fin sans répétition : arrêt immédiat) ;
- enveloppe ADSR complète (attaque, décroissance, maintien, relâchement ; linéaire ou exponentielle), selon le compteur de psx-spx (incrément 0x8000 >> max(0, décalage − 11), pas << max(0, 11 − décalage)) ; décalages du decay et du release pris tels quels depuis DEC-088 (ils étaient multipliés par 4, ISSUE-108) ;
- hauteur avec 12 bits de fraction, limitée à 0x3fff ; volumes fixes (registre × 2) ;
- 48 voix (2 cœurs × 24) mixées à 48 kHz dans un anneau de 16 384 trames par cœur.

**Raccordement :**
- MODSESQ (`send_rec`) et MODSEIN (fonction 0x0f) déposent leurs enregistrements dans la file du port, avec la même règle de débordement que MODSESQ (n + 0xe > 0x408) ⚠ pour MODSEIN.
- Le tic de 240 Hz rend les voix jusqu'à son instant, puis lit les files. Les voix sont rendues à la demande : un tic sans enregistrement ne change rien et peut toujours être sauté.
- `ps2_iop_cri_audio` rattrape les tics dus. Puis chaque demi-tampon PSM (512 trames) reçoit les trames des voix pour le même instant, chaque cœur multiplié par son volume général.
- `amHsynSoundOff` (0x21, SEAllNoteOff) relâche les voix du port. `amHsynReadyHdBd` (0x17) et `amHsynAssignHdBd` (0x1b) les arrêtent net (AllSoundOff). `amHsynSetVolume` (0x1f) s'applique aux voix qui sonnent.

**Non reproduit ⚠ :**
- réverbération (bits 2-3 du mix, fonction 0x22 seulement enregistrée) ;
- LFO ; contrôleurs Bx (comptés : le jeu n'en envoie aucun pendant le combat) ;
- voix de bruit (échantillon absent : la note échoue, comptée) ;
- interpolation gaussienne à 4 points du SPU2 (remplacée par une interpolation linéaire) ;
- passage du cœur 0 par le cœur 1 ;
- port 15 (MIDI) et banques Prog (instruments) : le jeu ne lance aucune séquence MIDI.

**Tests :**
- `hsyn` (475 vérifications), sur une banque synthétique au format du jeu : ADPCM, hauteur, une note jouée de bout en bout, boucle au milieu de l'échantillon, interpolation, note-off, identifiant 0xff, coupures Cx 1f et 1e, SEAllNoteOff, AllSoundOff, pan, phase, volume du port, gains des cœurs, vélocité, échecs de recherche et banque malformée, limites du flux, vol de voix, enveloppe pas à pas, anneau ;
- `iop` : les messages SEIN acceptés arrivent au synthétiseur.

Mutations : **44/46**. Les 2 restantes sont équivalentes : la borne du pan de la note est inatteignable, et `> 0x3ffe` donne le même résultat que `> 0x3fff`.

**Le jeu** (partie scriptée sans fenêtre jusqu'au combat contre Raditz, 22 000 VBLANK) :
- 619 enregistrements, 529 notes jouées, 90 note-off ; aucun échec de recherche, aucun débordement ;
- 507 notes finies d'elles-mêmes ; au plus 13 voix à la fois, aucun vol ;
- 17,6 millions de trames mixées, aucune en retard.

Pendant le combat, 0,27 % des échantillons de sortie saturent, quand musique et coups s'additionnent. La console sature aussi ses sommes, mais le niveau relatif musique / effets n'est pas comparé à la console ⚠. Écoute : écoute par l'utilisateur le 2026-11-27 (extrait du combat) : « Yes, it's good ».

## Jalon 5.41 — réverbération des cœurs SPU2 (DEC-066)

Demande de l'utilisateur : « Add the reverb ». La fonction 0x22 d'AMSOUND (`amHsynSetEffectAttr`) était seulement enregistrée ; les voix sonnaient sans effet.

**Ce que le jeu demande** (mesuré en combat) : mode 0x103 (mode 3 et bit 0x100 = effacement de la zone de travail), profondeur 0x50a / 0x50a, délai et retour 0, sur les deux cœurs ; puis `sceSdSetParam(0x800, 0xff0)` et `(0x801, 0xfcc)`. Au démarrage, `amInitSPU2` met chaque cœur en mode 0 effacé, profondeur 0, EEA = 0x1fffff − cœur × 0x20000, active l'effet (`sceSdSetCoreAttr(cœur | SD_CORE_EFFECT_ENABLE, 1)`) et ouvre VMIXL, VMIXR, VMIXEL et VMIXER aux 24 voix (`sceSdSetSwitch`, 0xffffff).

**Analyse statique de LIBSD.IRX** (lu comme données, sans symboles ; adresses du module) :
- `sceSdSetEffectAttr` (0x91c) : le bit 0x100 du mode demande l'effacement, puis il est retiré ; un mode ≥ 10 est refusé (−100). ESA = EEA − (taille[mode] × 8 − 1), avec EEA = (registre << 17) | 0x1ffff ;
- table des tailles (données 0x4158, en unités de 8 octets) : 2, 0x4d8, 0x3e8, 0x908, 0xdfc, 0x15bc, 0x1ed8, 0x3008, 0x3008, 0x780. Ce sont, × 8, les tailles des presets de psx-spx (mode 3 = « Studio Medium », 0x4840 octets) ;
- presets (données 0x4180, 0x44 octets par mode) : un mot de masque (0 = tous les registres), puis les 32 registres dans l'ordre de psx-spx (dAPF1 … vRIN). Le mode 3 commence par 0x00b1, 0x007f, 0x70f0, 0x4fa8 ;
- 0x12c écrit ces registres ; les adresses (champs 0-1 et 10-29) passent par 0x100, qui les décale de 2 et les écrit en adresse SPU2 32 bits (unités de 16 bits). La distance en octets est donc celle de psx-spx (registre × 8) ;
- profondeur → EVOLL / EVOLR (0x764 / 0x766 + cœur × 0x28) ; modes 7 et 8 : délai et retour modifient le preset (non reproduit, le jeu utilise le mode 3).

**MODHSYN** (0x5650 à 0x58b4) : les bits 0 à 3 de l'entrée +0xd vont dans VMIXL, VMIXR, VMIXEL, VMIXER de la voix. Les entrées « mix 0x0f » du disque passent donc à la fois sec et dans la réverbération ; les entrées 0x03 restent sèches.

**Réécrit en C** (`engine/runtime/ps2_hsyn.c`, formule « SPU Reverb Formula » de psx-spx) :
- une réverbération par cœur, alimentée par les voix de ce cœur qui ont VMIXEL / VMIXER, avec leur volume de voix ;
- 24 kHz : un pas toutes les deux trames de 48 kHz ⚠ (psx-spx décrit un pas à la moitié de la fréquence de mélange ; supposé identique sur le SPU2, ce que confirment les mêmes presets) ;
- entrée et sortie rééchantillonnées par le filtre à 39 coefficients de psx-spx ; la sortie, complétée de zéros, reçoit un gain de 2 ⚠ ;
- réflexions même côté et côté opposé (croisées), 4 peignes, 2 passe-tout, écritures saturées sur 16 bits, adresse du tampon avancée d'un échantillon par pas et repliée dans la zone ESA..EEA ;
- sortie × EVOL, ajoutée au mélange sec du même cœur, avant son volume général.

**Choix ⚠ :**
- la zone de travail est une copie privée (`Ps2HsynReverb.buf`) : elle n'est pas écrite dans la mémoire SPU2 native. Rien ne la relit dans le jeu, et cela évite d'écraser des échantillons si la zone était mal placée ;
- l'entrée AutoDMA (flux PSM de CRI ADX) n'entre pas dans la réverbération : le sens exact des bits 4-7 de MMIX (0xff0 sur le cœur 0) n'est pas vérifié ;
- ni l'alternance gauche / droite des pas, ni le défaut de vIIR = −0x8000, ni le comportement sans le bit 7 d'ATTR (effet coupé) ne sont reproduits.

**Tests :** `hsyn` (884 vérifications) :
- tables comparées aux tailles de psx-spx ; refus des modes ≥ 10 et de 0x203 ;
- ligne à retard construite avec des registres choisis : unités (8 octets = 4 échantillons), pas à 24 kHz, réflexion croisée, vLIN / vRIN, VMIXEL / VMIXER, IIR à 0,5, chaque peigne, passe-tout à 0,5 (chemin direct à demi-niveau, puis niveau d'entrée), saturation de l'entrée ;
- preset 3 : silence avant la plus courte distance écriture → lecture, puis réverbération des deux côtés ; EVOL ; voix sèches inchangées ; queue après l'arrêt des voix, effacée par le bit 0x100 ; mode 0 sans pas ; changement appliqué à partir de sa trame ; anneau replié.

Mutations : **31/32**. La restante est équivalente : le filtre est symétrique, son sens de lecture ne change rien.

**Le jeu** (même partie scriptée que le jalon 5.40, 22 000 VBLANK) :
- même déroulement qu'avant (journal identique hors son, 529 notes, aucun échec) ;
- 2 réglages reçus (mode 3, EVOL 0x50a, zone de 9 248 échantillons par cœur), 17,6 millions de pas, 108 100 écritures saturées (moins de 0,1 %) ;
- la réverbération ajoute en moyenne −31,6 dB d'énergie au mélange complet, et environ −27 dB dans les secondes de combat les plus chargées. C'est attendu avec EVOL = 0x50a (≈ −28 dB) : l'effet est discret ⚠ (non comparé à la console) ;
- échantillons de sortie saturés : 0,0640 % → 0,0644 % ;
- temps : 143 s → 149 s pour 22 000 VBLANK sans pacing.

Extraits envoyés à l'utilisateur (secondes 300 à 330, avec / sans, et réverbération seule × 8). Écoute par l'utilisateur le 2026-11-27 : « Oui, c'est bon ». Ce n'est pas une comparaison avec la console.

## Jalon 5.42 — port MIDI (15) et banques Prog de MODHSYN (DEC-071)

Demande de l'utilisateur : les bruitages des cinématiques manquaient (ISSUE-095). Le jeu joue des séquences MIDI (MODMIDI natif, jalon 5.39) dont la sortie n'était lue par personne.

**Ce que le jeu utilise** (relevé statique de `DATA_JP.AFS`) :
- 119 séquences MIDI et 119 banques HD de type « Prog » (instruments), à côté des 45 banques Setb des combats ;
- messages des 119 séquences, joués par le MODMIDI natif : notes (9x, 8x), programmes (Cx, canal k → programme k), pitch bend (Ex), contrôleurs 7 (volume), 10 (pan), 64 et 123 (envoyés à l'arrêt). Pas de banque, de modulation, de portamento ni de NRPN ;
- banques Prog (750 programmes, 1 055 splits) : aucun LFO, aucun suivi de note ou de vélocité, courbe de vélocité 0, aucun fondu. Ce qui varie : volume et transposition du programme, plage de notes, volume et plage de bend des splits (±2 demi-tons ; −12 pour un split), note de base, volume, ADSR et mixage (sec / réverbération) des échantillons.

**Analyse statique** (MODHSYN.IRX, adresses du module) :
- **Câblage** : AMSOUND (0x1ecc) donne au port HSYN *i* le flux 0x118b8 + 0x408 × *i* ; pour le port 15, c'est 0x15530, le flux de sortie de MODMIDI. Le tic (0x173c) lit les ports dans l'ordre ; un port sans le bit « effets » passe par 0x15cc.
- **Flux (0x15cc)** : octets MIDI bruts, sans running status (les octets de données sans statut sont sautés). Table 0xb5e0 : 9x, Ax, Bx, Ex ont deux octets de données, **8x un seul** (sa vélocité est ensuite sautée). SysEx sauté jusqu'à f7 ; f9 / fd (messages d'effets dans un flux MIDI) non reproduits, comptés.
- **Messages (0x12e8)** : 9x (vélocité 0 : note-off) → 0x65bc ; 8x → 0x5cb4 ; Bx → 0x1130 (table 0xb280 : 0 banque, 1 modulation, 2 souffle, 5 et 65 et 84 portamento, 6 / 98 / 99 NRPN, 7 volume, 10 pan, 11 expression, 64 sustain, 120, 121, 123) ; Cx → 0x7dc ; Ex → 0x878 (LSB puis MSB) ; Ax et Dx ignorés.
- **Canal (0x760, 0x38 octets)** : volume et expression 0x80, pan 0, bend 0, pas de programme. Volume et expression : valeur × 128 / 127 (0x9f8). Pan : valeur − 0x40, borné à −0x3f (0xc98).
- **Programme (0x7dc)** : enregistrement de banque n° (contrôleur 0) du port ; seul l'enregistrement 0 est chargé par AMSOUND. Programme hors table, absent ou sans split : refusé.
- **Note (0x65bc)** : pour chaque split dont la plage contient la note, l'Sset dont la plage de vélocité la contient, puis chaque Smpl accepté. Une voix par échantillon retenu. Les splits ont un pas fixe de 0x14 octets.
- **Démarrage différé** : une voix notée n'est déclenchée qu'au passage suivant (0x37a4). Un note-off reçu avant la libère sans son (0x5e60).
- **Hauteur (0x43e8, mode MIDI)** :
  - note = note + transposition du programme + celle du split ;
  - fin = bend + désaccords du programme, de l'échantillon et du split ;
  - un fin négatif est ramené dans 0..127 en baissant la note ;
  - puis `sceSdNote2Pitch(base, 0, note, fin)` × facteur de fréquence, borné à 0x3fff.
- **`sceSdNote2Pitch`** (LIBSD export 13, 0x3050, tables 0x4860 et 0x4878 lues dans LIBSD.IRX) :
  - demi-ton × 1/128 de demi-ton, décalé par octave ;
  - au centre : 0x1000, ce qui confirme l'hypothèse du jalon 5.40 ;
  - au-delà de deux octaves au-dessus, pas de décalage à gauche.
- **Bend (0x45f0)** : plage du split (+6 vers le bas, +8 vers le haut) × bend >> 13.
- **Volume** :
  - v +0x16 = volume programme × split × échantillon × vélocité >> 14, puis × fondu (0x10000 sans fondu) ;
  - v +0x18 = volume × expression × v +0x16 >> 14 (0x484c) ;
  - registres comme pour les effets (0x4644).
- **Pan** :
  - pan du programme + du split + de l'échantillon − 0x80, et suivi de note, borné à 0..0x7f (0x4a40, mode « borné », bit 0 de programme +0xc à 0) ;
  - plus le pan du canal (0x4b14), sans repli ni inversion de phase.
- **Note-off, sustain, 120, 121, 123** :
  - note-off : la voix est gardée si la pédale est enfoncée ;
  - pédale relâchée : les voix gardées sont relâchées ;
  - 123 : voix jouées et gardées ;
  - 120 : relâchement rapide (ADSR2 0xc021) ;
  - 121 : remise à zéro des contrôleurs ;
  - volume, pan et bend s'appliquent aussi aux voix déjà relâchées.

**Code** :
- `engine/runtime/ps2_hsyn.c` : `ps2_hsyn_midi_put`, `ps2_hsyn_note2pitch`, état des 16 canaux, flux lu à chaque tic après les ports d'effets ;
- `ps2_iop_midi.c` : chaque message de MODMIDI va aussi au flux du port 15.

**Non reproduit ⚠** (inutilisé par le jeu, compté dans `midi unsupported`) :
- LFO et contrôleurs 1 / 2 ;
- portamento ;
- NRPN ;
- suivi de note ou de vélocité de l'ADSR et de la hauteur ;
- fondus de vélocité ou de note ;
- courbes de vélocité autres que 0 ;
- groupes exclusifs ;
- pan replié ;
- limite de voix par port (48, jamais atteinte) ;
- attente de la fin d'enveloppe d'une voix volée ;
- messages f9 / fd.

**Tests** :
- `hsyn` (1 047 vérifications), sur une banque Prog synthétique au format du jeu :
  - Note2Pitch : centre, octaves, demi-ton, 1/128, fin du centre, fin négatif, borne des tables ;
  - programme absent, refusé ou sans split ; banque 1 ;
  - choix du split, de l'Sset et de l'échantillon ; cœur imposé, mixage ;
  - hauteur, transposition, borne 0x3fff ;
  - volume, contrôleurs 7 et 11, pan (canal, bords) ;
  - bend (deux plages, arrondi, fin négatif ramené) ;
  - note-off, démarrage différé, sustain, 120, 121, 123 ;
  - octets sans statut, message coupé, flux plein, banque malformée, son rendu.
- Mutations : **39/39**.

**Le jeu** (même partie scriptée, 21 000 VBLANK jusqu'au combat contre Raditz) :
- 104 messages MIDI → 16 notes, 16 voix, 12 programmes, aucun échec ni champ non reproduit ;
- le son change seulement pendant les cinématiques de l'arrivée de Raditz (secondes 181 à 242 de la partie) ;
- 1 853 échantillons saturés sur 6,4 millions dans ce passage (0 avant) : les bruitages s'ajoutent à la musique et aux voix. Le niveau n'est pas comparé à la console ⚠.
- Écoute par l'utilisateur : à faire (extraits avant / après envoyés).
