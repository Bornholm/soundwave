package auth

import (
	"context"
	"crypto"
	"crypto/rand"
	"crypto/rsa"
	"crypto/sha256"
	"encoding/base64"
	"encoding/json"
	"math/big"
	"net/http"
	"net/http/httptest"
	"sync"
	"testing"
	"time"
)

var b64 = base64.RawURLEncoding.EncodeToString

// fakeIssuer est un fournisseur OIDC de test : configuration publique, clés
// et point d'échange des codes.
type fakeIssuer struct {
	*httptest.Server
	mu      sync.Mutex
	key     *rsa.PrivateKey
	kid     string
	fetches int
	down    bool
	release chan struct{} // fermé pour laisser passer les téléchargements bloqués
}

func newFakeIssuer(t *testing.T) *fakeIssuer {
	t.Helper()
	key, err := rsa.GenerateKey(rand.Reader, 2048)
	if err != nil {
		t.Fatal(err)
	}
	f := &fakeIssuer{key: key, kid: "k1"}
	mux := http.NewServeMux()
	mux.HandleFunc("/.well-known/openid-configuration", func(w http.ResponseWriter, r *http.Request) {
		json.NewEncoder(w).Encode(map[string]string{
			"issuer": f.URL, "authorization_endpoint": f.URL + "/authorize", "token_endpoint": f.URL + "/token", "jwks_uri": f.URL + "/certs",
		})
	})
	mux.HandleFunc("/certs", func(w http.ResponseWriter, r *http.Request) {
		f.mu.Lock()
		release, down := f.release, f.down
		f.fetches++
		f.mu.Unlock()
		if release != nil {
			<-release
		}
		if down {
			http.Error(w, "panne", http.StatusServiceUnavailable)
			return
		}
		w.Header().Set("Cache-Control", "public, max-age=600")
		json.NewEncoder(w).Encode(map[string]any{"keys": []map[string]string{{
			"kid": f.kid, "kty": "RSA", "alg": "RS256", "n": b64(f.key.N.Bytes()), "e": b64(big.NewInt(int64(f.key.E)).Bytes()),
		}}})
	})
	f.Server = httptest.NewServer(mux)
	t.Cleanup(f.Close)
	return f
}

func (f *fakeIssuer) sign(key *rsa.PrivateKey, header, claims map[string]any) string {
	h, _ := json.Marshal(header)
	c, _ := json.Marshal(claims)
	input := b64(h) + "." + b64(c)
	digest := sha256.Sum256([]byte(input))
	sig, _ := rsa.SignPKCS1v15(rand.Reader, key, crypto.SHA256, digest[:])
	return input + "." + b64(sig)
}

func TestVerify(t *testing.T) {
	f := newFakeIssuer(t)
	now := time.Unix(1_800_000_000, 0)
	claims := func(change func(map[string]any)) map[string]any {
		c := map[string]any{"iss": f.URL, "aud": "web-client", "sub": "1234", "iat": now.Unix(), "exp": now.Add(time.Hour).Unix()}
		if change != nil {
			change(c)
		}
		return c
	}
	header := map[string]any{"alg": "RS256", "kid": "k1"}
	p := &Provider{Issuer: f.URL, Audiences: []string{"web-client", "desktop-client"}, Now: func() time.Time { return now }}
	ctx := context.Background()

	// L'identifiant est préfixé par l'émetteur.
	id, err := p.Verify(ctx, f.sign(f.key, header, claims(nil)))
	if err != nil || id.Subject != f.URL+"|1234" {
		t.Fatalf("jeton valide : %+v %v", id, err)
	}
	if _, err := p.Verify(ctx, f.sign(f.key, header, claims(func(c map[string]any) { c["aud"] = []string{"autre", "desktop-client"} }))); err != nil {
		t.Errorf("audience en tableau refusée : %v", err)
	}
	other, _ := rsa.GenerateKey(rand.Reader, 2048)
	for name, bad := range map[string]string{
		"audience":   f.sign(f.key, header, claims(func(c map[string]any) { c["aud"] = "autre" })),
		"émetteur":   f.sign(f.key, header, claims(func(c map[string]any) { c["iss"] = "https://evil.example" })),
		"expiré":     f.sign(f.key, header, claims(func(c map[string]any) { c["exp"] = now.Add(-time.Hour).Unix() })),
		"clé":        f.sign(f.key, map[string]any{"alg": "RS256", "kid": "k2"}, claims(nil)),
		"algorithme": f.sign(f.key, map[string]any{"alg": "none", "kid": "k1"}, claims(nil)),
		"signature":  f.sign(other, header, claims(nil)),
		"forme":      "pas.un.jeton",
	} {
		if _, err := p.Verify(ctx, bad); err == nil {
			t.Errorf("jeton %s accepté", name)
		}
	}
}

// Une clé inconnue ne relance pas le téléchargement avant une minute, et une
// panne du fournisseur laisse servir les clés déjà connues.
func TestRefresh(t *testing.T) {
	f := newFakeIssuer(t)
	now := time.Unix(1_800_000_000, 0)
	p := &Provider{Issuer: f.URL, Audiences: []string{"web"}, Now: func() time.Time { return now }}
	ctx := context.Background()
	if _, err := p.key(ctx, "k1"); err != nil {
		t.Fatal(err)
	}
	for i := 0; i < 5; i++ {
		if _, err := p.key(ctx, "inconnue"); err == nil {
			t.Fatal("clé inconnue acceptée")
		}
	}
	if f.fetches != 1 {
		t.Errorf("%d téléchargements pour des clés inconnues, 1 attendu", f.fetches)
	}
	now = now.Add(time.Hour)
	f.down = true
	if _, err := p.key(ctx, "k1"); err != nil {
		t.Errorf("clé en cache refusée pendant une panne : %v", err)
	}
	if f.fetches != 2 {
		t.Errorf("%d téléchargements, 2 attendus", f.fetches)
	}
}

// Une clé apparue chez le fournisseur (rotation) : les requêtes qui arrivent
// pendant le téléchargement l'attendent au lieu de la refuser.
func TestConcurrentRotation(t *testing.T) {
	f := newFakeIssuer(t)
	f.kid = "neuve"
	f.release = make(chan struct{})
	p := &Provider{Issuer: f.URL, Audiences: []string{"web"}}
	ctx := context.Background()
	if _, err := p.Discover(ctx); err != nil {
		t.Fatal(err)
	}
	errs := make(chan error, 4)
	for i := 0; i < 4; i++ {
		go func() {
			_, err := p.key(ctx, "neuve")
			errs <- err
		}()
	}
	time.Sleep(100 * time.Millisecond) // les quatre sont lancées, une télécharge
	close(f.release)
	for i := 0; i < 4; i++ {
		if err := <-errs; err != nil {
			t.Errorf("clé fraîchement publiée refusée : %v", err)
		}
	}
}

// Google est reconnu, avec ou sans barre finale, et lui seul.
func TestIsGoogle(t *testing.T) {
	if !(&Provider{}).IsGoogle() || !(&Provider{Issuer: "https://accounts.google.com/"}).IsGoogle() {
		t.Error("Google non reconnu")
	}
	if (&Provider{Issuer: "https://example.eu.auth0.com/"}).IsGoogle() {
		t.Error("Auth0 pris pour Google")
	}
}
