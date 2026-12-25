#!/bin/bash
# Host tests. No hardware needed.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
c=firmware/components/pocketnic
clang -std=c11 -O1 -g -Wall -Wextra -Wconversion -Wno-sign-conversion -Werror -fsanitize=address,undefined \
  -fno-sanitize-recover=all -I$c/include $c/src/pnic_link.c -c -o build/pnic_link.san.o
clang -std=c11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all \
  -I$c/include $c/host_test/test_link.c build/pnic_link.san.o -o build/test_link
time build/test_link
