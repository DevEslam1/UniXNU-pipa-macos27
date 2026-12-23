// SPDX-License-Identifier: MIT
// Explicit bring-up & opt-in performance launchd policy for Xiaomi Pad 6 (pipa).
// Runs after writable scratch Data mounts, before the unchanged launchd exec.
#ifndef PIPA_PERF_POLICY_HOST_TEST
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/proc.h>
#include <sys/sysproto.h>
#include <sys/fcntl.h>
#include <sys/stat.h>
#include <sys/dirent.h>
#include <sys/sysctl.h>
#include <pexpert/pexpert.h>
#else
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#endif

static const char policy_head[] =
 "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
 "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
 "<plist version=\"1.0\"><dict>";
static const char policy_watchdogd[] = "com.apple.watchdogd";
static const char policy_tail[] = "</dict></plist>\n";

// Non-essential Apple background daemons that cannot function on non-Apple hardware
// (Spotlight indexing, iCloud sync, telemetry/analytics, Siri, ML photo/media analysis)
// and burn RAM/CPU/UFS. Strictly opt-in via `trim-daemons=1` or `pipa-perf=1` (default 0).
static const char *const pipa_trimmed_daemons[] = {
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

#define PIPA_RAMOOPS_PASS_MS_DEFAULT 100U
#define PIPA_RAMOOPS_PASS_MS_QUIET   2000U
#define PIPA_RAMOOPS_SAVE_HOLD_MS    3000U

typedef struct {
 unsigned int quiet;
 unsigned int pass_ms;
 unsigned int save_passes;
 unsigned int suppress_periodic_telemetry;
 unsigned int preserve_crash_dumps;
} pipa_ramoops_policy_t;

void pipa_ramoops_compute_policy(unsigned int ramoops_quiet_arg,
                                 unsigned int pipa_perf_arg,
                                 pipa_ramoops_policy_t *out);
void pipa_ramoops_compute_policy_ex(unsigned int ramoops_quiet_present,
                                    unsigned int ramoops_quiet_arg,
                                    unsigned int pipa_perf_arg,
                                    pipa_ramoops_policy_t *out);
void pipa_ramoops_compute_policy_ex(unsigned int ramoops_quiet_present,
                                    unsigned int ramoops_quiet_arg,
                                    unsigned int pipa_perf_arg,
                                    pipa_ramoops_policy_t *out) {
 if (!out) return;
 /* An explicit ramoops-quiet=<0|1> wins over the pipa-perf preset, so a telemetry boot can keep
  * pipa-perf=1 (turbo/120 Hz) and still pass ramoops-quiet=0 to capture LIVE/SUBMIT rows. */
 unsigned int quiet = ramoops_quiet_present ? (ramoops_quiet_arg == 1U ? 1U : 0U)
                                            : (pipa_perf_arg == 1U ? 1U : 0U);
 unsigned int pass_ms = quiet ? PIPA_RAMOOPS_PASS_MS_QUIET : PIPA_RAMOOPS_PASS_MS_DEFAULT;
 unsigned int save_passes = (PIPA_RAMOOPS_SAVE_HOLD_MS + pass_ms - 1U) / pass_ms;
 out->quiet = quiet;
 out->pass_ms = pass_ms;
 out->save_passes = save_passes ? save_passes : 1U;
 out->suppress_periodic_telemetry = quiet;
 out->preserve_crash_dumps = 1U;
}
void pipa_ramoops_compute_policy(unsigned int ramoops_quiet_arg,
                                 unsigned int pipa_perf_arg,
                                 pipa_ramoops_policy_t *out) {
 if (!out) return;
 unsigned int quiet = (ramoops_quiet_arg == 1U || pipa_perf_arg == 1U) ? 1U : 0U;
 unsigned int pass_ms = quiet ? PIPA_RAMOOPS_PASS_MS_QUIET : PIPA_RAMOOPS_PASS_MS_DEFAULT;
 unsigned int save_passes = (PIPA_RAMOOPS_SAVE_HOLD_MS + pass_ms - 1U) / pass_ms;
 out->quiet = quiet;
 out->pass_ms = pass_ms;
 out->save_passes = save_passes ? save_passes : 1U;
 out->suppress_periodic_telemetry = quiet;
 out->preserve_crash_dumps = 1U;
}

size_t pipa_trimmed_daemon_count(void);
size_t pipa_trimmed_daemon_count(void) {
 return sizeof(pipa_trimmed_daemons) / sizeof(pipa_trimmed_daemons[0]);
}

const char *pipa_trimmed_daemon_label(size_t index);
const char *pipa_trimmed_daemon_label(size_t index) {
 if (index >= pipa_trimmed_daemon_count()) return NULL;
 return pipa_trimmed_daemons[index];
}

static int pipa_plist_append(char *out, size_t out_cap, size_t *pos, const char *src, size_t len) {
 if (*pos + len + 1U > out_cap) return EINVAL;
 memcpy(out + *pos, src, len);
 *pos += len;
 out[*pos] = '\0';
 return 0;
}

static int pipa_plist_has_key(const char *buf, size_t buf_len, const char *label, size_t label_len) {
 // Search for exact "<key><label></key>" inside the already-emitted XML prefix.
 const char *p = buf;
 const char *end = buf + buf_len;
 while (p + 5U + label_len + 6U <= end) {
  if (p[0] == '<' && memcmp(p, "<key>", 5U) == 0) {
   const char *k = p + 5U;
   if ((size_t)(end - k) >= label_len + 6U &&
       memcmp(k, label, label_len) == 0 &&
       memcmp(k + label_len, "</key>", 6U) == 0) {
    return 1;
   }
  }
  ++p;
 }
 return 0;
}

static int pipa_plist_add_job(char *out, size_t out_cap, size_t *pos, const char *label, size_t label_len) {
 if (label_len == 0U) return 0;
 if (pipa_plist_has_key(out, *pos, label, label_len)) return 0;
 int err = pipa_plist_append(out, out_cap, pos, "<key>", 5U);
 if (err) return err;
 err = pipa_plist_append(out, out_cap, pos, label, label_len);
 if (err) return err;
 return pipa_plist_append(out, out_cap, pos, "</key><true/>", 13U);
}

int pipa_build_disabled_plist(char *out, size_t out_cap,
                              int disable_watchdogd,
                              const char *extra_jobs,
                              int trim_daemons,
                              size_t *out_len);
int pipa_build_disabled_plist(char *out, size_t out_cap,
                              int disable_watchdogd,
                              const char *extra_jobs,
                              int trim_daemons,
                              size_t *out_len) {
 if (!out || out_cap == 0U || !out_len) return EINVAL;
 out[0] = '\0';
 *out_len = 0U;

 const char *jobs = extra_jobs ? extra_jobs : "";
 for (const char *c = jobs; *c; ++c) {
  if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') ||
        (*c >= '0' && *c <= '9') || *c == '.' || *c == '-' ||
        *c == '_' || *c == ',')) {
   return EINVAL;
  }
 }

 int wd = (disable_watchdogd == 1) ? 1 : 0;
 int trim = (trim_daemons == 1) ? 1 : 0;
 if (!wd && !trim && !jobs[0]) return 0;

 size_t pos = 0U;
 int err = pipa_plist_append(out, out_cap, &pos, policy_head, sizeof(policy_head) - 1U);
 if (err) return err;
 if (wd) {
  err = pipa_plist_add_job(out, out_cap, &pos, policy_watchdogd, sizeof(policy_watchdogd) - 1U);
  if (err) return err;
 }
 for (const char *c = jobs; *c;) {
  const char *e = c;
  while (*e && *e != ',') ++e;
  if (e > c) {
   err = pipa_plist_add_job(out, out_cap, &pos, c, (size_t)(e - c));
   if (err) return err;
  }
  c = *e ? e + 1 : e;
 }
 if (trim) {
  for (size_t i = 0U; i < pipa_trimmed_daemon_count(); ++i) {
   const char *lbl = pipa_trimmed_daemons[i];
   err = pipa_plist_add_job(out, out_cap, &pos, lbl, strlen(lbl));
   if (err) return err;
  }
 }
 err = pipa_plist_append(out, out_cap, &pos, policy_tail, sizeof(policy_tail) - 1U);
 if (err) return err;
 *out_len = pos;
 return 0;
}

