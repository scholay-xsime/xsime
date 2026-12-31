FROM golang:1.27-alpine AS build
WORKDIR /src
# Builders in mainland China set GOPROXY=https://goproxy.cn,direct (in .env for compose, or with --build-arg).
ARG GOPROXY=https://proxy.golang.org,direct
ENV GOPROXY=${GOPROXY}
COPY go.mod go.sum ./
RUN go mod download
COPY . .
ARG VERSION=dev
RUN CGO_ENABLED=0 go build -trimpath \
    -ldflags "-s -w -X github.com/scholay-xsime/xsime/server/internal/site.Version=${VERSION}" \
    -o /out/xsime-server ./cmd/xsime-server

FROM alpine:3.22
RUN apk add --no-cache ca-certificates \
    && adduser -D -u 10001 xsime \
    && mkdir /data && chown xsime /data
COPY --from=build /out/xsime-server /usr/local/bin/xsime-server
USER xsime
ENV XSIME_DATA_DIR=/data XSIME_LISTEN=:8080
VOLUME /data
EXPOSE 8080
HEALTHCHECK --interval=30s --timeout=3s CMD wget -qO- http://127.0.0.1:8080/healthz || exit 1
ENTRYPOINT ["/usr/local/bin/xsime-server"]
