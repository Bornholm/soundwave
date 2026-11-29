// Package auth vérifie les jetons d'identité OpenID Connect sans dépendance
// externe : configuration publique de l'émetteur, ses clés, signature RS256,
// émetteur, audience et expiration. Google par défaut, mais tout fournisseur
// OIDC convient (Auth0, Keycloak...).
package auth

import (
	"context"
	"crypto"
	"crypto/rsa"
	"crypto/sha256"
	"encoding/base64"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"math/big"
	"net/http"
	"slices"
	"strconv"
	"strings"
	"sync"
	"time"
)

// GoogleIssuer est l'émetteur des jetons de Google.
const GoogleIssuer = "https://accounts.google.com"

// Identity est ce que le serveur retient d'un compte : son identifiant
// stable, rien d'autre. Ni nom ni adresse ne sont gardés.
type Identity struct {
	Subject string
}

// Verifier vérifie un jeton d'identité.
type Verifier interface {
	Verify(ctx context.Context, token string) (Identity, error)
}

var ErrInvalidToken = errors.New("jeton invalide")

// Discovery est la configuration publique d'un fournisseur OIDC.
type Discovery struct {
	Issuer                string `json:"issuer"`
	AuthorizationEndpoint string `json:"authorization_endpoint"`
	TokenEndpoint         string `json:"token_endpoint"`
	JWKSURI               string `json:"jwks_uri"`
}

// Provider vérifie les jetons d'un fournisseur OIDC, émis pour l'un des
// clients autorisés.
type Provider struct {
	Issuer    string // vide : Google
	Audiences []string
	Client    *http.Client
	Now       func() time.Time

	discMu      sync.Mutex
	discovery   Discovery
	discExpires time.Time

	mu        sync.Mutex
	keys      map[string]*rsa.PublicKey
	expires   time.Time
	lastFetch time.Time
	fetching  chan struct{} // fermé à la fin du téléchargement en cours
	fetchErr  error         // échec du dernier téléchargement, nil s'il a réussi
}

func (p *Provider) issuer() string {
	if p.Issuer == "" {
		return GoogleIssuer
	}
	return strings.TrimRight(p.Issuer, "/")
}

// IsGoogle dit si le fournisseur est Google : la connexion Android passe
// alors par le Credential Manager du système.
func (p *Provider) IsGoogle() bool { return p.issuer() == GoogleIssuer }

func (p *Provider) now() time.Time {
	if p.Now != nil {
		return p.Now()
	}
	return time.Now()
}

func (p *Provider) httpClient() *http.Client {
	if p.Client != nil {
		return p.Client
	}
	return &http.Client{Timeout: 10 * time.Second}
}

// Discover renvoie la configuration publique du fournisseur, relue chaque jour.
func (p *Provider) Discover(ctx context.Context) (Discovery, error) {
	p.discMu.Lock()
	defer p.discMu.Unlock()
	if p.discovery.JWKSURI != "" && p.now().Before(p.discExpires) {
		return p.discovery, nil
	}
	url := p.issuer() + "/.well-known/openid-configuration"
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, url, nil)
	if err != nil {
		return Discovery{}, err
	}
	resp, err := p.httpClient().Do(req)
	if err != nil {
		return p.staleDiscovery(fmt.Errorf("configuration OIDC : %w", err))
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return p.staleDiscovery(fmt.Errorf("configuration OIDC : statut %d", resp.StatusCode))
	}
	var d Discovery
	if err := json.NewDecoder(io.LimitReader(resp.Body, 1<<20)).Decode(&d); err != nil {
		return p.staleDiscovery(fmt.Errorf("configuration OIDC : %w", err))
	}
	if strings.TrimRight(d.Issuer, "/") != p.issuer() || d.JWKSURI == "" || d.TokenEndpoint == "" || d.AuthorizationEndpoint == "" {
		return p.staleDiscovery(errors.New("configuration OIDC incomplète ou d'un autre émetteur"))
	}
	p.discovery = d
	p.discExpires = p.now().Add(24 * time.Hour)
	return d, nil
}

