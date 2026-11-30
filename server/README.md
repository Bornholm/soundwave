# Serveur du classement

Le classement en ligne de Soundwave : connexion par un fournisseur OpenID Connect (Google par défaut), pseudo et pays, et meilleures courses par morceau. Le jeu n'envoie jamais de score. Il envoie le journal de sa course, que le serveur rejoue avec le vérificateur du jeu (`tools/verify.cpp`) pour recalculer le score. La simulation est déterministe au bit près sur toutes les plateformes : voir `docs/developper.md`.

Go, SQLite en pur Go, sans dépendance à un service extérieur hors du fournisseur d'identité.

## Lancer en local

```sh
cmake --build ../build      # le jeu, pour build/verify
make run                    # crée .env à partir de .env.dist au premier lancement
make test
```

## Configuration

| Variable | Rôle |
|---|---|
| `SW_ADDRESS` | adresse d'écoute ; à défaut `PORT`, puis `:3000` |
| `SW_DATABASE` | fichier SQLite |
| `SW_VERIFIER` | vérificateur du jeu |
| `SW_PARTITIONS` | partitions des morceaux livrés (`assets/partitions`) |
| `SW_OIDC_ISSUER` | émetteur OpenID Connect ; `https://accounts.google.com` par défaut. Auth0, Keycloak ou un autre fournisseur conviennent : le serveur lit leur configuration publique |
| `SW_OIDC_NAME` | nom du fournisseur sur le bouton de connexion du jeu ; `Google` par défaut |
| `SW_OIDC_SCOPE` | portée demandée ; `openid` par défaut, ni e-mail ni profil |
| `SW_OIDC_CLIENT_IDS` | clients dont les jetons d'identité sont acceptés, séparés par des virgules. Avec Google, le premier est le client « Web » que demande la version Android |
| `SW_OIDC_DESKTOP_CLIENT_ID`, `SW_OIDC_DESKTOP_CLIENT_SECRET` | client des versions Windows et Linux. Le serveur échange leurs codes d'autorisation avec ce secret, qui ne quitte jamais le serveur ; le jeu reçoit l'identifiant par `GET /v1/auth/config` |
| `SW_TRUSTED_PROXIES` | proxys dont `X-Forwarded-For` est cru, en CIDR. À renseigner derrière un proxy, sans quoi toutes les requêtes partagent ses limites de débit ; `setup.sh` met celui de Dokku |
| `SW_VERIFY_CONCURRENCY` | courses rejouées en même temps, au plus (4) |
| `SW_ADMIN_TOKEN` | jeton des requêtes d'administration |
| `SW_LOG_LEVEL` | -4 debug, 0 info |

## API

Les requêtes du joueur portent `Authorization: Bearer <jeton de session>`. Les morceaux sont désignés par l'empreinte SHA-256, en hexadécimal, de leur partition empaquetée : c'est elle qui fait la piste.

| Requête | Rôle |
|---|---|
| `GET /v1/auth/config` | comment se connecter : `{name, desktop: {authorizationEndpoint, clientId, scope}, android: {serverClientId}}`, chaque partie absente si non configurée. Le jeu n'embarque ainsi que l'adresse du serveur |
| `POST /v1/auth/token` | `{"idToken": "..."}` : jeton d'identité (Android) contre une session de 180 jours, `{token, expires, player}` |
| `POST /v1/auth/code` | `{"code", "verifier", "redirectUri"}` : versions de bureau, code d'autorisation obtenu avec PKCE sur un port local (`http://127.0.0.1:<port>`), échangé par le serveur ; même réponse |
| `GET /v1/me` | le joueur : `{id, name, country, continent, deletionCode}` ; le code de suppression n'est montré qu'à lui |
| `PATCH /v1/me` | `{"name": "...", "country": "FR"}`, l'un ou l'autre ; pays vide pour l'effacer |
| `DELETE /v1/me` | efface le compte, ses sessions et ses courses |
| `GET /v1/songs` | les morceaux perso courus au moins une fois : `q` (recherche dans le titre), `sort` (`players` par défaut, `title`, `duration`, `recent`), `order` (`asc` ou `desc`), `limit` (20 au plus), `offset` (10 000 au plus). Réponse : `{songs: [{hash, title, duration, players, lastRun}], total}`. 120 demandes par minute et par adresse, avec la suivante |
| `POST /v1/songs/stats` | `{hashes}`, 200 au plus, morceaux livrés compris : `{stats: [{hash, players, lastRun}]}`, sans les morceaux jamais courus |
| `GET /v1/songs/{hash}` | un morceau connu : `{builtin, title, duration}` |
| `GET /v1/songs/{hash}/partition` | sa partition |
| `POST /v1/songs/match` | `{fingerprint, duration}` : partition de référence d'un morceau perso, reconnu par son empreinte acoustique, `{hash, title, duration}` ou 404. Joueurs connectés seulement |
| `PUT /v1/songs/{hash}/partition` | `{partition, fingerprint, title}` : enregistre un morceau perso, partition contrôlée par le vérificateur. 409 `reference_exists` avec la `reference` si l'empreinte désigne un morceau déjà connu |
| `POST /v1/runs` | le journal d'une course, en binaire ; en-têtes facultatifs `X-Soundwave-Platform` et `X-Soundwave-Version`. Réponse : `{result, best, position}` ; 409 `unknown_song` si la partition manque ; 422 `unranked` hors configuration standard (trois adversaires aux personnalités variées, départ arrêté), 422 `rejected` si le vérificateur refuse le journal |
| `GET /v1/boards/{hash}` | un classement : `rules` (par défaut les règles actuelles, `CurrentRules` dans `internal/api`), `difficulty` (2 par défaut), `ship` (-1 : tous), `country` ou `continent`, `limit`, `offset`. Réponse : `{entries, me, total}`, `me` étant la place du joueur connecté où qu'elle soit. 240 demandes par minute et par adresse |
| `DELETE /v1/admin/runs/{id}` | administration : retire une course |
| `PATCH /v1/admin/songs/{hash}` | administration : `{title}`, renomme un morceau perso |
| `DELETE /v1/admin/songs/{hash}` | administration : retire un morceau perso et ses courses |
| `POST /v1/admin/players/{id}/ban` | administration : suspend un joueur ; `?lift` pour lever |
| `DELETE /v1/admin/players/{id}` | administration : efface un compte |
| `GET /v1/admin/deletion-requests` | administration : demandes de suppression faites sans code |
| `DELETE /v1/admin/deletion-requests/{id}` | administration : clôt une demande |
| `GET /compte/suppression` | page web de suppression, exigée par Google Play : avec le pseudo et le code de suppression que montre le jeu, le compte est effacé aussitôt ; sans code, une demande est gardée et traitée à la main après vérification auprès du demandeur |

