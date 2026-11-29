package api

import (
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"net/netip"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/bornholm/soundwave/server/internal/auth"
	"github.com/bornholm/soundwave/server/internal/store"
	"github.com/bornholm/soundwave/server/internal/verify"
)

// Ces tests utilisent le vrai vérificateur du jeu (build/verify), les vraies
// partitions et une course enregistrée : ils sautent si le jeu n'est pas compilé.
var root = filepath.Join("..", "..", "..")

type fakeAuth map[string]string // jeton -> identifiant Google

func (f fakeAuth) Verify(_ context.Context, token string) (auth.Identity, error) {
	if sub, ok := f[token]; ok {
		return auth.Identity{Subject: sub}, nil
	}
	return auth.Identity{}, auth.ErrInvalidToken
}

// unrankedReplayer rejoue la course pour de bon, mais la déclare hors
// configuration standard.
type unrankedReplayer struct{ verify.Verifier }

func (u unrankedReplayer) Replay(ctx context.Context, journal, partition []byte) (verify.Result, error) {
	r, err := u.Verifier.Replay(ctx, journal, partition)
	r.Ranked = false
	return r, err
}

type client struct {
	t     *testing.T
	base  string
	token string
}

func (c *client) do(method, path string, body io.Reader, out any) int {
	c.t.Helper()
	req, _ := http.NewRequest(method, c.base+path, body)
	if c.token != "" {
		req.Header.Set("Authorization", "Bearer "+c.token)
	}
	resp, err := http.DefaultClient.Do(req)
	if err != nil {
		c.t.Fatal(err)
	}
	defer resp.Body.Close()
	if out != nil {
		json.NewDecoder(resp.Body).Decode(out)
	}
	return resp.StatusCode
}

func (c *client) json(method, path string, body any, out any) int {
	b, _ := json.Marshal(body)
	return c.do(method, path, bytes.NewReader(b), out)
}