// staleDiscovery sert la configuration déjà connue quand le fournisseur ne
// répond pas.
func (p *Provider) staleDiscovery(err error) (Discovery, error) {
	if p.discovery.JWKSURI != "" {
		slog.Warn("configuration OIDC indisponible, celle en cache reste servie", slog.Any("error", err))
		return p.discovery, nil
	}
	return Discovery{}, err
}

func (p *Provider) Verify(ctx context.Context, token string) (Identity, error) {
	parts := strings.Split(token, ".")
	if len(parts) != 3 {
		return Identity{}, ErrInvalidToken
	}
	var header struct {
		Alg string `json:"alg"`
		Kid string `json:"kid"`
	}
	if err := decodePart(parts[0], &header); err != nil || header.Alg != "RS256" {
		return Identity{}, ErrInvalidToken
	}
	key, err := p.key(ctx, header.Kid)
	if err != nil {
		return Identity{}, err
	}
	signature, err := base64.RawURLEncoding.DecodeString(parts[2])
	if err != nil {
		return Identity{}, ErrInvalidToken
	}
	digest := sha256.Sum256([]byte(parts[0] + "." + parts[1]))
	if rsa.VerifyPKCS1v15(key, crypto.SHA256, digest[:], signature) != nil {
		return Identity{}, ErrInvalidToken
	}
	var claims struct {
		Iss string          `json:"iss"`
		Aud json.RawMessage `json:"aud"`
		Sub string          `json:"sub"`
		Exp int64           `json:"exp"`
		Iat int64           `json:"iat"`
	}
	if err := decodePart(parts[1], &claims); err != nil {
		return Identity{}, ErrInvalidToken
	}
	// L'audience peut être une chaîne ou un tableau.
	var audiences []string
	var single string
	if json.Unmarshal(claims.Aud, &single) == nil {
		audiences = []string{single}
	} else if json.Unmarshal(claims.Aud, &audiences) != nil {
		return Identity{}, ErrInvalidToken
	}
	accepted := slices.ContainsFunc(audiences, func(a string) bool { return slices.Contains(p.Audiences, a) })
	issuer := strings.TrimRight(claims.Iss, "/")
	// Google écrit parfois son émetteur sans le schéma.
	sameIssuer := issuer == p.issuer() || (p.IsGoogle() && issuer == "accounts.google.com")
	now := p.now().Unix()
	const skew = 300 // horloges décalées de quelques minutes
	switch {
	case !sameIssuer:
		return Identity{}, fmt.Errorf("%w : émetteur", ErrInvalidToken)
	case !accepted:
		return Identity{}, fmt.Errorf("%w : audience", ErrInvalidToken)
	case claims.Exp+skew < now || claims.Iat-skew > now:
		return Identity{}, fmt.Errorf("%w : expiré", ErrInvalidToken)
	case claims.Sub == "":
		return Identity{}, ErrInvalidToken
	}
	// Les identifiants de deux fournisseurs ne doivent jamais se confondre :
	// ils sont préfixés par leur émetteur.
	return Identity{Subject: p.issuer() + "|" + claims.Sub}, nil
}

// Au plus un téléchargement des clés par minute : un jeton forgé avec une clé
// inconnue ne déclenche pas une requête vers le fournisseur à chaque tentative.
const minRefresh = time.Minute

