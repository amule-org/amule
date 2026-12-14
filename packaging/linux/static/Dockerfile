# syntax=docker/dockerfile:1
#
# Fully static aMule daemon (musl/Alpine) — self-contained amuled, amulecmd
# and amuleapi binaries with no runtime shared-library dependencies. Feature
# set: UPnP, IP2Country (GeoIP), BFD backtraces, NLS, and wxWebRequest
# downloads. The monolithic GUI is intentionally excluded: wxGTK dlopen()s
# loader/theme/input-method modules, so it cannot be meaningfully static.
#
# Driven by packaging/linux/build.sh, which feeds the ARGs below from
# packaging/linux/versions.env (the single source of truth for pinned
# versions). Build from the repository root:
#
#   packaging/linux/build.sh static            # host arch, tarball in dist/
#
# or directly (context is the checkout):
#
#   docker build -f packaging/linux/static/Dockerfile \
#     --build-arg ALPINE_STATIC_BASE=3.25 --build-arg WX_VERSION=... \
#     --output type=local,dest=out .
#
# Build args have no defaults so a missing pin fails loud — the caller must
# source versions.env.

ARG ALPINE_STATIC_BASE

FROM alpine:${ALPINE_STATIC_BASE} AS builder

ARG WX_VERSION
ARG WX_TARBALL_URL
ARG WX_SHA256
ARG CRYPTOPP_TAG_SUFFIX
ARG LIBUPNP_VERSION
ARG LIBUPNP_TARBALL_URL
ARG LIBUPNP_SHA256
ARG GMP_TARBALL_URL
ARG GMP_SHA256
ARG NETTLE_TARBALL_URL
ARG NETTLE_SHA256
ARG LIBTASN1_TARBALL_URL
ARG LIBTASN1_SHA256
ARG GNUTLS_TARBALL_URL
ARG GNUTLS_SHA256
ARG NGTCP2_TARBALL_URL
ARG NGTCP2_SHA256

RUN apk add --no-cache \
        build-base cmake git python3 pkgconf wget m4 xz \
        autoconf automake libtool \
        linux-headers \
        boost-dev \
        zlib-dev zlib-static \
        expat-dev expat-static \
        curl-dev curl-static \
        openssl-dev openssl-libs-static \
        nghttp2-dev nghttp2-static \
        brotli-dev brotli-static \
        # Since Alpine 3.25 c-ares-dev carries libcares.a; there is no c-ares-static.
        c-ares-dev \
        zstd-dev zstd-static \
        libidn2-dev libidn2-static \
        libunistring-dev libunistring-static \
        libpsl-dev libpsl-static \
        binutils-dev \
        libmaxminddb-dev libmaxminddb-static \
        gettext gettext-dev gettext-static

# GitHub release downloads now and then fail with a 5xx; retry them.
RUN printf 'tries = 4\nwaitretry = 10\nretry_on_http_error = 408,429,500,502,503,504\n' > /etc/wgetrc-retry
ENV WGETRC=/etc/wgetrc-retry

# --- Crypto++ (static libcryptopp.a) ---
RUN git clone --depth 1 --branch "CRYPTOPP_${CRYPTOPP_TAG_SUFFIX}" \
        https://github.com/weidai11/cryptopp.git /tmp/cryptopp \
 && make -C /tmp/cryptopp -j"$(nproc)" libcryptopp.a \
 && make -C /tmp/cryptopp PREFIX=/usr/local install

# --- wxWidgets (static, base + net, no GUI) ---
# System zlib: wx's builtin copy calls lseek/read/close without unistd.h,
# which GCC 14+ rejects.
RUN wget -qO /tmp/wx.tar.bz2 "${WX_TARBALL_URL}" \
 && echo "${WX_SHA256}  /tmp/wx.tar.bz2" | sha256sum -c - \
 && mkdir -p /tmp/wx && tar -xf /tmp/wx.tar.bz2 -C /tmp/wx --strip-components=1 \
 && cd /tmp/wx && ./configure \
        --disable-shared \
        --disable-gui \
        --with-zlib=sys \
        --with-expat=builtin \
        --prefix=/usr/local \
 && make -j"$(nproc)" && make install

