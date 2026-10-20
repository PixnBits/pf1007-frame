# Simulator build image, rebuildable from public inputs (see frame.Dockerfile).
FROM debian:bookworm@sha256:6ebd97fa83deb272194a2cf015b3d26a4d538e9ad3a7a79d544c8af5b0a01443
COPY snapshot.sources /etc/apt/sources.list.d/debian.sources
RUN apt-get update && apt-get install -y --no-install-recommends \
        gcc=4:12.2.0-3 \
        gcc-12=12.2.0-14+deb12u1 \
        libc6-dev=2.36-9+deb12u14 \
        make=4.3-4.1 \
        pkg-config=1.8.1-1 \
        cmake=3.25.1-1 \
        libsdl2-dev=2.26.5+dfsg-1 \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