Les continents sont AF, AN, AS, EU, NA (Amérique centrale et Caraïbes comprises), OC et SA.

## Morceaux du joueur

L'analyse d'un même fichier ne donne pas exactement la même partition sur téléphone et sur ordinateur, et deux encodages d'un même morceau en donnent deux autres. Pour qu'un morceau n'ait qu'un classement, le jeu calcule son empreinte acoustique avec [Chromaprint](https://acoustid.org/chromaprint), sur ses deux premières minutes, et le serveur la compare à celles des morceaux qu'il connaît (`internal/match`) :

- s'il le reconnaît, le jeu télécharge sa partition de référence et court dessus ;
- sinon, la partition du premier joueur devient la référence, avec le titre de ses étiquettes.

Deux empreintes désignent le même morceau quand moins de 20 % de leurs bits diffèrent, au meilleur décalage. Mesuré sur les morceaux livrés : au plus 4,4 % entre deux versions d'un même morceau (MP3, AAC, Ogg, coupé de 1,5 s, baissé de 6 dB), au moins 39,7 % entre deux morceaux différents.

Le titre vient des seules étiquettes du fichier, jamais de son nom, qui peut contenir n'importe quoi de personnel ; vide s'il n'y en a pas. L'audio ne quitte jamais l'appareil. L'empreinte, qui dit ce qu'écoute le joueur, ne part que s'il est connecté et publie ses courses. `build/analyze morceau.mp3 --fingerprint empreinte.bin` la calcule comme le jeu.

Une reconnaissance compare au plus les 500 morceaux de durée la plus proche (`maxCandidates`), pour borner son coût. Au-delà de 500 morceaux à 7 secondes près, un morceau connu pourrait ne pas être comparé et recevoir une seconde référence ; il faudrait alors indexer les empreintes.

Le serveur n'a pas le son : il contrôle la partition, pas son lien avec l'empreinte. Un joueur malveillant pourrait associer la partition d'un morceau à l'empreinte d'un autre, qui recevrait alors une mauvaise référence. Le premier envoi fait foi ; une référence erronée se retire avec `DELETE /v1/admin/songs/{hash}`, et le prochain envoi honnête la remplace.

## Déployer sur Dokku

Le serveur se construit depuis la racine du dépôt, car le vérificateur se compile à partir des sources du jeu. Une fois sur l'hôte Dokku, en root :

```sh
APP=soundwave DOMAIN=soundwave.dev.lookingfora.name \
OIDC_CLIENT_IDS=web.apps.googleusercontent.com \
OIDC_DESKTOP_CLIENT_ID=desktop.apps.googleusercontent.com OIDC_DESKTOP_CLIENT_SECRET=... \
sh misc/dokku/setup.sh
```

Puis, depuis ce dossier :

```sh
make dokku-deploy DOKKU_HOST=dokku@<hôte> DOKKU_APP=soundwave
```

La base vit dans le volume `/data`. Une seule instance tourne, SQLite n'acceptant qu'un écrivain.
