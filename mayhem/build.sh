#!/usr/bin/env bash
#
# mayhem/build.sh — build this repo's fuzz harness(es). EDIT per repo.
#
# Runs inside the commit image (mayhem/Dockerfile) as `mayhem` in /mayhem. The base image
# (ghcr.io/savantenvs/base) already exports the build contract — use these, don't redefine:
#   CC, CXX             stock clang / clang++
#   LIB_FUZZING_ENGINE  -fsanitize=fuzzer   (link into each harness that has a LLVMFuzzer entry)
#   SANITIZER_FLAGS     -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
#                       (ASan + UBSan, both set to HALT — so Mayhem catches memory AND UB defects)
#   DEBUG_FLAGS         -g -gdwarf-3   (DWARF debug info — always on for fuzz/standalone builds,
#                       independent of the sanitizer off-switch; DWARF version must be < 4)
#   RUST_DEBUG_FLAGS    -C debuginfo=2 -C force-frame-pointers=yes -C llvm-args=-gdwarf-3
#                       (thread through RUSTFLAGS on every cargo-fuzz build)
#   GO_DEBUG_FLAGS      -gcflags=all=-N -l
#                       (thread through go build / go-fuzz-build so the linked ELF keeps symbols)
#   SRC                 /mayhem (the repo source)
#
# Contract: build EVERYTHING here — one runnable binary per fuzz harness, AND the project's test
# suite (so mayhem/test.sh only has to RUN it, never compile). Keep it ADDITIVE (build upstream as
# upstream documents; don't edit upstream files). IMPORTANT: build the PROJECT ITSELF with
# $SANITIZER_FLAGS and $DEBUG_FLAGS (not just the harness) so the fuzzed code is instrumented
# AND carries DWARF < 4 symbols — otherwise ASan/UBSan only see the harness, not the library
# you're trying to find bugs in, and backtraces won't resolve project source lines. Build the TEST
# suite with the project's NORMAL flags (a clean, independent build) so test.sh stays an honest
# functional oracle and won't false-fail on benign UB. Leave the test binary/runner where test.sh
# expects it.
set -euo pipefail

# clang rejects SOURCE_DATE_EPOCH='' (empty) — it must be unset or a valid integer.
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH

# Build knobs come from the ENVIRONMENT (overridable), with sane defaults — no if-statements,
# just parameter-expansion fallbacks. Default sanitizers are the base's ASan+UBSan (halting); override
# per build via the Dockerfile's `--build-arg SANITIZER_FLAGS="..."`.
# NB: SANITIZER_FLAGS uses `=` (no colon) on purpose — `=` only fills when the var is UNSET, so an
# explicit EMPTY value (`--build-arg SANITIZER_FLAGS=`) is honored and builds with NO sanitizers
# (useful when you want the program's natural crash / full backtrace, not an ASan report). The other
# knobs use `:=` (default on empty too). MAYHEM_JOBS sets build parallelism (falls back to nproc).
: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
# DEBUG_FLAGS carries DWARF debug info INDEPENDENTLY of the sanitizer off-switch (so an empty
# SANITIZER_FLAGS still yields DWARF symbols). DWARF MUST be < 4 (Mayhem triage can't read >=4); clang-19's
# plain `-g` emits DWARF-5, so `-gdwarf-3` is explicit. Apply $DEBUG_FLAGS to the fuzz/harness/standalone
# builds (NOT the test/oracle build). Rust/Go carry the same intent via their language flags below.
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${RUST_DEBUG_FLAGS:=-C debuginfo=2 -C force-frame-pointers=yes -C llvm-args=-gdwarf-3}"
: "${GO_DEBUG_FLAGS:=-gcflags=all=-N -l}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
# COVERAGE_FLAGS: empty by default → no effect on the normal oracle build. Set it via the Dockerfile's
# `--build-arg COVERAGE_FLAGS="-fprofile-instr-generate -fcoverage-mapping"` to instrument the TEST
# build for source-coverage measurement (how much of the project the test suite actually exercises —
# a quality signal for the oracle; complements the anti-reward-hack sabotage check). APPEND it to the
# test build's compile+link flags in step 3 (NOT the fuzz build); after `test.sh` runs, merge with
# `llvm-profdata` and report with `llvm-cov`. Empty value is honored (`=`, not `:=`).
: "${COVERAGE_FLAGS=}"
export SANITIZER_FLAGS DEBUG_FLAGS RUST_DEBUG_FLAGS GO_DEBUG_FLAGS CC CXX LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS

cd "$SRC"

