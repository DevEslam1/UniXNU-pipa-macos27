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

 // 3. All 13 non-essential daemons trimmed when trim-daemons=1 / pipa-perf=1.
 assert(pipa_trimmed_daemon_count() == 13U);
 assert(pipa_build_disabled_plist(buf, sizeof(buf), 1, "", 1, &len) == 0);
 assert(len > 0U && len < sizeof(buf));
 assert(strncmp(buf, "<?xml version=\"1.0\"", 19U) == 0);
 assert(strstr(buf, "</dict></plist>\n") != NULL);
 assert(count_occurrences(buf, "<key>com.apple.watchdogd</key><true/>") == 1U);

 static const char *const expected_13[] = {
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
 };
 for (size_t i = 0U; i < 13U; ++i) {
  char tag[96];
  int n = snprintf(tag, sizeof(tag), "<key>%s</key><true/>", expected_13[i]);
  assert(n > 0 && (size_t)n < sizeof(tag));
  assert(count_occurrences(buf, tag) == 1U);
  assert(strcmp(pipa_trimmed_daemon_label(i), expected_13[i]) == 0);
 }
 assert(pipa_trimmed_daemon_label(13U) == NULL);

 // 4. Deduplication with sheng-disable-jobs + watchdogd.
 const char *jobs = "com.apple.cloudd,com.apple.identityservicesd,com.apple.watchdogd,com.apple.analyticsd,com.apple.identityservicesd";
 assert(pipa_build_disabled_plist(buf, sizeof(buf), 1, jobs, 1, &len) == 0);
 assert(count_occurrences(buf, "<key>com.apple.watchdogd</key><true/>") == 1U);
 assert(count_occurrences(buf, "<key>com.apple.cloudd</key><true/>") == 1U);
 assert(count_occurrences(buf, "<key>com.apple.analyticsd</key><true/>") == 1U);
 assert(count_occurrences(buf, "<key>com.apple.identityservicesd</key><true/>") == 1U);
 // Total keys: 1 watchdogd + 1 identityservicesd + 13 trimmed = 15 unique keys.
 assert(count_occurrences(buf, "<key>") == 15U);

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

int main(void) {
 test_ramoops_policy();
 test_daemon_trim_policy();
 printf("PerfPolicyTests: PASS (ramoops-quiet + 13-daemon trim + dedup + bounds)\n");
 return 0;
}
