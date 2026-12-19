#!/bin/sh

set -e

echo "[INF] Running $0"

WINE_HOST="dl.winehq.org"
WINE_BASE="https://${WINE_HOST}/wine-builds"
CODENAME="$(. /etc/os-release && echo "${VERSION_CODENAME}")"
sudo dpkg --add-architecture i386
sudo mkdir -pm755 /etc/apt/keyrings
sudo curl -fsSL "${WINE_BASE}/winehq.key" -o /etc/apt/keyrings/winehq-archive.key
sudo curl -fsSL "${WINE_BASE}/ubuntu/dists/${CODENAME}/winehq-${CODENAME}.sources" -o "/etc/apt/sources.list.d/winehq-${CODENAME}.sources"
sudo apt-get update
sudo apt-get install -y --install-recommends winehq-stable

sudo update-binfmts --disable cli || true
test -e /proc/sys/fs/binfmt_misc
if [ -e /proc/sys/fs/binfmt_misc/wine ]; then
  echo -1 | sudo tee /proc/sys/fs/binfmt_misc/wine >/dev/null
fi
echo ':wine:M::MZ::/usr/bin/wine:' | sudo tee /proc/sys/fs/binfmt_misc/register >/dev/null
test -e /proc/sys/fs/binfmt_misc/wine
grep -q '/usr/bin/wine' /proc/sys/fs/binfmt_misc/wine
wine --version
wineboot --init
wineserver -w

echo "[INF] --- [DONE] ---"
