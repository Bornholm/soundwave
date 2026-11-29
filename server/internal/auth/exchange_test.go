package auth

import (
	"context"
	"errors"
	"net/http"
	"net/http/httptest"
	"testing"
)

func TestDesktopExchange(t *testing.T) {
	token := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		r.ParseForm()
		f := r.PostForm
		if f.Get("client_secret") != "secret" || f.Get("client_id") != "desktop" || f.Get("grant_type") != "authorization_code" ||
			f.Get("redirect_uri") != "http://127.0.0.1:5555" {
			http.Error(w, `{"error":"invalid_client"}`, http.StatusUnauthorized)
			return
		}
		if f.Get("code") != "bon" || f.Get("code_verifier") != "vérificateur" {
			w.WriteHeader(http.StatusBadRequest)
			w.Write([]byte(`{"error":"invalid_grant"}`))
			return
		}
		w.Write([]byte(`{"id_token":"jeton","access_token":"x"}`))
	}))
	defer token.Close()
	d := DesktopExchange{ClientID: "desktop", ClientSecret: "secret", TokenURL: token.URL}
	ctx := context.Background()
	if id, err := d.Exchange(ctx, "bon", "vérificateur", "http://127.0.0.1:5555"); err != nil || id != "jeton" {
		t.Fatalf("échange : %q %v", id, err)
	}
	if _, err := d.Exchange(ctx, "mauvais", "vérificateur", "http://127.0.0.1:5555"); !errors.Is(err, ErrInvalidCode) {
		t.Errorf("code refusé : %v", err)
	}
	down := DesktopExchange{ClientID: "desktop", ClientSecret: "secret", TokenURL: "http://127.0.0.1:1"}
	if _, err := down.Exchange(ctx, "bon", "vérificateur", "http://127.0.0.1:5555"); err == nil || errors.Is(err, ErrInvalidCode) {
		t.Errorf("panne prise pour un refus : %v", err)
	}
}
