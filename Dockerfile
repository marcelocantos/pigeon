FROM golang:1.27-alpine AS build
WORKDIR /src

# Build deps for libsodium's autotools chain + cgo, and git to fetch it.
RUN apk add --no-cache build-base autoconf automake libtool bash pkgconf git

# Build the vendored static libsodium that cwire links against. The
# build context carries no submodule (.dockerignore): c/vendor/pins.sh
# fetches libsodium by its pinned commit and checks it out exactly.
# Cached when the pin and the build scripts are unchanged.
COPY c/vendor/build.sh c/vendor/pins.sh c/vendor/pins.txt c/vendor/
RUN bash c/vendor/build.sh libsodium
ENV PKG_CONFIG_PATH=/src/c/vendor/build/lib/pkgconfig

COPY go.mod go.sum ./
RUN go mod download

COPY *.go agents-guide.md ./
COPY crypto/ crypto/
COPY protocol/ protocol/
COPY qr/ qr/
COPY cwire/ cwire/
COPY internal/ internal/
COPY c/src/ c/src/
COPY c/include/ c/include/
COPY dist/ dist/
COPY cmd/pigeon/ cmd/pigeon/

# VERSION / COMMIT are injected by CI (`flyctl deploy --build-arg`) so
# GET /status and --version report what is actually running. Local
# docker builds default to "dev" with an empty commit.
ARG VERSION=dev
ARG COMMIT=
RUN CGO_ENABLED=1 go build \
    -ldflags "-X main.version=${VERSION} -X github.com/marcelocantos/pigeon.Commit=${COMMIT}" \
    -o /pigeon ./cmd/pigeon

FROM alpine:3.21
RUN apk add --no-cache ca-certificates && mkdir -p /data/certmagic
COPY --from=build /pigeon /pigeon
EXPOSE 443/udp 443/tcp 4433/udp 4434/tcp
CMD ["/pigeon"]
