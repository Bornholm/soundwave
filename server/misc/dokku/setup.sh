#!/bin/sh
# Prépare l'application Dokku du classement en ligne. À exécuter en root sur
# l'hôte Dokku (le répertoire de stockage doit appartenir à l'uid 10001).
#
#   APP=soundwave DOMAIN=soundwave.dev.lookingfora.name \
#   GOOGLE_CLIENT_IDS=web.apps.googleusercontent.com \
#   GOOGLE_DESKTOP_CLIENT_ID=desktop.apps.googleusercontent.com \
#   GOOGLE_DESKTOP_CLIENT_SECRET=... \
#   sh setup.sh
#
# Le secret du client de bureau ne va que dans la configuration du serveur :
# le jeu n'embarque que l'identifiant.
set -eu

APP=${APP:-soundwave}
DOMAIN=${DOMAIN:?définissez DOMAIN}
STORAGE=${STORAGE:-/var/lib/dokku/data/storage/$APP}

dokku apps:exists "$APP" 2>/dev/null || dokku apps:create "$APP"

# Construction à partir du Dockerfile du serveur, depuis la racine du dépôt.
dokku builder:set "$APP" selected dockerfile
dokku builder-dockerfile:set "$APP" dockerfile-path server/misc/docker/Dockerfile
dokku app-json:set "$APP" appjson-path server/app.json

# Base SQLite persistante, propriété de l'utilisateur de l'image (uid 10001).
dokku storage:ensure-directory --chown false "$APP"
mkdir -p "$STORAGE" && chown 10001:10001 "$STORAGE"
if ! dokku storage:list "$APP" | grep -q "$STORAGE:/data"; then
	dokku storage:mount "$APP" "$STORAGE:/data"
fi

# SQLite n'accepte qu'un écrivain : une seule instance, et l'ancienne s'arrête
# avant que la nouvelle ne démarre.
dokku ps:scale --skip-deploy "$APP" web=1
dokku checks:set "$APP" wait-to-retire 5
dokku config:set --no-restart "$APP" DOKKU_DOCKER_STOP_TIMEOUT=35

dokku domains:set "$APP" "$DOMAIN"
dokku ports:set "$APP" http:80:5000

# Jeton d'administration : généré une seule fois.
if [ -z "$(dokku config:get "$APP" SW_ADMIN_TOKEN || true)" ]; then
	dokku config:set --no-restart "$APP" SW_ADMIN_TOKEN="$(openssl rand -hex 32)"
fi
# Le proxy de Dokku joint le conteneur depuis le réseau des conteneurs : son
# en-tête X-Forwarded-For est cru, celui d'un autre non.
dokku config:set --no-restart "$APP" \
	SW_GOOGLE_CLIENT_IDS="${GOOGLE_CLIENT_IDS:?définissez GOOGLE_CLIENT_IDS}" \
	SW_TRUSTED_PROXIES="${TRUSTED_PROXIES:-172.16.0.0/12}"
if [ -n "${GOOGLE_DESKTOP_CLIENT_ID:-}" ]; then
	dokku config:set --no-restart "$APP" \
		SW_GOOGLE_DESKTOP_CLIENT_ID="$GOOGLE_DESKTOP_CLIENT_ID" \
		SW_GOOGLE_DESKTOP_CLIENT_SECRET="${GOOGLE_DESKTOP_CLIENT_SECRET:?définissez GOOGLE_DESKTOP_CLIENT_SECRET}"
fi

echo "Application $APP prête. Déployez depuis le dossier server du dépôt :"
echo "  make dokku-deploy DOKKU_HOST=dokku@<hôte> DOKKU_APP=$APP"
echo "Puis activez TLS, une fois le DNS de $DOMAIN en place :"
echo "  dokku letsencrypt:set $APP email <adresse> && dokku letsencrypt:enable $APP"
echo "Jeton d'administration : dokku config:get $APP SW_ADMIN_TOKEN"
