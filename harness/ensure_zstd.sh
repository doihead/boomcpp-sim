#!/bin/bash
# Make a zstd library available for the boomcpp build on a worker without
# libzstd-dev.  Prints the directory to use as ZSTD_DIR (contains include/ and
# lib/libzstd.a), or "system" if the system/conda header exists.  The containers
# have no curl, so the tarball is fetched with python3.
set -e
if [ -f /usr/include/zstd.h ] || { [ -n "$CONDA_PREFIX" ] && [ -f "$CONDA_PREFIX/include/zstd.h" ]; }; then echo system; exit 0; fi
DIR=${1:-$HOME/boomcpp_zstd}
mkdir -p $DIR
# several turns may prepare workspaces on one node at once: build under a lock
exec 9>$DIR/.lock; flock 9
if [ -f $DIR/lib/libzstd.a ] && [ -f $DIR/include/zstd.h ]; then echo $DIR; exit 0; fi
cd $DIR
python3 - <<'PY'
import urllib.request, tarfile, io
u="https://github.com/facebook/zstd/releases/download/v1.5.6/zstd-1.5.6.tar.gz"
data=urllib.request.urlopen(u, timeout=120).read()
tarfile.open(fileobj=io.BytesIO(data), mode="r:gz").extractall(".")
PY
make -s -C zstd-1.5.6/lib libzstd.a -j4 ZSTD_LIB_MINIFY=1 >/dev/null 2>&1
mkdir -p include lib && cp zstd-1.5.6/lib/zstd.h include/ && cp zstd-1.5.6/lib/libzstd.a lib/
echo $DIR