#ifndef PIPA_PERF_POLICY_HOST_TEST
static char policy[2048], jobs_arg[256];
volatile int sheng_watchdog_policy_status = -1;

// sheng-setup=1 or sheng-data-reset=2 (the install entry's "show Hello" choice): remove Setup's completion flags once, so this boot shows the Hello page.
// iPadOS writes them again when Setup finishes, so later boots do not show it. Absent files are fine.
static int sheng_boot_setup_reset(proc_t p, uint64_t scratch) {
 static const char *const files[] = {
  "/private/var/mobile/Library/Preferences/com.apple.purplebuddy.plist",
  "/private/var/mobile/Library/Preferences/com.apple.purplebuddy.notbackedup.plist"};
 for (unsigned i = 0; i < sizeof(files) / sizeof(files[0]); ++i) {
  int32_t result = 0;
  int error = copyout(files[i], scratch, strlen(files[i]) + 1);
  if (error) return error;
  struct unlink_args rm = {.path = scratch};
  error = unlink(p, &rm, &result);
  if (error && error != ENOENT) return error;
 }
 return 0;
}

#ifdef __clang__
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

__attribute__((noinline)) static void pipa_unlink_if_exists(proc_t p, uint64_t scratch, const char *path) {
 int32_t result = 0;
 size_t len = strlen(path) + 1U;
 if (len > 512U) return;
 if (copyout(path, scratch, len) == 0) {
  struct unlink_args rm = {.path = scratch};
  if (unlink(p, &rm, &result) == 0) printf("pipa: cleared %s\n", path);
 }
}

