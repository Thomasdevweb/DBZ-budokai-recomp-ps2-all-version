# Jalon 5.6 — SIF et IOP natifs

Date : 2026-11-22. Plateforme : Linux x86-64. Statut : **Testé** contre le protocole documenté côté EE (ps2sdk, utilisé comme documentation) et contre la bibliothèque SIF de Sony du jeu, recompilée telle quelle : SLPS-25174 franchit toute son initialisation SIF/IOP. **Rien n'est vérifié sur console.**

Décision : DEC-019 (côté IOP du protocole réimplémenté en C, aucun code IOP exécuté).

## Principe
```text
bibliothèque SIF du jeu (code EE recompilé, inchangée)
   │ sceSifSetDma / SetDChain / SetReg / GetReg / DmaStat / StopDma (services du noyau)
   ▼
ps2_iop.c ── mémoire IOP (2 Mio, données seulement)
   │ paquets de commande SIF : INIT_CMD, CHANGE_SADDR, SET_SREG, RESET_CMD
   │ RPC : BIND → RPC_END(serveur, tampon) ; CALL → données vers le tampon EE + RPC_END
   │ serveurs natifs : loadfile, tas IOP, cdvdfsv (init, mmode, diskready, recherche de fichier), fileio (liaison seule)
   ▼
réponses écrites dans la mémoire EE (comme le DMA SIF0) + CIS5 → gestionnaire DMAC 5 du jeu
disque : ps2_disc (C) sur le lecteur ISO 9660 existant, en lecture seule
```
Aucune instruction IOP n'est lue ni exécutée. `IOPRP243.IMG` n'est lu que comme données, pour vérifier qu'il existe et en tirer la version de LOADFILE. Les modules `.IRX` ne sont jamais chargés : `LoadModule` vérifie que le fichier existe et enregistre le module.

## Composants
| Fichier | Rôle |
|---|---|
| `engine/runtime/ps2_iop.{h,c}` | registres SIF, services 0x6b, 0x76–0x7a, protocole de commandes et RPC, serveurs natifs, registres D5/D6/D7 |
| `engine/runtime/ps2_kernel.{h,c}` | point d'extension (services, événements datés, travail à chaque point d'événement) ; `Deci2Call` (0x7c) refusé |
| `engine/iso/ps2_disc.{h,cpp}` | interface C au disque (recherche, lecture de secteurs) au-dessus d'`IsoImage` |
| `engine/host/ps2_runner.c` (anciennement `tests/homebrew/runner.c`, déplacé par DEC-063) | installe l'IOP ; avec `-DPS2_RUNNER_DISC`, ouvre l'image nommée par `PS2_RUNNER_ISO`. Diagnostics (5.19) : `PS2_RUNNER_VBLANKS=N` arrête le programme à la VBLANK N (code 6) et affiche alors l'état de chaque thread ; `PS2_RUNNER_PEEK=adresse,...` affiche des mots de la mémoire invitée à cet arrêt |

## Règles appliquées
⚠ = déduit du code client documenté ou choisi par ce projet, non confirmé.

**Registres et services**
- MSCOM (1) écrit par l'EE ; SMCOM (2) écrit par l'IOP seul. Une écriture EE dans MSFLG (3) met des bits à 1 ⚠ ; dans SMFLG (4), elle les remet à 0 ⚠.
- Registres logiciels du noyau 0x80000000 + i (SUBADDR, MAINADDR, RPCINIT…) : simple mémoire.
- `sceSifSetReg` rend l'ancienne valeur ⚠. `sceSifDmaStat` rend −1 (terminé) ⚠ : les transferts sont instantanés. `sceSifSetDma` rend un identifiant non nul, 0 si la liste est vide.
- Taille d'un transfert arrondie au quadruple mot ⚠.
- Un transfert avec l'attribut INT_O signale l'arrivée d'un paquet de commande. Le paquet est traité au point d'événement suivant (début de bloc), dans l'ordre d'arrivée.
- `Deci2Call` (canal de débogage des kits de développement) : refusé (−1) ⚠, car ce projet n'a pas d'hôte DECI2. Le jeu gère ce refus.