# --- libupnp / pupnp (static; no static Alpine package, build from source) ---
# pupnp 22.x is CMake-only (upstream dropped autotools), so build with CMake:
# static libs only (UPNP_BUILD_SHARED=OFF), no samples/tests.
# CMAKE_INSTALL_LIBDIR=lib keeps libupnp.pc out of lib64. The install also
# drops a UPNP CMake package config that exposes only a UPNP::Static target,
# but aMule links UPNP::Shared -- so remove lib/cmake/{UPNP,IXML} to make
# aMule's find_package(UPNP CONFIG) fall back to pkg-config, which synthesises
# UPNP::Shared from the static libupnp.a / libixml.a (the same path the 1.14.x
# autotools build relied on). 22.x no longer needs the musl "-include stddef.h"
# workaround the 1.14.x threadutil sources did.
RUN wget -qO /tmp/libupnp.tar.gz "${LIBUPNP_TARBALL_URL}" \
 && echo "${LIBUPNP_SHA256}  /tmp/libupnp.tar.gz" | sha256sum -c - \
 && mkdir -p /tmp/libupnp && tar -xf /tmp/libupnp.tar.gz -C /tmp/libupnp --strip-components=1 \
 && cd /tmp/libupnp \
 && cmake -B build -DCMAKE_BUILD_TYPE=Release \
        -DUPNP_BUILD_SHARED=OFF -DUPNP_BUILD_STATIC=ON \
        -DUPNP_BUILD_SAMPLES=OFF -DUPNP_BUILD_TESTS=OFF -Dreuseaddr=ON -Dipv6=ON \
        -DCMAKE_INSTALL_PREFIX=/usr/local -DCMAKE_INSTALL_LIBDIR=lib \
 && cmake --build build -j"$(nproc)" && cmake --install build \
 && rm -rf /usr/local/lib/cmake/UPNP /usr/local/lib/cmake/IXML

# --- GnuTLS for QUIC (static; Alpine has no static GnuTLS) ---
# GMP, Nettle on it, libtasn1, then GnuTLS with the static libidn2 and
# libunistring above. No p11-kit, TPM or compression: QUIC needs none.
# GnuTLS's own AES assembly defines the same symbols as the static libcrypto
# that libcurl links, so it is off; Nettle's fat build still uses the CPU's AES.
# gnu17: GMP 6.3.0's configure probes use pre-C23 declarations, so GCC 15's
# default C23 makes it report "could not find a working compiler".
RUN wget -qO /tmp/gmp.tar.xz "${GMP_TARBALL_URL}" \
 && echo "${GMP_SHA256}  /tmp/gmp.tar.xz" | sha256sum -c - \
 && mkdir -p /tmp/gmp && tar -xf /tmp/gmp.tar.xz -C /tmp/gmp --strip-components=1 \
 && cd /tmp/gmp && ./configure --prefix=/usr/local --enable-static --disable-shared \
        CC="gcc -std=gnu17" \
 && make -j"$(nproc)" && make install
RUN wget -qO /tmp/nettle.tar.gz "${NETTLE_TARBALL_URL}" \
 && echo "${NETTLE_SHA256}  /tmp/nettle.tar.gz" | sha256sum -c - \
 && mkdir -p /tmp/nettle && tar -xf /tmp/nettle.tar.gz -C /tmp/nettle --strip-components=1 \
 && cd /tmp/nettle && ./configure --prefix=/usr/local --libdir=/usr/local/lib \
        --enable-static --disable-shared --disable-documentation --disable-openssl \
        CPPFLAGS=-I/usr/local/include LDFLAGS=-L/usr/local/lib \
 && make -j"$(nproc)" && make install
