# Cross toolchain for the LinHT (glibc 2.39 = Ubuntu 24.04 = NXP scarthgap image)
FROM ubuntu:24.04
RUN apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends \
      crossbuild-essential-arm64 cmake ninja-build pkg-config git ca-certificates \
      python3-pip python3-mako python3-yaml python3-packaging bison flex >/dev/null && \
    pip3 install --break-system-packages -q meson==1.6.1 && rm -rf /var/lib/apt/lists/*
