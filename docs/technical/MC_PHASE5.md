# Jalon 5.11 — Serveur de cartes mémoire (MCSERV) côté IOP, natif (initialisation)

Date : 2026-11-22. Plateforme : Linux x86-64. Décision : DEC-023.

| Partie | Statut |
|---|---|
| Serveur 0x80000400, `sceMcInit` (0xfe), test de port (0x15), numéros hors aiguillage | **Testé** |
| `sceMcGetInfo`, `sceMcGetDir` (DEC-035, DEC-036) | **Testé** |
| Fichiers : ouverture et création, lecture, écriture, fermeture, flush, seek, chdir, infos de fichier, suppression, entrées libres (DEC-061) | **Testé** (le jeu crée et recharge sa sauvegarde) |
| Formatage (0x10), déformatage (0x11), 0x14, 0x33 | **Non commencé** (une faute visible signale leur appel) |
| Stockage des cartes sur le PC : image brute de 8 Mo (DEC-035), `save/card0.ps2` avec `play_game.py` (DEC-061) | **Testé** |

Rien n'est vérifié sur console.

## Sources
- `MCSERV.IRX` (version « 24300 ») et `MCMAN.IRX`, sur le disque du jeu, étudiés par **analyse statique** : désassemblage hors ligne avec `llvm-objdump`, tables d'import et d'export lues comme données. Les deux modules n'ont **pas** de table de symboles. `SIO2MAN.IRX` a aussi été lu pour une fonction (export 59).
- Aucun module n'est chargé ni exécuté. Les fichiers extraits restent dans un répertoire temporaire hors du dépôt.
- La bibliothèque EE du jeu (libmc), recompilée :
  - `sceMcInit` (0x10d7xx) lie le serveur, envoie la fonction 0xfe et vérifie les versions ;
  - un autre appel envoie la fonction 0x15 avec le numéro de port dans le mot 1.

## Architecture
```text
EE : libmc  ──RPC 0x80000400──►  MCSERV (aiguillage 0x310, tampon 0x428 octets)
                                   └─ fonctions de MCMAN (exports 6 à 53)
                                        └─ SIO2MAN (bus série des cartes), SECRMAN (authentification)
```
MCMAN parle aux cartes physiques par le SIO2 et les authentifie par SECRMAN. Ce projet ne reproduit pas cette couche matérielle : les cartes seront des fichiers de l'hôte, derrière une réimplémentation native des fonctions de MCSERV.

## Règles reproduites
- **Aiguillage** (0x310) : les fonctions reconnues sont 0x01 à 0x06, 0x0a, 0x0c à 0x12, 0x14, 0x15, 0x33 et 0xfe.
  - Le résultat va dans le mot 0 de la zone de réponse (0x1290), qui est toujours la réponse.
  - Un autre numéro n'appelle rien. La zone de réponse garde alors son contenu précédent. Le runtime fait de même et compte l'appel dans `unknown`.
- **0xfe** (`sceMcInit`) : la réponse est {résultat, version de MCSERV, version de MCMAN}.
  - Le résultat est celui de l'export 37 de MCMAN, qui rend toujours 0.
  - La version de MCSERV est 0x20f (`.data` 0x1284).
  - La version de MCMAN est 0x220. Elle est lue dans la structure d'information que rend l'export 42 de MCMAN.
  - La bibliothèque EE exige au moins 0x20a et 0x20e.
- **0x15** : export 26 de MCMAN (port = mot 1). Il appelle l'export 59 de SIO2MAN avec `(port & 1) | 2`.
  - Cet export appelle le crochet multitap si un module (MTAPMAN) en a enregistré un, et rend 1 sinon.
  - Le jeu ne charge pas MTAPMAN : le résultat est 1.
- **Tampon du serveur** : 0x428 octets, l'espace entre le tampon enregistré (0x32a0) et la variable suivante (0x36c8) ⚠.

