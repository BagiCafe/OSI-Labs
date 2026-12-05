FROM ubuntu:24.04
RUN apt-get update && apt-get install -y --no-install-recommends g++ cmake make pkg-config libzmq3-dev cppzmq-dev python3 strace && rm -rf /var/lib/apt/lists/*
WORKDIR /app
CMD ["/bin/bash"]
