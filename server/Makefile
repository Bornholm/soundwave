SHELL := /bin/bash

GIT_VERSION ?= $(shell git describe --tags --abbrev=8 --always 2>/dev/null || echo dev)

DOKKU_APP ?= soundwave
DOKKU_HOST ?= dokku@dokku.example.org

.PHONY: build
build:
	CGO_ENABLED=0 go build -trimpath -ldflags "-w -s -X main.version=$(GIT_VERSION)" -o bin/soundwave-server ./cmd/server

# Les tests rejouent une vraie course avec le vérificateur du jeu.
.PHONY: test
test: ../build/verify
	go test ./...

../build/verify:
	cmake --build ../build --target verify

.PHONY: run
run: .env build ../build/verify
	( set -o allexport && source .env && set +o allexport && bin/soundwave-server )

.PHONY: docker-image
docker-image:
	docker build -f misc/docker/Dockerfile --build-arg VERSION=$(GIT_VERSION) -t soundwave-server:$(GIT_VERSION) ..

# Déploiement Dokku : pousse la révision courante du dépôt entier, le
# vérificateur se compilant à partir des sources du jeu.
.PHONY: dokku-deploy
dokku-deploy:
	git push --atomic $(DOKKU_HOST):$(DOKKU_APP) $(shell git rev-parse HEAD):refs/heads/main --force

.PHONY: purge
purge:
	rm -f soundwave.sqlite* bin/soundwave-server

.env:
	cp .env.dist .env