**Choix de ce projet** ⚠
- Après chaque appel, MCSERV appelle les exports 24 et 53 de MCMAN. Ils portent sur l'état des cartes (cache, détection). Ils ne sont pas reproduits : sans carte stockée, ils n'ont pas d'effet visible de l'EE.

## Non implémenté
Les fonctions 0x02 à 0x06, 0x0a, 0x0c, 0x0e à 0x12, 0x14 et 0x33 donnent une faute `iop` (« MCSERV: function not implemented yet », numéro de fonction).

Stockage décidé par l'utilisateur le 2026-11-23 : **image brute de 8 Mo** (DEC-035, section « Images de carte » ci-dessous).

## Tests
| Test | Contenu | Résultat |
|---|---|---|
| `iop`, scénario L (3 cas) | `LoadModule` de `MCSERV.IRX` (module natif), liaison, `sceMcInit` (résultat et versions), test de port 0 et 1, numéros hors aiguillage (réponse gardée), redémarrage de l'IOP qui retire le serveur ; fautes pour une fonction pas encore écrite et pour une liaison sans le module | 865/865 au total |
| `game-boot` (ISO) | SLPS-25174 : voir ci-dessous | frontière figée |

Mutations : 11 erreurs volontaires dans `ps2_iop_mc.{h,c}` et `ps2_iop.c`. Elles portent sur le module natif, le serveur sans le module, le redémarrage, le résultat d'initialisation, les deux versions, le résultat du test de port, la fonction 2 acceptée, le numéro inconnu (faute ou réponse effacée) et la taille du tampon. **11/11 détectées** par `iop`.

## Le jeu (SLPS-25174)
Le jeu appelle `sceMcInit`, puis teste les ports 0 et 1 : `mc calls=3 functions: 15 x2 fe x1`. Il ne lit aucune carte pendant le démarrage.

Il charge ensuite `PADMAN.IRX` (manettes) et s'arrête à la liaison au serveur **0x80000100** de PADMAN : `iop fault at pc=00101da4 addr=80000100` (ISSUE-049).

## Images de carte (jalon 5.23, DEC-035)
**Format** : l'image brute de la mémoire flash d'une carte de 8 Mo.
- 16 384 pages de 512 octets de données, plus 16 octets de réserve chacune : 8 650 752 octets en tout.
- Dans la réserve : 3 octets d'ECC par secteur de 128 octets (octets 0 à 11), puis les octets 12 à 15 à 0.
- Fichiers : `engine/runtime/ps2_mcard.{h,c}` (logique pure sur l'image en mémoire) et `engine/platform/ps2_mcard_store.{h,c}` (fichiers de l'hôte).

**ECC** (export 20 de MCMAN, 0x3b74), reproduit instruction par instruction.
- La table de 256 octets (.text 0x10e38) n'est pas recopiée. Elle est **générée par une règle** : le bit i d'une entrée est la parité de l'octet masqué par {0x55, 0x33, 0x0f, 0, 0xaa, 0xcc, 0xf0, 0xff}[i].
- La règle a été comparée aux 256 entrées du MCMAN du jeu, et le test `mcard` refait cette comparaison quand l'ISO est disponible.

**Formatage** (`ps2_mcard_format`) : la disposition écrite par le formatage de MCMAN sur une carte sans bloc défectueux.

| Élément | Contenu |
|---|---|
| Superbloc, cluster 0 | « Sony PS2 Memory Card Format 1.2.0.0 » ; pages de 512 octets, 2 pages par cluster, 16 pages par bloc, 0xff00 ; 8 192 clusters ; alloc_offset 49 ; alloc_end 8 127 ; racine 0 ; blocs de secours 1 023 et 1 022 ; ifc_list[0] = 16 ; aucun bloc défectueux (−1) ; type 2 ; drapeaux 0x52 ⚠ |
| FAT indirecte, cluster 16 | clusters 17 à 48 |
| FAT | entrée 0 = fin de chaîne (racine) ; entrées 1 à 8 126 libres (0x7fffffff) ; le reste effacé |
| Racine, cluster 49 | « . » (mode 0x8427, 2 entrées) et « .. » (0xa426), datés de l'heure de création |