# multipass's own CMake build needs its vcpkg closure (Qt6, gRPC, QEMU, Rust cxx bridge, ...), which
# takes hours to build. The fuzzed sources below only need a few libraries, so they are compiled
# directly against apt packages (c-ares, Boost headers, Qt6 Core, yaml-cpp, protobuf/gRPC headers,
# the cxx crate's header) plus fmt 11, which apt lacks (cached by the Dockerfile under
# /opt/toolchains/deps). Objects go to mayhem/build/ (gitignored by upstream's `build` pattern).
OUT="$SRC/mayhem/build"
FMT_DIR="${FMT_DIR:-/opt/toolchains/deps/fmt-11.1.4}"
XZE_DIR="${XZE_DIR:-/opt/toolchains/deps/xz-embedded-2024-12-30}/src"
mkdir -p "$OUT/fuzz" "$OUT/test" "$OUT/gen/multipass/rpc" "$OUT/inc/rust"

# Generated headers multipass/format.h includes (upstream generates them with protoc in src/rpc).
protoc -I"$SRC/src/rpc" --cpp_out="$OUT/gen/multipass/rpc" --grpc_out="$OUT/gen/multipass/rpc" \
    --plugin=protoc-gen-grpc="$(command -v grpc_cpp_plugin)" "$SRC/src/rpc/multipass.proto"
# <rust/cxx.h> (included by multipass/logging/log.h) is the cxx crate's header (apt librust-cxx-dev).
cp -f "$(ls -d /usr/share/cargo/registry/cxx-1.*/include | sort -V | tail -1)/cxx.h" "$OUT/inc/rust/cxx.h"

# ip_address.cpp uses std::ranges::all_of without including <algorithm> (it arrives transitively in
# upstream's vcpkg build), hence -include algorithm.
CXXSTD="-std=c++23 -include algorithm -DFMT_HEADER_ONLY"
INCS="-I$SRC -I$SRC/include -I$OUT/gen -I$OUT/inc -I$FMT_DIR/include -I$XZE_DIR/linux/include/linux
      -DXZ_USE_CRC64 $(pkg-config --cflags Qt6Core)"
# xz-embedded, compiled the way upstream's vcpkg port builds it (3rd-party/vcpkg-ports/xz-embedded:
# these four files, XZ_USE_CRC64, no BCJ filters). It parses the image bytes, so it is instrumented too.
XZE_SRCS="xz_crc32.c xz_crc64.c xz_dec_lzma2.c xz_dec_stream.c"
XZE_INCS="-DXZ_USE_CRC64 -I$XZE_DIR/userspace -I$XZE_DIR/linux/include/linux -I$XZE_DIR/linux/lib/xz"
# log.cpp also defines logging::rust::log_message (the Rust logging bridge, needing the Rust cxx
# runtime); nothing here calls it, and lld drops it with --gc-sections (GNU ld keeps the reference).
SECTIONS="-ffunction-sections -fdata-sections"
LINK_GC="-fuse-ld=lld -Wl,--gc-sections"

# Project sources each target reaches, and the libraries they need.
declare -A TARGET_SRCS=(
  [dns_make_response]="src/network/dns_message.cpp"
  [ip_address]="src/network/ip_address.cpp"
  [cloud_init_yaml]="src/utils/yaml_node_utils.cpp"
  [memory_size]="src/utils/memory_size.cpp src/logging/log.cpp src/logging/log_location.cpp"
)
declare -A TARGET_LIBS=(
  [dns_make_response]="-lcares"
  [ip_address]=""
  [cloud_init_yaml]="-lyaml-cpp"
  [memory_size]="$(pkg-config --libs Qt6Core)"
)
ALL_SRCS="src/network/dns_message.cpp src/network/ip_address.cpp src/utils/yaml_node_utils.cpp
          src/utils/memory_size.cpp src/logging/log.cpp src/logging/log_location.cpp
          src/xz_decoder/xz_image_decoder.cpp"

# 1) The project code with $SANITIZER_FLAGS + $DEBUG_FLAGS (instrumented, DWARF 3).
FUZZ_FLAGS="$SANITIZER_FLAGS $DEBUG_FLAGS -O1 -fsanitize=fuzzer-no-link $SECTIONS"
for f in $ALL_SRCS; do
  $CXX $CXXSTD $FUZZ_FLAGS $INCS -c "$SRC/$f" -o "$OUT/fuzz/$(basename "${f%.cpp}").o"
done
xze_objs=()
for f in $XZE_SRCS; do
  $CC $FUZZ_FLAGS $XZE_INCS -c "$XZE_DIR/linux/lib/xz/$f" -o "$OUT/fuzz/xze_${f%.c}.o"
  xze_objs+=("$OUT/fuzz/xze_${f%.c}.o")
done
rm -f "$OUT/fuzz/xz-embedded.a" && ar rcs "$OUT/fuzz/xz-embedded.a" "${xze_objs[@]}"
$CXX $SANITIZER_FLAGS $DEBUG_FLAGS -c "$SRC/mayhem/lsan_off.cc" -o "$OUT/fuzz/lsan_off.o"
$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c "$STANDALONE_FUZZ_MAIN" -o "$OUT/fuzz/standalone_main.o"

