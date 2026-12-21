# The relay image (🎯T97.6).
#
# - Base images are pinned by digest; the tag beside each digest is for
#   the reader. Move a pin by resolving the new tag's digest
#   (`docker buildx imagetools inspect <tag>`) and changing both.
# - The relay runs as the distroless "nonroot" user (65532) from a
#   static binary, in an image with no shell, package manager or other
#   tools, and writes only to its certificate volume (/data/certmagic),
#   so the root filesystem can be mounted read-only.
# - It binds UDP 443 (WebTransport), UDP 4433 (raw QUIC), TCP 443
#   (HTTPS /health and ACME TLS-ALPN-01) and TCP 4434 (datagram tunnel).
#   Ports below 1024 need CAP_NET_BIND_SERVICE: the binary carries it as
#   a file capability (setcap below), so it gets that one capability and
#   no other. Port mapping cannot replace it on Fly.io, which does not
#   rewrite UDP ports, so UDP 443 must be bound inside the machine.

# golang:1.27.5-alpine3.25 (go.mod's toolchain). 1.27.5 publishes no
# alpine3.23 image; 1.27.5-alpine is this 3.25 index.
FROM golang:1.27.5-alpine3.25@sha256:8a75a689dd0c842764e6df05ff6d8a06fd2c2824f3668352f747bef28e6b39fa AS build
WORKDIR /src

# Build deps for libsodium's autotools chain + cgo, git to fetch it, and
# libcap for setcap. Package versions follow the Alpine 3.25 branch (its
# signed index); they are build-time only and never reach the image.
RUN apk add --no-cache build-base autoconf automake libtool bash pkgconf git libcap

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
#
# Statically linked against musl and libsodium (netgo/osusergo keep the
# resolver and user lookup in Go), so the runtime image needs no libc.
ARG VERSION=dev
ARG COMMIT=
# 🎯T97.5: a static position-independent executable, with full RELRO and a
# non-executable stack. scripts/check-hardening.py inspects the built file
# (ci.yml: hardening).
RUN CGO_ENABLED=1 go build -trimpath -buildmode=pie -tags netgo,osusergo \
    -ldflags "-linkmode external -extldflags '-static-pie -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack' -X main.version=${VERSION} -X github.com/marcelocantos/pigeon.Commit=${COMMIT}" \
    -o /pigeon ./cmd/pigeon \
 && setcap cap_net_bind_service=+ep /pigeon \
 && mkdir -p /rootfs/data/certmagic

# gcr.io/distroless/static-debian13:nonroot: CA certificates, tzdata,
# /etc/passwd with nonroot (65532); no shell.
FROM gcr.io/distroless/static-debian13:nonroot@sha256:8ce6dd87e9823c5b48dcfb2c8604714ccb351ce59607327bcc4957448da279b5
COPY --from=build /pigeon /pigeon
COPY --from=build --chown=65532:65532 /rootfs/data /data
USER 65532:65532
EXPOSE 443/udp 443/tcp 4433/udp 4434/tcp
CMD ["/pigeon"]
