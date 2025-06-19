FROM ubuntu:22.04 AS builder

ENV DEBIAN_FRONTEND=noninteractive

# Install specific versions to avoid conflicts
RUN apt-get update && apt-get install -y \
    build-essential \
    cmake \
    git \
    libssl3 \
    libssl-dev \
    openssl \
    zlib1g-dev \
    pkg-config \
    ninja-build \
    liblxc-dev \
    liburing-dev \
    libargon2-dev \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

# Set OpenSSL environment
ENV OPENSSL_ROOT_DIR=/usr
ENV OPENSSL_LIBRARIES=/usr/lib/x86_64-linux-gnu

WORKDIR /app

COPY . .

RUN mkdir -p build && cd build && \
    cmake -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_COMPILER=g++ \
    -DCMAKE_C_COMPILER=gcc \
    ..

RUN cd build && ninja -j$(nproc)

FROM scratch AS artifacts

COPY --from=builder /app/build/bash_hero_service /bash_hero_service

FROM builder AS default

WORKDIR /app/build

CMD ["ls", "-la", "/app/build"]