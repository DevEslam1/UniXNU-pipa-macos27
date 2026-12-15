#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build/verify driver archive libPipaAth11kWifi.a for Xiaomi Pad 6 (pipa, SM8250 + QCA6390).

Combines UniXNU/Ath12kWifi's shared cfg80211/mac80211/nw_control/MHI/QMI/crypto/runtime sources with
PipaAth11kWifi's QCA6390 shims and Linux drivers/net/wireless/ath/ath11k/.

Supports `--check` to validate manifest integrity, source layout, and ABI parity with
UniXNU/Ath12kWifi on hosts without an arm64e kernel cross-compiler.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
REPO_ROOT = ROOT.parents[1]
DEFAULT_ATH12K_CANDIDATES = [
    REPO_ROOT.parent / "unixnu-deps" / "Ath12kWifi",
    REPO_ROOT / "drivers" / "Ath12kWifi",
]
DEFAULT_TOOLCHAIN = Path(os.environ.get("UNIXNU_TOOLCHAIN", "/run/media/eslam/linux/mac/unixnu-linux-toolchain"))


def find_ath12k(explicit: str | None) -> Path | None:
    if explicit:
        p = Path(explicit).expanduser().resolve()
        return p if p.is_dir() else None
    env = os.environ.get("UNIXNU_ATH12K_DIR")
    if env:
        p = Path(env).expanduser().resolve()
        if p.is_dir():
            return p
    for cand in DEFAULT_ATH12K_CANDIDATES:
        if cand.is_dir():
            return cand
    return None


def find_tool(explicit: str | None, env_var: str, *names: str) -> str | None:
    if explicit:
        return explicit if (Path(explicit).is_file() or shutil.which(explicit)) else None
    ev = os.environ.get(env_var)
    if ev and (Path(ev).is_file() or shutil.which(ev)):
        return ev
    for name in names:
        for base in (
            DEFAULT_TOOLCHAIN / "llvm" / "bin",
            DEFAULT_TOOLCHAIN / "CommandLineTools" / "usr" / "bin",
            DEFAULT_TOOLCHAIN / "bin",
            REPO_ROOT.parent / "toolchain" / "bin",
        ):
            cand = base / name
            if cand.is_file():
                return str(cand)
        found = shutil.which(name)
        if found:
            return found
    return None


def parse_sources(path: Path) -> list[tuple[str, str]]:
    entries: list[tuple[str, str]] = []
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if ":" not in line:
            raise ValueError(f"Malformed manifest entry (expected prefix:relpath): {line}")
        prefix, rel = line.split(":", 1)
        entries.append((prefix.strip(), rel.strip()))
    return entries


def extract_struct_fields(header_text: str, struct_name: str) -> list[str]:
    m = re.search(rf"struct\s+{re.escape(struct_name)}\s*\{{(.*?)\}};", header_text, re.S)
    if not m:
        raise ValueError(f"struct {struct_name} not found")
    body = re.sub(r"/\*.*?\*/", "", m.group(1), flags=re.S)
    body = re.sub(r"//[^\n]*", "", body)
    names: list[str] = []
    for stmt in body.split(";"):
        stmt = stmt.strip()
        if not stmt:
            continue
        fp = re.search(r"\(\s*\*\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)", stmt)
        if fp:
            names.append(fp.group(1))
            continue
        for part in stmt.split(","):
            part = part.strip()
            tok = re.findall(r"([A-Za-z_][A-Za-z0-9_]*)(?:\s*\[[^\]]*\])?\s*$", part)
            if tok:
                names.append(tok[-1])
    return names


