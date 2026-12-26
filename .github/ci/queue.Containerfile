FROM docker.io/library/archlinux@sha256:4d20337386fe97f8da4f9815250ea19adbb813db31a8e2cf47d9c8dceefd6c7b
RUN echo 'Server = https://archive.archlinux.org/repos/2026/12/22/$repo/os/$arch' > /etc/pacman.d/mirrorlist && \
    pacman -Syyuu --noconfirm --needed gcc clang compiler-rt llvm binutils ninja curl tar gzip \
        pkgconf python nlohmann-json pugixml && \
    pacman -Q > /opt/queue-packages.txt && \
    rm -f /var/cache/pacman/pkg/*.pkg.tar.*
RUN archive=cmake-4.4.5-linux-x86_64.tar.gz && \
    curl -fsSL --retry 3 "https://github.com/Kitware/CMake/releases/download/v4.4.5/$archive" -o "/tmp/$archive" && \
    echo "ed85135c5a5135b45e50423cb406dea04ca3338da0b8ef3c9ede963559680be0  /tmp/$archive" | sha256sum -c && \
    mkdir -p /opt/cmake /opt/ut/boost && \
    tar -xzf "/tmp/$archive" -C /opt/cmake --strip-components=1 && rm "/tmp/$archive" && \
    curl -fsSL --retry 3 https://raw.githubusercontent.com/boost-ext/ut/f923e6fe4b7542d75e0c4ee54ad0af6a5382a87c/include/boost/ut.hpp \
         -o /opt/ut/boost/ut.hpp && \
    echo "5be9e228ba9055917e5c98a042858ae624ca9285e985b8297bd3ac2e2e49967d  /opt/ut/boost/ut.hpp" | sha256sum -c
ENV PATH="/opt/cmake/bin:${PATH}" FLOW_UT_INCLUDE=/opt/ut LC_ALL=C TZ=UTC
WORKDIR /flow
