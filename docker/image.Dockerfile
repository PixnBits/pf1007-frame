# Toolchain image for the PF1007 boot files (kernel, U-Boot, FEL stub,
# busybox, iw, wpa_supplicant). Same debian:bookworm digest and the same
# snapshot.debian.org instant as docker/frame.Dockerfile. Every package
# named here is pinned. The compile step runs this image with --network none.
FROM debian:bookworm@sha256:6ebd97fa83deb272194a2cf015b3d26a4d538e9ad3a7a79d544c8af5b0a01443
COPY snapshot.sources /etc/apt/sources.list.d/debian.sources
RUN rm -f /etc/apt/sources.list \
    && apt-get update && apt-get install -y --no-install-recommends \
        gcc-arm-linux-gnueabihf=4:12.2.0-3 \
        gcc-12-arm-linux-gnueabihf=12.2.0-14cross1 \
        cpp-12-arm-linux-gnueabihf=12.2.0-14cross1 \
        libgcc-12-dev-armhf-cross=12.2.0-14cross1 \
        libgcc-s1-armhf-cross=12.2.0-14cross1 \
        binutils-arm-linux-gnueabihf=2.40-2 \
        libc6-dev-armhf-cross=2.36-8cross1 \
        libc6-armhf-cross=2.36-8cross1 \
        linux-libc-dev-armhf-cross=6.1.4-1cross1 \
        gcc=4:12.2.0-3 \
        gcc-12=12.2.0-14+deb12u1 \
        cpp=4:12.2.0-3 \
        cpp-12=12.2.0-14+deb12u1 \
        binutils=2.40-2 \
        libc6-dev=2.36-9+deb12u14 \
        make=4.3-4.1 \
        bc=1.07.1-3+b1 \
        bison=2:3.8.2+dfsg-1+b1 \
        flex=2.6.4-8.2 \
        gawk=1:5.2.1-2 \
        perl=5.36.0-7+deb12u4 \
        libssl-dev=3.0.22-1~deb12u1 \
        libgnutls28-dev=3.7.9-2+deb12u7 \
        uuid-dev=2.38.1-5+deb12u3 \
        u-boot-tools=2023.01+dfsg-2+deb12u3 \
        device-tree-compiler=1.6.1-4+b1 \
        cpio=2.13+dfsg-7.1 \
        xz-utils=5.4.1-1+deb12u2 \
        bzip2=1.0.8-5+b1 \
        patch=2.7.6-7 \
        kmod=30+20221128-1 \
        python3=3.11.2-1+b1 \
        python3-minimal=3.11.2-1+b1 \
        libpython3.11-stdlib=3.11.2-6+deb12u9 \
        python3-dev=3.11.2-1+b1 \
        python3-setuptools=66.1.1-1+deb12u2 \
        python3-pyelftools=0.29-1 \
        swig=4.1.0-0.2 \
        pkg-config=1.8.1-1 \
        e2fsprogs=1.47.0-2+b2 \
        fdisk=2.38.1-5+deb12u3 \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
