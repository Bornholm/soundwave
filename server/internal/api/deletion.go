package api

import (
	"errors"
	"html/template"
	"net/http"
	"strings"
	"time"
	"unicode/utf8"

	"github.com/bornholm/soundwave/server/internal/store"
)

// Page web de suppression de compte, que Google Play exige en plus de
// l'option du jeu. Avec le code de suppression que le jeu affiche, le compte
// est effacé aussitôt. Sans lui, la demande est gardée et traitée à la main,
// après vérification auprès du demandeur : un pseudo seul ne prouve pas que
// le compte est le sien.
var deletionTemplate = template.Must(template.New("page").Parse(`<!doctype html>
<html lang="fr"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Soundwave : supprimer son compte</title>
<style>body{font-family:system-ui,sans-serif;max-width:40rem;margin:2rem auto;padding:0 1rem;line-height:1.5;color:#111;background:#fff}
input,button{font:inherit;padding:.4rem .6rem;margin:.2rem 0}label{display:block;margin-top:.8rem}.error{color:#a00}</style></head>
<body>
<h1>Supprimer son compte Soundwave</h1>
{{if eq .Done "deleted"}}<p><strong>Compte supprimé.</strong> Le pseudo, le pays et tous les scores ont été effacés.</p>
{{else if eq .Done "requested"}}<p><strong>Demande reçue.</strong> Nous vérifions auprès de vous que le compte est bien le vôtre, puis l'effaçons sous 30 jours.</p>
{{else}}
{{if .Error}}<p class="error">{{.Error}}</p>{{end}}
<p>Le plus simple : dans le jeu, ouvrez <em>Options</em>, puis <em>Compte</em>, et choisissez <em>Supprimer mon compte</em>.</p>
<h2>Avec le code de suppression</h2>
<p>Le jeu l'affiche dans <em>Options</em>, <em>Compte</em>. Le compte est effacé aussitôt.</p>
<form method="post"><input type="hidden" name="mode" value="code">
<label>Pseudo <input name="name" required maxlength="16"></label>
<label>Code de suppression <input name="code" required maxlength="10" autocomplete="off"></label>
<p><button type="submit">Supprimer le compte</button></p></form>
<h2>Sans le jeu</h2>
<p>Indiquez votre pseudo et l'adresse e-mail du compte Google utilisé. Nous vérifions auprès de vous que le compte est le vôtre, puis l'effaçons sous 30 jours.</p>
<form method="post"><input type="hidden" name="mode" value="request">
<label>Pseudo <input name="name" required maxlength="16"></label>
<label>Adresse e-mail <input name="contact" type="email" required maxlength="120"></label>
<p><button type="submit">Demander la suppression</button></p></form>
{{end}}
<p>Données gardées par le classement : un identifiant de compte Google (sans nom ni adresse), le pseudo, le pays s'il a été choisi, et les meilleures courses avec leur journal de commandes.</p>
</body></html>`))

type deletionView struct {
	Done  string
	Error string
}

func (s *Server) deletionPage(w http.ResponseWriter, r *http.Request) {
	s.renderDeletion(w, http.StatusOK, deletionView{})
}

func (s *Server) renderDeletion(w http.ResponseWriter, status int, v deletionView) {
	w.Header().Set("Content-Type", "text/html; charset=utf-8")
	w.WriteHeader(status)
	deletionTemplate.Execute(w, v)
}

func (s *Server) deletionRequest(w http.ResponseWriter, r *http.Request) {
	if !s.limits.allow("deletion:"+s.clientIP(r), 10, time.Hour, s.now()) {
		s.renderDeletion(w, http.StatusTooManyRequests, deletionView{Error: "Trop de tentatives, réessayez dans une heure."})
		return
	}
	r.Body = http.MaxBytesReader(w, r.Body, 4<<10)
	if err := r.ParseForm(); err != nil {
		s.renderDeletion(w, http.StatusBadRequest, deletionView{Error: "Formulaire illisible."})
		return
	}
	name := strings.TrimSpace(r.PostForm.Get("name"))
	if name == "" || utf8.RuneCountInString(name) > 16 {
		s.renderDeletion(w, http.StatusBadRequest, deletionView{Error: "Pseudo requis."})
		return
	}
	switch r.PostForm.Get("mode") {
	case "code":
		err := s.Store.DeletePlayerByCode(r.Context(), name, strings.TrimSpace(r.PostForm.Get("code")))
		if errors.Is(err, store.ErrNotFound) {
			s.renderDeletion(w, http.StatusBadRequest, deletionView{Error: "Ce pseudo et ce code ne correspondent à aucun compte."})
			return
		} else if err != nil {
			internal(w, r, err)
			return
		}
		s.renderDeletion(w, http.StatusOK, deletionView{Done: "deleted"})
	case "request":
		contact := strings.TrimSpace(r.PostForm.Get("contact"))
		if !strings.Contains(contact, "@") || len(contact) > 120 {
			s.renderDeletion(w, http.StatusBadRequest, deletionView{Error: "Adresse e-mail requise."})
			return
		}
		if err := s.Store.AddDeletionRequest(r.Context(), name, contact, s.now()); err != nil {
			internal(w, r, err)
			return
		}
		s.renderDeletion(w, http.StatusOK, deletionView{Done: "requested"})
	default:
		s.renderDeletion(w, http.StatusBadRequest, deletionView{Error: "Formulaire illisible."})
	}
}
