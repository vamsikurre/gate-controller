#!/bin/sh
# Host unit tests for the gate firmware's pure logic (gcc on the PC).
set -e
cd "$(dirname "$0")"
gcc -std=c11 -Wall -Werror -I. -I../main test_gate_logic.c ../main/gate_logic.c -o t.exe
./t.exe
