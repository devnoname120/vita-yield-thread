#!/bin/sh
set -eu

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
plugin_dir=$(CDPATH= cd -- "$script_dir/../plugin" && pwd)
project_root=$(CDPATH= cd -- "$script_dir/../../.." && pwd)
if [ "$#" -gt 1 ]; then
  echo "usage: $0 [build-directory-under-project-root]" >&2
  exit 2
fi
mkdir -p "$project_root/.reverse-tmp"
if [ "$#" -eq 1 ]; then
  build=$1
  case "$build" in
    "$project_root"/*) ;;
    *) echo "build directory must be under $project_root" >&2; exit 2 ;;
  esac
  mkdir -p "$build"
else
  build=$(mktemp -d "$project_root/.reverse-tmp/vyr-plugin-harness-local.XXXXXX")
fi
mkdir -p "$build/host" "$build/plugin" "$build/hard" "$build/soft"
sh -n "$script_dir/verify_local.sh"
python3 -m py_compile "$script_dir/verify_package.py" \
  "$script_dir/verify_package_tests.py"

sh "$plugin_dir/verify_local.sh" "$build/plugin"
plugin_identity=$(python3 - "$project_root" <<'PY'
import hashlib
import sys
from pathlib import Path
root = Path(sys.argv[1])
paths = (
    'yield-audit/public-relay/plugin/CMakeLists.txt',
    'yield-audit/public-relay/plugin/main.c',
    'yield-audit/public-relay/plugin/delay_hook_policy.c',
    'yield-audit/public-relay/plugin/delay_hook_policy.h',
    'yield-audit/public-relay/plugin/vita_yield_thread_plugin.h',
    'yield-audit/public-relay/plugin/vita-yield-thread.yml',
    'yield-audit/public-relay/vita_yield_thread.c',
    'yield-audit/public-relay/vita_yield_thread.h',
    'yield-audit/public-relay/vita_yield_relay.c',
    'yield-audit/public-relay/vita_yield_relay.h',
    'yield-audit/public-relay/vita_yield_relay_internal.h',
)
material = bytearray()
for relative in paths:
    material.extend(hashlib.sha256((root / relative).read_bytes()).hexdigest().encode() + b'|')
print(hashlib.sha256(material).hexdigest())
PY
)

clang -std=c11 -O1 -g -fno-omit-frame-pointer \
  -Wall -Wextra -Werror -fsanitize=address,undefined \
  "$script_dir/plugin_report_tests.c" "$script_dir/plugin_report.c" \
  "$script_dir/../device-harness/harness_core.c" \
  -I "$script_dir" -I "$script_dir/../device-harness" \
  -o "$build/host/plugin-report-tests"
ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
  "$build/host/plugin-report-tests" \
  > "$build/host/plugin-report.json" 2> "$build/host/plugin-report.log"
python3 -m json.tool "$build/host/plugin-report.json" >/dev/null
(
  cd "$script_dir"
  python3 -m unittest -v verify_package_tests.py
) > "$build/host/package-tests.log" 2>&1
python3 "$script_dir/scheduler_model.py" \
  --output "$build/host/scheduler-model.json" \
  > "$build/host/scheduler-model.log"

hard_rel=${build#"$project_root/"}/hard
soft_rel=${build#"$project_root/"}/soft
plugin_hard_rel=${build#"$project_root/"}/plugin/hard
plugin_soft_rel=${build#"$project_root/"}/plugin/soft
docker run --rm -v "$project_root:/src" \
  -w /src/yield-audit/public-relay/plugin-harness \
  vitasdk/vitasdk:latest sh -lc \
  "cmake -S . -B /src/$hard_rel -G Ninja -DCMAKE_BUILD_TYPE=Release \
     -DVYRP_PLUGIN_STUB_DIR=/src/$plugin_hard_rel \
     -DVYRP_EXPECTED_PLUGIN_SOURCE_SHA256=$plugin_identity && \
   cmake --build /src/$hard_rel --verbose"

soft_image=$(docker images --format '{{.Repository}} {{.ID}}' |
  awk '$1=="vitasdk/vitasdk-softfp"{print $2; exit}')
if [ -z "$soft_image" ]; then
  echo "missing local vitasdk/vitasdk-softfp image" >&2
  exit 1
fi
docker run --rm -v "$project_root:/src" \
  -w /src/yield-audit/public-relay/plugin-harness \
  "$soft_image" sh -lc \
  "cmake -S . -B /src/$soft_rel -G Ninja -DCMAKE_BUILD_TYPE=Release \
     -DVYRP_PLUGIN_STUB_DIR=/src/$plugin_soft_rel \
     -DVYRP_EXPECTED_PLUGIN_SOURCE_SHA256=$plugin_identity && \
   cmake --build /src/$soft_rel --target vita-yield-plugin-test --verbose"

python3 "$script_dir/verify_package.py" \
  --vpk "$build/hard/vita-yield-plugin-test.vpk" \
  --self "$build/hard/vita-yield-plugin-test.self" \
  --elf "$build/hard/vita-yield-plugin-test" \
  --velf "$build/hard/vita-yield-plugin-test.velf" \
  --plugin-stub "$build/plugin/hard/libvita_yield_thread_stub_weak.a" \
  --plugin-source-identity "$plugin_identity" \
  --harness-dir "$script_dir" \
  --output "$build/plugin-harness-verification.json" \
  > "$build/package-verification.log"
harness_identity=$(python3 -c \
  'import json,sys; print(json.load(open(sys.argv[1]))["sources"]["harness_sha256"])' \
  "$build/plugin-harness-verification.json")

docker run --rm -v "$project_root:/src" \
  -w /src/yield-audit/public-relay/plugin-harness \
  vitasdk/vitasdk:latest sh -lc \
  "set -eu; common='-std=c11 -O2 -I. -I../device-harness -I../plugin -Wall -Wextra -Wshadow -Wconversion -Wsign-conversion -Wstrict-prototypes -Wmissing-prototypes -fanalyzer'; for source in main.c plugin_tests.c plugin_report.c ../device-harness/harness_core.c; do echo \"=== \$source ===\"; arm-vita-eabi-gcc \$common -DVYRP_EXPECTED_PLUGIN_SOURCE_SHA256=\\\"$plugin_identity\\\" -DVYRP_HARNESS_SOURCE_SHA256=\\\"$harness_identity\\\" -c \"\$source\" -o /tmp/\$(basename \"\$source\").o; done" \
  > "$build/analyzer.log" 2>&1

docker run --rm -v "$project_root:/src" -w /src \
  vitasdk/vitasdk:latest sh -lc \
  "set -eu; \
   arm-vita-eabi-readelf -h /src/$hard_rel/vita-yield-plugin-test > /src/${hard_rel%/hard}/hard-elf-header.txt; \
   arm-vita-eabi-readelf -A /src/$hard_rel/vita-yield-plugin-test > /src/${hard_rel%/hard}/hard-elf-attributes.txt; \
   arm-vita-eabi-readelf -W -l /src/$hard_rel/vita-yield-plugin-test > /src/${hard_rel%/hard}/hard-program-headers.txt; \
   arm-vita-eabi-nm -u /src/$hard_rel/vita-yield-plugin-test > /src/${hard_rel%/hard}/hard-undefined.txt; \
   grep -q 'hard-float ABI' /src/${hard_rel%/hard}/hard-elf-header.txt; \
   if grep -Eq '(^|[[:space:]])U[[:space:]]' /src/${hard_rel%/hard}/hard-undefined.txt; then exit 1; fi; \
   if arm-vita-eabi-nm /src/$hard_rel/vita-yield-plugin-test | grep -E '__atomic|__sync'; then exit 1; fi; \
   strings /src/$hard_rel/vita-yield-plugin-test | grep -Fqx '$plugin_identity'; \
   strings /src/$hard_rel/vita-yield-plugin-test | grep -Fqx '$harness_identity'; \
   if strings /src/$hard_rel/vita-yield-plugin-test | grep -E '192\\.168\\.|ftp://|curl[[:space:]]'; then exit 1; fi"

docker run --rm -v "$project_root:/src" -w /src \
  "$soft_image" sh -lc \
  "set -eu; \
   arm-vita-eabi-readelf -h /src/$soft_rel/vita-yield-plugin-test > /src/${soft_rel%/soft}/soft-elf-header.txt; \
   arm-vita-eabi-readelf -A /src/$soft_rel/vita-yield-plugin-test > /src/${soft_rel%/soft}/soft-elf-attributes.txt; \
   arm-vita-eabi-nm -u /src/$soft_rel/vita-yield-plugin-test > /src/${soft_rel%/soft}/soft-undefined.txt; \
   ! grep -q 'hard-float ABI' /src/${soft_rel%/soft}/soft-elf-header.txt; \
   if grep -Eq '(^|[[:space:]])U[[:space:]]' /src/${soft_rel%/soft}/soft-undefined.txt; then exit 1; fi; \
   if arm-vita-eabi-nm /src/$soft_rel/vita-yield-plugin-test | grep -E '__atomic|__sync'; then exit 1; fi; \
   strings /src/$soft_rel/vita-yield-plugin-test | grep -Fqx '$plugin_identity'; \
   strings /src/$soft_rel/vita-yield-plugin-test | grep -Fqx '$harness_identity'; \
   if strings /src/$soft_rel/vita-yield-plugin-test | grep -E '192\\.168\\.|ftp://|curl[[:space:]]'; then exit 1; fi"

(
  cd "$build"
  find . -type f ! -name SHA256SUMS -print0 | sort -z | xargs -0 shasum -a 256 > SHA256SUMS
)
printf 'Plugin harness local verification PASS\nBuild: %s\nPlugin source identity: %s\nHarness source identity: %s\nDeployment: NOT PERFORMED\n' \
  "$build" "$plugin_identity" "$harness_identity"
