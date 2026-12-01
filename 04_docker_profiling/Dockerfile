FROM debian:bookworm-slim AS builder

RUN apt-get update && apt-get install -y --no-install-recommends \
        gcc make libc6-dev && \
    rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY app/ .
RUN make

FROM debian:bookworm-slim AS runtime

ENTRYPOINT ["/bin/sh", "-c", "printf '%s\\n' ROI_BEGIN; status=0; \"$@\" || status=$?; printf '%s\\n' ROI_END; exit \"$status\"", "roi-wrapper"]

FROM runtime AS cpu_hog
COPY --from=builder /src/cpu_hog /usr/local/bin/cpu_hog
CMD ["/usr/local/bin/cpu_hog"]

FROM runtime AS mem_hog
COPY --from=builder /src/mem_hog /usr/local/bin/mem_hog
CMD ["/usr/local/bin/mem_hog"]