**Validation** (`ps2_mcard_probe`) : les contrôles de MCMAN à l'insertion.
- Magie, et version 1.0 refusée.
- Entrées 0 « . » et 1 « .. » de la racine.
- Calcul de max_allocatable comme à 0x4374 : les (clusters / 1000) × 1000 + 1 premiers bons clusters à partir de alloc_offset ; seules les entrées 0 à 15 de la liste des blocs défectueux sont lues. Résultat : 8 001 pour une carte neuve.
- Le contrôle des blocs de secours (checkBackupBlocks) n'est pas reproduit ⚠.

**Espace libre** (export 38) : nombre d'entrées de la FAT dont le bit 31 est à 0, sous max_allocatable. Une carte neuve a 8 000 clusters libres. Une FAT qui pointe hors de la carte donne une erreur, que MCSERV rend comme −0xb.

**Stockage sur l'hôte**
- Un fichier `card<port>.ps2` par port, dans `$XDG_DATA_HOME/ps2-native/memcards`, sinon dans `~/.local/share/ps2-native/memcards` (Linux), ou dans `%APPDATA%\ps2-native\memcards` (Windows, non testé).
- Le runner accepte `PS2_RUNNER_MC_DIR` pour choisir un autre répertoire.
- Fichier absent : une carte vide formatée est créée et enregistrée.
- Fichier d'une autre taille : il est refusé et laissé intact.
- Écriture : dans un fichier `.tmp`, puis renommage (le remplacement n'est pas atomique sous Windows ⚠).
- Date : l'horloge UTC de l'hôte plus 9 h, l'heure du Japon (JST) d'une console japonaise ⚠.

**Fonction 1 de MCSERV** (`sceMcGetInfo`, gestionnaire 0xd0c)
- Requête : +4 port, +8 slot, +0xc format voulu, +0x10 espace libre voulu, +0x14 type voulu, +0x1c adresse EE d'un bloc de 0xc0 octets.
- Le bloc reçoit le type à +0, l'espace libre à +4 et le format à +0x90 ; il est envoyé à l'EE. Les autres champs, non définis dans le module, valent 0 ici ⚠.
- Le premier mot de la réponse est le résultat :

| Situation | Résultat | Autres effets |
|---|---|---|
| Pas de carte | −11 | type et état remis à 0 |
| Carte formatée, première fois | −1 (« changée ») | |
| Carte formatée, ensuite | 0 | |
| Carte non formatée | −2 une fois, puis 0 | espace libre 0, format 0 |
| Erreur de lecture de la FAT | −0xb | champs remis à 0 |

- Seul le slot 0 des ports 0 et 1 peut porter une carte. Les autres slots sont vides et n'affectent pas l'état du slot 0.
- Le matériel de la carte (protocole SIO2, authentification) n'est pas reproduit.

**Tests**
| Test | Contenu | Résultat |
|---|---|---|
| `mcard` (nouveau) | ECC (vecteurs calculés à la main depuis 0x3b74, table comparée au MCMAN de l'ISO) ; carte vierge ; formatage (superbloc, FAT indirecte, FAT, racine, ECC de réserve, pages effacées) ; corruptions (magie, versions 1.0, 1.1 et 2.0, « . » et « .. », racine hors carte, entrées de FAT utilisées, bloc défectueux 6 ou 10, entrées 16 à 31 ignorées, FAT hors carte) ; stockage (création avec répertoires parents, rechargement, écriture relue, fichiers de taille fausse laissés intacts, répertoire impossible, répertoire par défaut, JST) | 386/386 |
| `iop`, scénario L | `sceMcGetInfo` : pas de carte, carte formatée (−1 puis 0), chaque champ demandé seul, rien demandé, slot 1, port 1, port 2, carte retirée puis remise, carte non formatée, FAT illisible avec ou sans compte | 2 848/2 848 au total |

Mutations : 34 erreurs volontaires dans `ps2_mcard.c`, `ps2_mcard_store.c` et `ps2_iop_mc.c`.
- Au premier passage, 28 ont été détectées. Trois des survivantes montraient des manques réels, maintenant couverts : champs 0x2e à 0x170 du superbloc, décalage JST, cluster 8 192.
- Les autres sont équivalentes :
  - recalcul de l'état du bloc à chaque cluster (même bloc, même résultat) ;
  - test « r < −2 » au lieu de « r < −1 » (pour −2, les deux chemins donnent 0) ;
  - espace libre compté pour une carte non formatée (max_allocatable vaut alors 0) ;
  - deux bornes de `cluster_data` qui se couvrent l'une l'autre.

**Le jeu** : la carte du port 0 est créée vide et formatée.
- SLPS-25174 appelle `sceMcGetInfo` 82 fois : type 2, formatée, 8 000 clusters libres.
- Après **176 VBLANK** (94 avant), il appelle `sceMcGetDir` (fonction 0x0d, gestionnaire 0xabc), **sans attendre la réponse** (rmode 0).
- Ce gestionnaire lit les entrées de répertoire (0x40 octets chacune) par MCMAN et les envoie à l'EE. Il n'est pas encore écrit (ISSUE-064).
- Les images restent noires.

## Lecture des répertoires, `sceMcGetDir` (jalon 5.24, DEC-036)
**Fonction 0x0d de MCSERV** (gestionnaire 0xabc)
- Requête : +0 port, +4 slot, +8 drapeaux, +0xc nombre maximal d'entrées, +0x10 adresse EE de la table, +0x14 nom (« /RÉP/motif »).
- maxent < 0 : un seul appel à MCMAN, qui compte les entrées sans rien envoyer.
- Sinon, un appel à MCMAN par entrée. Chaque entrée de 0x40 octets est envoyée à l'EE. Les appels suivants passent les drapeaux à 1 (« continuer »).
- Le résultat est le nombre d'entrées envoyées, ou l'erreur du dernier appel.
- Le jeu l'appelle sans attendre la réponse (rmode 0).

**MCMAN, export 12** (0x14f0)
- Contrôle de la carte (export 5, 0x760, par 0x351c) : 0 si formatée, −2 si non formatée ; sans carte −11.
- Nom vide : −4.
- Carte PS2 : 0x8060.
- Le contrôle repère aussi une carte changée : une autre image attachée au port est sondée de nouveau.

**0x8060** (liste d'un répertoire)
- Drapeaux à 0 (nouvelle recherche) :
  - le nom est coupé au dernier « / » : le répertoire va dans un tampon de 0x3ff octets ; le motif est ce qui suit, relu à chaque appel à son décalage dans le tampon du serveur ;
  - le chemin est résolu (0x630c, recherche 0x66b0) ;
  - l'entrée « . » du répertoire doit renvoyer à sa place dans le parent, sinon −6 ;
  - une cible qui n'est pas un répertoire donne −4 et annule la liste en cours. Les autres échecs gardent la liste précédente (variable 0xf50).
- La racine est listée à partir de l'entrée 2 : « . » et « .. » sont omis.
- Les entrées sans le bit « existe » (0x8000) sont omises.
- Les entrées cachées (0x2000) sont omises, car l'indicateur 0x10e00 vaut 0 et n'est jamais écrit. En particulier, le « .. » des sous-répertoires (0xa426) n'est **pas** listé.
- « . » reçoit les attributs de l'entrée du répertoire dans son parent ; « .. » non caché recevrait ceux du parent.
- Entrée de 0x40 octets : création +0, modification +8, taille +0x10 (fichiers seulement), mode +0x14, deuxième demi-mot +0x16, attr +0x18, nom +0x20 (32 octets).

**Chemins** (0x630c, 0x66b0)
- « / » part de l'entrée (0,0) ; un chemin relatif part du répertoire courant (la racine tant que `sceMcChdir`, fonction 0x0c, ne l'a pas changé ; DEC-061).
- Chaque répertoire traversé doit avoir les droits 0x5 (lecture + exécution), sinon −5.
- Les noms sont comparés exactement : strncmp sur max(longueur du composant, longueur du nom).
- Un composant « .. » mène au répertoire parent (le « . » du parent ; la racine est son propre parent), depuis DEC-061.
- Une chaîne de FAT qui sort de la carte donne la faute `iop` « memory card image unreadable ». Le code d'erreur de MCMAN n'est pas connu ⚠.

**Motifs** (0x520) : « ? » prend un caractère (la fin du nom suffit) ; « * » essaie chaque occurrence du caractère suivant ; un « ? » après « * » ne prend rien. Ces règles sont reproduites telles quelles.

**Tests**
| Test | Contenu | Résultat |
|---|---|---|
| `mcard` | motifs (17 cas) ; carte vide (demande du jeu → −4, racine vide) ; carte de test `tests/kernel/mcard_fixture.h` (racine sur 3 clusters chaînés, sous-répertoire, fichiers, entrée cachée, entrée effacée) : entrée du jeu, racine, comptage, chemin relatif, continuation, « . » et « .. », motifs, liste gardée après un échec, fichier pris pour un répertoire, préfixe de nom, droits, lien « . » faux, « . » de la racine caché, chaînes cassées | 494/494 |
| `iop`, scénario L | `sceMcGetDir` : sans carte, carte jamais sondée (−1 ⚠), continuation sans recherche, entrée envoyée à l'EE (octets), nombre d'entrées limité, 0 entrée, comptage, continuation par l'EE, drapeaux de 32 bits, −4, nom vide, slot 1, carte non formatée, chaîne cassée (faute) | 3 380/3 380 au total |

Mutations : 39 erreurs volontaires.
- Au premier passage, 27 ont été détectées. Huit des survivantes montraient des manques, maintenant couverts : bit 31 au milieu d'une chaîne, débordement d'un numéro de cluster, « . » caché, entrée effacée, préfixe, fichier pris pour un répertoire, entrée de cluster 0, continuation initiale.
- Les 4 autres sont équivalentes :
  - fin de chaîne arrêtée aussi par la borne de cluster ;
  - composant intermédiaire manquant (toujours −4) ;
  - « / » contre « » tant que le répertoire courant est la racine ;
  - double masque des drapeaux, présent aussi dans MCMAN.

**Le jeu**
- Il demande `/BISLPS-25174DBZ/BISLPS-25174DBZ`, maxent 1 : pas de sauvegarde, −4.
- Il affiche ensuite ses logos : **BANDAI** (VBLANK 250), puis **Dimps** (VBLANK 800). Ce sont les premières images réelles du jeu ; la moitié basse de l'écran reste unie (entrelacement ignoré, ISSUE-023).
- Il baisse le volume général de 0x3fff à 1 (AMSOUND 0x1d, 309 appels), puis s'arrête après **1 141 VBLANK** sur AMSOUND 0x21, `amSoundOff` (ISSUE-067).

## Écriture des fichiers, sauvegardes (DEC-061)
**Requêtes de MCSERV** (tampon du serveur ; nom à +0x14)
| Fonction | Gestionnaire | Requête | MCMAN |
|---|---|---|---|
| 2 `sceMcOpen` | 0x6a8 | port +0, slot +4, drapeaux +8 | export 6 |
| 3 `sceMcClose` | 0x6d8 | descripteur +0 | export 7 |
| 4 `sceMcSeek` | 0x6fc | descripteur +0, décalage +0x10, origine +0x14 (0 début, 1 courant, 2 fin) | export 10 |
| 5 `sceMcRead` | 0x72c | descripteur +0, taille +0xc, tampon EE +0x18, bloc `rdata` EE +0x1c | export 8 |
| 6 `sceMcWrite` | 0x9b0 | descripteur +0, taille +0xc, taille du début +0x14, tampon EE +0x18, début à +0x20 | export 9 |
| 0x0a `sceMcFlush` | 0xec0 | descripteur +0 | export 14 |
| 0x0c `sceMcChdir` | 0xc14 | port, slot, tampon EE +0x10 (0x400 octets envoyés quel que soit le résultat) | export 15 |
| 0x0e `sceMcSetFileInfo` | 0xee4 | port, slot, drapeaux +8, table EE de 0x40 octets +0x10 | export 16 |
| 0x0f `sceMcDelete` | 0xe90 | port, slot, drapeaux +8 | export 13 |
| 0x12 `sceMcGetEntSpace` | 0xe64 | port, slot | export 23 |

**Lecture** (0x72c) : le début du tampon jusqu'à la ligne de 64 octets suivante (toute la taille si elle fait 64 octets ou moins) et la fin qui ne remplit pas une ligne sont lus dans un bloc `rdata` {taille du début, taille de la fin, adresse du début, adresse de la fin, début[64], fin[64]} ; les lignes entières vont directement dans le tampon EE par morceaux de 0x2000 octets. Une lecture courte arrête la suite ; la ligne partielle d'un morceau court passe dans la fin. Le bloc de 0xc0 octets part toujours vers l'EE ; ses 0x30 derniers octets sont de la pile de MCSERV (0 ici ⚠). Résultat : total lu, ou l'erreur.

**Écriture** (0x9b0) : d'abord le début, depuis le paquet RPC ; une écriture courte rend son résultat. Puis le reste, lu dans la mémoire EE par morceaux de 0x2000 octets. Résultat : total écrit, ou l'erreur.

**MCMAN, carte PS2** (ouverture 0x6b50, lecture 0x5c88, écriture 0x5e40, mise à jour de l'entrée 0x60b0, infos 0x590c)
- Drapeaux : lecture 1, écriture 2, création de répertoire 0x40, création de fichier 0x200 (ajoute l'écriture).
- Ouverture : nom vide ou avec contrôle, « ? », « * » → −4 ; trois descripteurs au plus (−7). Répertoire créé à la racine seulement (−5 ailleurs) ; entrée existante : −4. Fichier existant ouvert avec création : l'ancien est supprimé (chaîne libérée), son entrée est reprise. Deux descripteurs en écriture sur le même fichier : −5. Un répertoire ouvert donne un descripteur de liste (ni lecture ni écriture).
- Nouvelle entrée : première entrée qui n'existe plus, sinon une de plus ; un cluster est ajouté au répertoire quand le dernier est plein (2 entrées par cluster). Fichier : mode 0x8417, cluster −1, taille 0. Répertoire : mode 0x8427, longueur 2, un cluster avec « . » (renvoie à l'entrée dans le parent) et « .. » (copie du « . » du parent).
- Écriture : la première écriture après une ouverture ou un flush retire le bit « fermé » (0x80) de l'entrée ; la fermeture et le flush le remettent. Les clusters sont pris dans la FAT au fil de l'écriture (marqués fin de chaîne, puis chaînés). Taille, premier cluster et date de modification sont écrits dans l'entrée, la date aussi dans celle du répertoire. Carte pleine : −3.
- Suppression : l'entrée perd le bit « existe » et sa chaîne est libérée (bit 31 retiré) ; répertoire non vide : −6 ; fichier ouvert : −5.
- Répertoire courant : `sceMcChdir` le change et rend le chemin (« / » ou « /RÉP ») ; les chemins relatifs partent de lui, « .. » remonte.
- Choix de ce projet ⚠ : écriture immédiate dans l'image (pas de cache, blocs de secours effacés), cluster libre le plus bas (ISSUE-090).

**Stockage** : après chaque requête, une carte modifiée sans fichier ouvert en écriture est confiée à l'hôte ; le runner réécrit `card0.ps2` (fichier temporaire puis renommage). `play_game.py` utilise `save/card0.ps2`.

**Tests** : `mcard` 639 vérifications, `iop` scénario L (fichiers par RPC). Le jeu : création de `/BISLPS-25174DBZ` (`icon.sys`, `icon0.ico`, données de 864 octets) puis chargement au démarrage suivant.

