FROM debian:bookworm
RUN apt-get update && apt-get install -y --no-install-recommends \
        gcc make pkg-config cmake libsdl2-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
