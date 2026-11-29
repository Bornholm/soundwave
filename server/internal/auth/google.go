// Package auth vérifie les jetons d'identité Google (OpenID Connect) sans
// dépendance externe : clés publiques de Google, signature RS256, émetteur,
// audience et expiration.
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
	"math/big"
	"net/http"
	"slices"
	"strconv"
	"strings"
	"sync"
	"time"
)

// CertsURL publie les clés publiques qui signent les jetons de Google.
const CertsURL = "https://www.googleapis.com/oauth2/v3/certs"

// Identity est ce que le serveur retient d'un compte Google : son identifiant
// stable, rien d'autre. Ni nom ni adresse ne sont gardés.
type Identity struct {
	Subject string
}

// Verifier vérifie un jeton d'identité.
type Verifier interface {
	Verify(ctx context.Context, token string) (Identity, error)
}

var ErrInvalidToken = errors.New("jeton invalide")

// Google vérifie les jetons émis par Google pour l'un des clients autorisés.
type Google struct {
	Audiences []string
	Client    *http.Client
	Now       func() time.Time
	CertsURL  string // vide : celle de Google

	mu      sync.Mutex
	keys    map[string]*rsa.PublicKey
	expires time.Time
}

func (g *Google) Verify(ctx context.Context, token string) (Identity, error) {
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
	key, err := g.key(ctx, header.Kid)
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
		Iss string `json:"iss"`
		Aud string `json:"aud"`
		Sub string `json:"sub"`
		Exp int64  `json:"exp"`
		Iat int64  `json:"iat"`
	}
	if err := decodePart(parts[1], &claims); err != nil {
		return Identity{}, ErrInvalidToken
	}
	now := g.now().Unix()
	const skew = 300 // horloges décalées de quelques minutes
	switch {
	case claims.Iss != "accounts.google.com" && claims.Iss != "https://accounts.google.com":
		return Identity{}, fmt.Errorf("%w : émetteur", ErrInvalidToken)
	case !slices.Contains(g.Audiences, claims.Aud):
		return Identity{}, fmt.Errorf("%w : audience", ErrInvalidToken)
	case claims.Exp+skew < now || claims.Iat-skew > now:
		return Identity{}, fmt.Errorf("%w : expiré", ErrInvalidToken)
	case claims.Sub == "":
		return Identity{}, ErrInvalidToken
	}
	return Identity{Subject: claims.Sub}, nil
}

func (g *Google) now() time.Time {
	if g.Now != nil {
		return g.Now()
	}
	return time.Now()
}

// key renvoie la clé publique désignée, en rechargeant celles de Google
// quand elles ont expiré ou qu'une clé inconnue apparaît (rotation).
func (g *Google) key(ctx context.Context, kid string) (*rsa.PublicKey, error) {
	g.mu.Lock()
	defer g.mu.Unlock()
	if k, ok := g.keys[kid]; ok && g.now().Before(g.expires) {
		return k, nil
	}
	if err := g.refresh(ctx); err != nil {
		return nil, err
	}
	if k, ok := g.keys[kid]; ok {
		return k, nil
	}
	return nil, fmt.Errorf("%w : clé inconnue", ErrInvalidToken)
}

func (g *Google) refresh(ctx context.Context) error {
	client := g.Client
	if client == nil {
		client = &http.Client{Timeout: 10 * time.Second}
	}
	url := g.CertsURL
	if url == "" {
		url = CertsURL
	}
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, url, nil)
	if err != nil {
		return err
	}
	resp, err := client.Do(req)
	if err != nil {
		return fmt.Errorf("clés de Google : %w", err)
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return fmt.Errorf("clés de Google : statut %d", resp.StatusCode)
	}
	var set struct {
		Keys []struct {
			Kid string `json:"kid"`
			Kty string `json:"kty"`
			N   string `json:"n"`
			E   string `json:"e"`
		} `json:"keys"`
	}
	if err := json.NewDecoder(resp.Body).Decode(&set); err != nil {
		return fmt.Errorf("clés de Google : %w", err)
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
	g.keys = keys
	g.expires = g.now().Add(maxAge(resp.Header.Get("Cache-Control")))
	return nil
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
