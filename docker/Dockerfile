FROM ubuntu:18.04
RUN \
    dpkg --add-architecture i386 && \
    apt-get update && \
    apt-get install -y \
        gpg \
        wget \
    && \
    wget -O- https://apt.kitware.com/keys/kitware-archive-latest.asc 2>/dev/null | \
    gpg --dearmor - | \
    tee /usr/share/keyrings/kitware-archive-keyring.gpg >/dev/null && \
    echo 'deb [signed-by=/usr/share/keyrings/kitware-archive-keyring.gpg] https://apt.kitware.com/ubuntu/ bionic main' | \
    tee /etc/apt/sources.list.d/kitware.list >/dev/null && \
    apt-get update && \
    apt-get install -y \
        cmake \
        ninja-build \
        python3-pip \
        g++-multilib \
        libstdc++6:i386 \
        libc6:i386 \
    && \
    useradd -m user

COPY docker-entrypoint.sh /home/user/docker-entrypoint.sh
RUN sed -i 's/\r//' /home/user/docker-entrypoint.sh && chmod +x /home/user/docker-entrypoint.sh && chown user:user /home/user/docker-entrypoint.sh

USER user

ENV PATH=~/.local/bin:${PATH}

CMD ["/home/user/docker-entrypoint.sh"]
