# Stage 1: Build release binary
FROM ubuntu:24.04 AS builder

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    cmake \
    ninja-build \
    g++ \
    qt6-base-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY CMakeLists.txt ./
COPY *.h *.cpp ./

RUN cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DUSE_GUI_CHARTS=OFF \
    && cmake --build build --parallel

# Stage 2: Minimal runtime image
FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    libqt6core6t64 \
    libqt6network6t64 \
    ca-certificates \
    tzdata \
    openssl \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --no-create-home --shell /usr/sbin/nologin bot

WORKDIR /app
COPY --from=builder /src/build/CheckOnlineBot /app/CheckOnlineBot
RUN chown bot:bot /app/CheckOnlineBot && chmod 750 /app/CheckOnlineBot

USER bot
EXPOSE 10000

# Map Render's PORT env var to HEALTH_PORT and exec so CheckOnlineBot receives SIGTERM directly
CMD ["sh", "-c", "export HEALTH_PORT=\"${HEALTH_PORT:-${PORT:-10000}}\" && exec /app/CheckOnlineBot"]
