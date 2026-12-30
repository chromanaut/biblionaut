# Build with the tools directory as context. Only the version files below
# enter the image. The firmware sources come from the checkout at run time.
FROM ubuntu:24.04

RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      ca-certificates git wget patch flex bison gperf python3 python3-pip python3-venv \
      cmake ninja-build libffi-dev libssl-dev dfu-util libusb-1.0-0 build-essential \
      ccache llvm-18 zstd unzip file \
    && rm -rf /var/lib/apt/lists/*

# Keep the SDK at its installation path. The Python environment contains
# absolute paths, and the checkout links .esp here at run time.
WORKDIR /opt/biblionaut
COPY setup-idf.sh tools/
RUN tools/setup-idf.sh \
    && rm -rf .esp/tools/dist /root/.cache/pip

# The Eegoread assembler comes from Ubuntu. clang-tidy follows the same
# version pin as the native jobs and can change without rebuilding the SDK.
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
