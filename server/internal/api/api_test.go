package api

import (
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"io"
	"net/http"
	"net/http/httptest"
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
	if code := a.json("POST", "/v1/auth/google", map[string]string{"idToken": "faux"}, nil); code != 401 {
		t.Fatalf("jeton refusé attendu, %d", code)
	}
	if code := a.json("POST", "/v1/auth/google", map[string]string{"idToken": "google-a"}, &login); code != 200 || !strings.HasPrefix(login.Player.Name, "Pilote") {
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
	if code := a.do("POST", "/v1/runs", bytes.NewReader(journal), &run); code != 200 || !run.Best || run.Position != 1 || run.Result.Score != 1039 || run.Result.Ship != 2 {
		t.Fatalf("course : %d %+v", code, run)
	}
	if code := a.do("POST", "/v1/runs", bytes.NewReader(journal), &run); code != 200 || run.Best {
		t.Errorf("la même course ne bat pas le record : %d %+v", code, run)
	}
	if code := a.do("POST", "/v1/runs", bytes.NewReader(journal[:len(journal)-5]), nil); code != 422 {
		t.Errorf("journal tronqué : %d", code)
	}
	if code := (&client{t: t, base: srv.URL}).do("POST", "/v1/runs", bytes.NewReader(journal), nil); code != 401 {
		t.Errorf("course sans connexion : %d", code)
	}

	// Classements : monde, continent, pays, vaisseau.
	b := &client{t: t, base: srv.URL}
	b.json("POST", "/v1/auth/google", map[string]string{"idToken": "google-b"}, &login)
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
	if got.Me == nil || got.Me.Name != "Willou" || got.Me.Score != 1039 || got.Me.Country != "FR" {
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

	// Administration, puis suppression du compte : ses scores disparaissent.
	if code := b.do("POST", "/v1/admin/players/1/ban", nil, nil); code != 401 {
		t.Errorf("administration sans jeton : %d", code)
	}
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

	// Page web de suppression.
	resp, _ = http.PostForm(srv.URL+"/compte/suppression", url.Values{"name": {"Willou"}, "contact": {"w@example.org"}})
	page, _ := io.ReadAll(resp.Body)
	resp.Body.Close()
	if resp.StatusCode != 200 || !strings.Contains(string(page), "Demande reçue") {
		t.Errorf("demande de suppression : %d", resp.StatusCode)
	}
}
