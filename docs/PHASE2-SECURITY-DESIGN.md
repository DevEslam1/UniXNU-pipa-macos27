# Phase 2 Security Hardening Notes (`UniXNU-pipa-macos27`)

Status of the three Phase 2 security items after `dd2139b`:

## Item 9 — Per-Process GPU Page Tables & ASIDs
- **Implemented foundation:** `NativeAdrenoAsidAllocator.h` (+ `tests/test_asid_allocator_host.cpp`) inside `patches/adreno650-pipa-local.patch`. Reserves ASIDs `0` (invalid), `1` (GMU CB1), and `2` (shared CB0), allocating `3..255` with monotonic generations for deferred `TLBIASID`.
- **Remaining hardware work (requires live SM8250 testing):**
  1. Split `NativeAdrenoVm` into shared kernel/ring/SQE/zap mappings and per-client L0/L1 TTBR0 tables.
  2. Switch `SMMU_CB0_TTBR0` (with ASID in `[63:48]`) via `CP_SMMU_TABLE_UPDATE` or ring-idle CB0 reprogramming per submission.
  3. Issue `TLBIASID` using the allocator's release generation before reusing any freed ASID.

## Item 10 — Replace Process-Name Trust
- **Implemented (`924db4c`):** `NativeAdrenoExportMethod` (`0x7100`) and `NativeAdrenoMailboxType` (`0xC0DE`) now verify exact kernel `current_task() == gCompositorTask` captured when the compositor opens `slot 0` (`0x4147`), and clear `gCompositorTask` on `clientClose()`.
- **Legitimate callers:**
  - `WindowServer` / `backboardd`: GPU `0x4147` slot 0, handoff `0x4148` / `0x7000..0x7003`, scanout `0x5343`, mailbox `0xC0DE`, log export `0x7100`.
  - Metal UI apps/daemons: `0x4147` dynamic slots `1..31` only.
- **Remaining XNU work:** replace the initial compositor name match with code-signing flag/entitlement verification once `proc_selfcsflags` / entitlement helpers are exported.

## Item 11 — Disjoint SMMU VA Carveout for `PipaHakiosMetalBridge`
- **Implemented (`7363ad2`):** `NativeAdrenoPublish.cpp` caps `NativeAdrenoClientAllocator` at `0xF8000000` (`[0x04000000, 0xF8000000)` = `3968 MiB`), reserving the top `128 MiB` `[0xF8000000, 0x100000000)` exclusively for `PipaHakiosMetalBridge` (`HAKIOS_GPU_VA_BASE` / `HAKIOS_GPU_VA_SIZE` in `package/HakiosMetalBridgeBoard.h`).
- **Remaining work:** route `PipaHakiosMetalBridge` BO allocations through `NativeAdrenoVm` inside `[HAKIOS_GPU_VA_BASE, HAKIOS_GPU_VA_BASE + HAKIOS_GPU_VA_SIZE)` with non-coherent PTEs and `TLBIVA` on free.
