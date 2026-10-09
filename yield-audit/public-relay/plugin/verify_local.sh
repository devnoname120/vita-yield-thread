#!/bin/sh
set -eu

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
relay_dir=$(CDPATH= cd -- "$script_dir/.." && pwd)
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
  build=$(mktemp -d "$project_root/.reverse-tmp/vyr-plugin-local.XXXXXX")
fi
mkdir -p "$build/host" "$build/hard" "$build/soft"

clang -std=c11 -O1 -g -fno-omit-frame-pointer \
  -Wall -Wextra -Werror -fsanitize=address,undefined \
  "$script_dir/delay_hook_policy.c" "$script_dir/delay_hook_policy_tests.c" \
  -I "$relay_dir" -I "$script_dir" -o "$build/host/hook-policy-asan"
ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
  "$build/host/hook-policy-asan" > "$build/host/hook-policy-asan.log"

compile_lifecycle() {
  scenario=$1
  extra=$2
  clang -std=c11 -O1 -g -fno-omit-frame-pointer \
    -Wall -Wextra -Werror -DVYR_HOST_TEST -fsanitize=address,undefined $extra \
    '-DVYR_PLUGIN_SOURCE_SHA256="0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"' \
    -I "$script_dir/host-test/include" -I "$script_dir" -I "$relay_dir" \
    "$script_dir/main.c" "$script_dir/delay_hook_policy.c" \
    "$script_dir/host-test/plugin_lifetime_tests.c" \
    -o "$build/host/lifecycle-$scenario"
  ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
    "$build/host/lifecycle-$scenario" > "$build/host/lifecycle-$scenario.log"
}
compile_lifecycle success ''
compile_lifecycle optional-failure '-DVYR_TEST_OPTIONAL_FAILURE'
compile_lifecycle delay-failure '-DVYR_TEST_DELAY_FAILURE'
compile_lifecycle post-activation-failure '-DVYR_TEST_POST_ACTIVATION_FAILURE'

compile_thread_api() {
  name=$1
  sanitizer=$2
  extra=$3
  clang -std=c11 -O1 -g -fno-omit-frame-pointer \
    -Wall -Wextra -Werror -DVYR_HOST_TEST -pthread $extra \
    -fsanitize="$sanitizer" \
    "$relay_dir/vita_yield_relay.c" "$relay_dir/vita_yield_thread.c" \
    "$relay_dir/test_api.c" "$relay_dir/thread_api_tests.c" \
    -o "$build/host/$name"
  case "$sanitizer" in
    thread) TSAN_OPTIONS=halt_on_error=1 "$build/host/$name" > "$build/host/$name.log" ;;
    *) ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
       "$build/host/$name" > "$build/host/$name.log" ;;
  esac
}
compile_thread_api thread-api-asan address,undefined ''
compile_thread_api thread-cap-asan address,undefined '-DVYR_CAP_TEST -DVYR_MAX_LIVE_RELAYS=2'
compile_thread_api thread-pool-asan address,undefined '-DVYR_RELAY_POOL_CAPACITY=64'
compile_thread_api thread-api-tsan thread ''
compile_thread_api thread-cap-tsan thread '-DVYR_CAP_TEST -DVYR_MAX_LIVE_RELAYS=2'
compile_thread_api thread-pool-tsan thread '-DVYR_RELAY_POOL_CAPACITY=64'

clang -std=c11 -O1 -g -fno-omit-frame-pointer \
  -Wall -Wextra -Werror -DVYR_HOST_TEST -DVYR_RELAY_POOL_CAPACITY=2 \
  -pthread -fsanitize=address,undefined \
  "$relay_dir/vita_yield_relay.c" "$relay_dir/test_api.c" \
  "$relay_dir/relay_pool_tests.c" -o "$build/host/relay-pool-asan"
ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
  "$build/host/relay-pool-asan" > "$build/host/relay-pool-asan.log"

