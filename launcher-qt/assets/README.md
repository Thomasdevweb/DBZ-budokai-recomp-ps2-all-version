# Images du lanceur (jaquettes, logos, bannières)

Dossier lu en lecture seule par le lanceur, après `<données>/Library/covers/`.
Noms reconnus (png, jpg, jpeg, webp) :

| Rôle | Nom | Exemple |
|---|---|---|
| Jaquette d'une région | `<jeu>_<région>` | `budokai1_jp.jpg` pour SLPS-25174 |
| Jaquette d'une version | `<serial>` | `SLPS-25174.png` |
| Jaquette par défaut d'un jeu | `<jeu>` | `budokai1.jpg` |
| Bannière | `banner_<jeu>` | `banner_budokai1.jpg` |
| Logo d'une région | `logo_<jeu>_<région>` | `logo_budokai1_jp.png` |
| Logo d'un jeu (colonne JEUX, jaquette neutre) | `logo_<jeu>` | `logo_budokai2.png` |
| Image d'un trophée | `trophies/<identifiant>` (joueur : `<données>/Library/trophies/<identifiant>`) | `trophies/b1_saga_namek.png` |
| Icône de la fenêtre | `launcher_icon` | `launcher_icon.png` |
| Icône de la fenêtre après la combinaison secrète | `easter_egg` | `easter_egg.jpg` |

Régions : `jp`, `us`, `eu`, `kr`, `cn`, `asia`. Jeux : `budokai1`, `budokai2`, `budokai3`, `infinite_world`.

## Provenance

Les 7 images reprises (`banner_budokai1.jpg`, `budokai1_eu.jpg`, `budokai1_jp.jpg`,
`budokai2_eu.jpg`, `budokai3_jp.jpg`, `infinite_world_jp.jpg`, `easter_egg.jpg`) viennent
du dépôt de référence `github.com/Thomasdevweb/DBZ_Launcher_recompiled` (commit `54a86c2`,
dossier `assets/`), copiées sans modification et versionnées à la demande de l'utilisateur
(2026-12-03, DEC-093). Ce dépôt ne déclare pas de licence et les images représentent la
licence Dragon Ball : leur redistribution relève de l'utilisateur.

Les 8 `logo_*.png` ont été fournis par l'utilisateur (2027-01-01) : bords vides retirés, réduits à
840×420 au plus, enregistrés en PNG. Aucun logo japonais de Budokai 2 n'a été fourni : le logo
commun `logo_budokai2.png` est utilisé.

`launcher_icon.png` est le logo OpenDBZDC fourni par l'utilisateur (2026-12-31,
`docs/images/opendbzdc_logo.jpg`), fond noir rendu transparent (DEC-197). L'ancienne icône du dépôt de référence (`launcher_icon.jpg`)
s'appelle maintenant `easter_egg.jpg`.

`launcher-qt/ui/style/` (DEC-204) : `fonts/Kanit-*.ttf` viennent de Google Fonts (licence OFL,
`Kanit-OFL.txt`), réduites aux lettres utiles ; `fonts/Saiyan-Sans.ttf`, `img/sky.jpg` et
`img/logo.png` viennent du site OpenDBZ de l'utilisateur. La licence de Saiyan Sans n'est pas connue.

Une image placée par le joueur dans `<données>/Library/covers/` sous le même nom est prioritaire.
