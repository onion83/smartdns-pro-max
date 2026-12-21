#!/bin/sh
set -eu
export SSL_CERT_FILE=/run/build-ca.pem
export CARGO_HTTP_CAINFO=/run/build-ca.pem
apk add --no-cache zstd-static brotli-static patchelf pax-utils
make clean
make WITH_UI=1 OPTIMIZE_SIZE=1 STATIC_DEPS=1 -j4
mkdir -p /export/bin /export/lib /export/certs /export/licenses &&
cp src/smartdns /export/bin/smartdns &&
cp plugin/smartdns-ui/target/smartdns_ui.so /export/lib/smartdns_ui.so &&
cp /lib/ld-musl-x86_64.so.1 /export/lib/ld-musl-x86_64.so.1 &&
ln -sfn ld-musl-x86_64.so.1 /export/lib/libc.musl-x86_64.so.1 &&
cp /usr/lib/libgcc_s.so.1 /export/lib/ &&
cp /etc/ssl/certs/ca-certificates.crt /export/certs/ &&
cp LICENSE /export/licenses/SmartDNS-GPL-3.0.txt &&
cp /opt/openssl/include/openssl/opensslv.h /export/licenses/openssl-version.h &&
cp /opt/curl/include/curl/curlver.h /export/licenses/curl-version.h &&
strip --strip-unneeded /export/bin/smartdns /export/lib/smartdns_ui.so &&
patchelf --set-interpreter lib/ld-musl-x86_64.so.1 --set-rpath '$ORIGIN/../lib' /export/bin/smartdns &&
patchelf --set-rpath '$ORIGIN' /export/lib/smartdns_ui.so &&
chmod 755 /export/bin/smartdns /export/lib/smartdns_ui.so &&
scanelf -n /export/bin/smartdns /export/lib/smartdns_ui.so > /export/ELF-DEPENDENCIES.txt &&
rustc --version > /export/TOOLCHAIN.txt &&
cc --version >> /export/TOOLCHAIN.txt &&
apk info -v musl libgcc zstd-static brotli-static >> /export/TOOLCHAIN.txt
