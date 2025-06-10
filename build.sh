#!/bin/bash
set -e

echo "Building project in Docker..."
docker build -t bash-hero-builder .

echo "Extracting artifacts..."
mkdir -p dist
docker run --rm -v $(pwd)/dist:/output bash-hero-builder \
    sh -c "cp /app/build/bash_hero_service /output/ && \
           cp -r /app/build/usockets /output/ 2>/dev/null || true"

echo "Build complete! Artifacts in ./dist/"
ls -la dist/