RUN wget -qO /tmp/libtasn1.tar.gz "${LIBTASN1_TARBALL_URL}" \
 && echo "${LIBTASN1_SHA256}  /tmp/libtasn1.tar.gz" | sha256sum -c - \
 && mkdir -p /tmp/libtasn1 && tar -xf /tmp/libtasn1.tar.gz -C /tmp/libtasn1 --strip-components=1 \
 && cd /tmp/libtasn1 && ./configure --prefix=/usr/local --enable-static --disable-shared --disable-doc \
 && make -j"$(nproc)" && make install
RUN wget -qO /tmp/gnutls.tar.xz "${GNUTLS_TARBALL_URL}" \
 && echo "${GNUTLS_SHA256}  /tmp/gnutls.tar.xz" | sha256sum -c - \
 && mkdir -p /tmp/gnutls && tar -xf /tmp/gnutls.tar.xz -C /tmp/gnutls --strip-components=1 \
 && cd /tmp/gnutls && PKG_CONFIG_PATH=/usr/local/lib/pkgconfig ./configure --prefix=/usr/local \
        --enable-static --disable-shared \
        --without-p11-kit --without-tpm --without-tpm2 \
        --without-zlib --without-brotli --without-zstd \
        --disable-tools --disable-doc --disable-tests --disable-cxx --disable-nls \
        --disable-libdane --disable-hardware-acceleration \
 && make -j"$(nproc)" && make install

# --- ngtcp2 for QUIC (static, GnuTLS crypto library) ---
RUN wget -qO /tmp/ngtcp2.tar.xz "${NGTCP2_TARBALL_URL}" \
 && echo "${NGTCP2_SHA256}  /tmp/ngtcp2.tar.xz" | sha256sum -c - \
 && mkdir -p /tmp/ngtcp2 && tar -xf /tmp/ngtcp2.tar.xz -C /tmp/ngtcp2 --strip-components=1 \
 && PKG_CONFIG_PATH=/usr/local/lib/pkgconfig cmake -S /tmp/ngtcp2 -B /tmp/ngtcp2/build \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/usr/local \
        -DENABLE_GNUTLS=ON -DENABLE_OPENSSL=OFF -DENABLE_SHARED_LIB=OFF -DBUILD_TESTING=OFF \
        -DCMAKE_INSTALL_PREFIX=/usr/local -DCMAKE_INSTALL_LIBDIR=lib \
 && cmake --build /tmp/ngtcp2/build -j"$(nproc)" && cmake --install /tmp/ngtcp2/build

# Force static resolution for deps that ship BOTH .so and .a. CMake's
# find_library prefers the .so dev symlink and hands its ABSOLUTE path to the
# linker, which -static then rejects ("attempted static link of dynamic
# object"). -DCMAKE_FIND_LIBRARY_SUFFIXES=.a doesn't stick (the platform module
# resets it during project()). Dropping just the libX.so dev symlinks — while
# keeping libX.so.N for dynamic build tools like msgfmt — makes find_library
# resolve to the static archive. Every lib below has a .a present.
RUN for l in bfd opcodes ctf sframe zstd z maxminddb intl curl; do \
        rm -f "/usr/lib/lib$l.so" "/lib/lib$l.so"; \
    done