func TestLeaderboard(t *testing.T) {
	verifier := filepath.Join(root, "build", "verify")
	if _, err := os.Stat(verifier); err != nil {
		t.Skip("build/verify absent : compiler le jeu d'abord")
	}
	ctx := context.Background()
	db, err := store.Open(ctx, filepath.Join(t.TempDir(), "test.sqlite"))
	if err != nil {
		t.Fatal(err)
	}
	defer db.Close()
	v := verify.Verifier{Binary: verifier}
	duration := func(p []byte) (float64, error) {
		info, err := v.Partition(ctx, p)
		return info.Duration, err
	}
	if err := db.RegisterBuiltin(ctx, filepath.Join(root, "assets", "partitions"), duration, time.Now()); err != nil {
		t.Fatal(err)
	}
	srv := httptest.NewServer((&Server{Store: db, Auth: fakeAuth{"google-a": "sub-a", "google-b": "sub-b"}, Replayer: v, AdminToken: "admin"}).Handler())
	defer srv.Close()

	partition, _ := os.ReadFile(filepath.Join(root, "assets", "partitions", "neon.bin"))
	sum := sha256.Sum256(partition)
	neon := hex.EncodeToString(sum[:])
	journal, _ := os.ReadFile(filepath.Join(root, "tests", "data", "neon.swrp"))

	// Connexion : un pseudo provisoire, puis le joueur choisit le sien et son pays.
	a := &client{t: t, base: srv.URL}
	var login struct {
		Token  string       `json:"token"`
		Player store.Player `json:"player"`
	}
	if code := a.json("POST", "/v1/auth/token", map[string]string{"idToken": "faux"}, nil); code != 401 {
		t.Fatalf("jeton refusé attendu, %d", code)
	}
	if code := a.json("POST", "/v1/auth/token", map[string]string{"idToken": "google-a"}, &login); code != 200 || !strings.HasPrefix(login.Player.Name, "Pilote") {
		t.Fatalf("connexion : %d %+v", code, login)
	}
	a.token = login.Token
	var me store.Player
	if code := a.json("PATCH", "/v1/me", map[string]string{"name": "  Willou  ", "country": "fr"}, &me); code != 200 || me.Name != "Willou" || me.Country != "FR" || me.Continent != "EU" {
		t.Fatalf("profil : %d %+v", code, me)
	}
	for _, bad := range []map[string]string{{"name": "ab"}, {"name": "x<script>"}, {"country": "ZZ"}} {
		if code := a.json("PATCH", "/v1/me", bad, nil); code != 400 {
			t.Errorf("profil %v accepté : %d", bad, code)
		}
	}

	// Une course : le serveur la rejoue et retient son propre score.
	var run struct {
		Result   verify.Result `json:"result"`
		Best     bool          `json:"best"`
		Position int           `json:"position"`
	}
	if code := a.do("POST", "/v1/runs", bytes.NewReader(journal), &run); code != 200 || !run.Best || run.Position != 1 || run.Result.Score != 1231 || run.Result.Ship != 2 || !run.Result.Ranked {
		t.Fatalf("course : %d %+v", code, run)
	}
	if code := a.do("POST", "/v1/runs", bytes.NewReader(journal), &run); code != 200 || run.Best {
		t.Errorf("la même course ne bat pas le record : %d %+v", code, run)
	}
	if code := a.do("POST", "/v1/runs", bytes.NewReader(journal[:len(journal)-5]), nil); code != 422 {
		t.Errorf("journal tronqué : %d", code)
	}
	// Un journal trafiqué (départ lancé) change la course : il ne finit plus
	// au même pas et le vérificateur le refuse.
	rolling := bytes.Clone(journal)
	rolling[43] = 0
	if code := a.do("POST", "/v1/runs", bytes.NewReader(rolling), nil); code != 422 {
		t.Errorf("journal trafiqué : %d", code)
	}
	// Une course valable hors configuration standard est refusée au classement.
	unranked := httptest.NewServer((&Server{Store: db, Auth: fakeAuth{"google-a": "sub-a"}, Replayer: unrankedReplayer{v}}).Handler())
	defer unranked.Close()
	var refused apiError
	if code := (&client{t: t, base: unranked.URL, token: a.token}).do("POST", "/v1/runs", bytes.NewReader(journal), &refused); code != 422 || refused.Code != "unranked" {
		t.Errorf("course hors configuration standard : %d %+v", code, refused)
	}
	if code := (&client{t: t, base: srv.URL}).do("POST", "/v1/runs", bytes.NewReader(journal), nil); code != 401 {
		t.Errorf("course sans connexion : %d", code)
	}

	// Classements : monde, continent, pays, vaisseau.
	b := &client{t: t, base: srv.URL}
	b.json("POST", "/v1/auth/token", map[string]string{"idToken": "google-b"}, &login)
	b.token = login.Token
	if code := b.json("PATCH", "/v1/me", map[string]string{"name": "willou"}, nil); code != 409 {
		t.Errorf("pseudo déjà pris, à la casse près : %d", code)
	}
	type board struct {
		Entries []store.Entry `json:"entries"`
		Me      *store.Entry  `json:"me"`
	}
	for query, want := range map[string]int{
		"": 1, "continent=EU": 1, "continent=AS": 0, "country=FR": 1, "country=BE": 0,
		"ship=2": 1, "ship=0": 0, "difficulty=1": 0, "rules=2": 0,
	} {
		var got board
		if code := b.do("GET", "/v1/boards/"+neon+"?"+query, nil, &got); code != 200 || len(got.Entries) != want {
			t.Errorf("classement %q : %d, %d entrées au lieu de %d", query, code, len(got.Entries), want)
		}
	}
	var got board
	a.do("GET", "/v1/boards/"+neon, nil, &got)
	if got.Me == nil || got.Me.Name != "Willou" || got.Me.Score != 1231 || got.Me.Country != "FR" {
		t.Errorf("place du joueur : %+v", got.Me)
	}

	// Partitions : un morceau connu, une partition qui ne correspond pas à son empreinte.
	if code := b.do("PUT", "/v1/songs/"+neon+"/partition", bytes.NewReader(partition), nil); code != 204 {
		t.Errorf("partition connue : %d", code)
	}
	garbage := []byte("pas une partition")
	gsum := sha256.Sum256(garbage)
	if code := b.do("PUT", "/v1/songs/"+hex.EncodeToString(gsum[:])+"/partition", bytes.NewReader(garbage), nil); code != 422 {
		t.Errorf("partition invalide : %d", code)
	}
	if code := b.do("PUT", "/v1/songs/"+neon+"/partition", bytes.NewReader(garbage), nil); code != 400 {
		t.Errorf("empreinte fausse : %d", code)
	}
	var data []byte
	resp, _ := http.Get(srv.URL + "/v1/songs/" + neon + "/partition")
	data, _ = io.ReadAll(resp.Body)
	resp.Body.Close()
	if !bytes.Equal(data, partition) {
		t.Error("partition téléchargée différente")
	}

	// Administration : suspension puis levée, avec ?lift sans valeur.
	if code := b.do("POST", "/v1/admin/players/1/ban", nil, nil); code != 401 {
		t.Errorf("administration sans jeton : %d", code)
	}
	admin := &client{t: t, base: srv.URL, token: "admin"}
	if code := admin.do("POST", fmt.Sprintf("/v1/admin/players/%d/ban", me.ID), nil, nil); code != 204 {
		t.Fatalf("suspension : %d", code)
	}
	if code := a.do("GET", "/v1/me", nil, nil); code != 401 {
		t.Errorf("joueur suspendu encore connecté : %d", code)
	}
	if code := admin.do("POST", fmt.Sprintf("/v1/admin/players/%d/ban?lift", me.ID), nil, nil); code != 204 {
		t.Fatalf("levée : %d", code)
	}
	if code := a.do("GET", "/v1/me", nil, nil); code != 200 {
		t.Errorf("suspension non levée : %d", code)
	}

	// Suppression du compte : ses scores disparaissent.
	if code := a.do("DELETE", "/v1/me", nil, nil); code != 204 {
		t.Fatalf("suppression : %d", code)
	}
	b.do("GET", "/v1/boards/"+neon, nil, &got)
	if len(got.Entries) != 0 {
		t.Errorf("scores d'un compte supprimé : %+v", got.Entries)
	}
	if code := a.do("GET", "/v1/me", nil, nil); code != 401 {
		t.Errorf("session d'un compte supprimé : %d", code)
	}

	// Page web de suppression : avec le code que montre le jeu, le compte est
	// effacé aussitôt ; un mauvais code ne fait rien ; sans code, une demande
	// est gardée pour l'administration.
	var mine store.Player
	b.do("GET", "/v1/me", nil, &mine)
	if len(mine.DeletionCode) != 10 {
		t.Fatalf("code de suppression : %q", mine.DeletionCode)
	}
	post := func(values url.Values) (int, string) {
		resp, err := http.PostForm(srv.URL+"/compte/suppression", values)
		if err != nil {
			t.Fatal(err)
		}
		page, _ := io.ReadAll(resp.Body)
		resp.Body.Close()
		return resp.StatusCode, string(page)
	}
	if code, _ := post(url.Values{"mode": {"code"}, "name": {mine.Name}, "code": {"ABCDEFGHJK"}}); code != 400 {
		t.Errorf("mauvais code : %d", code)
	}
	if code, page := post(url.Values{"mode": {"code"}, "name": {mine.Name}, "code": {strings.ToLower(mine.DeletionCode)}}); code != 200 || !strings.Contains(page, "Compte supprimé") {
		t.Errorf("suppression par code : %d", code)
	}
	if code := b.do("GET", "/v1/me", nil, nil); code != 401 {
		t.Errorf("compte supprimé par code encore actif : %d", code)
	}
	if code, page := post(url.Values{"mode": {"request"}, "name": {"Willou"}, "contact": {"w@example.org"}}); code != 200 || !strings.Contains(page, "Demande reçue") {
		t.Errorf("demande de suppression : %d", code)
	}
	var requests []store.DeletionRequest
	if code := admin.do("GET", "/v1/admin/deletion-requests", nil, &requests); code != 200 || len(requests) != 1 || requests[0].Contact != "w@example.org" {
		t.Errorf("demandes : %d %+v", code, requests)
	}
	if code := admin.do("DELETE", fmt.Sprintf("/v1/admin/deletion-requests/%d", requests[0].ID), nil, nil); code != 204 {
		t.Errorf("demande close : %d", code)
	}
}

