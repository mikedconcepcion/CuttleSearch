# CuttleSearch in a container: the program and its four .tbin files, no compiler and no source.
# Needs a LINUX build in trine/build first (README.md, Build). From the repository's root:
#   docker build -f deploy/Dockerfile -t cuttlesearch:1.0.0 .
#   docker run --rm --read-only -p 127.0.0.1:8787:8787 -v "$PWD/docs.rows:/data/docs.rows:ro" cuttlesearch:1.0.0
FROM debian:trixie-slim
RUN useradd --system --no-create-home --uid 10001 cuttle
WORKDIR /opt/cuttlesearch
COPY trine/build/cuttlesearch-host-nodb ./cuttlesearch-host
COPY trine/build/*.tbin ./
USER cuttle
EXPOSE 8787
# Asks /health over bash's own sockets: the image has no curl.
HEALTHCHECK --interval=30s --timeout=3s --start-period=5s --retries=3 \
  CMD bash -c 'exec 3<>/dev/tcp/127.0.0.1/8787 && printf "GET /health HTTP/1.0\r\n\r\n" >&3 && grep -q "ok" <&3'
ENTRYPOINT ["/opt/cuttlesearch/cuttlesearch-host"]
CMD ["/data/docs.rows", "--http", "0.0.0.0:8787"]
