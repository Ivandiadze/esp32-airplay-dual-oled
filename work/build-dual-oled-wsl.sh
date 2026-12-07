#!/usr/bin/env bash
set -euo pipefail

work_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
build_root="$HOME/squeezelite-dual-oled"
idf_source="$build_root/esp-idf"
project="$build_root/squeezelite"
mkdir -p "$build_root" "$work_dir/../outputs"
exec > >(tee "$work_dir/dual-oled-wsl.log") 2>&1

if [[ ! -d "$idf_source/.git" ]]; then
    git clone --branch v4.4.8 --depth 1 --recurse-submodules \
        https://github.com/espressif/esp-idf.git "$idf_source"
fi
if [[ ! -d "$project/.git" ]]; then
    git clone --branch S3-i2s.16.1779.master-v4.3 --depth 1 --recurse-submodules \
        https://github.com/sle118/squeezelite-esp32.git "$project"
fi

for source in \
    components/display/display.c \
    components/display/display.h \
    components/display/stereo_oled.c \
    components/display/stereo_oled.h \
    components/display/stereo_oled_cyrillic.h \
    components/display/core/gds_private.h \
    components/display/core/ifaces/default_if_i2c.c \
    components/spotify/CMakeLists.txt \
    components/squeezelite/output_i2s.c \
    components/wifi-manager/network_manager_handlers.c \
    main/esp_app_main.c; do
    cp -- "$work_dir/sq1779/$source" "$project/$source"
done

export IDF_TOOLS_PATH="${IDF_TOOLS_PATH:-$HOME/.espressif}"
bootstrap="$build_root/python-bootstrap"
if [[ ! -x "$bootstrap/bin/uv" ]]; then
    python3 -m venv "$bootstrap"
    "$bootstrap/bin/python" -m pip install uv
fi

idf_python_env="$IDF_TOOLS_PATH/python_env/idf4.4_py3.11_env"
if [[ ! -x "$idf_python_env/bin/python" ]]; then
    "$bootstrap/bin/uv" venv --python 3.11 --managed-python --seed "$idf_python_env"
fi
export PATH="$idf_python_env/bin:$PATH"
export IDF_PATH="$idf_source"
python -m pip install -r "$idf_source/requirements.txt"
python "$idf_source/tools/idf_tools.py" install --targets=esp32s3
# Import the SDK paths directly. The interactive export script also runs
# idf.py's shell-completion hook, which is unnecessary in a batch build.
idf_exports=$(python "$idf_source/tools/idf_tools.py" export)
eval "$idf_exports"
python "$idf_source/tools/check_python_dependencies.py"
xtensa-esp32s3-elf-gcc --version
cd "$project"
export IDF_TARGET=esp32s3
sdkconfig="$project/sdkconfig"
build_dir="$project/build-dual-oled-s3"
if [[ -f "$sdkconfig" ]] && ! tr -d '\r' < "$sdkconfig" | grep -Fx 'CONFIG_IDF_TARGET="esp32s3"' >/dev/null; then
    mv -- "$sdkconfig" "$(mktemp "$project/sdkconfig.before-dual-oled.XXXXXX")"
fi
if [[ ! -f "$sdkconfig" ]]; then
    tr -d '\r' < build-scripts/S3-i2s-sdkconfig.defaults > "$sdkconfig"
fi
tr -d '\r' < "$sdkconfig" | grep -Fx 'CONFIG_IDF_TARGET="esp32s3"'
# The AirPlay build doesn't link the separate Spotify Connect client.
sed -i 's/^CONFIG_CSPOT_SINK=y\r*$/# CONFIG_CSPOT_SINK is not set/' "$sdkconfig"
printf 'Starting ESP32-S3 build in %s\n' "$build_dir"
python "$idf_source/tools/idf.py" -B "$build_dir" -D IDF_TARGET=esp32s3 \
    -D CMAKE_POLICY_VERSION_MINIMUM=3.5 -DDEPTH=16 -DBUILD_NUMBER=1779-16 build
test -s "$build_dir/squeezelite.bin"
cp -- "$build_dir/squeezelite.bin" "$work_dir/../outputs/squeezelite-dual-oled.bin"
sha256sum "$work_dir/../outputs/squeezelite-dual-oled.bin"
