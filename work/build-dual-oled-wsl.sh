#!/usr/bin/env bash
set -euo pipefail

work_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
build_root="$HOME/squeezelite-dual-oled"
idf_source="$build_root/esp-idf"
project="$build_root/squeezelite-v1.1"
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

check_revision() {
    if [[ $(git -C "$1" rev-parse HEAD) != "$2" ]]; then
        echo "Unexpected dependency revision in $1" >&2
        exit 1
    fi
}
check_revision "$idf_source" e499576efdb086551abe309a72899302f82077b7
check_revision "$project" feba031be516892b8c3924ebb462076d6f697189
if git -C "$project" submodule status --recursive | grep -E '^[-+U]'; then
    echo "Missing or mismatched Squeezelite submodule" >&2
    exit 1
fi

# Populate only the pinned project copy. Keep the upstream RAOP constant
# in its original repository, even when building from an exported ZIP.
python3 - "$work_dir" "$project" <<'PY'
from pathlib import Path
import re, subprocess, sys
work, dest = map(Path, sys.argv[1:])
raw = subprocess.check_output(["git", "-C", str(dest), "show", "HEAD:components/raop/raop.c"])
decl = re.search(rb"const static char super_secret_key\[\] =[^;]*;", raw)
if not decl:
    raise SystemExit("Cannot find pinned upstream RAOP declaration")
(dest / "components/raop/raop_upstream_key.inc").write_bytes(decl.group() + b"\n")
# The two ELFs share the audio component. Link the full web panel only with the main app.
app_unit = "components/platform_console/app_squeezelite/cmd_squeezelite.c"
unit = subprocess.check_output(["git", "-C", str(dest), "show", "HEAD:"+app_unit])
unit += b'\n#include "../../squeezelite/diagnostic_page.h"\n'
if (dest/app_unit).read_bytes() != unit:
    (dest/app_unit).write_bytes(unit)
names = (work / "overlay-files.txt").read_text().splitlines()
if sorted(names) != sorted(p.relative_to(work / "sq1779").as_posix()
                           for p in (work / "sq1779").rglob("*")
                           if p.suffix in (".c", ".h", ".txt") and p.is_file()):
    raise SystemExit("Overlay manifest is incomplete or inconsistent")
for name in names:
    path = Path(name)
    if path.is_absolute() or ".." in path.parts or path.suffix not in (".h", ".c", ".txt"):
        raise SystemExit("Unexpected overlay path")
    data = (work / "sq1779" / path).read_bytes()
    target = dest / path
    if not target.exists() or target.read_bytes() != data:
        target.write_bytes(data)
PY
# A source digest also identifies builds from a ZIP without Git metadata.
build_id=$(cd "$work_dir" && { sha256sum build-dual-oled-wsl.sh overlay-files.txt
    while IFS= read -r f; do sha256sum "sq1779/$f"; done < overlay-files.txt
} | sha256sum | cut -c1-10)
export PROJECT_VER="1.3.3-$build_id"
printf 'AirPlay firmware %s\n' "$PROJECT_VER"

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
if [[ ${AIRPLAY_OFFLINE:-0} != 1 ]]; then
    python -m pip install -r "$idf_source/requirements.txt"
    python "$idf_source/tools/idf_tools.py" install --targets=esp32s3
fi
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
    -D PROJECT_VER="$PROJECT_VER" -D CMAKE_POLICY_VERSION_MINIMUM=3.5 -DDEPTH=16 -DBUILD_NUMBER=1779-16 build
test -s "$build_dir/squeezelite.bin"
python - "$build_dir" "$PROJECT_VER" <<'PY'
from pathlib import Path
import hashlib, struct, sys
folder = Path(sys.argv[1])
image = (folder / "squeezelite.bin").read_bytes()
pt = (folder / "partition_table/partition-table.bin").read_bytes()
if image[0] != 0xe9 or image[12:14] != bytes([9, 0]) or image[23] != 1:
    raise SystemExit("Not a hashed ESP32-S3 application")
if image[-32:] != hashlib.sha256(image[:-32]).digest():
    raise SystemExit("Invalid image digest")
if image[48:80].rstrip(bytes([0])).decode() != sys.argv[2]:
    raise SystemExit("Application version does not match overlay")
if not any(t == 0 and st == 16 and offset == 0x150000 and size >= len(image)
           for magic,t,st,offset,size in (struct.unpack_from("<HBBII",pt,i)
              for i in range(0,len(pt)-31,32)) if magic == 0x50aa):
    raise SystemExit("Application does not fit the expected OTA partition")
print("Image verified:", sys.argv[2], len(image), "bytes")
PY
cp -- "$build_dir/squeezelite.bin" "$work_dir/../outputs/airplay-1.3.3.bin"
python "$work_dir/package-release.py" "$build_dir" "$work_dir/../outputs"
