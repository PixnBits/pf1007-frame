# pf1007-build:latest has the armhf cross compiler and no CMake.
# libjpeg-turbo 3.2.0 is built with CMake, so the frame image adds it.
FROM pf1007-build:latest
USER root
RUN apt-get update && apt-get install -y --no-install-recommends cmake \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
