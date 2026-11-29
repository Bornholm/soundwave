#!/bin/sh
# Prépare l'application Dokku du classement en ligne. À exécuter en root sur
# l'hôte Dokku (le répertoire de stockage doit appartenir à l'uid 10001).
#
#   APP=soundwave DOMAIN=soundwave.dev.lookingfora.name \
#   OIDC_CLIENT_IDS=web.apps.googleusercontent.com \
#   OIDC_DESKTOP_CLIENT_ID=desktop.apps.googleusercontent.com \
#   OIDC_DESKTOP_CLIENT_SECRET=... \
#   sh setup.sh
#
# Google par défaut ; un autre fournisseur OpenID Connect avec OIDC_ISSUER et
# OIDC_NAME. Le secret du client de bureau ne va que dans la configuration du
# serveur : le jeu ne reçoit que les identifiants, par GET /v1/auth/config.
set -eu

APP=${APP:-soundwave}
DOMAIN=${DOMAIN:?définissez DOMAIN}
STORAGE=${STORAGE:-/var/lib/dokku/data/storage/$APP}
if [ -z "${OIDC_CLIENT_IDS:-}${OIDC_DESKTOP_CLIENT_ID:-}" ]; then
	echo "Sans OIDC_CLIENT_IDS ni OIDC_DESKTOP_CLIENT_ID, les classements restent consultables mais la connexion est fermée." >&2
	echo "Pour l'ouvrir plus tard : dokku config:set $APP SW_OIDC_CLIENT_IDS=... SW_OIDC_DESKTOP_CLIENT_ID=... SW_OIDC_DESKTOP_CLIENT_SECRET=..." >&2
fi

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
	# Sans écho : dokku config:set afficherait le jeton.
	dokku config:set --no-restart "$APP" SW_ADMIN_TOKEN="$(openssl rand -hex 32)" > /dev/null
fi
# Le proxy de Dokku joint le conteneur depuis le réseau des conteneurs : son
# en-tête X-Forwarded-For est cru, celui d'un autre non.
dokku config:set --no-restart "$APP" \
	SW_OIDC_ISSUER="${OIDC_ISSUER:-https://accounts.google.com}" \
	SW_OIDC_NAME="${OIDC_NAME:-Google}" \
	SW_OIDC_CLIENT_IDS="${OIDC_CLIENT_IDS:-}" \
	SW_TRUSTED_PROXIES="${TRUSTED_PROXIES:-172.16.0.0/12}"
if [ -n "${OIDC_DESKTOP_CLIENT_ID:-}" ]; then
	dokku config:set --no-restart "$APP" \
		SW_OIDC_DESKTOP_CLIENT_ID="$OIDC_DESKTOP_CLIENT_ID" \
		SW_OIDC_DESKTOP_CLIENT_SECRET="${OIDC_DESKTOP_CLIENT_SECRET:?définissez OIDC_DESKTOP_CLIENT_SECRET}" > /dev/null
fi
echo "Application $APP prête. Déployez depuis le dossier server du dépôt :"
echo "  make dokku-deploy DOKKU_HOST=dokku@<hôte> DOKKU_APP=$APP"
echo "Puis activez TLS, une fois le DNS de $DOMAIN en place :"
echo "  dokku letsencrypt:set $APP email <adresse> && dokku letsencrypt:enable $APP"
echo "Jeton d'administration : dokku config:get $APP SW_ADMIN_TOKEN"
