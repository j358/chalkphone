# The test client: Python's standard library plus the openssl command. It also holds the network namespace the
# whole test stack shares, so nothing is published on the host.
FROM python:3.12-slim
RUN apt-get update && apt-get install -y --no-install-recommends openssl && rm -rf /var/lib/apt/lists/*
CMD ["sleep", "infinity"]
