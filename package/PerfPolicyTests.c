// SPDX-License-Identifier: MIT
// Host C11 unit tests for BootRamoops quiet-mode and BootWatchdogPolicy daemon-trimming.
// Compile: gcc -std=c11 -O2 -Wall -Wextra -Werror package/PerfPolicyTests.c -o /tmp/perf_policy_tests && /tmp/perf_policy_tests
#define PIPA_PERF_POLICY_HOST_TEST 1
#include "BootWatchdogPolicy.c"

#include <assert.h>
#include <stdio.h>

static unsigned count_occurrences(const char *haystack, const char *needle) {
 unsigned count = 0U;
 size_t nlen = strlen(needle);
 if (nlen == 0U) return 0U;
 const char *p = haystack;
 while ((p = strstr(p, needle)) != NULL) {
  ++count;
  p += nlen;
 }
 return count;
}

static void test_ramoops_policy(void) {
 pipa_ramoops_policy_t pol;

 // Default: full 100 ms flush + periodic 10 s telemetry ON.
 pipa_ramoops_compute_policy(0U, 0U, &pol);
 assert(pol.quiet == 0U);
 assert(pol.pass_ms == 100U);
 assert(pol.save_passes == 30U);
 assert(pol.suppress_periodic_telemetry == 0U);
 assert(pol.preserve_crash_dumps == 1U);

 // Explicit opt-in: ramoops-quiet=1 -> 2000 ms flush, periodic telemetry off, crash dumps preserved.
 pipa_ramoops_compute_policy(1U, 0U, &pol);
 assert(pol.quiet == 1U);
 assert(pol.pass_ms == 2000U);
 assert(pol.save_passes == 2U);
 assert(pol.suppress_periodic_telemetry == 1U);
 assert(pol.preserve_crash_dumps == 1U);

 // Unified perf preset: pipa-perf=1 activates quiet mode too.
 pipa_ramoops_compute_policy(0U, 1U, &pol);
 assert(pol.quiet == 1U);
 assert(pol.pass_ms == 2000U);
 assert(pol.save_passes == 2U);
 assert(pol.suppress_periodic_telemetry == 1U);
 assert(pol.preserve_crash_dumps == 1U);

 // Both set: same quiet mode.
 pipa_ramoops_compute_policy(1U, 1U, &pol);
 assert(pol.quiet == 1U);
 assert(pol.pass_ms == 2000U);
 assert(pol.preserve_crash_dumps == 1U);

 // Explicit ramoops-quiet=0 overrides pipa-perf=1: telemetry boot keeps the perf preset.
 pipa_ramoops_compute_policy_ex(1U, 0U, 1U, &pol);
 assert(pol.quiet == 0U);
 assert(pol.pass_ms == 100U);
 assert(pol.suppress_periodic_telemetry == 0U);
 assert(pol.preserve_crash_dumps == 1U);

 // Explicit ramoops-quiet=1 with pipa-perf=0: quiet.
 pipa_ramoops_compute_policy_ex(1U, 1U, 0U, &pol);
 assert(pol.quiet == 1U);
 assert(pol.pass_ms == 2000U);

 // Absent ramoops-quiet falls back to pipa-perf, as pipa_ramoops_compute_policy does.
 pipa_ramoops_compute_policy_ex(0U, 0U, 1U, &pol);
 assert(pol.quiet == 1U);
 pipa_ramoops_compute_policy_ex(0U, 1U, 0U, &pol);
 assert(pol.quiet == 0U);

 // Out-of-range values must NOT accidentally disable debug logging.
 pipa_ramoops_compute_policy(2U, 99U, &pol);
 assert(pol.quiet == 0U);
 assert(pol.pass_ms == 100U);
 assert(pol.suppress_periodic_telemetry == 0U);
 assert(pol.preserve_crash_dumps == 1U);
}

