#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")"

cleanup() {
    rm -f ./*.o
}
trap cleanup EXIT

gcc -Wall -Wextra -c disk.c inode.c main.c myfs.c util.c vfs.c
gcc -Wall -Wextra disk.o inode.o main.o myfs.o util.o vfs.o -o simulador

./simulador "$@"