static char pipa_dent_buf[1024];
static char pipa_pref_path[256];
static char pipa_users[8][64];

__attribute__((noinline)) static void pipa_unlink_prefix_in_dir(proc_t p, uint64_t scratch, const char *dir, const char *prefix) {
 int32_t fd = -1, result = 0;
 size_t dlen = strlen(dir) + 1U, plen = strlen(prefix);
 if (dlen > 512U || copyout(dir, scratch, dlen) != 0) return;
 struct open_args op = {.path = scratch, .flags = O_RDONLY, .mode = 0};
 if (open(p, &op, &fd) != 0 || fd < 0) return;
 int64_t pos = 0;
 (void)copyout(&pos, scratch + 0x7F0, sizeof(pos));
 for (unsigned iter = 0; iter < 16U; ++iter) {
  struct getdirentries64_args gd = {
   .fd = fd, .buf = scratch + 0x800, .bufsize = sizeof(pipa_dent_buf), .position = scratch + 0x7F0};
  user_ssize_t n = 0;
  if (getdirentries64(p, &gd, &n) != 0 || n <= 0) break;
  if ((size_t)n > sizeof(pipa_dent_buf)) n = (user_ssize_t)sizeof(pipa_dent_buf);
  if (copyin(scratch + 0x800, pipa_dent_buf, (size_t)n) != 0) break;
  for (size_t off = 0; off + 24U <= (size_t)n;) {
   struct direntry *de = (struct direntry *)(pipa_dent_buf + off);
   if (de->d_reclen < 24U || off + de->d_reclen > (size_t)n) break;
   if (de->d_namlen >= plen && memcmp(de->d_name, prefix, plen) == 0) {
    if (snprintf(pipa_pref_path, sizeof(pipa_pref_path), "%s/%.*s", dir, (int)de->d_namlen, de->d_name) <
        (int)sizeof(pipa_pref_path)) {
     pipa_unlink_if_exists(p, scratch, pipa_pref_path);
    }
   }
   off += de->d_reclen;
  }
 }
 struct close_args cl = {.fd = fd};
 (void)sys_close(p, &cl, &result);
}

// NativeLegacyDisplay only accepts native 1800x2880 full-frame swaps; any scaled mode
// saved in system or per-user WindowServer preferences causes validateSwap reason=3 (black screen).
static void pipa_reset_display_prefs(proc_t p, uint64_t scratch) {
 int keep_prefs = 0;
 PE_parse_boot_argn("pipa-keep-display-prefs", &keep_prefs, sizeof(keep_prefs));
 if (keep_prefs != 0) {
  printf("pipa: keeping WindowServer display prefs (pipa-keep-display-prefs=%d)\n", keep_prefs);
  return;
 }
 pipa_unlink_if_exists(p, scratch, "/Library/Preferences/com.apple.windowserver.displays.plist");
 pipa_unlink_if_exists(p, scratch, "/Library/Preferences/com.apple.windowserver.plist");

 int32_t fd = -1, result = 0;
 unsigned nusers = 0;
 if (copyout("/Users", scratch, 7U) == 0) {
  struct open_args op = {.path = scratch, .flags = O_RDONLY, .mode = 0};
  if (open(p, &op, &fd) == 0 && fd >= 0) {
   int64_t pos = 0;
   (void)copyout(&pos, scratch + 0x7F0, sizeof(pos));
   for (unsigned iter = 0; iter < 8U && nusers < 8U; ++iter) {
    struct getdirentries64_args gd = {
     .fd = fd, .buf = scratch + 0x800, .bufsize = sizeof(pipa_dent_buf), .position = scratch + 0x7F0};
    user_ssize_t n = 0;
    if (getdirentries64(p, &gd, &n) != 0 || n <= 0) break;
    if ((size_t)n > sizeof(pipa_dent_buf)) n = (user_ssize_t)sizeof(pipa_dent_buf);
    if (copyin(scratch + 0x800, pipa_dent_buf, (size_t)n) != 0) break;
    for (size_t off = 0; off + 24U <= (size_t)n && nusers < 8U;) {
     struct direntry *de = (struct direntry *)(pipa_dent_buf + off);
     if (de->d_reclen < 24U || off + de->d_reclen > (size_t)n) break;
     if (de->d_namlen > 0 && de->d_namlen < 63 && de->d_name[0] != '.' &&
         !(de->d_namlen == 6 && memcmp(de->d_name, "Shared", 6) == 0)) {
      memcpy(pipa_users[nusers], de->d_name, de->d_namlen);
      pipa_users[nusers][de->d_namlen] = '\0';
      ++nusers;
     }
     off += de->d_reclen;
    }
   }
   struct close_args cl = {.fd = fd};
   (void)sys_close(p, &cl, &result);
  }
 }
 for (unsigned i = 0; i < nusers; ++i) {
  static char user_dir[192];
  if (snprintf(user_dir, sizeof(user_dir), "/Users/%s/Library/Preferences/com.apple.windowserver.plist",
               pipa_users[i]) < (int)sizeof(user_dir)) {
   pipa_unlink_if_exists(p, scratch, user_dir);
  }
  if (snprintf(user_dir, sizeof(user_dir), "/Users/%s/Library/Preferences/ByHost", pipa_users[i]) <
      (int)sizeof(user_dir)) {
   pipa_unlink_prefix_in_dir(p, scratch, user_dir, "com.apple.windowserver");
  }
 }
}

