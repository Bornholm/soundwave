# Publier

## Intégration continue

`.github/workflows/build.yml` compile le jeu pour Linux et pour Windows, lance les tests des deux, puis compile l'APK de debug. Il tourne à chaque push sur `main`, sur les pull requests, sur les tags `v*` et à la demande. Les trois résultats sont à télécharger dans les artefacts de l'exécution : `soundwave-linux-x86_64`, `soundwave-windows-x86_64` et `soundwave-android`.

Pousser un tag `v*`, par exemple `v0.2.0`, crée en plus une release GitHub avec l'archive Linux, l'archive Windows, l'APK en variante release et leurs sommes SHA-256. Le numéro de version de l'APK vient du tag. Le menu principal affiche cette version en bas à droite. Hors d'un tag, il affiche la sortie de `git describe`, par exemple `v0.5.0-3-gabc1234`.

## Classement en ligne

Le jeu vise le serveur du classement décrit dans `server/README.md`. Sa seule configuration est l'adresse du serveur, `SOUNDWAVE_SERVER_URL`, lue dans l'environnement ou passée à CMake avec `-D` ; à défaut, le serveur de test `https://soundwave.dev.lookingfora.name`. La CI la lit dans les variables du dépôt (Settings, Secrets and variables, Actions, onglet Variables) : ce n'est pas un secret.

Tout le reste vient du serveur, par `GET /v1/auth/config` : le fournisseur d'identité (Google par défaut, ou un autre fournisseur OpenID Connect), sa page de connexion et l'identifiant de son client. Changer de fournisseur ou de client ne demande donc pas de republier le jeu. Le secret du client de bureau ne quitte pas le serveur, qui échange les codes d'autorisation.

## Clé de signature

Sans réglage, chaque exécution signe l'APK avec une clé de debug différente, et Android refuse alors d'installer un APK par-dessus le précédent. Pour une clé fixe, créer un keystore une fois :

```sh
keytool -genkeypair -keystore soundwave.keystore -storetype PKCS12 \
  -alias soundwave -keyalg RSA -keysize 4096 -validity 10000
```

Puis déclarer quatre secrets dans le dépôt GitHub :

| Secret | Contenu |
|---|---|
| `ANDROID_KEYSTORE_BASE64` | le keystore encodé, sortie de `base64 -w0 soundwave.keystore` |
| `ANDROID_KEYSTORE_PASSWORD` | mot de passe du keystore |
| `ANDROID_KEY_ALIAS` | alias de la clé, `soundwave` dans l'exemple |
| `ANDROID_KEY_PASSWORD` | mot de passe de la clé, facultatif s'il est le même que celui du keystore |

Garder une copie du keystore hors du dépôt : une clé perdue ne se régénère pas. La même signature marche en local avec les variables `SOUNDWAVE_KEYSTORE`, qui est le chemin du fichier, `SOUNDWAVE_KEYSTORE_PASSWORD`, `SOUNDWAVE_KEY_ALIAS` et `SOUNDWAVE_KEY_PASSWORD`.

## Play Store

Sur un tag `v*`, la CI produit aussi un bundle `soundwave.aab`, à télécharger dans l'artefact `soundwave-android-bundle` de l'exécution. C'est ce fichier que reçoit le Play Store, envoyé par la CI (voir plus bas) ou à la main dans la Play Console. En local :

```sh
cd android
gradle bundleRelease
```

Le bundle sort dans `app/build/outputs/bundle/release/app-release.aab`.

La Play Console refuse un bundle dont le numéro de version (`versionCode`) a déjà servi. La CI prend le numéro de l'exécution, qui ne fait que monter. En local, le fixer avec `SOUNDWAVE_VERSION_CODE`.

### Envoi automatique

Sur un tag `v*`, le job `play` envoie le bundle sur la piste de test fermé (`alpha` dans l'API) et le soumet à l'examen de Google, une fois les trois compilations et leurs tests réussis. La version porte le nom du tag. Passer ensuite en production se fait à la main, depuis la Play Console, en promouvant la version testée.

Le job a besoin d'un compte de service Google, à créer une fois :

1. Dans Google Cloud, activer l'API Google Play Android Developer : https://console.cloud.google.com/apis/library/androidpublisher.googleapis.com.
2. Dans IAM et administration, Comptes de service, créer un compte sans lui donner de rôle. Dans son onglet Clés, ajouter une clé au format JSON : le fichier se télécharge.
3. Dans la Play Console, Utilisateurs et autorisations, inviter l'adresse du compte de service et lui donner, pour Soundwave, le droit de publier sur les pistes de test.
4. Déclarer le contenu du fichier JSON dans le secret `PLAY_SERVICE_ACCOUNT_JSON` du dépôt, puis supprimer le fichier :

```sh
gh secret set PLAY_SERVICE_ACCOUNT_JSON < cle.json
```

Sans ce secret, le job s'arrête sans erreur et le bundle reste à envoyer à la main. L'application doit déjà exister dans la Play Console, avec un premier bundle envoyé à la main : l'API ne sait pas créer une fiche.

### Notes de version

Chaque tag a ses notes, à écrire avant de le poser, dans `fastlane/notes/<tag>/fr-FR.txt` et `fastlane/notes/<tag>/en-US.txt` : ce qui change pour le joueur, 500 caractères au plus par langue. La CI les publie à deux endroits, dans les nouveautés du Play Store et dans le texte de la release GitHub, le français puis l'anglais. Un tag sans notes, ou avec une note trop longue, fait échouer la CI avant la compilation. Pour vérifier en local :

```sh
tools/release-notes.sh v0.13.0 check
```

### Signature

Avec la signature d'application de Google Play, Google signe lui-même ce que les joueurs installent. Le keystore décrit plus haut devient la clé d'import : il prouve seulement que le bundle vient de nous. Conséquence : un APK pris dans une release GitHub et le jeu installé depuis le Play Store n'ont pas la même signature, et Android refuse de remplacer l'un par l'autre. Il faut désinstaller pour passer de l'un à l'autre.

### Fiche

Les textes et les images de la fiche sont dans `fastlane/metadata/android`, un dossier par langue :

| Fichier | Contenu |
|---|---|
| `title.txt` | nom, 30 caractères au plus |
| `short_description.txt` | accroche, 80 caractères au plus |
| `full_description.txt` | description, 4 000 caractères au plus |
| `images/icon.png` | icône de 512 × 512 |
| `images/featureGraphic.png` | bannière de 1 024 × 500 |
| `images/phoneScreenshots/` | captures de 1 920 × 1 080 |

Les captures viennent du jeu lancé sans fenêtre, par exemple :

```sh
./build/soundwave --headless --lang en --race --autopilot --track 1 --time 52 \
  --frames 4 --size 1920x1080 --no-audio --out 1.png
```

La politique de confidentialité que demande la Play Console est publiée sur https://lookingfora.name/soundwave/confidentialite/. Cette adresse est liée depuis la fiche, elle ne doit pas changer. Le texte de référence est [confidentialite.md](confidentialite.md) : après une modification, reporter le changement sur la page du blog.