def check_abi_parity(ath12k_dir: Path) -> None:
    up_abi = (ath12k_dir / "include" / "nw_abi.h").read_text(encoding="utf-8")
    local_abi = (ROOT / "include" / "pipa_ath11k_abi.h").read_text(encoding="utf-8")
    for struct_name in ("lx_platform", "nw_board", "nw_wifi_stats", "nw_wifi_status", "nw_wifi_events"):
        up_fields = extract_struct_fields(up_abi, struct_name)
        lo_fields = extract_struct_fields(local_abi, struct_name)
        if up_fields != lo_fields:
            raise AssertionError(
                f"ABI mismatch in struct {struct_name}:\n"
                f"  Ath12kWifi:     {up_fields}\n"
                f"  PipaAth11kWifi: {lo_fields}"
            )


def run_check(ath12k_dir: Path | None) -> int:
    sources = parse_sources(ROOT / "tools" / "sources.txt")
    pipa_files = [rel for prefix, rel in sources if prefix == "pipa"]
    ath12k_files = [rel for prefix, rel in sources if prefix == "ath12k"]
    ath11k_files = [rel for prefix, rel in sources if prefix == "ath11k"]

    missing: list[str] = []
    for rel in pipa_files:
        if not (ROOT / rel).is_file():
            missing.append(f"pipa:{rel}")
    if ath12k_dir:
        for rel in ath12k_files:
            if rel.startswith("deps/"):
                continue
            if not (ath12k_dir / rel).is_file():
                missing.append(f"ath12k:{rel}")
        check_abi_parity(ath12k_dir)
    if missing:
        print("FAIL: missing manifest files:", ", ".join(missing), file=sys.stderr)
        return 1

    print(
        f"PASS: PipaAth11kWifi manifest valid "
        f"({len(pipa_files)} pipa shims, {len(ath12k_files)} shared Ath12kWifi files, "
        f"{len(ath11k_files)} ath11k files, {len(sources)} total)"
    )
    if ath12k_dir:
        print(f"PASS: ABI parity verified field-for-field against {ath12k_dir / 'include' / 'nw_abi.h'}")
    else:
        print("WARN: Ath12kWifi checkout not found; skipped upstream ABI parity check")
    return 0


