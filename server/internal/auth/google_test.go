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
		"audience":  sign(header, claims(func(c map[string]any) { c["aud"] = "autre" })),
		"émetteur":  sign(header, claims(func(c map[string]any) { c["iss"] = "https://evil.example" })),
		"expiré":    sign(header, claims(func(c map[string]any) { c["exp"] = now.Add(-time.Hour).Unix() })),
		"clé":       sign(map[string]any{"alg": "RS256", "kid": "k2"}, claims(nil)),
		"algorithme": sign(map[string]any{"alg": "none", "kid": "k1"}, claims(nil)),
		"forme":     "pas.un.jeton",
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
