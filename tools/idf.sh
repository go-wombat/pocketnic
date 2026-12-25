#!/bin/bash
# Runs idf.py with ESP-IDF 6.0.2 and the Xtensa toolchain, which the EIM
# activation script omits when IDF was installed for a RISC-V target only.
# Usage: tools/idf.sh -C firmware/examples/https_over_ble build
set -euo pipefail
export IDF_PATH="${IDF_PATH:-$HOME/esp/v6.0.2/esp-idf}"
export IDF_TOOLS_PATH="${IDF_TOOLS_PATH:-$HOME/.espressif/tools}"
export IDF_PYTHON_ENV_PATH="${IDF_PYTHON_ENV_PATH:-$IDF_TOOLS_PATH/python/v6.0.2/venv}"
export ESP_IDF_VERSION="${ESP_IDF_VERSION:-6.0.2}"
export ESP_ROM_ELF_DIR="${ESP_ROM_ELF_DIR:-$IDF_TOOLS_PATH/esp-rom-elfs/20241011/}"
export PATH="$IDF_TOOLS_PATH/xtensa-esp-elf/esp-15.2.0_20251204/xtensa-esp-elf/bin:$IDF_TOOLS_PATH/cmake/4.0.3/CMake.app/Contents/bin:$IDF_TOOLS_PATH/ninja/1.12.1:$IDF_PYTHON_ENV_PATH/bin:$PATH"
exec "$IDF_PYTHON_ENV_PATH/bin/python" "$IDF_PATH/tools/idf.py" "$@"