def stage_ath11k_src(linux_ath11k: Path, staged: Path) -> None:
    """Stage ath11k sources into out_dir/ath11k-src with trace.h stubs and XNU runtime adaptations.

    Never modifies upstream Ath12kWifi/deps/linux.
    """
    if staged.exists():
        shutil.rmtree(staged)
    staged.mkdir(parents=True)
    # ath11k/spectral.h includes "../spectral_common.h" from drivers/net/wireless/ath/
    spectral_common = linux_ath11k.parent / "spectral_common.h"
    if spectral_common.is_file():
        sc_link = staged.parent / "spectral_common.h"
        sc_link.unlink(missing_ok=True)
        sc_link.symlink_to(spectral_common)

    trace_names: set[str] = set()
    for p in sorted(linux_ath11k.iterdir()):
        if p.suffix in (".c", ".h"):
            text = p.read_text(encoding="utf-8", errors="replace")
            trace_names.update(re.findall(r"\btrace_ath11k_[a-z_0-9]+\b", text))
            if p.name != "trace.h":
                (staged / p.name).symlink_to(p)

    # Generate no-op trace.h matching Ath12kWifi/tools/prepare.sh convention
    lines = ["#ifndef LX_ATH11K_TRACE_H", "#define LX_ATH11K_TRACE_H"]
    for name in sorted(trace_names):
        if name.endswith("_enabled"):
            lines.append(f"#define {name}(...) (0)")
        else:
            lines.append(f"#define {name}(...) ((void)0)")
    lines.append("#endif")
    (staged / "trace.h").write_text("\n".join(lines) + "\n", encoding="utf-8")

    # Adapt wmi.c: wait_event_timeout -> wait_event_timeout_once inside ath11k_wmi_cmd_send
    wmi_dst = staged / "wmi.c"
    wmi_dst.unlink(missing_ok=True)
    wmi_txt = (linux_ath11k / "wmi.c").read_text(encoding="utf-8")
    m = re.search(r"^(int ath11k_wmi_cmd_send\b.*?\n\})", wmi_txt, re.M | re.S)
    if m:
        body = m.group(1).replace("wait_event_timeout(", "wait_event_timeout_once(")
        wmi_txt = wmi_txt[: m.start(1)] + body + wmi_txt[m.end(1) :]
    wmi_dst.write_text(wmi_txt, encoding="utf-8")

    # Adapt mac.c: fall back to nw_board_mac() when QCA6390 firmware reports invalid/default 00:03:7f MAC
    mac_dst = staged / "mac.c"
    mac_dst.unlink(missing_ok=True)
    mac_txt = (linux_ath11k / "mac.c").read_text(encoding="utf-8")
    mac_txt = mac_txt.replace('#include "mac.h"\n', '#include "mac.h"\nvoid nw_board_mac(u8 *a);\n', 1)
    # Linux v7.0.14 ath11k_mac_register() picks each radio's address from pdev->mac_addr, device_get_mac_address() or
    # ab->mac_addr; the earlier anchor "if (!is_valid_ether_addr(mac_addr)) {" no longer exists there, so the fallback was
    # never applied and mac80211 refused to open wlan0 (-EADDRNOTAVAIL, wifi-supp3). Anchor on the per-radio assignment.
    mac_hook = "\t\t\tar->mac_addr[4] += i;\n\t\t}\n"
    if mac_txt.count(mac_hook) != 1:
        raise SystemExit("ath11k mac.c: per-radio MAC assignment anchor not found")
    mac_txt = mac_txt.replace(
        mac_hook,
        mac_hook +
        "\t\tif (!is_valid_ether_addr(ar->mac_addr) ||\n"
        "\t\t    (!ar->mac_addr[0] && ar->mac_addr[1] == 0x03 && ar->mac_addr[2] == 0x7f)) {\n"
        "\t\t\tnw_board_mac(ar->mac_addr);\n"
        "\t\t\tar->mac_addr[4] += i;\n"
        "\t\t}\n",
        1,
    )
    mac_dst.write_text(mac_txt, encoding="utf-8")

    # Adapt dp_rx.c: allocate/free REO queue descriptors from DMA window so QCA6390 endpoint can access them
    dprx_dst = staged / "dp_rx.c"
    dprx_dst.unlink(missing_ok=True)
    dprx_txt = (linux_ath11k / "dp_rx.c").read_text(encoding="utf-8")
    dprx_txt = dprx_txt.replace(
        "vaddr = kzalloc(hw_desc_sz + HAL_LINK_DESC_ALIGN - 1, GFP_ATOMIC);",
        "vaddr = lx_dma_zalloc(hw_desc_sz + HAL_LINK_DESC_ALIGN - 1);",
    )
    dprx_txt = dprx_txt.replace("\tkfree(tid_qbuf->vaddr);", "\tlx_dma_kfree(tid_qbuf->vaddr);")
    dprx_dst.write_text(dprx_txt, encoding="utf-8")

    # Export ath11k_pci_init / ath11k_pci_exit so nw_qca6390_wifi.c can invoke them directly
    pci_dst = staged / "pci.c"
    pci_dst.unlink(missing_ok=True)
    pci_txt = (linux_ath11k / "pci.c").read_text(encoding="utf-8")
    pci_txt = pci_txt.replace("static int ath11k_pci_init(void)", "int ath11k_pci_init(void)", 1)
    pci_txt = pci_txt.replace("static void ath11k_pci_exit(void)", "void ath11k_pci_exit(void)", 1)
    pci_dst.write_text(pci_txt, encoding="utf-8")


def find_wifi_fw_dir() -> Path | None:
    cands: list[Path] = []
    if os.environ.get("PIPA_WIFI_FIRMWARE_DIR"):
        cands.append(Path(os.environ["PIPA_WIFI_FIRMWARE_DIR"]).expanduser())
    if os.environ.get("UNIXNU_DEVICE"):
        cands.append(Path(os.environ["UNIXNU_DEVICE"]).expanduser() / ".cache/firmware/wifi/ath11k/QCA6390/hw2.0")
    cands.append(REPO_ROOT / ".cache/firmware/wifi/ath11k/QCA6390/hw2.0")
    cands.append(Path("/run/media/eslam/linux/mac/unixnu-pipa-macos27/.cache/firmware/wifi/ath11k/QCA6390/hw2.0"))
    for p in cands:
        if (p / "amss.bin").is_file() and (p / "m3.bin").is_file():
            return p.resolve()
    return None


