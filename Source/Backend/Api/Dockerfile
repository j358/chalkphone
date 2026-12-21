# ChalkPhone management service (the `web` compose service). Built off the server, then loaded
# (operations.md §2): compiling Rust needs more memory than a 1 GB server has.
#
#   docker build -f Backend/Api/Dockerfile -t chalkphone-web:<tag> .     (run in Source/)
#
# The context is Source/ because the binary embeds Source/Database/migrations and the image carries the
# web app built from Source/Frontend.

FROM node:22.23.2-bookworm-slim AS frontend
WORKDIR /src/Frontend
COPY Frontend/package.json Frontend/package-lock.json ./
RUN npm ci --no-audit --no-fund
COPY Frontend/ ./
RUN npm run build

FROM rust:1.97.1-slim-bookworm AS chef
RUN cargo install cargo-chef --locked --version 0.1.78
WORKDIR /src/Backend/Api

FROM chef AS planner
COPY Backend/Api/ ./
RUN cargo chef prepare --recipe-path recipe.json

# Dependencies first, so a change to our own code rebuilds only our crate.
FROM chef AS build
COPY --from=planner /src/Backend/Api/recipe.json recipe.json
RUN cargo chef cook --release --locked --recipe-path recipe.json
COPY Backend/Api/ ./
COPY Database/migrations /src/Database/migrations
RUN cargo build --release --locked

FROM debian:bookworm-slim AS web
RUN useradd --system --uid 10001 --home-dir /nonexistent --shell /usr/sbin/nologin chalkphone
COPY --from=build /src/Backend/Api/target/release/chalkphone /usr/local/bin/chalkphone
COPY --from=frontend /src/Frontend/dist /usr/share/chalkphone/web
ENV STATIC_DIR=/usr/share/chalkphone/web
USER chalkphone
ENTRYPOINT ["chalkphone"]
CMD ["serve"]
