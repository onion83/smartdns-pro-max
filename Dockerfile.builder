# Fully dynamic-linked smartdns (musl) — works for BOTH linux/amd64 and linux/arm64.
# All dependencies linked dynamically: libssl, libcrypto, libcurl, musl libc.
# UI plugin (smartdns_ui.so) loads via dlopen() — works out of the box.
#
# Architecture selection (TARGETARCH):
#   - buildx: set automatically, just pass --platform linux/amd64 or linux/arm64
#   - legacy builder (DOCKER_BUILDKIT=0): TARGETARCH is NOT set automatically,
#     REQUIRED: --build-arg TARGETARCH=amd64 (or arm64)
#
# Prerequisite: Build the base builder image ONCE per architecture:
#   amd64: docker buildx build -f Dockerfile.builder-base --platform linux/amd64 \
#            -t smartdns-builder-amd64-base .
#   arm64: docker buildx build -f Dockerfile.builder-base --platform linux/arm64 \
#            -t smartdns-builder-arm64-base .
#
# Then build (~2 min):
#   amd64: docker buildx build -f Dockerfile.builder --platform linux/amd64 \
#            -t smartdns-dynamic-amd64 .
#   arm64: docker buildx build -f Dockerfile.builder --platform linux/arm64 \
#            -t smartdns-dynamic-arm64 .

ARG TARGETARCH
FROM smartdns-builder-${TARGETARCH}-base AS builder

ARG TARGETARCH

# Source code
COPY Makefile /build/Makefile
COPY src/ /build/src/
COPY third_party/build_geosite.sh /build/third_party/build_geosite.sh
COPY plugin/ /build/plugin/
COPY systemd/ /build/systemd/
COPY etc/ /build/etc/

# Build: dynamic linking against /opt/curl and /opt/openssl
# Makefile auto-detects LOCAL_DEPS_PREFIX=/opt (set in main Makefile)
# NO static/hybrid flags → dynamic linking with -lssl -lcrypto -lcurl
# RPATH is auto-added by src/Makefile for runtime .so discovery
ENV LOCAL_GEOSITE_INSTALL=/opt/geosite
RUN apk add --no-cache pcre2-dev pcre2-static git && \
    cd /build && \
    echo "=== Building smartdns (dynamic ${TARGETARCH}) ===" && \
    make clean && make WITH_UI=1 WITH_GEOSITE_DB=1 GEOSITE_LINK=dynamic OPTIMIZE_SIZE=1 -j$(nproc) 2>&1 && \
    echo "=== Done ==="

# Verify outputs
RUN echo "=== Binary info ===" && \
    ls -lh /build/src/smartdns && file /build/src/smartdns && \
    ldd /build/src/smartdns 2>&1 || true && \
    echo "=== UI Plugin ===" && \
    ls -lh /build/plugin/smartdns-ui/target/smartdns_ui.so && \
    file /build/plugin/smartdns-ui/target/smartdns_ui.so && \
    ldd /build/plugin/smartdns-ui/target/smartdns_ui.so 2>&1 || true && \
    echo "=== OK ==="

# Create fixed symlinks for runtime .so files (version-agnostic)
# OpenSSL and CURL .so version numbers change between versions;
# we create .so.runtime symlinks that always point to the actual .so files.
RUN cd /opt/openssl/lib && \
    ln -sf libssl.so.* libssl.so.runtime && \
    ln -sf libcrypto.so.* libcrypto.so.runtime && \
    echo "OpenSSL .so: $(ls -lh libssl.so.*)" && \
    cd /opt/curl/lib && \
    ln -sf libcurl.so.* libcurl.so.runtime && \
    echo "CURL .so: $(ls -lh libcurl.so.*)"

# --- Runtime image ---
# Copy dynamic libraries from builder, install only runtime deps (no -dev)
FROM alpine:3.25
# brotli-libs: libcurl.so.4 (built with brotli support in builder-base) needs libbrotlidec
RUN apk add --no-cache ca-certificates binutils bind-tools libgcc brotli-libs
# Copy OpenSSL and curl shared libraries from builder (using .runtime symlinks)
COPY --from=builder /opt/openssl/lib/libssl.so.runtime /usr/lib/libssl.so
COPY --from=builder /opt/openssl/lib/libcrypto.so.runtime /usr/lib/libcrypto.so
COPY --from=builder /opt/curl/lib/libcurl.so.runtime /usr/lib/libcurl.so
# The .runtime files are actual .so files (via symlink), need to find actual SONAME
# Extract SONAME from the .runtime files and create proper symlinks
RUN SONAME_SSL=$(readelf -d /usr/lib/libssl.so 2>/dev/null | grep SONAME | awk '{print $NF}' | tr -d '[]') && \
    if [ -n "$SONAME_SSL" ]; then \
        mv /usr/lib/libssl.so /usr/lib/$SONAME_SSL && \
        ln -sf $SONAME_SSL /usr/lib/libssl.so && \
        echo "OpenSSL SONAME: $SONAME_SSL"; \
    else \
        echo "WARNING: could not determine OpenSSL SONAME"; \
    fi && \
    SONAME_CRYPTO=$(readelf -d /usr/lib/libcrypto.so 2>/dev/null | grep SONAME | awk '{print $NF}' | tr -d '[]') && \
    if [ -n "$SONAME_CRYPTO" ]; then \
        mv /usr/lib/libcrypto.so /usr/lib/$SONAME_CRYPTO && \
        ln -sf $SONAME_CRYPTO /usr/lib/libcrypto.so && \
        echo "Crypto SONAME: $SONAME_CRYPTO"; \
    else \
        echo "WARNING: could not determine Crypto SONAME"; \
    fi && \
    SONAME_CURL=$(readelf -d /usr/lib/libcurl.so 2>/dev/null | grep SONAME | awk '{print $NF}' | tr -d '[]') && \
    if [ -n "$SONAME_CURL" ]; then \
        mv /usr/lib/libcurl.so /usr/lib/$SONAME_CURL && \
        ln -sf $SONAME_CURL /usr/lib/libcurl.so && \
        echo "CURL SONAME: $SONAME_CURL"; \
    else \
        echo "WARNING: could not determine CURL SONAME"; \
    fi
COPY --from=builder /build/src/smartdns /usr/sbin/smartdns
COPY --from=builder /opt/geosite/lib/libgeosite.so /usr/lib/libgeosite.so
COPY --from=builder /opt/geosite/share/licenses/libgeosite/LICENSE /usr/share/licenses/libgeosite/LICENSE
COPY --from=builder /build/plugin/smartdns-ui/target/smartdns_ui.so /usr/lib/smartdns/smartdns_ui.so
# examples/conf/smartdns.conf loads `plugin /smartdns/smartdns_ui.so`
COPY --from=builder /build/plugin/smartdns-ui/target/smartdns_ui.so /smartdns/smartdns_ui.so
RUN mkdir -p /smartdns/conf /smartdns/db /smartdns/cache /smartdns/geosite /smartdns/www

# Copy openssl and curl binaries from builder for debugging
COPY --from=builder /opt/openssl/bin/openssl /usr/bin/openssl
COPY --from=builder /opt/curl/bin/curl /usr/bin/curl

ENTRYPOINT ["/usr/sbin/smartdns"]