def build_fw_blobs_obj(cc: str, target: str, out_dir: Path, embed_fw: bool = False) -> tuple[Path, dict[str, int]]:
    """Assemble QCA6390 firmware symbols in non-const __DATA,__data (0-byte placeholders by default;
    macOS 27.3 loads QCA6390 firmware from NGPUADD2 GpuAddon so native __DATA stays under 2.52 MiB)."""
    fw_dir = find_wifi_fw_dir() if embed_fw else None
    blobs = (
        ("pipa_wifi_fw_amss", "amss.bin"),
        ("pipa_wifi_fw_m3", "m3.bin"),
        ("pipa_wifi_fw_board2", "board-2.bin"),
        ("pipa_wifi_fw_board", "board.bin"),
        ("pipa_wifi_fw_mac", "wlan_mac.bin"),
    )
    asm = [
        "/* Generated at build time from local .cache/firmware/wifi (never tracked in git). */",
        "/* Kept strictly in non-const __DATA,__data so __PRELINK_TEXT cannot overflow. */",
        ".section __DATA,__data",
    ]
    sizes: dict[str, int] = {}
    for sym, fname in blobs:
        p = (fw_dir / fname) if fw_dir else None
        if p and p.is_file():
            sz = p.stat().st_size
            sizes[fname] = sz
            escaped = str(p).replace("\\", "\\\\").replace('"', '\\"')
            asm.extend([
                ".p2align 4",
                f".globl _{sym}",
                f"_{sym}:",
                f'.incbin "{escaped}"',
                ".p2align 2",
                f".globl _{sym}_size",
                f"_{sym}_size:",
                f".long {sz}",
            ])
        else:
            sizes[fname] = 0
            asm.extend([
                ".p2align 2",
                f".globl _{sym}",
                f"_{sym}:",
                ".byte 0",
                ".p2align 2",
                f".globl _{sym}_size",
                f"_{sym}_size:",
                ".long 0",
            ])
    asm_path = out_dir / "pipa_wifi_fw_blobs.S"
    obj_path = out_dir / "pipa_wifi_fw_blobs.o"
    asm_path.write_text("\n".join(asm) + "\n", encoding="utf-8")
    subprocess.run([cc, f"--target={target}", "-c", str(asm_path), "-o", str(obj_path)], check=True)
    return obj_path, sizes