type fakeExchanger map[string]string // code -> jeton d'identité

func (f fakeExchanger) Exchange(_ context.Context, code, verifier, redirect string) (string, error) {
	if id, ok := f[code]; ok {
		return id, nil
	}
	return "", auth.ErrInvalidCode
}

// Connexion des versions de bureau : le jeu envoie son code d'autorisation, le
// serveur l'échange et ouvre la session.
func TestAuthCode(t *testing.T) {
	db, err := store.Open(context.Background(), filepath.Join(t.TempDir(), "code.sqlite"))
	if err != nil {
		t.Fatal(err)
	}
	defer db.Close()
	srv := httptest.NewServer((&Server{Store: db, Auth: fakeAuth{"google-a": "sub-a"}, Exchanger: fakeExchanger{"bon": "google-a"}}).Handler())
	defer srv.Close()
	c := &client{t: t, base: srv.URL}
	verifier := strings.Repeat("v", 64)
	var login struct {
		Token string `json:"token"`
	}
	if code := c.json("POST", "/v1/auth/code", map[string]string{"code": "bon", "verifier": verifier, "redirectUri": "http://127.0.0.1:41234"}, &login); code != 200 || login.Token == "" {
		t.Fatalf("connexion par code : %d", code)
	}
	for name, body := range map[string]map[string]string{
		"code refusé":        {"code": "mauvais", "verifier": verifier, "redirectUri": "http://127.0.0.1:41234"},
		"retour distant":     {"code": "bon", "verifier": verifier, "redirectUri": "http://evil.example:41234"},
		"retour sans port":   {"code": "bon", "verifier": verifier, "redirectUri": "http://127.0.0.1"},
		"vérificateur court": {"code": "bon", "verifier": "court", "redirectUri": "http://127.0.0.1:41234"},
	} {
		if code := c.json("POST", "/v1/auth/code", body, nil); code != 400 && code != 401 {
			t.Errorf("%s : %d", name, code)
		}
	}
	// Sans client de bureau configuré, la route le dit.
	bare := httptest.NewServer((&Server{Store: db, Auth: fakeAuth{}}).Handler())
	defer bare.Close()
	if code := (&client{t: t, base: bare.URL}).json("POST", "/v1/auth/code", map[string]string{"code": "bon", "verifier": verifier, "redirectUri": "http://127.0.0.1:41234"}, nil); code != 501 {
		t.Errorf("échange non configuré : %d", code)
	}
}

