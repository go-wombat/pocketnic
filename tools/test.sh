#!/bin/bash
# Host tests. No hardware needed.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
c=firmware/components/pocketnic
flags=(-std=gnu11 -O1 -g -Wall -Wextra -Wconversion -Wno-sign-conversion -Werror -fsanitize=address,undefined -fno-sanitize-recover=all)
clang "${flags[@]}" $c/host_test/test_pace.c $c/src/pace.c -o build/test_pace
build/test_pace
clang "${flags[@]}" -I$c/host_test/stubs $c/host_test/test_owner.c $c/src/owner.c -o build/test_owner
build/test_owner
# The two package files must not disagree.
v=$(sed -n 's/^version: "\(.*\)"/\1/p' $c/idf_component.yml)
grep -qx "version=$v" $c/library.properties && grep -q "^## $v" $c/CHANGELOG.md || { echo "version $v is not the same everywhere"; exit 1; }
cmp -s LICENSE $c/LICENSE || { echo "the two LICENSE files differ"; exit 1; }
