# Multi-stage build for optimal size and clean environment
FROM ubuntu:22.04 AS builder

# Set non-interactive mode for apt
ENV DEBIAN_FRONTEND=noninteractive

# Install build dependencies
RUN apt-get update && apt-get install -y \
    build-essential \
    cmake \
    git \
    libssl-dev \
    zlib1g-dev \
    pkg-config \
    ninja-build \
    && rm -rf /var/lib/apt/lists/*

# Set working directory
WORKDIR /app

# Copy source files
COPY . .

# Create build directory and configure
RUN mkdir -p build && cd build && \
    cmake -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_COMPILER=g++ \
    -DCMAKE_C_COMPILER=gcc \
    ..

# Build the project
RUN cd build && ninja -j$(nproc)

# Final stage - build artifacts only
FROM scratch AS artifacts

# Copy built binary and any other artifacts
COPY --from=builder /app/build/bash_hero_service /bash_hero_service

# Multi-stage build complete - use builder stage as default
FROM builder AS default

# Set working directory
WORKDIR /app/build

# Default command shows build artifacts
CMD ["ls", "-la", "/app/build"]