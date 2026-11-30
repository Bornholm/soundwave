package api

import (
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"io"
	"math/rand/v2"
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
		Total   int           `json:"total"`
	}
	for query, want := range map[string]int{
		"": 1, "continent=EU": 1, "continent=AS": 0, "country=FR": 1, "country=BE": 0,
		"ship=2": 1, "ship=0": 0, "difficulty=1": 0, "rules=1": 0, "rules=2": 1,
	} {
		var got board
		if code := b.do("GET", "/v1/boards/"+neon+"?"+query, nil, &got); code != 200 || len(got.Entries) != want || got.Total != want {
			t.Errorf("classement %q : %d, %d entrées et total %d au lieu de %d", query, code, len(got.Entries), got.Total, want)
		}
	}
	var beyond board
	if a.do("GET", "/v1/boards/"+neon+"?offset=10&limit=10", nil, &beyond); len(beyond.Entries) != 0 || beyond.Total != 1 || beyond.Me == nil {
		t.Errorf("page au-delà du classement : %+v", beyond)
	}
	var got board
	a.do("GET", "/v1/boards/"+neon, nil, &got)
	if got.Me == nil || got.Me.Name != "Willou" || got.Me.Score != 1231 || got.Me.Country != "FR" {
		t.Errorf("place du joueur : %+v", got.Me)
	}

	// Partitions : un morceau connu, une partition qui ne correspond pas à son empreinte.
	fp := fingerprint(1, 0)
	if code := b.json("PUT", "/v1/songs/"+neon+"/partition", songUpload{partition, fp, ""}, nil); code != 204 {
		t.Errorf("partition connue : %d", code)
	}
	garbage := []byte("pas une partition")
	gsum := sha256.Sum256(garbage)
	if code := b.json("PUT", "/v1/songs/"+hex.EncodeToString(gsum[:])+"/partition", songUpload{garbage, fp, ""}, nil); code != 422 {
		t.Errorf("partition invalide : %d", code)
	}
	if code := b.json("PUT", "/v1/songs/"+neon+"/partition", songUpload{garbage, fp, ""}, nil); code != 400 {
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

type songUpload struct {
	Partition   []byte `json:"partition"`
	Fingerprint []byte `json:"fingerprint"`
	Title       string `json:"title"`
}

// fingerprint fabrique une empreinte de 960 valeurs : même graine, même
// morceau ; `noise` est la part de bits changés, comme un autre encodage.
func fingerprint(seed uint64, noise float64) []byte {
	base := rand.New(rand.NewPCG(seed, seed))
	flip := rand.New(rand.NewPCG(seed+1000, uint64(noise*1e6)))
	out := make([]byte, 4*960)
	for i := 0; i < 960; i++ {
		v := base.Uint32()
		for b := 0; b < 32; b++ {
			if flip.Float64() < noise {
				v ^= 1 << b
			}
		}
		binary.LittleEndian.PutUint32(out[4*i:], v)
	}
	return out
}

// anyPartition accepte toute partition, longue de trois minutes : les
// morceaux du joueur se testent sans vrais fichiers.
type anyPartition struct{}

func (anyPartition) Replay(context.Context, []byte, []byte) (verify.Result, error) {
	return verify.Result{}, verify.ErrRejected
}

func (anyPartition) Partition(context.Context, []byte) (verify.PartitionInfo, error) {
	return verify.PartitionInfo{OK: true, Duration: 180}, nil
}

// Un même morceau du joueur, sous deux encodages, n'a qu'une partition de
// référence ; un autre morceau en a une à lui.
func TestCustomSongs(t *testing.T) {
	ctx := context.Background()
	db, err := store.Open(ctx, filepath.Join(t.TempDir(), "test.sqlite"))
	if err != nil {
		t.Fatal(err)
	}
	defer db.Close()
	srv := httptest.NewServer((&Server{Store: db, Auth: fakeAuth{"a": "sub-a", "b": "sub-b"}, Replayer: anyPartition{}, AdminToken: "admin"}).Handler())
	defer srv.Close()
	login := func(token string) *client {
		c := &client{t: t, base: srv.URL}
		var out struct {
			Token string `json:"token"`
		}
		c.json("POST", "/v1/auth/token", map[string]string{"idToken": token}, &out)
		c.token = out.Token
		return c
	}
	a, b := login("a"), login("b")
	hashOf := func(p []byte) string {
		sum := sha256.Sum256(p)
		return hex.EncodeToString(sum[:])
	}
	mp3, m4a, other := []byte("partition du MP3"), []byte("partition du M4A"), []byte("autre morceau")

	// Sans connexion, pas de reconnaissance : une empreinte dit ce qu'on écoute.
	anon := &client{t: t, base: srv.URL}
	if code := anon.json("POST", "/v1/songs/match", map[string]any{"fingerprint": fingerprint(1, 0), "duration": 180}, nil); code != 401 {
		t.Errorf("reconnaissance sans compte : %d", code)
	}
	if code := a.json("POST", "/v1/songs/match", map[string]any{"fingerprint": fingerprint(1, 0), "duration": 180}, nil); code != 404 {
		t.Errorf("morceau encore inconnu : %d", code)
	}
	if code := a.json("PUT", "/v1/songs/"+hashOf(mp3)+"/partition", songUpload{mp3, fingerprint(1, 0), "  Artiste\n - Titre "}, nil); code != 201 {
		t.Fatalf("premier envoi : %d", code)
	}
	if code := a.json("PUT", "/v1/songs/"+hashOf(mp3)+"/partition", songUpload{mp3, []byte("court"), ""}, nil); code != 400 {
		t.Errorf("empreinte illisible : %d", code)
	}
	// Le même morceau, autre encodage : la référence existe déjà.
	var conflict struct {
		Code      string        `json:"code"`
		Reference songReference `json:"reference"`
	}
	if code := b.json("PUT", "/v1/songs/"+hashOf(m4a)+"/partition", songUpload{m4a, fingerprint(1, 0.04), "Autre titre"}, &conflict); code != 409 ||
		conflict.Code != "reference_exists" || conflict.Reference.Hash != hashOf(mp3) || conflict.Reference.Title != "Artiste - Titre" {
		t.Errorf("second encodage : %d %+v", code, conflict)
	}
	var ref songReference
	if code := b.json("POST", "/v1/songs/match", map[string]any{"fingerprint": fingerprint(1, 0.04), "duration": 183}, &ref); code != 200 || ref.Hash != hashOf(mp3) {
		t.Errorf("reconnaissance : %d %+v", code, ref)
	}
	// Un autre morceau de même durée n'est pas confondu ; trop loin en durée, pas comparé.
	if code := b.json("POST", "/v1/songs/match", map[string]any{"fingerprint": fingerprint(2, 0), "duration": 180}, nil); code != 404 {
		t.Errorf("autre morceau reconnu : %d", code)
	}
	if code := b.json("POST", "/v1/songs/match", map[string]any{"fingerprint": fingerprint(1, 0), "duration": 240}, nil); code != 404 {
		t.Errorf("durée trop différente : %d", code)
	}
	if code := b.json("PUT", "/v1/songs/"+hashOf(other)+"/partition", songUpload{other, fingerprint(2, 0), ""}, nil); code != 201 {
		t.Errorf("autre morceau : %d", code)
	}

	// Modération : renommer, retirer ; jamais un morceau livré.
	admin := &client{t: t, base: srv.URL, token: "admin"}
	if code := admin.json("PATCH", "/v1/admin/songs/"+hashOf(mp3), map[string]string{"title": "Titre corrigé"}, nil); code != 204 {
		t.Errorf("renommage : %d", code)
	}
	var song store.Song
	a.do("GET", "/v1/songs/"+hashOf(mp3), nil, &song)
	if song.Title != "Titre corrigé" {
		t.Errorf("titre après renommage : %q", song.Title)
	}
	if code := admin.do("DELETE", "/v1/admin/songs/"+hashOf(mp3), nil, nil); code != 204 {
		t.Errorf("retrait : %d", code)
	}
	if code := b.json("POST", "/v1/songs/match", map[string]any{"fingerprint": fingerprint(1, 0.04), "duration": 180}, nil); code != 404 {
		t.Errorf("morceau retiré encore reconnu : %d", code)
	}
	if code := admin.do("DELETE", "/v1/admin/songs/"+hashOf(mp3), nil, nil); code != 404 {
		t.Errorf("second retrait : %d", code)
	}
}

// GET /v1/songs : bornes de la pagination, empreintes en hexadécimal, et
// POST /v1/songs/stats sur des empreintes données.
func TestListSongs(t *testing.T) {
	ctx := context.Background()
	db, err := store.Open(ctx, filepath.Join(t.TempDir(), "test.sqlite"))
	if err != nil {
		t.Fatal(err)
	}
	defer db.Close()
	srv := httptest.NewServer((&Server{Store: db, Auth: fakeAuth{"a": "sub-a"}, Replayer: anyPartition{}}).Handler())
	defer srv.Close()
	a := &client{t: t, base: srv.URL}
	var login struct {
		Token string `json:"token"`
	}
	a.json("POST", "/v1/auth/token", map[string]string{"idToken": "a"}, &login)
	a.token = login.Token
	partition := []byte("partition perso")
	sum := sha256.Sum256(partition)
	hash := hex.EncodeToString(sum[:])
	if code := a.json("PUT", "/v1/songs/"+hash+"/partition", songUpload{partition, fingerprint(9, 0), "Artiste - Titre"}, nil); code != 201 {
		t.Fatalf("envoi du morceau : %d", code)
	}
	// Une course, écrite directement : le vérificateur factice n'en accepte pas.
	if _, err := db.SubmitRun(ctx, store.Run{PlayerID: 1, SongHash: sum[:], Rules: 1, Difficulty: 2, Score: 100, Time: 60, Rank: 1, Racers: 4, Detail: "{}", Journal: []byte{0}}, time.Now()); err != nil {
		t.Fatal(err)
	}
	type listing struct {
		Songs []struct {
			Hash    string `json:"hash"`
			Title   string `json:"title"`
			Players int    `json:"players"`
			LastRun int64  `json:"lastRun"`
		} `json:"songs"`
		Total int `json:"total"`
	}
	var got listing
	if code := a.do("GET", "/v1/songs?q="+strings.Repeat("x", 100)+"&limit=999&offset=-5", nil, &got); code != 200 || got.Total != 0 {
		t.Errorf("recherche trop longue : %d %+v", code, got)
	}
	if code := a.do("GET", "/v1/songs?limit=999&offset=-5&sort=inconnu", nil, &got); code != 200 || got.Total != 1 || len(got.Songs) != 1 ||
		got.Songs[0].Hash != hash || got.Songs[0].Title != "Artiste - Titre" || got.Songs[0].Players != 1 || got.Songs[0].LastRun == 0 {
		t.Errorf("liste : %d %+v", code, got)
	}
	var stats struct {
		Stats []struct {
			Hash    string `json:"hash"`
			Players int    `json:"players"`
		} `json:"stats"`
	}
	if code := a.json("POST", "/v1/songs/stats", map[string]any{"hashes": []string{hash}}, &stats); code != 200 || len(stats.Stats) != 1 || stats.Stats[0].Players != 1 {
		t.Errorf("statistiques : %d %+v", code, stats)
	}
	if code := a.json("POST", "/v1/songs/stats", map[string]any{"hashes": []string{"pas une empreinte"}}, nil); code != 400 {
		t.Errorf("empreinte invalide : %d", code)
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
