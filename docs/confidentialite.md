# Politique de confidentialité

*English version below.*

Soundwave n'a ni publicité, ni outil de mesure d'audience, ni rapport de plantage envoyé à un tiers. Sans compte, il ne collecte aucune donnée personnelle. Le classement en ligne, facultatif, demande un compte : ce qu'il garde est décrit plus bas.

## Ce qui reste sur l'appareil

Le jeu enregistre dans son dossier privé vos réglages, vos meilleurs scores, la trajectoire de vos meilleurs temps pour le fantôme, votre pseudo et les morceaux que vous avez ajoutés. Ces fichiers ne quittent pas l'appareil, sauf par la sauvegarde d'Android si vous l'avez activée. Désinstaller le jeu les supprime.

## Multijoueur en Wi-Fi local

Une partie à plusieurs passe par le réseau Wi-Fi local, directement entre les appareils des joueurs, sans serveur. Les appareils de la partie s'échangent le pseudo de chaque joueur, les données de la course et le morceau choisi par l'hôte. Rien ne sort du réseau local.

C'est la raison des deux autorisations demandées : l'accès au réseau, et la réception des annonces de partie diffusées sur le Wi-Fi.

## Recherche de mise à jour, versions Windows et Linux

Au démarrage, les versions Windows et Linux demandent à GitHub le numéro de la dernière version publiée, par une requête à `api.github.com`. Elles n'envoient rien d'autre que cette demande : ni pseudo, ni réglage, ni identifiant. Comme pour toute connexion, GitHub voit l'adresse IP de l'ordinateur, selon sa propre [politique de confidentialité](https://docs.github.com/fr/site-policy/privacy-policies/github-general-privacy-statement). Le réglage MISES À JOUR de l'écran Options coupe cette recherche. La version Android ne la fait pas.

## Vos fichiers de musique

Un morceau que vous ajoutez est lu et analysé sur l'appareil. Le jeu ne l'envoie nulle part, sauf aux autres joueurs d'une partie en Wi-Fi local quand vous êtes l'hôte et que vous le choisissez.

## Classement en ligne

Le classement en ligne est facultatif. Son serveur, `soundwave.dev.lookingfora.name`, est hébergé chez Scaleway, dans l'Union européenne, et administré par l'éditeur du jeu.

**Consulter sans compte.** Afficher un classement envoie au serveur le morceau, la difficulté, le vaisseau et la zone demandés. Rien d'autre.

**Connexion.** Elle passe par Google. Le jeu ne demande que l'identité du compte (portée `openid`) : ni adresse e-mail, ni nom, ni photo. Le serveur ne garde qu'un identifiant de compte opaque, fourni par Google. Google traite la connexion selon sa propre [politique de confidentialité](https://policies.google.com/privacy).

**Ce que le serveur garde, tant que le compte existe :**

- l'identifiant de compte, le pseudo choisi et, si vous l'avez indiqué, le pays et son continent ;
- un code de suppression, montré dans le jeu ;
- l'empreinte des jetons de session, valables 180 jours ;
- pour chaque meilleure course publiée : le journal de la course (les commandes, image par image), le score, le temps, la place, le vaisseau, la difficulté, la date, la plateforme et la version du jeu ;
- pour un morceau à vous : sa partition (les données d'analyse : temps, intensité, sections), son empreinte acoustique et le titre lu dans ses étiquettes. Jamais le son, jamais le nom du fichier. L'empreinte, qui dit quel morceau vous écoutez, ne part que si vous êtes connecté et publiez vos courses.

**Ce qui est public.** Le pseudo, le pays et les résultats des courses publiées apparaissent dans les classements, visibles sans compte.

**Adresse IP.** Le serveur s'en sert en mémoire pour limiter les abus, sans l'enregistrer. Les journaux techniques du serveur web la gardent 52 jours.

**Envoi des courses.** Connecté, chaque course classée est publiée, sauf si le réglage PUBLIER de l'écran COMPTE est sur « Rien ».

**Suppression.** Le bouton SUPPRIMER de l'écran COMPTE efface aussitôt le compte, les sessions et toutes les courses publiées. Sans le jeu, la page [soundwave.dev.lookingfora.name/compte/suppression](https://soundwave.dev.lookingfora.name/compte/suppression) fait de même avec le pseudo et le code de suppression ; sans code, elle enregistre une demande, avec le contact que vous laissez, traitée à la main. Les morceaux publiés restent, détachés du compte : ils servent de référence aux autres joueurs.

Vous pouvez à tout moment modifier votre pseudo et votre pays dans le jeu, et demander une copie de vos données à l'adresse de contact.

## Contact

Pour toute question, ouvrir un ticket sur https://github.com/Bornholm/soundwave/issues

---

# Privacy policy

Soundwave has no ads, no analytics and no crash reporting sent to a third party. Without an account, it collects no personal data. The online leaderboard is optional and needs an account: what it keeps is described below.

## What stays on the device

The game saves your settings, your best scores, the path of your best times for the ghost, your nickname and the songs you added in its private folder. These files never leave the device, except through Android's own backup if you turned it on. Uninstalling the game deletes them.

## Local Wi-Fi multiplayer

A multiplayer game runs over the local Wi-Fi network, directly between the players' devices, with no server. The devices in the game exchange each player's nickname, the race data and the song picked by the host. Nothing leaves the local network.

This is why the game asks for two permissions: network access, and receiving the game announcements broadcast over Wi-Fi.

## Update check, Windows and Linux versions

At startup, the Windows and Linux versions ask GitHub for the number of the latest release, with one request to `api.github.com`. They send nothing but that request: no nickname, no setting, no identifier. As with any connection, GitHub sees the computer's IP address, under its own [privacy statement](https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement). The UPDATES setting in the Options screen turns this check off. The Android version does not make it.

## Your music files

A song you add is read and analysed on the device. The game sends it nowhere, except to the other players of a local Wi-Fi game when you are the host and you pick it.

## Online leaderboard

The online leaderboard is optional. Its server, `soundwave.dev.lookingfora.name`, is hosted by Scaleway, in the European Union, and run by the game's publisher.

**Browsing without an account.** Showing a leaderboard sends the server the song, difficulty, ship and area asked for. Nothing else.

**Signing in.** It goes through Google. The game only asks for the account's identity (`openid` scope): no email address, no name, no picture. The server keeps only an opaque account identifier provided by Google. Google handles the sign-in under its own [privacy policy](https://policies.google.com/privacy).

**What the server keeps, as long as the account exists:**

- the account identifier, the chosen nickname and, if you gave it, the country and its continent;
- a deletion code, shown in the game;
- the hash of the session tokens, valid for 180 days;
- for each published best race: the race log (the controls, frame by frame), score, time, place, ship, difficulty, date, platform and game version;
- for a song of your own: its chart (the analysis data: beats, intensity, sections), its acoustic fingerprint and the title read from its tags. Never the audio, never the file name. The fingerprint, which tells which song you listen to, is only sent when you are signed in and publish your races.

**What is public.** The nickname, country and results of published races appear in the leaderboards, visible without an account.

**IP address.** The server uses it in memory to limit abuse, without storing it. The web server's technical logs keep it for 52 days.

**Sending races.** Signed in, every ranked race is published, unless the PUBLISH setting of the ACCOUNT screen is set to "Nothing".

**Deletion.** The DELETE button of the ACCOUNT screen immediately erases the account, its sessions and all published races. Without the game, the page [soundwave.dev.lookingfora.name/compte/suppression](https://soundwave.dev.lookingfora.name/compte/suppression) does the same with the nickname and the deletion code; without the code, it records a request, with the contact you leave, handled by hand. Published songs remain, detached from the account: they are the reference for other players.

You can change your nickname and country in the game at any time, and ask for a copy of your data at the contact address.

## Contact

For any question, open an issue at https://github.com/Bornholm/soundwave/issues
