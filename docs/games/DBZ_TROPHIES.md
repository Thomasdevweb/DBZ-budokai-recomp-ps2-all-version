# Trophées des trois Budokai (DEC-194)

Le jeu (`games/dbz_budokai/dbz_trophies.c`) regarde sa propre mémoire deux fois par seconde et
écrit `save/<version>/trophies.txt` (une ligne par trophée : identifiant et date). Le lanceur
Opendbzdc lit ces fichiers, réunit les versions d'un même jeu et en déduit le platine.
Une version dont le code ne correspond pas (empreinte de trois fonctions) n'est pas suivie.

Versions suivies : Budokai 1 Europe, États-Unis, Japon ; Budokai 2 Europe, Japon ; Budokai 3
Europe, Collector, Japon. Une sauvegarde déjà avancée donne au chargement les trophées dont la
condition se lit dans la sauvegarde.

## Origine

- Budokai 1 et 3 : d'après la liste de trophées de *Dragon Ball Z Budokai HD Collection*, séparée
  en deux jeux. Textes écrits pour ce projet. Platine de Budokai 1 créé ; celui de Budokai 3
  reprend le platine général de la collection (« Le guerrier ultime »).
- Budokai 2 : liste créée pour ce projet (ce jeu n'est pas dans la collection).
- **Images :** dessinées par le lanceur (`launcher-qt/ui/TrophyPage.cpp`). Les images originales de
  la collection ne sont pas dans le dépôt. Une image nommée `<identifiant>.png` (ou jpg, webp)
  placée dans `<données>/Library/trophies/` remplace le dessin.

## Budokai 1

| Identifiant | Nom | Grade | Condition |
|---|---|---|---|
| `b1_ep_raditz` | Makkankosappo ! | Bronze | Terminer l'épisode « Attaque alien mystère » de l'histoire. |
| `b1_ep_training` | Concentre ton Ki | Bronze | Terminer l'épisode « Un ennemi mortel » de l'histoire. |
| `b1_ep_saibamen` | Chasseur de Saibaimen | Bronze | Terminer l'épisode « Attaque Saiyan » de l'histoire. |
| `b1_saga_saiyan` | Saga des Saiyans | Argent | Terminer le dernier épisode de la saga des Saiyans. |
| `b1_ep_namek` | Entraînement intensif | Bronze | Terminer le premier épisode de la saga de Namek. |
| `b1_ep_recovery` | Récupération | Bronze | Terminer le troisième épisode de la saga de Namek. |
| `b1_ep_super_saiyan` | Le Super Saiyan | Bronze | Terminer le septième épisode de la saga de Namek. |
| `b1_saga_namek` | Saga de Namek | Argent | Terminer le dernier épisode de la saga de Namek. |
| `b1_ep_illness` | Combats la maladie | Bronze | Terminer le premier épisode de la saga des cyborgs. |
| `b1_ep_fusion` | Fusion avec le Tout-Puissant | Bronze | Terminer le troisième épisode de la saga des cyborgs. |
| `b1_ep_super_saiyan2` | Au-delà du Super Saiyan | Bronze | Terminer le neuvième épisode de la saga des cyborgs. |
| `b1_saga_cyborg` | Saga des cyborgs | Argent | Terminer le dernier épisode de la saga des cyborgs. |
| `b1_cup_novice` | Champion novice | Bronze | Gagner le tournoi mondial en difficulté novice. |
| `b1_cup_adept` | Champion adepte | Argent | Gagner le tournoi mondial en difficulté adepte. |
| `b1_cup_master` | Champion maître | Or | Gagner le tournoi mondial en difficulté maître. |
| `b1_team_earth` | Défenseurs de la Terre | Argent | Débloquer Great Saiyaman, Trunks, Yamcha et Mr. Satan. |
| `b1_team_frieza` | L'armée de Freezer | Bronze | Débloquer Zabon et Dodoria. |
| `b1_team_cyborg` | Les cyborgs | Argent | Débloquer C-16, C-18 et C-19. |
| `b1_legend_satan` | La légende de Satan | Or | Débloquer le mode « La légende de Mr. Satan ». |
| `b1_platinum` | Maître du Budokai | Platine | Obtenir tous les autres trophées de Budokai. |

## Budokai 2

| Identifiant | Nom | Grade | Condition |
|---|---|---|---|
| `b2_story_first` | Le voyage commence | Bronze | Terminer le premier chapitre de l'histoire. |
| `b2_story_half` | À mi-chemin | Bronze | Terminer quatre chapitres de l'histoire. |
| `b2_story_last` | Aux portes de la fin | Argent | Atteindre le dernier chapitre de l'histoire. |
| `b2_story_end` | La paix est revenue | Or | Terminer l'histoire. |
| `b2_cup_novice` | Ceinture du novice | Bronze | Gagner le tournoi mondial en difficulté novice. |
| `b2_cup_adept` | Ceinture de l'adepte | Argent | Gagner le tournoi mondial en difficulté adepte. |
| `b2_cup_master` | Ceinture du maître | Or | Gagner le tournoi mondial en difficulté maître. |
| `b2_cup_ten` | Dix fois champion | Argent | Gagner dix tournois mondiaux, toutes difficultés réunies. |
| `b2_team_earth` | Les amis de la Terre | Bronze | Débloquer Yamcha, Mr. Satan, Great Saiyaman et Videl. |
| `b2_gohan` | Le fils de Goku | Bronze | Débloquer Gohan adolescent. |
| `b2_team_saiyan` | Sang de Saiyan | Bronze | Débloquer Vegeta et Trunks. |
| `b2_team_frieza` | Les envahisseurs | Argent | Débloquer Nappa, Ginyu, Recoome et Freezer. |
| `b2_team_cyborg` | Le laboratoire du Dr Gero | Argent | Débloquer C-16, C-17, C-18, C-20 et Cell. |
| `b2_team_buu` | Magie et chewing-gum | Argent | Débloquer Buu, Super Buu, Buu petit, Dabra et Kaïo Shin. |
| `b2_all_fighters` | Tous réunis | Or | Débloquer tous les combattants. |
| `b2_new_mode` | Une porte de plus | Argent | Débloquer le mode supplémentaire du menu principal. |
| `b2_platinum` | Maître de Budokai 2 | Platine | Obtenir tous les autres trophées de Budokai 2. |

## Budokai 3

| Identifiant | Nom | Grade | Condition |
|---|---|---|---|
| `b3_dw_goku` | Monde de Goku | Argent | Terminer le Monde du Dragon avec Goku. |
| `b3_dw_gohan_kid` | Monde de Gohan petit | Bronze | Terminer le Monde du Dragon avec Gohan petit. |
| `b3_dw_gohan_teen` | Monde de Gohan adolescent | Bronze | Terminer le Monde du Dragon avec Gohan adolescent. |
| `b3_dw_gohan` | Monde de Gohan | Bronze | Terminer le Monde du Dragon avec Gohan adulte. |
| `b3_dw_vegeta` | Monde de Vegeta | Argent | Terminer le Monde du Dragon avec Vegeta. |
| `b3_dw_krillin` | Monde de Krilin | Bronze | Terminer le Monde du Dragon avec Krilin. |
| `b3_dw_piccolo` | Monde de Piccolo | Bronze | Terminer le Monde du Dragon avec Piccolo. |
| `b3_dw_tien` | Monde de Ten Shin Han | Bronze | Terminer le Monde du Dragon avec Ten Shin Han. |
| `b3_dw_yamcha` | Monde de Yamcha | Bronze | Terminer le Monde du Dragon avec Yamcha. |
| `b3_dw_uub` | Monde de Uub | Bronze | Terminer le Monde du Dragon avec Uub. |
| `b3_dw_broly` | Monde de Broly | Argent | Terminer le Monde du Dragon avec Broly. |
| `b3_cup_novice` | Vainqueur novice | Bronze | Gagner le tournoi mondial en difficulté novice. |
| `b3_cup_adept` | Vainqueur adepte | Argent | Gagner le tournoi mondial en difficulté adepte. |
| `b3_cup_master` | Vainqueur maître | Argent | Gagner le tournoi mondial en difficulté maître. |
| `b3_cup_cell` | Vainqueur du Cell Game | Or | Gagner le Cell Game. |
| `b3_family_goku` | La famille de Goku | Argent | Débloquer Goku petit, Gohan adolescent, Gohan, Great Saiyaman et Goten. |
| `b3_family_vegeta` | La famille de Vegeta | Bronze | Débloquer Vegeta, Trunks et Trunks petit. |
| `b3_team_earth` | Les Terriens | Bronze | Débloquer Mr. Satan, Videl et Uub. |
| `b3_team_frieza` | La menace de Freezer | Argent | Débloquer Ginyu, Recoome, Freezer et Saibaiman. |
| `b3_team_cyborg` | Les créations du Dr Gero | Argent | Débloquer C-16, C-17, C-18, Dr Gero, Cell et Cell Jr. |
| `b3_team_buu` | La menace de Buu | Argent | Débloquer Buu, Super Buu, Buu petit, Dabra et Kaïo Shin. |
| `b3_fierce` | Les redoutables | Argent | Débloquer Cooler, Bardock, Broly et Li Shenron. |
| `b3_arena` | L'arène du Dragon | Or | Débloquer le mode Dragon Arena. |
| `b3_platinum` | Le guerrier ultime | Platine | Obtenir tous les autres trophées de Budokai 3. |

## Ce qui est lu

Adresses par version : table `follow[]` de `dbz_trophies.c`.

- **Budokai 1 :** bits des épisodes ouverts (un épisode ouvert prouve que le précédent est fini),
  commande de script de fin d'épisode, un octet par case du choix des personnages, tâche qui remet
  le prix du tournoi, mode « La légende de Mr. Satan ».
- **Budokai 2 :** masque des personnages, tournois gagnés par niveau, chapitre en cours, fin de
  l'histoire (commande de script en Europe, compteur au Japon), objet qui ouvre le mode
  supplémentaire. Ce mode serait le « vaisseau de Babidi » ⚠ non vérifié : le texte du trophée
  reste donc général.
- **Budokai 3 :** deux bits par personnage pour le Monde du Dragon, tournois gagnés par niveau
  (le quatrième est le Cell Game), masque des personnages, mode Dragon Arena.

## Vérifié, pas vérifié

- **Vérifié (2027-01-01) :** mémoire fabriquée, huit versions (`dbz-trophies-tests`) ; vrais programmes
  Budokai 1 Japon, 2 Europe et 3 Europe, 1200 images : aucun trophée dans une partie neuve, le bon
  trophée quand la valeur est écrite dans la mémoire du jeu.
- **Pas vérifié ⚠ :** un trophée gagné en jouant (épisode, tournoi ou histoire finis à la manette).
- **Dans la partie (DEC-199) :** un panneau et un petit son annoncent le trophée.
