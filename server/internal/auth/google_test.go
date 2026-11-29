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
	"testing"
	"time"
)

func TestGoogleVerify(t *testing.T) {
	key, err := rsa.GenerateKey(rand.Reader, 2048)
	if err != nil {
		t.Fatal(err)
	}
	b64 := base64.RawURLEncoding.EncodeToString
	certs := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Cache-Control", "public, max-age=600")
		json.NewEncoder(w).Encode(map[string]any{"keys": []map[string]string{{
			"kid": "k1", "kty": "RSA", "alg": "RS256",
			"n": b64(key.N.Bytes()), "e": b64(big.NewInt(int64(key.E)).Bytes()),
		}}})
	}))
	defer certs.Close()
	now := time.Unix(1_800_000_000, 0)
	sign := func(header, claims map[string]any) string {
		h, _ := json.Marshal(header)
		c, _ := json.Marshal(claims)
		input := b64(h) + "." + b64(c)
		digest := sha256.Sum256([]byte(input))
		sig, _ := rsa.SignPKCS1v15(rand.Reader, key, crypto.SHA256, digest[:])
		return input + "." + b64(sig)
	}
	claims := func(change func(map[string]any)) map[string]any {
		c := map[string]any{"iss": "https://accounts.google.com", "aud": "web-client", "sub": "1234", "iat": now.Unix(), "exp": now.Add(time.Hour).Unix()}
		if change != nil {
			change(c)
		}
		return c
	}
	header := map[string]any{"alg": "RS256", "kid": "k1"}
	g := &Google{Audiences: []string{"web-client", "desktop-client"}, CertsURL: certs.URL, Now: func() time.Time { return now }}
	ctx := context.Background()

	id, err := g.Verify(ctx, sign(header, claims(nil)))
	if err != nil || id.Subject != "1234" {
		t.Fatalf("jeton valide refusé : %v", err)
	}
	if _, err := g.Verify(ctx, sign(header, claims(func(c map[string]any) { c["aud"] = "desktop-client" }))); err != nil {
		t.Errorf("client de bureau refusé : %v", err)
	}
	for name, bad := range map[string]string{
		"audience":   sign(header, claims(func(c map[string]any) { c["aud"] = "autre" })),
		"émetteur":   sign(header, claims(func(c map[string]any) { c["iss"] = "https://evil.example" })),
		"expiré":     sign(header, claims(func(c map[string]any) { c["exp"] = now.Add(-time.Hour).Unix() })),
		"clé":        sign(map[string]any{"alg": "RS256", "kid": "k2"}, claims(nil)),
		"algorithme": sign(map[string]any{"alg": "none", "kid": "k1"}, claims(nil)),
		"forme":      "pas.un.jeton",
	} {
		if _, err := g.Verify(ctx, bad); err == nil {
			t.Errorf("jeton %s accepté", name)
		}
	}
	// Signature d'une autre clé.
	other, _ := rsa.GenerateKey(rand.Reader, 2048)
	key = other
	if _, err := g.Verify(ctx, sign(header, claims(nil))); err == nil {
		t.Error("signature d'une autre clé acceptée")
	}
}

// Une clé inconnue ne relance pas le téléchargement avant une minute, et une
// panne de Google laisse servir les clés déjà connues.
func TestGoogleRefresh(t *testing.T) {
	key, _ := rsa.GenerateKey(rand.Reader, 2048)
	b64 := base64.RawURLEncoding.EncodeToString
	fetches, down := 0, false
	certs := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		fetches++
		if down {
			http.Error(w, "panne", http.StatusServiceUnavailable)
			return
		}
		w.Header().Set("Cache-Control", "max-age=600")
		json.NewEncoder(w).Encode(map[string]any{"keys": []map[string]string{{
			"kid": "k1", "kty": "RSA", "n": b64(key.N.Bytes()), "e": b64(big.NewInt(int64(key.E)).Bytes()),
		}}})
	}))
	defer certs.Close()
	now := time.Unix(1_800_000_000, 0)
	g := &Google{Audiences: []string{"web"}, CertsURL: certs.URL, Now: func() time.Time { return now }}
	ctx := context.Background()

	if _, err := g.key(ctx, "k1"); err != nil {
		t.Fatal(err)
	}
	for i := 0; i < 5; i++ {
		if _, err := g.key(ctx, "inconnue"); err == nil {
			t.Fatal("clé inconnue acceptée")
		}
	}
	if fetches != 1 {
		t.Errorf("%d téléchargements pour des clés inconnues, 1 attendu", fetches)
	}
	// Les clés expirent et Google est en panne : la clé connue reste servie.
	now = now.Add(time.Hour)
	down = true
	if _, err := g.key(ctx, "k1"); err != nil {
		t.Errorf("clé en cache refusée pendant une panne : %v", err)
	}
	if fetches != 2 {
		t.Errorf("%d téléchargements, 2 attendus", fetches)
	}
}

// Une clé apparue chez Google (rotation) : les requêtes qui arrivent pendant
// le téléchargement l'attendent au lieu de la refuser.
func TestGoogleConcurrentRotation(t *testing.T) {
	key, _ := rsa.GenerateKey(rand.Reader, 2048)
	b64 := base64.RawURLEncoding.EncodeToString
	release := make(chan struct{})
	certs := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		<-release
		w.Header().Set("Cache-Control", "max-age=600")
		json.NewEncoder(w).Encode(map[string]any{"keys": []map[string]string{{
			"kid": "neuve", "kty": "RSA", "n": b64(key.N.Bytes()), "e": b64(big.NewInt(int64(key.E)).Bytes()),
		}}})
	}))
	defer certs.Close()
	g := &Google{Audiences: []string{"web"}, CertsURL: certs.URL}
	ctx := context.Background()
	errs := make(chan error, 4)
	for i := 0; i < 4; i++ {
		go func() {
			_, err := g.key(ctx, "neuve")
			errs <- err
		}()
	}
	time.Sleep(100 * time.Millisecond) // les quatre sont lancées, une télécharge
	close(release)
	for i := 0; i < 4; i++ {
		if err := <-errs; err != nil {
			t.Errorf("clé fraîchement publiée refusée : %v", err)
		}
	}
}