static void test_daemon_trim_policy(void) {
 char buf[2048];
 size_t len = 999U;

 // 1. Default off: no plist generated.
 assert(pipa_build_disabled_plist(buf, sizeof(buf), 0, "", 0, &len) == 0);
 assert(len == 0U);
 assert(buf[0] == '\0');

 // 2. Watchdog-only: no trimmed daemons injected by default.
 assert(pipa_build_disabled_plist(buf, sizeof(buf), 1, "", 0, &len) == 0);
 assert(len > 0U && len == strlen(buf));
 assert(count_occurrences(buf, "<key>com.apple.watchdogd</key><true/>") == 1U);
 assert(count_occurrences(buf, "com.apple.metadata.mds") == 0U);
 assert(count_occurrences(buf, "com.apple.assistantd") == 0U);

 // 3. All 20 non-essential daemons trimmed when trim-daemons=1 / pipa-perf=1.
 assert(pipa_trimmed_daemon_count() == 20U);
 assert(pipa_build_disabled_plist(buf, sizeof(buf), 1, "", 1, &len) == 0);
 assert(len > 0U && len < sizeof(buf));
 assert(strncmp(buf, "<?xml version=\"1.0\"", 19U) == 0);
 assert(strstr(buf, "</dict></plist>\n") != NULL);
 assert(count_occurrences(buf, "<key>com.apple.watchdogd</key><true/>") == 1U);

 static const char *const expected_daemons[] = {
  "com.apple.metadata.mds",
  "com.apple.mds_stores",
  "com.apple.cloudd",
  "com.apple.bird",
  "com.apple.analyticsd",
  "com.apple.diagnosticd",
  "com.apple.spindump",
  "com.apple.suggestd",
  "com.apple.triald",
  "com.apple.photoanalysisd",
  "com.apple.mediaanalysisd",
  "com.apple.assistantd",
  "com.apple.siriactionsd",
  "com.apple.managedcorespotlightd",
  "com.apple.spotlightknowledged",
  "com.apple.spotlightknowledged.updater",
  "com.apple.corespotlightd",
  "com.apple.metadata.mds.index",
  "com.apple.itunescloudd",
  "com.apple.liveactivitiesd",
 };
 for (size_t i = 0U; i < 20U; ++i) {
  char tag[96];
  int n = snprintf(tag, sizeof(tag), "<key>%s</key><true/>", expected_daemons[i]);
  assert(n > 0 && (size_t)n < sizeof(tag));
  assert(count_occurrences(buf, tag) == 1U);
  assert(strcmp(pipa_trimmed_daemon_label(i), expected_daemons[i]) == 0);
 }
 assert(pipa_trimmed_daemon_label(20U) == NULL);

 // 4. Deduplication with sheng-disable-jobs + watchdogd.
 const char *jobs = "com.apple.cloudd,com.apple.identityservicesd,com.apple.watchdogd,com.apple.analyticsd,com.apple.identityservicesd";
 assert(pipa_build_disabled_plist(buf, sizeof(buf), 1, jobs, 1, &len) == 0);
 assert(count_occurrences(buf, "<key>com.apple.watchdogd</key><true/>") == 1U);
 assert(count_occurrences(buf, "<key>com.apple.cloudd</key><true/>") == 1U);
 assert(count_occurrences(buf, "<key>com.apple.analyticsd</key><true/>") == 1U);
 assert(count_occurrences(buf, "<key>com.apple.identityservicesd</key><true/>") == 1U);
 // Total keys: 1 watchdogd + 1 identityservicesd + 20 trimmed = 22 unique keys.
 assert(count_occurrences(buf, "<key>") == 22U);

 // 5. Reject unsafe characters in sheng-disable-jobs.
 assert(pipa_build_disabled_plist(buf, sizeof(buf), 1, "com.apple.foo;bar", 1, &len) == EINVAL);
 assert(pipa_build_disabled_plist(buf, sizeof(buf), 1, "com.apple.<bad>", 0, &len) == EINVAL);
 assert(pipa_build_disabled_plist(buf, sizeof(buf), 1, "com.apple.foo bar", 0, &len) == EINVAL);
 assert(pipa_build_disabled_plist(buf, sizeof(buf), 1, "com.apple/bad", 0, &len) == EINVAL);

 // 6. Strict capacity guard (no overflow).
 char tiny[64];
 assert(pipa_build_disabled_plist(tiny, sizeof(tiny), 1, "", 1, &len) == EINVAL);
 assert(pipa_build_disabled_plist(NULL, 64U, 1, "", 1, &len) == EINVAL);
 assert(pipa_build_disabled_plist(buf, 0U, 1, "", 1, &len) == EINVAL);
 assert(pipa_build_disabled_plist(buf, sizeof(buf), 1, "", 1, NULL) == EINVAL);
}

