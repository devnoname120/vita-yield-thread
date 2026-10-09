#!/bin/sh
set -eu

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
relay_dir=$(CDPATH= cd -- "$script_dir/.." && pwd)
project_root=$(CDPATH= cd -- "$script_dir/../../.." && pwd)
if [ "$#" -gt 1 ]; then
  echo "usage: $0 [build-directory-under-project-root]" >&2
  exit 2
fi
tmp_root="$project_root/.reverse-tmp"
mkdir -p "$tmp_root"
if [ "$#" -eq 1 ]; then
  build=$1
  case "$build" in
    "$project_root"/*) ;;
    *) echo "build directory must be under $project_root" >&2; exit 2 ;;
  esac
  mkdir -p "$build"
else
  build=$(mktemp -d "$tmp_root/vyr-device-local.XXXXXX")
fi
mkdir -p "$build/host" "$build/hard" "$build/soft"
sh -n "$script_dir/verify_local.sh"
python3 -m py_compile "$script_dir/verify_package.py" \
  "$script_dir/verify_package_tests.py"

clang -std=c11 -O1 -g -fno-omit-frame-pointer \
  -Wall -Wextra -Werror -DVYR_HOST_TEST -pthread \
  -fsanitize=address,undefined \
  "$relay_dir/vita_yield_relay.c" "$relay_dir/test_api.c" \
  "$relay_dir/relay_tests.c" -o "$build/host/relay-asan"
ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
  "$build/host/relay-asan" > "$build/host/relay-asan.log"

clang -std=c11 -O1 -g -fno-omit-frame-pointer \
  -Wall -Wextra -Werror -DVYR_HOST_TEST -pthread -fsanitize=thread \
  "$relay_dir/vita_yield_relay.c" "$relay_dir/test_api.c" \
  "$relay_dir/relay_tests.c" -o "$build/host/relay-tsan"
TSAN_OPTIONS=halt_on_error=1 \
  "$build/host/relay-tsan" > "$build/host/relay-tsan.log"

clang -std=c11 -O2 -Wall -Wextra -Werror -DVYR_HOST_TEST -pthread \
  "$relay_dir/vita_yield_relay.c" "$relay_dir/test_api.c" \
  "$relay_dir/relay_tests.c" -o "$build/host/relay-stress"
for iteration in $(seq 1 20); do
  "$build/host/relay-stress" >/dev/null
done
printf '20 repeated relay runs PASS\n' > "$build/host/relay-stress.log"
python3 "$relay_dir/scheduler_model.py" \
  --output "$build/host/relay-model-results.json" \
  > "$build/host/relay-model.log"

clang -std=c11 -O1 -g -fno-omit-frame-pointer \
  -Wall -Wextra -Werror -fsanitize=address,undefined \
  "$script_dir/harness_core_tests.c" "$script_dir/harness_core.c" \
  -o "$build/host/harness-core-tests"
ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
  "$build/host/harness-core-tests" > "$build/host/harness-core.log"

clang -std=c11 -O1 -g -fno-omit-frame-pointer \
  -Wall -Wextra -Werror -fsanitize=address,undefined \
  "$script_dir/device_report_tests.c" "$script_dir/device_report.c" \
  "$script_dir/harness_core.c" -o "$build/host/device-report-tests"
ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
  "$build/host/device-report-tests" > "$build/host/device-report.json"
python3 -m json.tool "$build/host/device-report.json" >/dev/null
(
  cd "$script_dir"
  python3 -m unittest -v verify_package_tests.py
) > "$build/host/package-tests.log" 2>&1

hard_rel=${build#"$project_root/"}/hard
soft_rel=${build#"$project_root/"}/soft
docker run --rm -v "$project_root:/src" \
  -w /src/yield-audit/public-relay/device-harness \
  vitasdk/vitasdk:latest sh -lc \
  "cmake -S . -B /src/$hard_rel -G Ninja -DCMAKE_BUILD_TYPE=Release && \
   cmake --build /src/$hard_rel --verbose"

docker run --rm -v "$project_root:/src" \
  -w /src/yield-audit/public-relay/device-harness \
  vitasdk/vitasdk:latest sh -lc \
  "set -eu; \
   common='-std=c11 -O2 -I. -I.. -Wall -Wextra -Wshadow -Wconversion -Wsign-conversion -Wstrict-prototypes -Wmissing-prototypes -fanalyzer'; \
   for source in main.c vita_tests.c device_report.c harness_core.c ../vita_yield_relay.c; do \
     echo \"=== \$source ===\"; \
     arm-vita-eabi-gcc \$common \
       -DVYR_HARNESS_SOURCE_SHA256=\\\"audit\\\" \
       -DVYR_RELAY_SOURCE_SHA256=\\\"audit\\\" \
       -c \"\$source\" -o /tmp/\$(basename \"\$source\").o; \
   done" > "$build/analyzer.log" 2>&1

python3 "$script_dir/verify_package.py" \
  --vpk "$build/hard/vita-yield-relay-device-test.vpk" \
  --self "$build/hard/vita-yield-relay-device-test.self" \
  --elf "$build/hard/vita-yield-relay-device-test" \
  --relay-source "$script_dir/../vita_yield_relay.c" \
  --harness-dir "$script_dir" \
  --output "$build/device-harness-verification.json" \
  > "$build/package-verification.log"
harness_hash=$(python3 -c \
  'import json,sys; print(json.load(open(sys.argv[1]))["sources"]["harness_sha256"])' \
  "$build/device-harness-verification.json")
relay_hash=$(python3 -c \
  'import json,sys; print(json.load(open(sys.argv[1]))["artifacts"]["relay_source"]["sha256"])' \
  "$build/device-harness-verification.json")

soft_image=$(docker images --format '{{.Repository}} {{.ID}}' |
  awk '$1=="vitasdk/vitasdk-softfp"{print $2; exit}')
if [ -z "$soft_image" ]; then
  echo "missing local vitasdk/vitasdk-softfp image" >&2
  exit 1
fi
docker run --rm -v "$project_root:/src" \
  -w /src/yield-audit/public-relay/device-harness \
  "$soft_image" sh -lc \
  "cmake -S . -B /src/$soft_rel -G Ninja -DCMAKE_BUILD_TYPE=Release && \
   cmake --build /src/$soft_rel --target vita-yield-relay-device-test --verbose"

docker run --rm -v "$project_root:/src" -w /src \
  vitasdk/vitasdk:latest sh -lc \
  "set -eu; \
   arm-vita-eabi-readelf -h /src/$hard_rel/vita-yield-relay-device-test > /src/${hard_rel%/hard}/hard-elf-header.txt; \
   arm-vita-eabi-readelf -A /src/$hard_rel/vita-yield-relay-device-test > /src/${hard_rel%/hard}/hard-elf-attributes.txt; \
   arm-vita-eabi-readelf -W -l /src/$hard_rel/vita-yield-relay-device-test > /src/${hard_rel%/hard}/hard-program-headers.txt; \
   arm-vita-eabi-nm -u /src/$hard_rel/vita-yield-relay-device-test > /src/${hard_rel%/hard}/hard-undefined.txt; \
   grep -q 'hard-float ABI' /src/${hard_rel%/hard}/hard-elf-header.txt; \
   if grep -Eq '(^|[[:space:]])U[[:space:]]' /src/${hard_rel%/hard}/hard-undefined.txt; then exit 1; fi; \
   if arm-vita-eabi-nm /src/$hard_rel/vita-yield-relay-device-test | grep -E '__atomic|__sync'; then exit 1; fi; \
   strings /src/$hard_rel/vita-yield-relay-device-test | grep -Fqx '$harness_hash'; \
   strings /src/$hard_rel/vita-yield-relay-device-test | grep -Fqx '$relay_hash'; \
   if strings /src/$hard_rel/vita-yield-relay-device-test | grep -E '192\\.168\\.|ftp://|1337|1338|curl'; then exit 1; fi"

docker run --rm -v "$project_root:/src" -w /src \
  "$soft_image" sh -lc \
  "set -eu; \
   arm-vita-eabi-readelf -h /src/$soft_rel/vita-yield-relay-device-test > /src/${soft_rel%/soft}/soft-elf-header.txt; \
   arm-vita-eabi-readelf -A /src/$soft_rel/vita-yield-relay-device-test > /src/${soft_rel%/soft}/soft-elf-attributes.txt; \
   arm-vita-eabi-nm -u /src/$soft_rel/vita-yield-relay-device-test > /src/${soft_rel%/soft}/soft-undefined.txt; \
   ! grep -q 'hard-float ABI' /src/${soft_rel%/soft}/soft-elf-header.txt; \
   if grep -Eq '(^|[[:space:]])U[[:space:]]' /src/${soft_rel%/soft}/soft-undefined.txt; then exit 1; fi; \
   if arm-vita-eabi-nm /src/$soft_rel/vita-yield-relay-device-test | grep -E '__atomic|__sync'; then exit 1; fi; \
   strings /src/$soft_rel/vita-yield-relay-device-test | grep -Fqx '$harness_hash'; \
   strings /src/$soft_rel/vita-yield-relay-device-test | grep -Fqx '$relay_hash'; \
   if strings /src/$soft_rel/vita-yield-relay-device-test | grep -E '192\\.168\\.|ftp://|1337|1338|curl'; then exit 1; fi"

(
  cd "$build"
  shasum -a 256 \
    hard/vita-yield-relay-device-test \
    hard/vita-yield-relay-device-test.self \
    hard/vita-yield-relay-device-test.vpk \
    soft/vita-yield-relay-device-test \
    device-harness-verification.json \
    host/relay-asan.log host/relay-tsan.log \
    host/relay-stress.log host/relay-model-results.json \
    host/harness-core.log host/device-report.json \
    > SHA256SUMS
)

printf 'Local harness verification PASS\nBuild: %s\nDeployment: NOT PERFORMED\n' "$build"
