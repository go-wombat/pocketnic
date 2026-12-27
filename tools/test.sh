#!/bin/bash
# Host tests. No hardware needed.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
c=firmware/components/pocketnic
clang -std=c11 -O1 -g -Wall -Wextra -Wconversion -Wno-sign-conversion -Werror -fsanitize=address,undefined \
  -fno-sanitize-recover=all $c/host_test/test_pace.c $c/src/pace.c -o build/test_pace
build/test_pace