// One-time reset of stale SystemConfiguration plists from pre-persistent-MAC boots so configd binds en0 cleanly.
// Preserves com.apple.wifi.known-networks.plist and skips future boots via an O_CREAT|O_EXCL sentinel.
static void pipa_reset_wifi_net_prefs(proc_t p, uint64_t scratch) {
 static const char sc_dir[] = "/Library/Preferences/SystemConfiguration";
 static const char sentinel[] = "/Library/Preferences/SystemConfiguration/.pipa-wifi-netreset-v4";
 int32_t result = 0;
 if (copyout(sc_dir, scratch, sizeof(sc_dir)) == 0) {
  struct mkdir_args md = {.path = scratch, .mode = 0755};
  int mk_err = mkdir(p, &md, &result);
  if (mk_err && mk_err != EEXIST) return;
 }
 if (copyout(sentinel, scratch, sizeof(sentinel)) != 0) return;
 struct open_args op = {.path = scratch, .flags = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, .mode = 0644};
 if (open(p, &op, &result) != 0) return;
 struct close_args cl = {.fd = result};
 (void)sys_close(p, &cl, &result);
 pipa_unlink_prefix_in_dir(p, scratch, sc_dir, "NetworkInterfaces.plist");
 pipa_unlink_prefix_in_dir(p, scratch, sc_dir, "preferences.plist");
 pipa_unlink_prefix_in_dir(p, scratch, sc_dir, "com.apple.airport.preferences.plist");
}

static int pipa_klog_sysctl SYSCTL_HANDLER_ARGS {
#pragma unused(oidp, arg1, arg2)
 char buf[240];
 memset(buf, 0, sizeof(buf));
 if (req->newptr) {
  size_t n = req->newlen < sizeof(buf) - 1U ? req->newlen : sizeof(buf) - 1U;
  int err = SYSCTL_IN(req, buf, n);
  if (err) return err;
  buf[n] = '\0';
  printf("PIPA_AP_LOG: %s\n", buf);
  return 0;
 }
 return SYSCTL_OUT(req, "", 1);
}
SYSCTL_PROC(_kern, OID_AUTO, pipa_klog, CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, pipa_klog_sysctl, "A", "temporary userspace klog");

volatile int32_t native_als_stats[16] __attribute__((weak));
static int unixnu_als_diag_sysctl SYSCTL_HANDLER_ARGS {
#pragma unused(oidp, arg1, arg2)
  if (!&native_als_stats) return ENOTSUP;
  const volatile int32_t *a = native_als_stats;
  char text[256];
  int n = snprintf(text, sizeof text,
                   "als: m=%d st=%d n=%d:%d rx=%d err=%d smp=%d tx=%d mlux=%d sm=%d nits=%d upd=%d sup=%d man=%d on=%d txe=%d\n",
                   a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7],
                   a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15]);
  if (n <= 0) return ENOTSUP;
  size_t len = (size_t)n < sizeof text ? (size_t)n : sizeof text - 1;
  text[len] = 0;
  return SYSCTL_OUT(req, text, len + 1);
}
SYSCTL_PROC(_kern, OID_AUTO, unixnu_als_diag, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, unixnu_als_diag_sysctl, "A",
            "Read-only Pipa ALS HID telemetry");

