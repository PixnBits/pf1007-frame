# Emulator image for the on-host known-answer test of the ARMv7 SHA-256 code.
# Same pinned base image and apt snapshot as frame.Dockerfile. Run with
# --network none; it only executes the static armhf test binary.
FROM debian:bookworm@sha256:6ebd97fa83deb272194a2cf015b3d26a4d538e9ad3a7a79d544c8af5b0a01443
COPY snapshot.sources /etc/apt/sources.list.d/debian.sources
RUN apt-get update && apt-get install -y --no-install-recommends \
        qemu-user=1:7.2+dfsg-7+deb12u18+b3 \
    && rm -rf /var/lib/apt/lists/*
