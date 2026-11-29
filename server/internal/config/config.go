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
	// Identifiants OAuth acceptés comme audience des jetons Google : le
	// client « Web » (celui que demande le jeu sur Android) et le client
	// « Bureau » (Windows et Linux), séparés par des virgules.
	GoogleClientIDs []string `env:"GOOGLE_CLIENT_IDS" envSeparator:","`
	// Client OAuth « Bureau » des versions Windows et Linux : le serveur
	// échange leurs codes d'autorisation avec ce secret, qui ne quitte pas le
	// serveur. Vides : pas de connexion depuis ces versions.
	GoogleDesktopClientID     string `env:"GOOGLE_DESKTOP_CLIENT_ID"`
	GoogleDesktopClientSecret string `env:"GOOGLE_DESKTOP_CLIENT_SECRET"`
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