static void pipa_install_swap_tune_plist(proc_t p, uint64_t scratch) {
 static const char dir[] = "/Library/LaunchDaemons";
 static const char path[] = "/Library/LaunchDaemons/org.unixnu.swaptune.plist";
 static const char plist[] =
  "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
  "<plist version=\"1.0\"><dict><key>Label</key><string>org.unixnu.swaptune</string>"
  "<key>ProgramArguments</key><array><string>/bin/sh</string><string>-c</string><string>"
  "/bin/mkdir -p /private/var/vm &amp;&amp; /bin/chmod 0755 /private/var/vm;"
  "/usr/sbin/sysctl -w vm.compressor_mode=4 &gt;/dev/null 2&gt;&amp;1 || true;"
  "su=$(/usr/sbin/sysctl -n vm.swapusage 2&gt;/dev/null);"
  "cm=$(/usr/sbin/sysctl -n vm.compressor_mode 2&gt;/dev/null);"
  "vn=$(/usr/sbin/sysctl -n kern.maxvnodes 2&gt;/dev/null);"
  "/usr/sbin/sysctl -w kern.pipa_klog=\"SWAP mode=$cm vnodes=$vn $su\" &gt;/dev/null 2&gt;&amp;1 || true"
  "</string></array><key>RunAtLoad</key><true/></dict></plist>\n";
 int32_t result = 0;
 int fd = -1;
 int error = copyout(dir, scratch, sizeof(dir));
 if (error) goto out;
 {
  struct mkdir_args md = {.path = scratch, .mode = 0755};
  error = mkdir(p, &md, &result);
  if (error && error != EEXIST) goto out;
 }
 if ((error = copyout(path, scratch, sizeof(path)))) goto out;
 {
  struct open_args op = {.path = scratch, .flags = O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, .mode = 0644};
  if ((error = open(p, &op, &result))) goto out;
  fd = result;
 }
 {
  const size_t total = sizeof(plist) - 1U;
  for (size_t off = 0; off < total;) {
   size_t chunk = total - off;
   if (chunk > 512U) chunk = 512U;
   if ((error = copyout(plist + off, scratch + 0x200, chunk))) goto out;
   struct write_args wr = {.fd = fd, .cbuf = scratch + 0x200, .nbyte = chunk};
   user_ssize_t written = 0;
   if ((error = write(p, &wr, &written))) goto out;
   if (written != (user_ssize_t)chunk) { error = EIO; goto out; }
   off += chunk;
  }
 }
 {
  struct fchown_args owner = {.fd = fd, .uid = 0, .gid = 0};
  if ((error = fchown(p, &owner, &result))) goto out;
  struct fchmod_args mode = {.fd = fd, .mode = 0644};
  if ((error = fchmod(p, &mode, &result))) goto out;
  struct fsync_args sync = {.fd = fd};
  error = fsync(p, &sync, &result);
 }
out:
 if (fd >= 0) {
  struct close_args cl = {.fd = fd};
  (void)sys_close(p, &cl, &result);
 }
 if (error) printf("pipa-swap-tune: install failed %d\n", error);
}