// key renvoie la clé publique désignée. Les clés sont rechargées quand elles
// ont expiré, ou qu'une clé inconnue apparaît (rotation), hors du verrou ; les
// requêtes qui arrivent pendant le téléchargement attendent son résultat. Si
// le fournisseur ne répond pas, les clés déjà connues restent servies.
func (p *Provider) key(ctx context.Context, kid string) (*rsa.PublicKey, error) {
	p.mu.Lock()
	k, known := p.keys[kid]
	now := p.now()
	if known && now.Before(p.expires) {
		p.mu.Unlock()
		return k, nil
	}
	if p.fetching != nil {
		done := p.fetching
		p.mu.Unlock()
		select {
		case <-done:
		case <-ctx.Done():
			return nil, ctx.Err()
		}
		return p.cached(kid)
	}
	if !p.lastFetch.IsZero() && now.Sub(p.lastFetch) < minRefresh {
		p.mu.Unlock()
		return p.cached(kid)
	}
	done := make(chan struct{})
	p.fetching = done
	p.lastFetch = now
	p.mu.Unlock()
	// Indépendant de la requête qui l'a déclenché : d'autres l'attendent.
	fetchCtx, cancel := context.WithTimeout(context.WithoutCancel(ctx), 10*time.Second)
	keys, expires, err := p.fetch(fetchCtx)
	cancel()
	p.mu.Lock()
	if err == nil {
		p.keys, p.expires = keys, expires
	} else {
		slog.WarnContext(ctx, "clés du fournisseur indisponibles, celles en cache restent servies", slog.Any("error", err))
	}
	p.fetchErr = err
	p.fetching = nil
	close(done)
	p.mu.Unlock()
	return p.cached(kid)
}

// cached renvoie une clé déjà connue. Une clé inconnue est un jeton invalide,
// sauf si le dernier téléchargement a échoué : c'est alors une panne, que le
// serveur doit signaler comme telle et non comme un refus.
func (p *Provider) cached(kid string) (*rsa.PublicKey, error) {
	p.mu.Lock()
	defer p.mu.Unlock()
	if k, ok := p.keys[kid]; ok {
		return k, nil
	}
	if p.fetchErr != nil {
		return nil, p.fetchErr
	}
	return nil, fmt.Errorf("%w : clé inconnue", ErrInvalidToken)
}

func (p *Provider) fetch(ctx context.Context) (map[string]*rsa.PublicKey, time.Time, error) {
	d, err := p.Discover(ctx)
	if err != nil {
		return nil, time.Time{}, err
	}
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, d.JWKSURI, nil)
	if err != nil {
		return nil, time.Time{}, err
	}
	resp, err := p.httpClient().Do(req)
	if err != nil {
		return nil, time.Time{}, fmt.Errorf("clés du fournisseur : %w", err)
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return nil, time.Time{}, fmt.Errorf("clés du fournisseur : statut %d", resp.StatusCode)
	}
	var set struct {
		Keys []struct {
			Kid string `json:"kid"`
			Kty string `json:"kty"`
			N   string `json:"n"`
			E   string `json:"e"`
		} `json:"keys"`
	}
	if err := json.NewDecoder(io.LimitReader(resp.Body, 1<<20)).Decode(&set); err != nil {
		return nil, time.Time{}, fmt.Errorf("clés du fournisseur : %w", err)
	}
	keys := map[string]*rsa.PublicKey{}
	for _, k := range set.Keys {
		if k.Kty != "RSA" {
			continue
		}
		n, err1 := base64.RawURLEncoding.DecodeString(k.N)
		e, err2 := base64.RawURLEncoding.DecodeString(k.E)
		if err1 != nil || err2 != nil {
			continue
		}
		keys[k.Kid] = &rsa.PublicKey{N: new(big.Int).SetBytes(n), E: int(new(big.Int).SetBytes(e).Int64())}
	}
	if len(keys) == 0 {
		return nil, time.Time{}, errors.New("clés du fournisseur : aucune clé RSA")
	}
	return keys, p.now().Add(maxAge(resp.Header.Get("Cache-Control"))), nil
}

func maxAge(cacheControl string) time.Duration {
	for _, part := range strings.Split(cacheControl, ",") {
		if v, ok := strings.CutPrefix(strings.TrimSpace(part), "max-age="); ok {
			if s, err := strconv.Atoi(v); err == nil && s > 0 {
				return time.Duration(s) * time.Second
			}
		}
	}
	return time.Hour
}

func decodePart(part string, into any) error {
	raw, err := base64.RawURLEncoding.DecodeString(part)
	if err != nil {
		return err
	}
	return json.Unmarshal(raw, into)
}
