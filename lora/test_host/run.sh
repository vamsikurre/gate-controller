#!/bin/sh
# Host unit tests for the LoRa remote/relay pure logic (gcc on the PC).
# Each test_*.c is linked with fake_hmac.c and whichever pure sources exist.
set -e
cd "$(dirname "$0")"
SRCS=""
for f in ../main/proto.c ../main/relay_logic.c ../main/remote_logic.c ../main/web_util.c ../main/nets.c; do
    [ -f "$f" ] && SRCS="$SRCS $f"
done
for t in test_*.c; do
    exe="${t%.c}.exe"
    gcc -std=c11 -Wall -Werror -I../main "$t" fake_hmac.c $SRCS -o "$exe"
    "./$exe"
done