hard_rel=${build#"$project_root/"}/hard
soft_rel=${build#"$project_root/"}/soft
docker run --rm -v "$project_root:/src" -w /src/yield-audit/public-relay/plugin \
  vitasdk/vitasdk:latest sh -lc \
  "cmake -S . -B /src/$hard_rel -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build /src/$hard_rel --verbose"
soft_image=$(docker images --format '{{.Repository}} {{.ID}}' |
  awk '$1=="vitasdk/vitasdk-softfp"{print $2; exit}')
if [ -z "$soft_image" ]; then
  echo "missing local vitasdk/vitasdk-softfp image" >&2
  exit 1
fi
docker run --rm -v "$project_root:/src" -w /src/yield-audit/public-relay/plugin \
  "$soft_image" sh -lc \
  "cmake -S . -B /src/$soft_rel -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build /src/$soft_rel --verbose"

docker run --rm -v "$project_root:/src" -w /src/yield-audit/public-relay/plugin \
  vitasdk/vitasdk:latest sh -lc \
  "set -eu; common='-std=c11 -O2 -I. -I.. -DVYR_RELAY_POOL_CAPACITY=64 -Wall -Wextra -Wshadow -Wconversion -Wsign-conversion -Wstrict-prototypes -Wmissing-prototypes -fanalyzer'; for source in main.c delay_hook_policy.c ../vita_yield_thread.c ../vita_yield_relay.c; do echo \"=== \$source ===\"; arm-vita-eabi-gcc \$common -c \"\$source\" -o /tmp/\$(basename \"\$source\").o; done" \
  > "$build/analyzer.log" 2>&1

docker run --rm -v "$project_root:/src" -w /src vitasdk/vitasdk:latest sh -lc \
  "set -eu; arm-vita-eabi-readelf -h /src/$hard_rel/vita-yield-thread > /src/${hard_rel%/hard}/hard-elf-header.txt; arm-vita-eabi-readelf -A /src/$hard_rel/vita-yield-thread > /src/${hard_rel%/hard}/hard-elf-attributes.txt; arm-vita-eabi-readelf -W -l /src/$hard_rel/vita-yield-thread > /src/${hard_rel%/hard}/hard-program-headers.txt; arm-vita-eabi-nm -u /src/$hard_rel/vita-yield-thread > /src/${hard_rel%/hard}/hard-undefined.txt; arm-vita-eabi-nm -an /src/$hard_rel/vita-yield-thread > /src/${hard_rel%/hard}/hard-all-symbols.txt; arm-vita-eabi-nm /src/$hard_rel/vita-yield-thread | grep -E '__atomic|__sync' > /src/${hard_rel%/hard}/hard-atomic.txt || true; arm-vita-eabi-objdump -d /src/$hard_rel/vita-yield-thread > /src/${hard_rel%/hard}/hard-disassembly.txt; grep -q 'hard-float ABI' /src/${hard_rel%/hard}/hard-elf-header.txt; test ! -s /src/${hard_rel%/hard}/hard-undefined.txt; test ! -s /src/${hard_rel%/hard}/hard-atomic.txt; if grep -Eq 'SceLibc_|[[:space:]](calloc|free|memset)$' /src/${hard_rel%/hard}/hard-all-symbols.txt; then echo 'forbidden SceLibc dependency in hard-float SUPRX input' >&2; exit 1; fi; if strings /src/$hard_rel/vita-yield-thread.velf | grep -Fqx SceLibc; then echo 'forbidden SceLibc import in hard-float VELF' >&2; exit 1; fi"
docker run --rm -v "$project_root:/src" -w /src "$soft_image" sh -lc \
  "set -eu; arm-vita-eabi-readelf -h /src/$soft_rel/vita-yield-thread > /src/${soft_rel%/soft}/soft-elf-header.txt; arm-vita-eabi-readelf -A /src/$soft_rel/vita-yield-thread > /src/${soft_rel%/soft}/soft-elf-attributes.txt; arm-vita-eabi-nm -u /src/$soft_rel/vita-yield-thread > /src/${soft_rel%/soft}/soft-undefined.txt; arm-vita-eabi-nm -an /src/$soft_rel/vita-yield-thread > /src/${soft_rel%/soft}/soft-all-symbols.txt; arm-vita-eabi-nm /src/$soft_rel/vita-yield-thread | grep -E '__atomic|__sync' > /src/${soft_rel%/soft}/soft-atomic.txt || true; ! grep -q 'hard-float ABI' /src/${soft_rel%/soft}/soft-elf-header.txt; test ! -s /src/${soft_rel%/soft}/soft-undefined.txt; test ! -s /src/${soft_rel%/soft}/soft-atomic.txt; if grep -Eq 'SceLibc_|[[:space:]](calloc|free|memset)$' /src/${soft_rel%/soft}/soft-all-symbols.txt; then echo 'forbidden SceLibc dependency in soft-float SUPRX input' >&2; exit 1; fi; if strings /src/$soft_rel/vita-yield-thread.velf | grep -Fqx SceLibc; then echo 'forbidden SceLibc import in soft-float VELF' >&2; exit 1; fi"

(
  cd "$build"
  find . -type f ! -name SHA256SUMS -print0 | sort -z | xargs -0 shasum -a 256 > SHA256SUMS
)
printf 'Plugin local verification PASS\nBuild: %s\nDeployment: NOT PERFORMED\n' "$build"
