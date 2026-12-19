#!/bin/bash
set -euo pipefail
dir=${SYSROOT:-$HOME/.cache/ss7e-noble}
mkdir -p "$dir/lists/partial" "$dir/packages" "$dir/root"
cd "$dir"
echo "deb [arch=arm64 signed-by=/usr/share/keyrings/ubuntu-archive-keyring.gpg] https://ports.ubuntu.com/ubuntu-ports noble main" > sources.list
apt=(apt-get -o Dir::Etc::sourcelist="$dir/sources.list" -o Dir::Etc::sourceparts=- -o Dir::State::lists="$dir/lists" -o APT::Architecture=arm64 -o Acquire::Languages=none -o Dir::Cache="$dir")
"${apt[@]}" update
cd packages
"${apt[@]}" download libevent-dev libsystemd-dev libssl-dev libjson-c-dev libnl-3-dev libnl-genl-3-dev libcurl4-openssl-dev libssl3t64 libsystemd0 libjson-c5 libnl-3-200 libnl-genl-3-200 libcurl4t64
for pkg in *.deb; do dpkg-deb -x "$pkg" "$dir/root"; done
