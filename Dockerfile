FROM ubuntu:22.04 AS builder

ENV DEBIAN_FRONTEND=noninteractive

# Install specific versions to avoid conflicts
RUN apt-get update && apt-get install -y \
    build-essential=12.9ubuntu3 \
    cmake=3.22.1-1ubuntu1.22.04.2 \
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
    && rm -rf /var/lib/apt/lists/* \
    && apt-get clean

# Set OpenSSL environment
ENV OPENSSL_ROOT_DIR=/usr
ENV OPENSSL_LIBRARIES=/usr/lib/x86_64-linux-gnu

WORKDIR /app

COPY CMakeLists.txt ./
COPY src/ src/
COPY include/ include/
COPY config/ config/
COPY scripts/ scripts/
COPY systemd/ systemd/

RUN mkdir -p build && cd build && \
    cmake -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_COMPILER=g++ \
    -DCMAKE_C_COMPILER=gcc \
    -DCMAKE_CXX_FLAGS="-O3 -DNDEBUG" \
    -DCMAKE_INSTALL_PREFIX=/usr/local \
    -DCMAKE_FIND_ROOT_PATH=/usr/lib/x86_64-linux-gnu \
    ..

 RUN cd build && ninja -j$(nproc) -v

RUN strip build/bash_hero_service

FROM scratch AS artifacts

COPY --from=builder /app/build/bash_hero_service /bash_hero_service
COPY --from=builder /app/build/config/* /config/
COPY --from=builder /app/build/scripts/* /scripts/
COPY --from=builder /app/build/systemd/* /systemd/

# Development debug stage
FROM builder AS debug
WORKDIR /app/build
RUN apt-get update && apt-get install -y \
    gdb \
    valgrind \
    strace \
    && rm -rf /var/lib/apt/lists/*
CMD ["gdb", "./bash_hero_service"]

# Production runtime stage
FROM ubuntu:22.04 AS runtime
RUN apt-get update && apt-get install -y \
    libssl3 \
    liburing2 \
    libargon2-1 \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && groupadd -r appuser && useradd -r -g appuser appuser
COPY --from=builder /app/build/bash_hero_service /usr/local/bin/
USER appuser
EXPOSE 8080
CMD ["/usr/local/bin/bash_hero_service"]

# Default stage (for development)
FROM builder AS default
WORKDIR /app/build
COPY --from=artifacts /* ./
CMD ["ls", "-la", "/app/build"]