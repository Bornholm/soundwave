# syntax=docker/dockerfile:1
# Construit depuis la racine du dépôt : le vérificateur se compile à partir
# des sources de la simulation du jeu.
#   docker build -f server/misc/docker/Dockerfile .

# 1. Vérificateur C++, lié en statique.
FROM alpine:3.22 AS verify
RUN apk add --no-cache g++ make cmake linux-headers
WORKDIR /src
COPY src ./src
COPY tools/verify.cpp ./tools/verify.cpp
COPY tools/determinism ./tools/determinism
RUN cmake -S tools/determinism -B /build -DCMAKE_EXE_LINKER_FLAGS=-static \
 && cmake --build /build --target verify -j "$(nproc)"

# 2. Serveur Go statique (SQLite pur Go, sans CGO).
FROM golang:1.27.1 AS server
WORKDIR /src/server
COPY server/go.mod server/go.sum ./
RUN --mount=type=cache,target=/go/pkg/mod go mod download
COPY server ./
ARG VERSION=docker
RUN --mount=type=cache,target=/go/pkg/mod --mount=type=cache,target=/root/.cache/go-build \
    CGO_ENABLED=0 go build -trimpath -ldflags "-w -s -X main.version=${VERSION}" -o /out/soundwave-server ./cmd/server

# 3. Image d'exécution minimale.
FROM alpine:3.22
RUN apk add --no-cache ca-certificates tzdata \
 && adduser -D -H -u 10001 soundwave \
 && mkdir -p /data && chown soundwave /data
COPY --from=verify /build/verify /usr/local/bin/soundwave-verify
COPY --from=server /out/soundwave-server /usr/local/bin/soundwave-server
COPY assets/partitions /usr/share/soundwave/partitions
ENV SW_DATABASE=/data/soundwave.sqlite \
    SW_VERIFIER=/usr/local/bin/soundwave-verify \
    SW_PARTITIONS=/usr/share/soundwave/partitions \
    PORT=5000 \
    TZ=Europe/Paris
USER soundwave
VOLUME /data
EXPOSE 5000
CMD ["/usr/local/bin/soundwave-server"]
