#!/usr/bin/env bash
#
# mayhem/test.sh — RUN this repo's OWN functional test suite (already built by mayhem/build.sh).
# exit 0 = pass. EDIT per repo. PATCH-grade oracle: after an agent patches the source, the grader
# rebuilds (build.sh) then runs this. DELETE this file if the repo has no meaningful tests.
#
# IMPORTANT:
#  * Must assert BEHAVIOR/OUTPUT, not just exit status. The oracle has to check asserted values /
#    golden-output diffs / known-answer results — so a PATCH that "fixes" a bug by making the program
#    exit(0) (or any no-op) FAILS here. Running inputs and checking only "exit 0 / didn't crash" is
#    NOT a functional test (it's trivially reward-hackable) — use the project's real assertion suite.
#  * Do NOT build here — mayhem/build.sh already compiled the test suite (with the project's normal
#    flags). This script only RUNS the pre-built tests and reports counts. If the test runner is
#    missing, that's a build.sh bug — fail loudly rather than silently rebuilding.
#  * REQUIRED OUTPUT — a CTRF (https://ctrf.io) summary so Mayhem/the PATCH grader reads the counts:
#      - writes a CTRF JSON report to ${CTRF_REPORT:-$SRC/ctrf-report.json}, and
#      - prints a one-line `CTRF {...}` marker to stdout (same JSON, compact).
#    Only `results.summary` (with tests/passed/failed/pending/skipped/other) is required.
#    Use the emit_ctrf helper below; it computes tests = passed+failed+skipped and sets the exit
#    code (0 iff failed==0). Map your framework's output to passed/failed/skipped.
set -uo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH
: "${MAYHEM_JOBS:=$(nproc)}"   # build parallelism; env-overridable, falls back to nproc (use -j"$MAYHEM_JOBS")
cd "$SRC"

# emit_ctrf <tool> <passed> <failed> [skipped] [pending] [other]
# Writes a CTRF report (file + stdout `CTRF {...}` marker) and returns non-zero iff failed>0.
emit_ctrf() {
  local tool="$1" passed="$2" failed="$3" skipped="${4:-0}" pending="${5:-0}" other="${6:-0}"
  local tests=$(( passed + failed + skipped + pending + other ))
  cat > "${CTRF_REPORT:-$SRC/ctrf-report.json}" <<JSON
{
  "results": {
    "tool": { "name": "$tool" },
    "summary": {
      "tests": $tests,
      "passed": $passed,
      "failed": $failed,
      "pending": $pending,
      "skipped": $skipped,
      "other": $other
    }
  }
}
JSON
  printf 'CTRF {"results":{"tool":{"name":"%s"},"summary":{"tests":%d,"passed":%d,"failed":%d,"pending":%d,"skipped":%d,"other":%d}}}\n' \
    "$tool" "$tests" "$passed" "$failed" "$pending" "$skipped" "$other"
  [ "$failed" -eq 0 ]
}

# Runs what build.sh produced: upstream's own gtest files (tests/unit/test_dns_server.cpp,
# test_ip_address.cpp, test_memory_size.cpp, test_xz_image_decoder.cpp, test_yaml_node_utils.cpp), then
# mayhem/tests/known_answers.cpp as an extra (exact DNS reply bytes, YAML rewrites, xz errors).
unit="$SRC/mayhem/build/test/unit_tests"
ka="$SRC/mayhem/build/test/known_answers"
for r in "$unit" "$ka"; do
  if [ ! -x "$r" ]; then
    echo "test runner $r missing — mayhem/build.sh must build it" >&2
    emit_ctrf "gtest" 0 1 0
    exit 1
  fi
done

out=$("$unit" 2>&1); rc=$?
echo "$out"
total=$(sed -n 's/^\[==========\] \([0-9]*\) tests\? from .* ran\..*/\1/p' <<<"$out" | tail -1)
g_passed=$(sed -n 's/^\[  PASSED  \] \([0-9]*\) tests\?\..*/\1/p' <<<"$out" | tail -1)
g_skipped=$(sed -n 's/^\[  SKIPPED \] \([0-9]*\) tests\?,.*/\1/p' <<<"$out" | tail -1)
g_failed=$(sed -n 's/^\[  FAILED  \] \([0-9]*\) tests\?,.*/\1/p' <<<"$out" | tail -1)
: "${total:=0}" "${g_passed:=0}" "${g_skipped:=0}" "${g_failed:=0}"
# A crash or a missing summary is a failure; so is a suite that shrank (869 upstream tests today).
[ "$rc" -eq 0 ] || [ "$g_failed" -gt 0 ] || g_failed=1
[ $((g_passed + g_failed + g_skipped)) -eq "$total" ] || g_failed=$((g_failed + 1))
[ "$total" -ge 869 ] || g_failed=$((g_failed + 1))

out=$("$ka" 2>&1); rc=$?
echo "$out"
k_passed=$(grep -c '^PASS ' <<<"$out" || true)
k_failed=$(grep -c '^FAIL ' <<<"$out" || true)
# Every check must report; a missing summary line or a non-zero exit is a failure too.
grep -q "^RESULT passed=$k_passed failed=$k_failed$" <<<"$out" || k_failed=$((k_failed + 1))
[ "$rc" -eq 0 ] || [ "$k_failed" -gt 0 ] || k_failed=1
[ "$k_passed" -ge 38 ] || k_failed=$((k_failed + 1))

emit_ctrf "gtest" $((g_passed + k_passed)) $((g_failed + k_failed)) "$g_skipped"