**État au démarrage et redémarrage**
- Au lancement du programme, l'IOP est démarré ⚠ : SMFLG = SIFINIT | CMDINIT | BOOTEND, SMCOM = tampon de commandes de l'IOP (0x10000, adresse choisie par ce projet).
- RESET_CMD : l'argument doit être `rom0:UDNL [image]` ; l'image doit exister sur le disque. L'IOP est indisponible pendant `reboot_cycles` (0,1 s invitée par défaut ⚠). Ses paquets reçus dans cet intervalle sont ignorés et comptés. Ensuite SMFLG reprend les trois bits et l'état IOP est neuf : modules, liaisons, tas, file d'attente et adresse du tampon EE.
- La version de LOADFILE (`0xff`) est lue dans l'étiquette `PsIIloadfile` du module LOADFILE de l'image démarrée : « 2430 » pour `IOPRP243.IMG`. Avant tout redémarrage, les modules en ROM ne sont pas disponibles dans ce projet, et la version donne une faute.

**Protocole**
- INIT_CMD avec opt = 0 : adresse du tampon de réception EE. Avec opt = 1 (`sceSifInitRpc`) : l'IOP répond SET_SREG(0, 1) ⚠.
- Les réponses (RPC_END, SET_SREG) attendent que SIF0 soit armé (`sceSifSetDChain`). Chaque paquet désarme SIF0 ⚠ : le gestionnaire du jeu le réarme après avoir copié le paquet.
- RPC_END reprend `rec_id`, `pkt_addr` et `rpc_id` de la requête, et donne le descripteur et le tampon du serveur.
- Les données d'une réponse vont directement au tampon de réception EE. Leur adresse et leur taille figurent dans l'en-tête.
- Un appel avec `rmode = 0` reçoit quand même RPC_END ⚠ ; ces appels sont comptés.

**Serveurs**
| Serveur | Fonctions natives | Règles ⚠ |
|---|---|---|
| loadfile 0x80000006 | 0 `LoadModule` depuis le disque, 0xff version | identifiant de module croissant depuis 1, résultat de démarrage 0, fichier absent −203 ; chemins `rom0:` et `host:` : faute |
| tas IOP 0x80000003 | 1 allocation (premier bloc libre, alignement 16), 2 libération, 3 chargement d'un fichier | zone 0x100000–0x1f0000 choisie par ce projet ; libération inconnue −1 |
| cdvdfsv 0x80000592 | 0 init → {1, 0, 0, 0} | versions inconnues mises à 0 |
| cdvdfsv 0x80000593 | 0x22 `sceCdMmode` → 1, 0x04 `sceCdGetError` → 0, 0x0c `sceCdStatus` → 0x0a (5.19) | « pause » toujours ⚠ |
| cdvdfsv 0x8000059a | 0 `sceCdDiskReady` → 2 (prêt) | |
| cdvdfsv 0x80000597 | 0 `sceCdSearchFile` → `sceCdlFILE` (lsn, taille, nom) écrit dans la mémoire EE, résultat 1 ou 0 ; requêtes de 292 octets ou de 0x128 octets (format de SLPS-25174, 5.19) | date non fournie (zéros) |
| cdvdfsv 0x80000595 | 14 `sceCdDiskReady` → 2, 1 `sceCdRead` (secteurs de 2 048 octets écrits dans la mémoire EE) — 5.19, `CDVD_PHASE5.md` | lecture instantanée ⚠ ; autres fonctions : faute |
| fileio 0x80000001 | liaison seulement ; toute fonction donne une faute | |

Toute liaison à un serveur inconnu, tout appel à une fonction non implémentée et toute commande SIF inconnue (RPC_RDATA comprise) donnent une faute `iop` qui nomme le serveur et la fonction.

