// Serveur du classement en ligne de Soundwave.
package main

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"net/http"
	"net/netip"
	"os"
	"os/signal"
	"strings"
	"syscall"
	"time"

	"github.com/bornholm/soundwave/server/internal/api"
	"github.com/bornholm/soundwave/server/internal/auth"
	"github.com/bornholm/soundwave/server/internal/config"
	"github.com/bornholm/soundwave/server/internal/store"
	"github.com/bornholm/soundwave/server/internal/verify"
)

// version est fixée à la compilation (-ldflags "-X main.version=...").
var version = "dev"

func main() {
	if err := run(); err != nil {
		slog.Error("arrêt sur erreur", slog.Any("error", err))
		os.Exit(1)
	}
}

func run() error {
	ctx, cancel := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer cancel()

	conf, err := config.Parse()
	if err != nil {
		return err
	}
	slog.SetDefault(slog.New(slog.NewTextHandler(os.Stderr, &slog.HandlerOptions{Level: slog.Level(conf.LogLevel)})))
	slog.Info("démarrage du serveur du classement", slog.String("version", version))
	if len(conf.OIDCClientIDs) == 0 && conf.OIDCDesktopClientID == "" {
		// Les classements restent consultables ; la connexion s'ouvrira dès
		// qu'un client sera configuré.
		slog.Warn("SW_OIDC_CLIENT_IDS et SW_OIDC_DESKTOP_CLIENT_ID sont vides : aucune connexion n'est acceptée")
	}

	db, err := store.Open(ctx, conf.Database)
	if err != nil {
		return err
	}
	defer db.Close()

	verifier := verify.Verifier{Binary: conf.Verifier, Slots: make(chan struct{}, max(conf.VerifyConcurrency, 1))}
	var proxies []netip.Prefix
	for _, cidr := range conf.TrustedProxies {
		if strings.TrimSpace(cidr) == "" {
			continue
		}
		p, err := netip.ParsePrefix(strings.TrimSpace(cidr))
		if err != nil {
			return fmt.Errorf("SW_TRUSTED_PROXIES : %w", err)
		}
		proxies = append(proxies, p)
	}
	if len(proxies) == 0 {
		slog.Warn("SW_TRUSTED_PROXIES vide : X-Forwarded-For est ignoré. Derrière un proxy, toutes les requêtes partageraient ses limites de débit")
	}
	partitionDuration := func(p []byte) (float64, error) {
		info, err := verifier.Partition(ctx, p)
		return info.Duration, err
	}
	if err := db.RegisterBuiltin(ctx, conf.Partitions, partitionDuration, time.Now()); err != nil {
		return err
	}

	provider := &auth.Provider{Issuer: conf.OIDCIssuer, Audiences: conf.OIDCClientIDs}
	identity := api.IdentityConfig{Provider: provider, Name: conf.OIDCName, Scope: conf.OIDCScope}
	var exchanger auth.CodeExchanger
	if conf.OIDCDesktopClientID != "" && conf.OIDCDesktopClientSecret != "" {
		exchanger = auth.DesktopExchange{Provider: provider, ClientID: conf.OIDCDesktopClientID, ClientSecret: conf.OIDCDesktopClientSecret}
		provider.Audiences = append(provider.Audiences, conf.OIDCDesktopClientID)
		identity.DesktopClientID = conf.OIDCDesktopClientID
	} else {
		slog.Warn("client de bureau non configuré : pas de connexion depuis Windows et Linux")
	}
	if provider.IsGoogle() && len(conf.OIDCClientIDs) > 0 {
		identity.AndroidClientID = conf.OIDCClientIDs[0]
	}
	server := &api.Server{
		Store:      db,
		Auth:       provider,
		Exchanger:  exchanger,
		Identity:   identity,
		Replayer:   verifier,
		AdminToken: conf.AdminToken,

		TrustedProxies: proxies,
	}
	httpServer := &http.Server{
		Addr:              conf.ListenAddress(),
		Handler:           server.Handler(),
		ReadHeaderTimeout: 10 * time.Second,
		ReadTimeout:       30 * time.Second,
		WriteTimeout:      60 * time.Second,
		IdleTimeout:       120 * time.Second,
	}

	// Ménage des sessions expirées, une fois par jour.
	go func() {
		ticker := time.NewTicker(24 * time.Hour)
		defer ticker.Stop()
		for {
			select {
			case <-ctx.Done():
				return
			case <-ticker.C:
				if err := db.PurgeSessions(ctx, time.Now()); err != nil {
					slog.Warn("ménage des sessions", slog.Any("error", err))
				}
			}
		}
	}()

	errs := make(chan error, 1)
	go func() {
		slog.Info("écoute", slog.String("address", httpServer.Addr))
		errs <- httpServer.ListenAndServe()
	}()
	select {
	case err := <-errs:
		if !errors.Is(err, http.ErrServerClosed) {
			return err
		}
	case <-ctx.Done():
		shutdown, cancelShutdown := context.WithTimeout(context.Background(), 20*time.Second)
		defer cancelShutdown()
		return httpServer.Shutdown(shutdown)
	}
	return nil
}
