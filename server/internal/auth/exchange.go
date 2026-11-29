package auth

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"strings"
	"time"
)

// TokenURL échange un code d'autorisation contre des jetons.
const TokenURL = "https://oauth2.googleapis.com/token"

// ErrInvalidCode : Google refuse le code (expiré, déjà utilisé, mauvais
// vérificateur PKCE). C'est une erreur du client, pas une panne.
var ErrInvalidCode = errors.New("code d'autorisation refusé")

// CodeExchanger échange le code d'autorisation obtenu par le jeu contre un
// jeton d'identité.
type CodeExchanger interface {
	Exchange(ctx context.Context, code, verifier, redirectURI string) (idToken string, err error)
}

// DesktopExchange échange les codes du client OAuth « Bureau » des versions
// Windows et Linux. Le secret du client reste sur le serveur : le jeu
// n'embarque que l'identifiant, public par nature.
type DesktopExchange struct {
	ClientID     string
	ClientSecret string
	Client       *http.Client
	TokenURL     string // vide : celle de Google
}

func (d DesktopExchange) Exchange(ctx context.Context, code, verifier, redirectURI string) (string, error) {
	form := url.Values{
		"grant_type":    {"authorization_code"},
		"code":          {code},
		"code_verifier": {verifier},
		"redirect_uri":  {redirectURI},
		"client_id":     {d.ClientID},
		"client_secret": {d.ClientSecret},
	}
	endpoint := d.TokenURL
	if endpoint == "" {
		endpoint = TokenURL
	}
	req, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint, strings.NewReader(form.Encode()))
	if err != nil {
		return "", err
	}
	req.Header.Set("Content-Type", "application/x-www-form-urlencoded")
	client := d.Client
	if client == nil {
		client = &http.Client{Timeout: 10 * time.Second}
	}
	resp, err := client.Do(req)
	if err != nil {
		return "", fmt.Errorf("échange du code : %w", err)
	}
	defer resp.Body.Close()
	var body struct {
		IDToken string `json:"id_token"`
		Error   string `json:"error"`
	}
	json.NewDecoder(io.LimitReader(resp.Body, 1<<20)).Decode(&body)
	switch {
	case resp.StatusCode == http.StatusOK && body.IDToken != "":
		return body.IDToken, nil
	case resp.StatusCode == http.StatusBadRequest || resp.StatusCode == http.StatusUnauthorized:
		return "", fmt.Errorf("%w : %s", ErrInvalidCode, body.Error)
	default:
		return "", fmt.Errorf("échange du code : statut %d", resp.StatusCode)
	}
}
