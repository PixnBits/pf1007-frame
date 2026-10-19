# Toolchain image for the armhf frame build, rebuildable from public inputs:
# the official debian:bookworm image pinned by digest, and apt from the
# snapshot.debian.org instant in snapshot.sources, with exact versions.
FROM debian:bookworm@sha256:6ebd97fa83deb272194a2cf015b3d26a4d538e9ad3a7a79d544c8af5b0a01443
COPY snapshot.sources /etc/apt/sources.list.d/debian.sources
RUN apt-get update && apt-get install -y --no-install-recommends \
        gcc-arm-linux-gnueabihf=4:12.2.0-3 \
        gcc-12-arm-linux-gnueabihf=12.2.0-14cross1 \
        cpp-12-arm-linux-gnueabihf=12.2.0-14cross1 \
        libgcc-12-dev-armhf-cross=12.2.0-14cross1 \
        libgcc-s1-armhf-cross=12.2.0-14cross1 \
        binutils-arm-linux-gnueabihf=2.40-2 \
        libc6-dev-armhf-cross=2.36-8cross1 \
        libc6-armhf-cross=2.36-8cross1 \
        linux-libc-dev-armhf-cross=6.1.4-1cross1 \
        cmake=3.25.1-1 \
        make=4.3-4.1 \
        python3-minimal=3.11.2-1+b1 \
        libpython3.11-stdlib=3.11.2-6+deb12u9 \
        python3=3.11.2-1+b1 \
        pkg-config=1.8.1-1 \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