## Tests
| Test | Contenu | Résultat |
|---|---|---|
| `iop` (`tests/kernel/test_iop.c`) | côté EE écrit en C comme du code recompilé, avec un faux disque. Il vérifie : registres et services, poignée de main des commandes, SET_SREG, armement de SIF0, BIND/CALL et champs de RPC_END, tas IOP (alignement, premier bloc libre, épuisement, chargement de fichier), loadfile (module enregistré, fichier absent, chemin dangereux refusé, version absente avant redémarrage), redémarrage (délai, paquets ignorés, état neuf, version tirée de l'image), un paquet par armement, cdvdfsv, fautes sur serveur, commande ou fonction inconnus | 265/265 |
| `game-boot` (ISO requise) | SLPS-25174 depuis son point d'entrée, avec le disque et les microprogrammes VU1 | frontière figée, voir ci-dessous |

Mutations : 21 erreurs volontaires dans `ps2_iop.c` et `Deci2Call`, une à la fois. Elles portent sur :
- la sémantique de MSFLG et SMFLG ;
- l'armement de SIF0 et CIS5 ;
- l'index de SET_SREG ;
- les identifiants recopiés dans RPC_END, et le type de réponse ;
- l'alignement et le premier bloc libre du tas ;
- le chemin dangereux ;
- le délai et l'état neuf au redémarrage ;
- la position de l'étiquette de version ;
- l'attribut INT_O ;
- l'adresse des données dans l'en-tête ;
- DmaStat ;
- les registres logiciels ;
- DiskReady ;
- l'identifiant de module ;
- `Deci2Call` accepté.

**21/21 détectées** : 20 par `iop`, `Deci2Call` par `game-boot`. Le premier passage en laissait survivre 2, le chemin dangereux et l'identifiant de module. Le test vérifie maintenant qu'un tel chemin n'atteint jamais le disque, et charge deux modules.

Il n'y a pas de homebrew SIF. Il réécrirait un client SIF à partir de la même documentation que le test `iop`, et ne contrôlerait donc rien de plus. Le contrôle indépendant est la bibliothèque de Sony contenue dans le jeu.

## Le jeu (SLPS-25174)
Avec le disque, le jeu effectue toute la séquence suivante :
1. `sceSifInitRpc` ;
2. `sceCdInit` ;
3. redémarrage de l'IOP avec `cdrom0:\MODULES\IOPRP243.IMG;1`, puis attente de BOOTEND ;
4. à nouveau `sceSifInitRpc` et `sceCdInit` ;
5. `sceCdMmode(DVD)` et `sceCdDiskReady` ;
6. liaisons au tas IOP et à fileio ;
7. version de LOADFILE (« 2430 », acceptée par le jeu) ;
8. `LoadModule("cdrom0:\MODULES\SIO2MAN.IRX")`, enregistré sans service natif ;
9. réinitialisation du GS (`SetGsCrt`, `GsPutIMR`).

Il quitte ainsi la partie SIF/IOP de son initialisation et entre dans son initialisation graphique (0x1002d0). Depuis le jalon 5.7 (registres VIF1, `VU1_PHASE5.md`), il franchit `sceGsResetPath`, puis :
10. `LoadModule("cdrom0:\MODULES\LIBSD.IRX")` (enregistré sans service natif) et `LoadModule("cdrom0:\MODULES\CRI_ADXI.IRX")` ;
11. l'initialisation de la bibliothèque audio CRI ADX côté EE (appelée par 0x147e18, fonction de liaison vers 0x12cbf0) lie son serveur RPC IOP **0x7d000000**.

Jusqu'au jalon 5.7, il s'arrêtait là (ISSUE-044). Depuis le jalon 5.8, le côté IOP de CRI ADX est natif (DEC-020, `CRI_ADX_PHASE5.md`), et le jeu :
12. exécute toute l'initialisation CRI ADX (40 appels, 20 SJ, 16 SJX, 4 IOPRNA, 2 canaux DTX, aucune erreur) ;
13. charge SDRDRV, MODHSYN, MODSESQ, MODSEIN, MODMIDI et AMSOUND.IRX (enregistrés sans service natif) ;
14. lie le serveur RPC IOP **0x11** d'AMSOUND.

Jusqu'au jalon 5.8, il s'arrêtait là (ISSUE-046). Depuis le jalon 5.9, AMSOUND est natif pour son serveur et son initialisation (DEC-021, `AMSOUND_PHASE5.md`), et le jeu :
15. appelle `amInitModules` (fonction 1) ;
16. lie le serveur RPC IOP **0x80000701** de SDRDRV.

Jusqu'au jalon 5.9, il s'arrêtait là (ISSUE-047). Depuis le jalon 5.10, SDRDRV est natif pour son serveur et son aiguillage (DEC-022, `SDR_PHASE5.md`), et le jeu :
17. ne lui envoie aucune commande ;
18. charge MCMAN.IRX et MCSERV.IRX (cartes mémoire, enregistrés sans service natif) ;
19. lie le serveur RPC IOP **0x80000400** de MCSERV.

Jusqu'au jalon 5.10, il s'arrêtait là (ISSUE-048). Depuis le jalon 5.11, MCSERV est natif pour son initialisation (DEC-023, `MC_PHASE5.md`), et le jeu :
20. appelle `sceMcInit` et teste les ports 0 et 1 ;
21. charge PADMAN.IRX (manettes, enregistré sans service natif) ;
22. lie le serveur RPC IOP **0x80000100** de PADMAN.

Jusqu'au jalon 5.11, il s'arrêtait là (ISSUE-049). Depuis le jalon 5.12, PADMAN est natif pour sa version et son initialisation (DEC-024, `PAD_PHASE5.md`), et le jeu :
23. lie aussi le serveur « Extend » 0x80000101 et lit la version du module (0x403) ;
24. appelle `scePadInit` ;
25. appelle `scePadPortOpen`.

Jusqu'au jalon 5.12, il s'arrêtait là (ISSUE-050). Depuis le jalon 5.13, une DualShock 2 est présentée sur le port 0 et l'ouverture de port est native (DEC-025, `PAD_PHASE5.md`), et le jeu :
26. ouvre les ports 0 et 1 (acceptés) ;
27. lance un transfert DMA par sa propre routine (0x14f4..), qui écrit +0x80 du canal VIF1.

Jusqu'au jalon 5.13, il s'arrêtait là (ISSUE-051). Depuis le jalon 5.14, cette écriture est acceptée sans effet (DEC-026), et le jeu :
28. lance ses deux transferts VIF1 (un paquet GS par DIRECT) ;
29. appelle la fonction 3 d'AMSOUND, avec rmode 0.

Il s'arrête là, sur « AMSOUND: function not implemented yet (function 3) » (ISSUE-053), avant le premier VBLANK vu par PADMAN. C'est la frontière figée par `game-boot` : 12 modules chargés, 7 sans service natif, 8 appels `Deci2Call` refusés, un appel RPC avec rmode 0.

## Limites
- Aucun service des modules chargés depuis le disque n'existe nativement : SIO2MAN, PADMAN, MCMAN/MCSERV, LIBSD/SDRDRV, CRI ADX, pilotes son, USB. Le jeu les chargera après l'initialisation graphique. Chaque service sera réimplémenté quand le jeu l'atteindra (jalons audio, manettes, cartes mémoire).
- Lectures CD : `sceCdRead` en secteurs de 2 048 octets seulement depuis 5.19 (`CDVD_PHASE5.md`). Les autres N-commands et fileio ne sont pas implémentés (faute explicite).
- Pas de modèle des délais IOP en dehors du redémarrage : les réponses arrivent au point d'événement suivant.
- Règles ⚠ ci-dessus (ISSUE-041).
- **DEC-187 :** serveur MTAPMAN (0x80000900, version 3.10) pour Budokai 3, voir `PAD_PHASE5.md`.
