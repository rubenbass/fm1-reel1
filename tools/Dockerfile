# REEL-1's build environment: Debian x86-64 (the JieLi toolchain's), Python with Pillow and libraqm (the fonts)
FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
        python3 python3-pil libraqm0 git ca-certificates xz-utils \
    && rm -rf /var/lib/apt/lists/*
