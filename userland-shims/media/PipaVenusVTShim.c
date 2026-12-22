// SPDX-License-Identifier: BSD-2-Clause-Patent
// macOS userspace VideoToolbox (VtHost) <-> PipaVenus IOUserClient bridge.
// Uses unified pipa_media_abi.h v2 selectors (PIPA_VENUS_UC_* 0..7) and structs.
// Enforces linear NV12/P010 only (NO UBWC 4.0), 4 KiB pages, DMA < 0xe0000000, CP size 0x25800000.
// When Venus HFI is inactive, cleanly signals software-decode fallback.
#include "pipa_media_abi.h"

#include <string.h>

#if defined(__APPLE__)
#include <IOKit/IOKitLib.h>
#endif

struct pipa_vt_bridge {
    int connected;
    struct pipa_venus_caps caps;
#if defined(__APPLE__)
    io_connect_t conn;
#endif
};

int pipa_vt_bridge_open(struct pipa_vt_bridge *br) {
    if (!br) return -1;
    memset(br, 0, sizeof(*br));
#if defined(__APPLE__)
    io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("PipaVenus"));
    if (!svc) return -2;
    kern_return_t kr = IOServiceOpen(svc, mach_task_self(), 0, &br->conn);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS) return -3;

    size_t outSize = sizeof(br->caps);
    kr = IOConnectCallStructMethod(br->conn, PIPA_VENUS_UC_GET_CAPS,
                                   NULL, 0, &br->caps, &outSize);
    if (kr != KERN_SUCCESS || outSize != sizeof(br->caps) ||
        pipa_venus_validate_caps(&br->caps) != 0) {
        IOServiceClose(br->conn);
        br->conn = 0;
        return -4;  // Caller falls back to VideoToolbox software decode.
    }
    br->connected = 1;
    return 0;
#else
    return -2;
#endif
}

void pipa_vt_bridge_close(struct pipa_vt_bridge *br) {
    if (!br) return;
#if defined(__APPLE__)
    if (br->connected && br->conn) {
        IOServiceClose(br->conn);
        br->conn = 0;
    }
#endif
    br->connected = 0;
}

int pipa_vt_bridge_create_session(struct pipa_vt_bridge *br, uint32_t domain,
                                  uint32_t codec_bit, uint32_t *out_session_id) {
    if (!br || !out_session_id) return -1;
    *out_session_id = 0u;
    if (!br->connected) return -2;
    struct pipa_venus_create_req req = { domain, codec_bit };
    int rc = pipa_venus_validate_create(&req, &br->caps);
    if (rc != 0) return rc;
#if defined(__APPLE__)
    struct pipa_venus_create_resp resp = { 0u, 0u };
    size_t outSize = sizeof(resp);
    kern_return_t kr = IOConnectCallStructMethod(br->conn, PIPA_VENUS_UC_CREATE_SESSION,
                                                 &req, sizeof(req), &resp, &outSize);
    if (kr != KERN_SUCCESS || outSize != sizeof(resp) || resp.session_id == 0u) return -10;
    *out_session_id = resp.session_id;
    return 0;
#else
    return -2;
#endif
}

int pipa_vt_bridge_configure_session(struct pipa_vt_bridge *br,
                                     const struct pipa_venus_config_req *req,
                                     struct pipa_venus_config_resp *resp) {
    if (!br || !req || !resp) return -1;
    if (!br->connected) return -2;
    int rc = pipa_venus_validate_config(req, &br->caps);
    if (rc != 0) return rc;
#if defined(__APPLE__)
    size_t outSize = sizeof(*resp);
    kern_return_t kr = IOConnectCallStructMethod(br->conn, PIPA_VENUS_UC_CONFIGURE_SESSION,
                                                 req, sizeof(*req), resp, &outSize);
    if (kr != KERN_SUCCESS || outSize != sizeof(*resp)) return -10;
    return 0;
#else
    (void)resp;
    return -2;
#endif
}

int pipa_vt_bridge_submit_input(struct pipa_vt_bridge *br,
                                const struct pipa_venus_submit_req *req) {
    if (!br || !req) return -1;
    if (!br->connected) return -2;
    int rc = pipa_venus_validate_submit(req, &br->caps);
    if (rc != 0) return rc;
#if defined(__APPLE__)
    kern_return_t kr = IOConnectCallStructMethod(br->conn, PIPA_VENUS_UC_SUBMIT_INPUT,
                                                 req, sizeof(*req), NULL, NULL);
    return (kr == KERN_SUCCESS) ? 0 : -10;
#else
    return -2;
#endif
}

int pipa_vt_bridge_submit_output(struct pipa_vt_bridge *br,
                                 const struct pipa_venus_output_req *req) {
    if (!br || !req) return -1;
    if (!br->connected) return -2;
    int rc = pipa_venus_validate_output(req, &br->caps);
    if (rc != 0) return rc;
#if defined(__APPLE__)
    kern_return_t kr = IOConnectCallStructMethod(br->conn, PIPA_VENUS_UC_SUBMIT_OUTPUT,
                                                 req, sizeof(*req), NULL, NULL);
    return (kr == KERN_SUCCESS) ? 0 : -10;
#else
    return -2;
#endif
}

int pipa_vt_bridge_poll_completion(struct pipa_vt_bridge *br,
                                   struct pipa_venus_completion *out) {
    if (!br || !out) return -1;
    if (!br->connected) return -2;
#if defined(__APPLE__)
    size_t outSize = sizeof(*out);
    kern_return_t kr = IOConnectCallStructMethod(br->conn, PIPA_VENUS_UC_POLL_COMPLETION,
                                                 NULL, 0, out, &outSize);
    if (kr != KERN_SUCCESS || outSize != sizeof(*out)) return -10;
    return 0;
#else
    (void)out;
    return -2;
#endif
}

int pipa_vt_bridge_flush_session(struct pipa_vt_bridge *br, uint32_t session_id, uint32_t flush_type) {
    if (!br || session_id == 0u) return -1;
    if (!br->connected) return -2;
    struct pipa_venus_flush_req req = { session_id, flush_type ? flush_type : PIPA_VENUS_FLUSH_ALL };
#if defined(__APPLE__)
    kern_return_t kr = IOConnectCallStructMethod(br->conn, PIPA_VENUS_UC_FLUSH_SESSION,
                                                 &req, sizeof(req), NULL, NULL);
    return (kr == KERN_SUCCESS) ? 0 : -10;
#else
    (void)req;
    return -2;
#endif
}

int pipa_vt_bridge_destroy_session(struct pipa_vt_bridge *br, uint32_t session_id) {
    if (!br || session_id == 0u) return -1;
    if (!br->connected) return -2;
    struct pipa_venus_destroy_req req = { session_id, 0u };
#if defined(__APPLE__)
    kern_return_t kr = IOConnectCallStructMethod(br->conn, PIPA_VENUS_UC_DESTROY_SESSION,
                                                 &req, sizeof(req), NULL, NULL);
    return (kr == KERN_SUCCESS) ? 0 : -10;
#else
    (void)req;
    return -2;
#endif
}