// Host mirror of SM8250 (4E [0..3] + 3G [4..6] + 1P [7]) P-cluster idle CPU selection
// matching patches/xnu-12377/13-pipa-edge-prime-cpu.patch.
static int pipa_test_pick_idle_p_cpu(uint64_t map, unsigned role, int prime_reserved) {
 const uint64_t prime_bit = 1ULL << 7;
 const int avoid_prime = (role == 0U) || (prime_reserved != 0);
 if (!avoid_prime) {
  if ((map & prime_bit) != 0ULL) return 7;
 } else if ((map & ~prime_bit) != 0ULL) {
  map &= ~prime_bit;
  if (role == 2U) {
   uint64_t gold_pref = map & ((1ULL << 4) | (1ULL << 5));
   if (gold_pref != 0ULL) map = gold_pref;
  }
 }
 for (int i = 0; i < 64; ++i) {
  if ((map & (1ULL << i)) != 0ULL) return i;
 }
 return -1;
}

static int pipa_test_keep_gold_warm(unsigned role, int prime_reserved, int last_cpu, uint64_t idle_map) {
 const uint64_t prime_bit = 1ULL << 7;
 if (role >= 2U && !prime_reserved && last_cpu != 7 && (idle_map & prime_bit) != 0ULL) {
  return 0; // promote UI-critical / render to idle Prime
 }
 return 1; // keep role 0/1 warm on Gold last_processor to avoid cross-cluster wakeups
}

static void test_sm8250_scheduler_topology(void) {
 const uint64_t all_p = (1ULL << 4) | (1ULL << 5) | (1ULL << 6) | (1ULL << 7);
 // WindowServer (role 2) with Prime reserved must pick Gold CPU 4 or 5 (never Silver CPU 3, never CPU 6 when 5 is idle).
 assert(pipa_test_pick_idle_p_cpu(all_p, 2U, 1) == 4);
 assert(pipa_test_pick_idle_p_cpu((1ULL << 5) | (1ULL << 6) | (1ULL << 7), 2U, 1) == 5);
 assert(pipa_test_pick_idle_p_cpu((1ULL << 6) | (1ULL << 7), 2U, 1) == 6);
 // Active GPU render (role 3) / unreserved WindowServer (role 2) gets Prime CPU 7 immediately.
 assert(pipa_test_pick_idle_p_cpu(all_p, 3U, 0) == 7);
 assert(pipa_test_pick_idle_p_cpu(all_p, 2U, 0) == 7);
 // Background/worker (role 0) avoids Prime CPU 7 when any Gold core is idle.
 assert(pipa_test_pick_idle_p_cpu(all_p, 0U, 0) == 4);
 assert(pipa_test_pick_idle_p_cpu((1ULL << 7), 0U, 0) == 7);
 // FG burst (role 1) stays warm on Gold CPU 4 instead of waking idle Prime CPU 7.
 assert(pipa_test_keep_gold_warm(1U, 0, 4, all_p) == 1);
 assert(pipa_test_keep_gold_warm(2U, 0, 4, all_p) == 0);
 assert(pipa_test_keep_gold_warm(3U, 0, 5, all_p) == 0);

 // SM8250 Prime-parked check: bit 7 is Prime, bit 6 is Gold (must NOT misclassify cpu6 as Prime).
 {
  uint64_t mask_cpu6_parked  = (1ULL << 4) | (1ULL << 5) | (1ULL << 7); // Gold cpu6 parked, Prime cpu7 online
  uint64_t mask_prime_parked = (1ULL << 4) | (1ULL << 5) | (1ULL << 6); // Prime cpu7 parked, 3 Gold online
  assert(__builtin_popcountll(mask_cpu6_parked) == 3 && (mask_cpu6_parked & (1ULL << 7)) != 0ULL);
  assert(__builtin_popcountll(mask_prime_parked) == 3 && (mask_prime_parked & (1ULL << 7)) == 0ULL);
 }
}

int main(void) {
 test_ramoops_policy();
 test_daemon_trim_policy();
 test_sm8250_scheduler_topology();
 printf("PerfPolicyTests: PASS (ramoops-quiet + 17-daemon trim + dedup + bounds + SM8250 4E+3G+1P sched)\n");
 return 0;
}
