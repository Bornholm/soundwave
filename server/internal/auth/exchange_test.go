package auth

import (
	"context"
	"errors"
	"net/http"
	"testing"
)

func TestDesktopExchange(t *testing.T) {
	f := newFakeIssuer(t)
	// Le point d'échange du faux fournisseur.
	f.Config.Handler.(*http.ServeMux).HandleFunc("/token", func(w http.ResponseWriter, r *http.Request) {
		r.ParseForm()
		form := r.PostForm
		if form.Get("client_secret") != "secret" || form.Get("client_id") != "desktop" || form.Get("grant_type") != "authorization_code" ||
			form.Get("redirect_uri") != "http://127.0.0.1:5555" {
			http.Error(w, `{"error":"invalid_client"}`, http.StatusUnauthorized)
			return
		}
		if form.Get("code") != "bon" || form.Get("code_verifier") != "vérificateur" {
			w.WriteHeader(http.StatusBadRequest)
			w.Write([]byte(`{"error":"invalid_grant"}`))
			return
		}
		w.Write([]byte(`{"id_token":"jeton","access_token":"x"}`))
	})
	d := DesktopExchange{Provider: &Provider{Issuer: f.URL}, ClientID: "desktop", ClientSecret: "secret"}
	ctx := context.Background()
	if id, err := d.Exchange(ctx, "bon", "vérificateur", "http://127.0.0.1:5555"); err != nil || id != "jeton" {
		t.Fatalf("échange : %q %v", id, err)
	}
	if _, err := d.Exchange(ctx, "mauvais", "vérificateur", "http://127.0.0.1:5555"); !errors.Is(err, ErrInvalidCode) {
		t.Errorf("code refusé : %v", err)
	}
	down := DesktopExchange{Provider: &Provider{Issuer: "http://127.0.0.1:1"}, ClientID: "desktop", ClientSecret: "secret"}
	if _, err := down.Exchange(ctx, "bon", "vérificateur", "http://127.0.0.1:5555"); err == nil || errors.Is(err, ErrInvalidCode) {
		t.Errorf("panne prise pour un refus : %v", err)
	}
}
