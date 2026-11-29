// Package config lit la configuration depuis l'environnement (préfixe SW_).
package config

import (
	"os"

	"github.com/caarlos0/env/v11"
)

type Config struct {
	// Adresse d'écoute. Vide, le port est lu dans PORT (Dokku), à défaut :3000.
	Address string `env:"ADDRESS"`
	// Base SQLite.
	Database string `env:"DATABASE" envDefault:"soundwave.sqlite"`
	// Vérificateur C++ qui rejoue les courses (build/verify).
	Verifier string `env:"VERIFIER" envDefault:"verify"`
	// Dossier des partitions des morceaux livrés (assets/partitions).
	Partitions string `env:"PARTITIONS" envDefault:"partitions"`
	// Fournisseur d'identité OpenID Connect : son émetteur (Google par
	// défaut ; Auth0, Keycloak... conviennent) et le nom montré sur le bouton
	// de connexion du jeu.
	OIDCIssuer string `env:"OIDC_ISSUER" envDefault:"https://accounts.google.com"`
	OIDCName   string `env:"OIDC_NAME" envDefault:"Google"`
	OIDCScope  string `env:"OIDC_SCOPE" envDefault:"openid"`
	// Clients dont les jetons d'identité sont acceptés directement, séparés
	// par des virgules. Avec Google, le premier est le client « Web » que
	// demande la version Android.
	OIDCClientIDs []string `env:"OIDC_CLIENT_IDS" envSeparator:","`
	// Client des versions Windows et Linux : le serveur échange leurs codes
	// d'autorisation avec ce secret, qui ne quitte pas le serveur. Le jeu
	// reçoit l'identifiant par GET /v1/auth/config.
	OIDCDesktopClientID     string `env:"OIDC_DESKTOP_CLIENT_ID"`
	OIDCDesktopClientSecret string `env:"OIDC_DESKTOP_CLIENT_SECRET"`
	// Proxys dont l'en-tête X-Forwarded-For est cru, en notation CIDR. Vide,
	// l'adresse du client est celle de la connexion. Derrière Dokku : le réseau
	// des conteneurs, 172.16.0.0/12.
	TrustedProxies []string `env:"TRUSTED_PROXIES" envSeparator:","`
	// Courses rejouées en même temps, au plus.
	VerifyConcurrency int `env:"VERIFY_CONCURRENCY" envDefault:"4"`
	// Jeton des requêtes d'administration ; vide, elles sont refusées.
	AdminToken string `env:"ADMIN_TOKEN"`
	// Journalisation : -4 debug, 0 info.
	LogLevel int `env:"LOG_LEVEL" envDefault:"0"`
}

func Parse() (Config, error) {
	return env.ParseAsWithOptions[Config](env.Options{Prefix: "SW_"})
}

// ListenAddress renvoie l'adresse d'écoute effective.
func (c Config) ListenAddress() string {
	if c.Address != "" {
		return c.Address
	}
	if port := os.Getenv("PORT"); port != "" {
		return ":" + port
	}
	return ":3000"
}