def run_build(ath12k_dir: Path, out_dir: Path, cc: str, ar: str, target: str, jobs: int, embed_fw: bool = False) -> int:
    linux_ath11k = ath12k_dir / "deps" / "linux" / "drivers" / "net" / "wireless" / "ath" / "ath11k"
    if not linux_ath11k.is_dir():
        print(
            f"ERROR: pinned Linux ath11k sources missing at {linux_ath11k}; "
            f"fetch deps into {ath12k_dir / 'deps'} first",
            file=sys.stderr,
        )
        return 2

    ath12k_out = ath12k_dir / "out"
    if not (ath12k_out / "pinned").is_dir() or not (ath12k_out / "mac80211").is_dir():
        print(f"Staging Ath12kWifi generated trees via {ath12k_dir / 'tools' / 'prepare.sh'}...")
        subprocess.run(["bash", str(ath12k_dir / "tools" / "prepare.sh")], cwd=ath12k_dir, check=True)

    out_dir.mkdir(parents=True, exist_ok=True)
    staged_ath11k = out_dir / "ath11k-src"
    stage_ath11k_src(linux_ath11k, staged_ath11k)

    resource_dir = subprocess.check_output([cc, "-print-resource-dir"], text=True).strip()

    sources = parse_sources(ROOT / "tools" / "sources.txt")
    prefix_map = {
        "pipa": ROOT,
        "ath12k": ath12k_dir,
        "ath11k": staged_ath11k,
        "mhi": ath12k_out / "mhi-src",
        "qmi": ath12k_out / "os-src",
        "mac80211": ath12k_out / "mac80211",
        "cfg80211": ath12k_out / "cfg80211",
        "crypto": ath12k_out / "crypto",
        "generated": ath12k_out,
    }

    kernel_flags = [
        f"--target={target}",
        "-fptrauth-function-pointer-type-discrimination",
        "-mkernel",
        "-ffreestanding",
        "-fno-builtin",
        "-fno-common",
        "-fno-stack-protector",
        "-mgeneral-regs-only",
        "-fno-strict-aliasing",
        "-fwrapv",
        "-O2",
        "-g0",
        "-std=gnu11",
        "-nostdinc",
        "-isystem", str(ath12k_dir / "shim" / "libc"),
        "-isystem", f"{resource_dir}/include",
        "-Wno-incompatible-pointer-types",
        "-Wno-pointer-sign",
        "-Wno-macro-redefined",
        "-w",
    ]

    common_defines = [
        "-DCONFIG_CFG80211=1",
        "-DCONFIG_MAC80211=1",
        "-DCONFIG_MAC80211_STA_HASH_MAX_SIZE=0",
        '-DCONFIG_MAC80211_RC_DEFAULT=""',
        "-DCONFIG_ATH11K=1",
        "-DCONFIG_ATH11K_PCI=1",
        "-DCONFIG_ATH11K_DEBUG=1",
        "-Dsock_release=nw_sock_release",
        "-Daes_encrypt=nw_aes_encrypt",
        "-Daes_128_ctr_encrypt=nw_aes_128_ctr_encrypt",
        "-Domac1_aes_128=nw_omac1_aes_128",
    ]

    base_includes = [
        f"-I{ROOT / 'include'}",
        f"-I{ath12k_dir / 'shim' / 'include'}",
        f"-I{ath12k_dir / 'include'}",
        f"-I{ath12k_dir / 'src'}",
        f"-I{ath12k_out / 'pinned'}",
        f"-I{ath12k_out}",
        f"-I{ath12k_out / 'mhi-src'}",
        f"-I{ath12k_out / 'mac80211'}",
        f"-I{ath12k_out / 'cfg80211'}",
        f"-I{ath12k_dir / 'shim' / 'crypto'}",
        f"-I{ath12k_out / 'crypto'}",
        f"-I{staged_ath11k}",
    ]

    obj_dir = out_dir / "obj"
    obj_dir.mkdir(parents=True, exist_ok=True)

    tasks: list[tuple[str, str, Path, Path, list[str]]] = []
    for prefix, rel in sources:
        src = prefix_map[prefix] / rel
        if not src.is_file():
            print(f"ERROR: missing source {src}", file=sys.stderr)
            return 2
        obj = obj_dir / f"{prefix}_{rel.replace('/', '_')}.o"
        cmd = [cc, *kernel_flags, *common_defines]
        if prefix == "crypto":
            # Portable wpa_supplicant crypto builds directly against shim/crypto without lx_pci.h.
            cmd.extend([
                "-Daes_siv_encrypt=nw_aes_siv_encrypt",
                "-Daes_siv_decrypt=nw_aes_siv_decrypt",
                f"-I{ath12k_dir / 'shim' / 'crypto'}",
                f"-I{ath12k_dir / 'shim' / 'include'}",
                f"-I{ath12k_dir / 'include'}",
                f"-I{ath12k_out / 'pinned'}",
                f"-I{ath12k_out / 'mac80211'}",
                f"-I{ath12k_out / 'crypto'}",
            ])
        else:
            cmd.extend(["-include", "lx_pci.h"])
            if prefix == "ath11k":
                cmd.extend(["-include", "pipa_ath11k_compat.h"])
            cmd.extend(base_includes)
        cmd.extend(["-c", str(src), "-o", str(obj)])
        tasks.append((prefix, rel, src, obj, cmd))

    def compile_one(item: tuple[str, str, Path, Path, list[str]]) -> tuple[str, str, Path, int, str]:
        prefix, rel, _src, obj, cmd = item
        res = subprocess.run(cmd, capture_output=True, text=True)
        return prefix, rel, obj, res.returncode, res.stderr

    failed: list[tuple[str, str, str]] = []
    objs: list[Path] = []
    with ThreadPoolExecutor(max_workers=max(1, jobs)) as pool:
        futs = [pool.submit(compile_one, t) for t in tasks]
        for fut in as_completed(futs):
            prefix, rel, obj, rc, err = fut.result()
            if rc != 0:
                failed.append((prefix, rel, err))
            else:
                objs.append(obj)

    if failed:
        failed.sort()
        print(f"FAIL: {len(failed)}/{len(tasks)} translation units failed to compile:", file=sys.stderr)
        for prefix, rel, err in failed:
            first_errs = [ln for ln in err.splitlines() if "error:" in ln][:3]
            print(f"  {prefix}:{rel}:", file=sys.stderr)
            for ln in first_errs or err.splitlines()[:3]:
                print(f"    {ln}", file=sys.stderr)
        return 1

    # Assemble QCA6390 firmware symbols in __DATA,__data (0-byte placeholders unless --embed-fw is set)
    fw_obj, fw_sizes = build_fw_blobs_obj(cc, target, out_dir, embed_fw=embed_fw)

    # Preserve deterministic archive member order matching sources.txt
    ordered_objs = [t[3] for t in tasks] + [fw_obj]
    archive = out_dir / "libPipaAth11kWifi.a"
    archive.unlink(missing_ok=True)
    subprocess.run([ar, "rcs", str(archive), *(str(o) for o in ordered_objs)], check=True)
    fw_desc = ", ".join(f"{k}={v}" for k, v in fw_sizes.items() if v) or "none (0-byte placeholders)"
    print(f"BUILT: {archive} ({len(ordered_objs)} arm64e objects, {archive.stat().st_size} bytes; fw __DATA: {fw_desc})")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--check", action="store_true", help="Validate manifest and ABI parity without compiling")
    ap.add_argument("--ath12k", help="Path to UniXNU/Ath12kWifi checkout")
    ap.add_argument("--out", default=str(REPO_ROOT / "build" / "pipa-ath11k-wifi"), help="Output build directory")
    ap.add_argument("--cc", help="C compiler (defaults to UNIXNU_TOOLCHAIN/llvm/bin/clang)")
    ap.add_argument("--ar", help="Archiver (defaults to UNIXNU_TOOLCHAIN/llvm/bin/llvm-ar)")
    ap.add_argument("--target", default="arm64e-apple-ios27.0", help="Clang target triple")
    ap.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 4, help="Parallel compile jobs")
    ap.add_argument("--embed-fw", action="store_true", help="Embed raw QCA6390 firmware blobs in __DATA,__data (default off: use NGPUADD2 GpuAddon)")
    args = ap.parse_args()

    ath12k_dir = find_ath12k(args.ath12k)
    rc = run_check(ath12k_dir)
    if rc != 0 or args.check:
        return rc
    if not ath12k_dir:
        print("ERROR: --ath12k directory required to compile", file=sys.stderr)
        return 2
    cc = find_tool(args.cc, "CC", "clang")
    ar = find_tool(args.ar, "AR", "ar", "llvm-ar")
    if not cc or not ar:
        print(f"ERROR: toolchain not found (cc={cc}, ar={ar})", file=sys.stderr)
        return 2
    return run_build(ath12k_dir, Path(args.out), cc, ar, args.target, args.jobs, embed_fw=args.embed_fw)


if __name__ == "__main__":
    raise SystemExit(main())
