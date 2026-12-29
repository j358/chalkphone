# Asterisk for ChalkPhone, built from source (Debian has no Asterisk package).
#
#   build      compile Asterisk + bundled pjproject, install into /out
#   asterisk   runtime image (what docker-compose runs)
#   dbmigrate  Asterisk's own alembic scripts, version-matched, to create the realtime tables

ARG ASTERISK_VERSION=22.11.0

FROM debian:bookworm-slim AS build
ARG ASTERISK_VERSION
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential ca-certificates curl bzip2 patch pkg-config python3 \
        libedit-dev libjansson-dev libsqlite3-dev uuid-dev libxml2-dev libssl-dev \
        libsrtp2-dev unixodbc-dev libcurl4-openssl-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /usr/src
RUN curl -fsSL https://downloads.asterisk.org/pub/telephony/asterisk/releases/asterisk-${ASTERISK_VERSION}.tar.gz \
    | tar xz && mv asterisk-${ASTERISK_VERSION} asterisk
WORKDIR /usr/src/asterisk
RUN ./configure --with-pjproject-bundled --with-jansson-bundled=no --libdir=/usr/lib \
    && make menuselect.makeopts \
    && menuselect/menuselect \
        --disable BUILD_NATIVE \
        --disable-category MENUSELECT_CHANNELS --enable chan_pjsip --enable chan_bridge_media \
        --enable res_mwi_external --enable res_ari_mailboxes \
        --disable-category MENUSELECT_CDR --disable-category MENUSELECT_CEL \
        menuselect.makeopts \
    && make -j"$(nproc)" \
    && make install DESTDIR=/out \
    # Debian's /var/run is a symlink to /run; a real directory here can't be copied over it.
    && mkdir -p /out/run && cp -a /out/var/run/. /out/run/ && rm -rf /out/var/run

FROM debian:bookworm-slim AS asterisk
RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates gettext-base libedit2 libjansson4 libsqlite3-0 libuuid1 libxml2 libssl3 \
        libsrtp2-1 libcurl4 unixodbc odbc-postgresql sngrep openssl \
    && rm -rf /var/lib/apt/lists/* \
    && groupadd -r asterisk && useradd -r -g asterisk -d /var/lib/asterisk asterisk
COPY --from=build /out/ /
COPY odbc.ini odbcinst.ini /etc/
COPY entrypoint.sh /usr/local/bin/entrypoint.sh
# The ODBC driver's directory depends on the CPU (x86_64-linux-gnu, aarch64-linux-gnu); odbcinst.ini names one
# fixed path for every architecture. Fails the build if the driver is missing.
RUN drv="$(find /usr/lib -path '*/odbc/psqlodbcw.so' | head -n1)" \
    && [ -n "$drv" ] && ln -s "$drv" /usr/local/lib/psqlodbcw.so \
    && ldconfig \
    && mkdir -p /etc/asterisk /var/lib/asterisk /var/log/asterisk /var/spool/asterisk /run/asterisk \
    && chown -R asterisk:asterisk /etc/asterisk /var/lib/asterisk /var/log/asterisk /var/spool/asterisk /run/asterisk \
    && chmod +x /usr/local/bin/entrypoint.sh
ENTRYPOINT ["/usr/local/bin/entrypoint.sh"]
CMD ["asterisk", "-f", "-U", "asterisk", "-G", "asterisk", "-vvv"]

FROM python:3.12-slim AS dbmigrate
RUN pip install --no-cache-dir alembic "sqlalchemy<2.1" psycopg2-binary
COPY --from=build /usr/src/asterisk/contrib/ast-db-manage /ast-db-manage
WORKDIR /ast-db-manage
# config.ini comes from the sample with the database URL taken from the environment.
CMD ["sh", "-c", "sed \"s|^sqlalchemy.url = .*|sqlalchemy.url = ${DB_URL}|\" config.ini.sample > config.ini && alembic -c config.ini upgrade head"]
