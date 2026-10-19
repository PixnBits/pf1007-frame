# Toolchain image for the armhf frame build.
# The base is the local image id below, tagged pf1007-frame-base:<id> so a retag of
# pf1007-frame-build:latest cannot move this branch. make frame checks the id.
# This file does not apt-get. make frame tags the result from the sha256 of this file
# and does not use the tag pf1007-frame-build:latest.
# Recorded from that image (dpkg-query -W):
#   gcc-arm-linux-gnueabihf 4:12.2.0-3 (gcc 12.2.0, Debian 12.2.0-14)
#   binutils-arm-linux-gnueabihf 2.40-2
#   libc6-dev-armhf-cross 2.36-8cross1
#   cmake 3.25.1-1
# bzip2 is not installed. tools/build_mbedtls.sh extracts the vendored
# .tar.bz2 with python3's bz2 module, which is in the base image.
FROM pf1007-frame-base:8b71d0ceb2d0301aec151513abaa3965c78cc64db55d7cb0673177cca1c4258d
USER root
WORKDIR /src
