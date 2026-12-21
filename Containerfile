# syntax=docker/dockerfile:1
# ============================================================
# vote-backend Containerfile
# Multi-stage build for a rootless Podman container
# ============================================================

# ----------------------------------------------------------
# Stage 1 – Dependencies
#
# This stage depends on the dependency manifest only (vcpkg.json plus the
# overlay ports), never on src/, include/ or tests/. That is what makes it
# cacheable: a change to the project sources re-runs stage 2 and leaves this
# stage - by far the expensive one, since it compiles drogon and the rest of
# the dependency set - untouched. Builders that support a remote layer cache
# (e.g. `docker buildx --cache-to type=gha`) therefore restore it across runs
# instead of recompiling it.
# ----------------------------------------------------------
FROM docker.io/silkeh/clang:22-trixie AS deps

RUN <<EOF cat > /etc/apt/sources.list.d/debian-backports.sources
Types: deb deb-src
URIs: http://deb.debian.org/debian
Suites: trixie-backports
Components: main
Enabled: yes
Signed-By: /usr/share/keyrings/debian-archive-keyring.gpg
EOF

# Install build tools and runtime dependencies
RUN apt-get update && apt-get install -t trixie-backports -y --no-install-recommends \
    git \
    curl \
    zip \
    unzip \
    tar \
    cmake \
    ninja-build \
    pkg-config \
    libssl-dev \
    libpq-dev \
    zlib1g-dev \
    lzip \
    bison \
    flex \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src

# vcpkg resolves versions from git history at the "builtin-baseline" commit in
# vcpkg.json, so the image needs a real clone containing that commit. A COPY of
# the submodule is not enough: its .git is a pointer into the superproject.
ENV VCPKG_ROOT=/src/vcpkg
COPY vcpkg.json ./
RUN git clone https://github.com/microsoft/vcpkg.git "${VCPKG_ROOT}" \
 && baseline="$(sed -n 's/.*"builtin-baseline"[[:space:]]*:[[:space:]]*"\([0-9a-f]\{40\}\)".*/\1/p' vcpkg.json)" \
 && test -n "$baseline" \
 && git -C "${VCPKG_ROOT}" checkout "$baseline" \
 && "${VCPKG_ROOT}/bootstrap-vcpkg.sh"

COPY ports/ ./ports/

# vcpkg installs the manifest dependencies into a directory of its own so that
# stage 2 can build against them instead of running the install again. The
# location is also vcpkg's default in manifest mode (<manifest dir>/vcpkg_installed),
# so stage 2 finds them either way.
ENV VCPKG_INSTALLED_DIR=/src/vcpkg_installed \
    VCPKG_OVERLAY_PORTS=/src/ports

# Compiled vcpkg packages are cached here. In CI this directory is a host
# folder mounted with `podman build --volume`; locally it is just an empty dir.
ENV VCPKG_DEFAULT_BINARY_CACHE=/vcpkg-bin
RUN mkdir -p "${VCPKG_DEFAULT_BINARY_CACHE}"

# --clean-after-build drops the per-package build trees again: they are only
# needed to produce vcpkg_installed, and keeping them would make this layer (and
# therefore the cached image) needlessly large. The bootstrap leaves the binary
# at ${VCPKG_ROOT}/vcpkg and does not touch PATH, so it is invoked by path.
RUN --mount=type=cache,target=/src/vcpkg/downloads \
    "${VCPKG_ROOT}/vcpkg" install --triplet x64-linux --clean-after-build

# ----------------------------------------------------------
# Stage 2 – Build the project
# ----------------------------------------------------------
FROM deps AS build

# Build release binary with clang
ENV CXX=clang++

COPY CMakeLists.txt CMakePresets.json ./
COPY src/ ./src/
COPY include/ ./include/
COPY tests/ ./tests/

# VCPKG_MANIFEST_INSTALL=OFF: stage 1 already installed the dependencies into
# VCPKG_INSTALLED_DIR, so the configure step only has to find them. Letting
# vcpkg reinstall here is what the split above exists to avoid.
RUN --mount=type=cache,target=/src/vcpkg/downloads \
    cmake --preset ninja-multi-vcpkg \
          -DVCPKG_MANIFEST_INSTALL=OFF \
          -DVCPKG_INSTALLED_DIR=/src/vcpkg_installed \
    && cmake --build --preset ninja-vcpkg-release

# ----------------------------------------------------------
# Stage 3 – Runtime
# ----------------------------------------------------------
FROM docker.io/library/debian:trixie-slim AS runtime

LABEL org.opencontainers.image.title="vote-backend" \
      org.opencontainers.image.description="RESTful voting backend built with Drogon" \
      org.opencontainers.image.source="https://github.com/peschke/vote-backend"

# Install only runtime libraries (curl is what the container health check
# uses, see the HEALTHCHECK below and HealthCmd in the app quadlet)
RUN apt-get update && apt-get install -y --no-install-recommends \
    libpq5 \
    libssl3 \
    zlib1g \
    ca-certificates \
    curl \
    && rm -rf /var/lib/apt/lists/*

# Create a non-root user for the container
RUN groupadd --gid 1001 appuser \
    && useradd --uid 1001 --gid appuser --shell /bin/false --create-home appuser

# Configuration directory
ARG CONF_DIR=/etc/vote
RUN mkdir -p ${CONF_DIR} && chown appuser:appuser ${CONF_DIR}

ARG STATIC_DIR=/static
RUN mkdir -p ${STATIC_DIR} && chown appuser:appuser ${STATIC_DIR}

# Copy release binary from builder
COPY --from=build /src/builds/ninja-multi-vcpkg/Release/main /usr/local/bin/vote-backend

# Copy default configuration
COPY config.json ${CONF_DIR}/config.json

# Drop privileges
USER appuser

# Expose the application port
EXPOSE 8848

# Health check (declared again as HealthCmd= in the app quadlet: an image
# built with the OCI manifest format keeps this in its history but not in its
# config, so the container needs it passed on the command line)
HEALTHCHECK --interval=30s --timeout=5s --retries=3 \
    CMD curl -f http://localhost:8848/health || exit 1

# Allow the config path to be overridden at runtime
ENV VOTE_BACKEND_CONFPATH=${CONF_DIR}

ENTRYPOINT ["vote-backend"]