static void pipa_install_airport_diag_plist(proc_t p, uint64_t scratch) {
 static const char dir[] = "/Library/LaunchDaemons";
 static const char path[] = "/Library/LaunchDaemons/org.unixnu.airportdiag.plist";
 static const char plist[] =
  "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
  "<plist version=\"1.0\"><dict><key>Label</key><string>org.unixnu.airportdiag</string>"
  "<key>ProgramArguments</key><array><string>/bin/sh</string><string>-c</string><string>"
  "/bin/sleep 20;"
  "bo=$(/bin/launchctl bootout system/com.apple.wifip2pd 2&gt;&amp;1);bo_rc=$?;/usr/sbin/sysctl -w kern.pipa_klog=\"wifip2pd_bootout=$bo_rc:$bo\";"
  "di=$(/bin/launchctl disable system/com.apple.wifip2pd 2&gt;&amp;1);di_rc=$?;/usr/sbin/sysctl -w kern.pipa_klog=\"wifip2pd_disable=$di_rc:$di\";"
  "ka=$(/bin/launchctl kickstart -k system/com.apple.airportd 2&gt;&amp;1);ka_rc=$?;/usr/sbin/sysctl -w kern.pipa_klog=\"airportd_kick=$ka_rc:$ka\";"
  "/bin/sleep 15;/usr/sbin/sysctl -w kern.pipa_klog=\"+=35s\";"
  "(echo \"===LAUNCHD_DB===\";/bin/ls -laO /private/var/db/com.apple.xpc.launchd/ 2&gt;&amp;1;/bin/cat /private/var/db/com.apple.xpc.launchd/disabled.plist 2&gt;&amp;1;"
  "echo \"===PRINT_DISABLED===\";/bin/launchctl print-disabled system 2&gt;&amp;1|/usr/bin/head -n 40;"
  "echo \"===SC===\";printf \"list .*AirPort.*\\nlist .*en0.*\\nshow State:/Network/Interface/en0/AirPort\\nshow Setup:/Network/Interface/en0/AirPort\\n\"|/usr/sbin/scutil 2&gt;&amp;1;"
  "echo \"===WIFIP2PD===\";/bin/ls -laO /usr/libexec/wifip2pd /System/Library/LaunchDaemons/com.apple.wifip2pd.plist 2&gt;&amp;1;/bin/launchctl print system/com.apple.wifip2pd 2&gt;&amp;1|/usr/bin/head -n 45;"
  "echo \"===SAMPLE_AIRPORTD===\";/usr/bin/sample airportd 1 2&gt;&amp;1|/usr/bin/head -n 80;"
  ") 2&gt;&amp;1|while IFS= read -r l;do /usr/sbin/sysctl -w kern.pipa_klog=\"$l\"&gt;/dev/null;done;"
  "/usr/sbin/sysctl -w kern.pipa_klog=\"=end\""
  "</string></array><key>RunAtLoad</key><true/></dict></plist>\n";
 int32_t result = 0;
 int fd = -1;
 int error = copyout(dir, scratch, sizeof(dir));
 if (error) goto out;
 {
  struct mkdir_args md = {.path = scratch, .mode = 0755};
  error = mkdir(p, &md, &result);
  if (error && error != EEXIST) goto out;
 }
 if ((error = copyout(path, scratch, sizeof(path)))) goto out;
 {
  struct open_args op = {.path = scratch, .flags = O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, .mode = 0644};
  if ((error = open(p, &op, &result))) goto out;
  fd = result;
 }
 {
  const size_t total = sizeof(plist) - 1U;
  for (size_t off = 0; off < total;) {
   size_t chunk = total - off;
   if (chunk > 512U) chunk = 512U;
   if ((error = copyout(plist + off, scratch + 0x200, chunk))) goto out;
   struct write_args wr = {.fd = fd, .cbuf = scratch + 0x200, .nbyte = chunk};
   user_ssize_t written = 0;
   if ((error = write(p, &wr, &written))) goto out;
   if (written != (user_ssize_t)chunk) { error = EIO; goto out; }
   off += chunk;
  }
 }
 {
  struct fchown_args owner = {.fd = fd, .uid = 0, .gid = 0};
  if ((error = fchown(p, &owner, &result))) goto out;
  struct fchmod_args mode = {.fd = fd, .mode = 0644};
  if ((error = fchmod(p, &mode, &result))) goto out;
  struct fsync_args sync = {.fd = fd};
  error = fsync(p, &sync, &result);
 }
out:
 if (fd >= 0) {
  struct close_args cl = {.fd = fd};
  int e = sys_close(p, &cl, &result);
  if (!error) error = e;
 }
 printf("pipa airport diag plist: %d\n", error);
}