type fakeDiscoverer struct{ err error }

func (f fakeDiscoverer) Discover(context.Context) (auth.Discovery, error) {
	return auth.Discovery{AuthorizationEndpoint: "https://idp.example/authorize"}, f.err
}

// Le jeu apprend du serveur comment se connecter : rien n'est fixé dans le jeu.
func TestAuthConfig(t *testing.T) {
	get := func(id IdentityConfig) (int, map[string]any) {
		srv := httptest.NewServer((&Server{Identity: id}).Handler())
		defer srv.Close()
		var out map[string]any
		code := (&client{t: t, base: srv.URL}).do("GET", "/v1/auth/config", nil, &out)
		return code, out
	}
	code, out := get(IdentityConfig{Provider: fakeDiscoverer{}, Name: "Google", Scope: "openid", DesktopClientID: "desktop", AndroidClientID: "web"})
	desktop, _ := out["desktop"].(map[string]any)
	android, _ := out["android"].(map[string]any)
	if code != 200 || out["name"] != "Google" || desktop["clientId"] != "desktop" || desktop["authorizationEndpoint"] != "https://idp.example/authorize" ||
		desktop["scope"] != "openid" || android["serverClientId"] != "web" {
		t.Errorf("configuration : %d %v", code, out)
	}
	// Sans client de bureau ni Android : rien à proposer, mais pas d'erreur.
	if code, out := get(IdentityConfig{Provider: fakeDiscoverer{}, Name: "Auth0"}); code != 200 || out["desktop"] != nil || out["android"] != nil {
		t.Errorf("sans clients : %d %v", code, out)
	}
	if code, _ := get(IdentityConfig{Provider: fakeDiscoverer{err: context.DeadlineExceeded}, Name: "Google", DesktopClientID: "desktop"}); code != 502 {
		t.Errorf("fournisseur en panne : %d", code)
	}
}

// X-Forwarded-For n'est cru que d'un proxy déclaré.
func TestClientIP(t *testing.T) {
	s := &Server{TrustedProxies: []netip.Prefix{netip.MustParsePrefix("172.16.0.0/12")}}
	req := httptest.NewRequest("GET", "/", nil)
	req.Header.Set("X-Forwarded-For", "203.0.113.9, 198.51.100.7")
	req.RemoteAddr = "172.17.0.1:41234"
	if got := s.clientIP(req); got != "198.51.100.7" {
		t.Errorf("derrière le proxy : %s", got)
	}
	// Deux proxys de confiance en cascade : le client reste celui de gauche.
	req.Header.Set("X-Forwarded-For", "198.51.100.7, 172.18.0.5")
	if got := s.clientIP(req); got != "198.51.100.7" {
		t.Errorf("proxys en cascade : %s", got)
	}
	req.Header.Set("X-Forwarded-For", "203.0.113.9, 198.51.100.7")
	req.RemoteAddr = "203.0.113.50:5555"
	if got := s.clientIP(req); got != "203.0.113.50" {
		t.Errorf("connexion directe, en-tête forgé : %s", got)
	}
}