# 2) Each harness twice: the libFuzzer binary and the run-once standalone reproducer.
for h in "${!TARGET_SRCS[@]}"; do
  objs=()
  for f in ${TARGET_SRCS[$h]}; do objs+=("$OUT/fuzz/$(basename "${f%.cpp}").o"); done
  $CXX $CXXSTD $FUZZ_FLAGS $INCS -c "$SRC/mayhem/harnesses/fuzz_$h.cpp" -o "$OUT/fuzz/fuzz_$h.o"
  $CXX $SANITIZER_FLAGS $DEBUG_FLAGS $LIB_FUZZING_ENGINE $LINK_GC "$OUT/fuzz/fuzz_$h.o" "${objs[@]}" \
      "$OUT/fuzz/lsan_off.o" ${TARGET_LIBS[$h]} -o "$SRC/fuzz_$h"
  $CXX $SANITIZER_FLAGS $DEBUG_FLAGS $LINK_GC "$OUT/fuzz/standalone_main.o" "$OUT/fuzz/fuzz_$h.o" \
      "${objs[@]}" "$OUT/fuzz/lsan_off.o" ${TARGET_LIBS[$h]} -o "$SRC/fuzz_$h-standalone"
done

# xz_decoder is a file-input target (`xz_decoder @@`, see mayhem/harnesses/xz_decoder_main.cpp for why),
# so no libFuzzer runtime and no -standalone twin: the binary is its own reproducer. The decoder and
# xz-embedded still carry SanCov (fuzzer-no-link) and the sanitizers.
$CXX $CXXSTD $FUZZ_FLAGS $INCS -c "$SRC/mayhem/harnesses/xz_decoder_main.cpp" -o "$OUT/fuzz/xz_decoder_main.o"
$CXX $SANITIZER_FLAGS $DEBUG_FLAGS -fsanitize=fuzzer-no-link $LINK_GC "$OUT/fuzz/xz_decoder_main.o" \
    "$OUT/fuzz/xz_image_decoder.o" "$OUT/fuzz/xz-embedded.a" "$OUT/fuzz/lsan_off.o" -o "$SRC/xz_decoder"

# 3) The known-answer suite (mayhem/tests/known_answers.cpp) with normal flags, for test.sh.
xze_test=()
for f in $XZE_SRCS; do
  $CC -O2 $SECTIONS $COVERAGE_FLAGS $XZE_INCS -c "$XZE_DIR/linux/lib/xz/$f" -o "$OUT/test/xze_${f%.c}.o"
  xze_test+=("$OUT/test/xze_${f%.c}.o")
done
$CXX $CXXSTD -O2 $SECTIONS $COVERAGE_FLAGS $INCS "$SRC/mayhem/tests/known_answers.cpp" \
    $(for f in $ALL_SRCS; do echo "$SRC/$f"; done) "${xze_test[@]}" $LINK_GC -lcares -lyaml-cpp \
    $(pkg-config --libs Qt6Core) -o "$OUT/test/known_answers"

# 4) Upstream's own gtest files for the code above (tests/unit/*), with normal flags, for test.sh.
# The rest of tests/unit needs the full vcpkg closure and its mock framework; these six only need
# gtest/gmock, multipass/format.h (whose generated RPC header is made above) and tests/unit/common.cpp,
# temp_dir.cpp. dns_server.cpp/local_dns_provider.cpp are what test_dns_server.cpp drives dns_message
# through. mayhem/tests/gtest_main.cpp is upstream's tests/unit/main.cpp minus MockStandardPaths.
UNIT_TESTS="test_dns_server test_ip_address test_memory_size test_xz_image_decoder test_yaml_node_utils
            common temp_dir"
UNIT_SRCS="$ALL_SRCS src/network/dns_server.cpp src/network/local_dns_provider.cpp"
mkdir -p "$OUT/test/unit"
unit_objs=()
for t in $UNIT_TESTS; do
  $CXX $CXXSTD -O2 $SECTIONS $COVERAGE_FLAGS $INCS -I"$SRC/tests/unit" -c "$SRC/tests/unit/$t.cpp" \
      -o "$OUT/test/unit/$t.o"
  unit_objs+=("$OUT/test/unit/$t.o")
done
$CXX $CXXSTD -O2 $SECTIONS $COVERAGE_FLAGS $INCS "$SRC/mayhem/tests/gtest_main.cpp" "${unit_objs[@]}" \
    $(for f in $UNIT_SRCS; do echo "$SRC/$f"; done) "${xze_test[@]}" $LINK_GC -lgmock -lgtest -lcares \
    -lyaml-cpp $(pkg-config --libs Qt6Core) -o "$OUT/test/unit_tests"
