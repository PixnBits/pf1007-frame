# pf1007-build:latest has the armhf cross compiler and no CMake.
# libjpeg-turbo 3.2.0 is built with CMake, so the frame image adds it.
# mbedtls 3.6.7 is shipped as a .tar.bz2, so the image also adds bzip2.
FROM pf1007-build:latest
USER root
RUN apt-get update && apt-get install -y --no-install-recommends cmake bzip2 \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