# --- aMule (static daemon, full feature set: UPnP + IP2Country + BFD + NLS) ---
# Built from the repository checkout (the build context), so CI validates the
# code under review.
COPY . /src
WORKDIR /src
RUN export PKG_CONFIG_PATH=/usr/local/lib/pkgconfig:/usr/lib/pkgconfig \
 && cmake -S . -B build-static \
        -DCMAKE_BUILD_TYPE=Release \
        -DBUILD_MONOLITHIC=OFF \
        -DBUILD_DAEMON=ON \
        -DBUILD_AMULECMD=ON \
        -DBUILD_AMULEAPI=ON \
        -DENABLE_UPNP=ON \
        -DENABLE_IP2COUNTRY=ON \
        -DENABLE_BFD=ON \
        -DENABLE_NLS=ON \
        -DENABLE_VERSION_CHECK=OFF \
        -DENABLE_UTP=ON \
        -DENABLE_QUIC=ON \
        -DENABLE_NAT_TRAVERSAL=ON \
        -DENABLE_IPV6=ON \
        -DwxWidgets_USE_STATIC=ON \
        -DwxWidgets_CONFIG_EXECUTABLE=/usr/local/bin/wx-config \
        -DZLIB_USE_STATIC_LIBS=ON \
        -DCMAKE_EXE_LINKER_FLAGS="-static -static-libgcc -static-libstdc++" \
        -DCMAKE_CXX_STANDARD_LIBRARIES="$(pkg-config --static --libs libcurl gnutls)" \
 && cmake --build build-static -j"$(nproc)" \
 && mkdir -p /out \
 && for b in amuled amulecmd amuleapi amule-media-probe; do \
        cp "$(find build-static -type f -name "$b" | head -1)" /out/; \
    done \
 && strip /out/amuled /out/amulecmd /out/amuleapi /out/amule-media-probe

# Sanity gate: fail the build unless each binary is a static executable: no
# program interpreter and no shared library. Not ldd: since Alpine 3.25 GCC
# links -static as static-pie, and musl's ldd lists its own loader for those.
RUN for b in amuled amulecmd amuleapi amule-media-probe; do \
        file "/out/$b"; \
        if readelf -lW "/out/$b" | grep -q "INTERP" \
           || readelf -dW "/out/$b" | grep -q "(NEEDED)"; then \
            echo "FAIL: $b is dynamically linked"; readelf -dW "/out/$b"; exit 1; \
        fi; \
    done

# License files for what the binaries link statically. The libraries built
# from source above keep their own files. Alpine packages ship no license
# texts, so list each one's version, SPDX license and upstream instead.
RUN mkdir -p /out/licenses/cryptopp /out/licenses/wxwidgets /out/licenses/libupnp \
        /out/licenses/gmp /out/licenses/nettle /out/licenses/libtasn1 /out/licenses/gnutls \
        /out/licenses/ngtcp2 \
 && cp /tmp/cryptopp/License.txt /out/licenses/cryptopp/ \
 && cp /tmp/wx/docs/licence.txt /tmp/wx/docs/licendoc.txt /tmp/wx/docs/lgpl.txt \
        /tmp/wx/docs/gpl.txt /tmp/wx/docs/preamble.txt /out/licenses/wxwidgets/ \
 && cp /tmp/libupnp/COPYING /out/licenses/libupnp/ \
 && cp /tmp/gmp/COPYING* /out/licenses/gmp/ \
 && cp /tmp/nettle/COPYING* /out/licenses/nettle/ \
 && cp /tmp/libtasn1/COPYING* /out/licenses/libtasn1/ \
 && cp /tmp/gnutls/COPYING* /out/licenses/gnutls/ \
 && cp /tmp/ngtcp2/COPYING /out/licenses/ngtcp2/ \
 && for p in musl-dev libstdc++-dev libgcc zlib-static curl-static openssl-libs-static \
        nghttp2-static brotli-static c-ares-dev zstd-static libidn2-static \
        libunistring-static libpsl-static binutils-dev libmaxminddb-static \
        gettext-static boost-dev; do \
        printf '%s\t%s\t%s\n' "$(apk info -e -v "$p" 2>/dev/null)" \
            "$(apk info --license "$p" 2>/dev/null | sed -n 2p)" \
            "$(apk info --webpage "$p" 2>/dev/null | sed -n 2p)"; \
    done > /out/licenses/alpine-packages.tsv \
 && ! grep -q "^[[:space:]]" /out/licenses/alpine-packages.tsv

FROM scratch AS export
COPY --from=builder /out/ /
