# The image in which firmware-image.yml builds the firmware (docs/checks.md,
# Firmware image trial). Build it with the tools directory as context. Only
# setup-idf.sh and llvm-version enter the image from there. The firmware
# sources come from a checkout that is mounted at run time.
FROM ubuntu:24.04

RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      ca-certificates git wget patch flex bison gperf python3 python3-pip python3-venv \
      cmake ninja-build libffi-dev libssl-dev dfu-util libusb-1.0-0 build-essential \
      ccache llvm-18 zstd unzip file \
    && rm -rf /var/lib/apt/lists/*

# Do not move ESP-IDF after this step: its Python environment contains absolute
# paths. At run time, check-firmware-image.sh links the checkout's .esp to this
# installation.
WORKDIR /opt/biblionaut
COPY setup-idf.sh tools/
RUN tools/setup-idf.sh \
    && rm -rf .esp/tools/dist /root/.cache/pip

# The Eegoread A4 build needs an assembler for SPARC, which comes from Ubuntu's
# llvm-18. clang-tidy has the version that llvm-version names, as in the other
# CI jobs. Its layer comes after ESP-IDF's, so that Docker does not install
# ESP-IDF again for a new version.
ENV PATH="/usr/lib/llvm-18/bin:${PATH}"
COPY llvm-version tools/
RUN version="$(cat tools/llvm-version)" \
    && wget -qO /etc/apt/keyrings/llvm.asc https://apt.llvm.org/llvm-snapshot.gpg.key \
    && echo "deb [signed-by=/etc/apt/keyrings/llvm.asc] https://apt.llvm.org/noble/ llvm-toolchain-noble-$version main" \
        > /etc/apt/sources.list.d/llvm.list \
    && apt-get update \
    && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends "clang-tidy-$version" \
    && rm -rf /var/lib/apt/lists/* \
    && "clang-tidy-$version" --version && llvm-mc --version && llvm-objcopy --version