int sheng_boot_watchdog_policy(void *process, uint64_t scratch) {
 proc_t p = process;
 pipa_reset_display_prefs(p, scratch);
 pipa_reset_wifi_net_prefs(p, scratch);
 {
  // Only install airportd diagnostics when explicitly requested via pipa-wifi-diag=1 (zero overhead on normal boots).
  int wifi_diag = 0;
  PE_parse_boot_argn("pipa-wifi-diag", &wifi_diag, sizeof(wifi_diag));
  if (wifi_diag == 1) {
   pipa_install_airport_diag_plist(p, scratch);
  } else {
   pipa_unlink_if_exists(p, scratch, "/Library/LaunchDaemons/org.unixnu.airportdiag.plist");
  }
 }
 {
  // Boot-time SWAP + VM compressor health check & UFS I/O tuning (default ON under pipa-perf=1, disable via pipa-swap-tune=0).
  int swap_tune = -1, perf_tmp = 1;
  PE_parse_boot_argn("pipa-perf", &perf_tmp, sizeof(perf_tmp));
  int has_swap = PE_parse_boot_argn("pipa-swap-tune", &swap_tune, sizeof(swap_tune)) != 0;
  int want_swap = has_swap ? (swap_tune != 0) : (perf_tmp != 0);
  if (want_swap) {
   pipa_install_swap_tune_plist(p, scratch);
  } else {
   pipa_unlink_if_exists(p, scratch, "/Library/LaunchDaemons/org.unixnu.swaptune.plist");
  }
 }
 int enabled = 0, trim_arg = 0, perf_arg = 1, error = 0, fd = -1;
 int32_t result = 0;
 PE_parse_boot_argn("sheng-disable-watchdogd", &enabled, sizeof(enabled));
 PE_parse_boot_argn("trim-daemons", &trim_arg, sizeof(trim_arg));
 PE_parse_boot_argn("pipa-perf", &perf_arg, sizeof(perf_arg));
 if (!PE_parse_boot_argn("sheng-disable-jobs", jobs_arg, sizeof(jobs_arg))) jobs_arg[0] = 0;
 jobs_arg[sizeof(jobs_arg) - 1] = 0;
 /* com.apple.wifip2pd crash-loops with EX_CONFIG (78) without AWDL, keeping its Mach port queued
  * so airportd blocks forever in synchronous XPC copyActiveServiceUniqueIdentifiers. */
 unsigned wifi_arg = 5u;
 PE_parse_boot_argn("pipa-wifi", &wifi_arg, sizeof(wifi_arg));
 if (wifi_arg && !strnstr(jobs_arg, "com.apple.wifip2pd", sizeof(jobs_arg))) {
  size_t cur = strlen(jobs_arg);
  const char *p2p = cur ? ",com.apple.wifip2pd" : "com.apple.wifip2pd";
  size_t add = strlen(p2p);
  if (cur + add + 1U <= sizeof(jobs_arg)) {
   memcpy(jobs_arg + cur, p2p, add + 1U);
  }
 } else if (!wifi_arg && !strnstr(jobs_arg, "org.unixnu.wifi.supplicant", sizeof(jobs_arg))) {
  size_t cur = strlen(jobs_arg);
  const char *sup = cur ? ",org.unixnu.wifi.supplicant" : "org.unixnu.wifi.supplicant";
  size_t add = strlen(sup);
  if (cur + add + 1U <= sizeof(jobs_arg)) {
   memcpy(jobs_arg + cur, sup, add + 1U);
  }
 }

 unsigned lite_arg = 0u;
 PE_parse_boot_argn("lite", &lite_arg, sizeof(lite_arg));
 if (lite_arg >= 2u) {
  static const char *const kLiteDaemons[] = {
   "com.apple.biomesyncd", "com.apple.duetexpertd", "com.apple.knowledge-agent",
   "com.apple.parsec-fbf", "com.apple.proactived", "com.apple.remindd",
   "com.apple.tipsd", "com.apple.weatherd"
  };
  for (size_t li = 0; li < sizeof(kLiteDaemons) / sizeof(kLiteDaemons[0]); ++li) {
   if (!strnstr(jobs_arg, kLiteDaemons[li], sizeof(jobs_arg))) {
    size_t cur = strlen(jobs_arg);
    size_t add = strlen(kLiteDaemons[li]) + (cur ? 1U : 0U);
    if (cur + add + 1U <= sizeof(jobs_arg)) {
     if (cur) jobs_arg[cur++] = ',';
     memcpy(jobs_arg + cur, kLiteDaemons[li], strlen(kLiteDaemons[li]) + 1U);
    }
   }
  }
 }

 int trim = (trim_arg == 1 || perf_arg == 1) ? 1 : 0;

 int setup = 0, reset = 0;
 PE_parse_boot_argn("sheng-setup", &setup, sizeof(setup));
 PE_parse_boot_argn("sheng-data-reset", &reset, sizeof(reset)); // 2 = erase Data and show the Hello page; 1 = erase Data, Setup stays skipped
 if (reset == 2) setup = 1;
 if (setup == 1 && (error = sheng_boot_setup_reset(p, scratch))) {
  sheng_watchdog_policy_status = error;
  printf("sheng setup flags reset failed: %d\n", error);
  return error;
 }
 if (setup == 1) printf("sheng setup flags reset: Hello page on this boot\n");

 size_t policy_len = 0;
 error = pipa_build_disabled_plist(policy, sizeof(policy), enabled, jobs_arg, trim, &policy_len);
 if (error) {
  sheng_watchdog_policy_status = error;
  return error;
 }
 if (policy_len == 0) return 0;

 const char *directory = "/private/var/db/com.apple.xpc.launchd";
 const char *path = "/private/var/db/com.apple.xpc.launchd/disabled.plist";
 if ((error = copyout(directory, scratch, strlen(directory) + 1))) goto done;
 struct mkdir_args md = {.path = scratch, .mode = 0755};
 error = mkdir(p, &md, &result);
 if (error && error != EEXIST) goto done;
 if ((error = copyout(path, scratch, strlen(path) + 1))) goto done;
 // With persistent Data the previous boot's file is there: this policy is rewritten in place on every boot (it must follow the
 // boot arguments). Symlinks are still refused (O_NOFOLLOW) and the fstat check below insists on a root-owned regular file.
 struct open_args op = {.path = scratch, .flags = O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, .mode = 0644};
 if ((error = open(p, &op, &result))) goto done;
 fd = result;
 // Write in <=512-byte chunks through scratch+0x200 so the cache-mount environment slots at +0x400/+0x500/+0x600 stay untouched.
 for (size_t off = 0; off < policy_len;) {
  size_t chunk = policy_len - off;
  if (chunk > 512U) chunk = 512U;
  if ((error = copyout(policy + off, scratch + 0x200, chunk))) goto done;
  struct write_args wr = {.fd = fd, .cbuf = scratch + 0x200, .nbyte = chunk};
  user_ssize_t written = 0;
  if ((error = write(p, &wr, &written))) goto done;
  if (written != (user_ssize_t)chunk) {
   error = EIO;
   goto done;
  }
  off += chunk;
 }
 struct fchown_args owner = {.fd = fd, .uid = 0, .gid = 0};
 if ((error = fchown(p, &owner, &result))) goto done;
 struct fchmod_args mode = {.fd = fd, .mode = 0644};
 if ((error = fchmod(p, &mode, &result))) goto done;
 struct fsync_args sync = {.fd = fd};
 if ((error = fsync(p, &sync, &result))) goto done;
 // Preserve the cache-mount environment slots at +0x400, +0x500, +0x600.
 struct fstat64_args sa = {.fd = fd, .ub = scratch + 0x800};
 struct stat64 st = {0};
 if ((error = sys_fstat64(p, &sa, &result)) || (error = copyin(sa.ub, &st, sizeof(st)))) goto done;
 if (st.st_uid != 0 || st.st_gid != 0 || !S_ISREG(st.st_mode) ||
     (st.st_mode & 0777) != 0644 || st.st_size != (off_t)policy_len) {
  error = EINVAL;
 }
done:
 if (fd >= 0) {
  struct close_args cl = {.fd = fd};
  int e = sys_close(p, &cl, &result);
  if (!error) error = e;
 }
 // A real empty migration marker selects the qualified modern override loader.
 if (!error) {
  const char *marker = "/private/var/db/com.apple.xpc.launchd/disabled.migrated";
  error = copyout(marker, scratch, strlen(marker) + 1);
  if (!error) {
   struct open_args mark = {.path = scratch, .flags = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, .mode = 0644};
   error = open(p, &mark, &result);
   if (!error) {
    struct close_args cl = {.fd = result};
    error = sys_close(p, &cl, &result);
   } else if (error == EEXIST) {
    error = 0;
   }
  }
 }
 sheng_watchdog_policy_status = error;
 printf("sheng bring-up watchdogd launch policy: %d (trim=%d, bytes=%zu)\n", error, trim, policy_len);
 return error;
}
/* Compatibility stubs for optional hooks added by updated ArmCpu/RamBlock/Ath12kWifi submodules. */
void *arm64_platform_idle_enter_hook = NULL;
void *arm64_platform_idle_resume_hook = NULL;
__attribute__((weak)) volatile uint32_t native_legacy_panel_off = 0;
volatile uint32_t native_external_display_active = 0;
/* No native_ufs_store_readv stub here: RamBlock treats a present native_ufs_store_readv as a
 * working pipelined read and falls back to sequential store reads only when the weak import is
 * absent. A stub returning 0 therefore failed every pipelined read of a changed page (large
 * reads > one 256 KiB stage) with EIO while writes succeeded. scripts/build-pipa-ufs.py now
 * generates the real sequential implementation beside native_ufs_store_read. */
void nw_awdl_bridge_init(void) {}
void nw_awdl_bridge_shutdown(void) {}
void nw_awdl_bridge_radio_off(void) {}
void nw_awdl_bridge_drain_scan_events(void) {}
void nw_awdl_bridge_step(void) {}
void nw_awdl_bridge_quiesce_p2p_device(int reason) { (void)reason; }
void nw_awdl_bridge_preempt_roc(int reason) { (void)reason; }
int nw_awdl_bridge_pending(void) { return 0; }
unsigned nw_awdl_bridge_next_wait_ms(unsigned best) { return best; }
void nw_awdl_rx_hook_unbind(void) {}
void nw_roc_init(void) {}
unsigned nw_roc_next_wait_ms(unsigned best) { return best; }
void nw_roc_preempt(int reason) { (void)reason; }
void nw_roc_tick(void) {}
void nw_vdev_set_primary_state(int state) { (void)state; }
void nw_vdev_table_init(void) {}
volatile uint32_t sheng_system_sleeping = 0;
#ifdef __clang__
#pragma clang attribute pop
#endif
#endif