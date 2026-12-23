// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

#include "PipaUvcProto.h"

using namespace pipa_uvc;

static std::string decodeUtf16LeStringDesc(const uint8_t *desc, uint32_t len)
{
    assert(len >= 2u);
    assert(desc[1] == 0x03u);
    std::string out;
    for (uint32_t i = 2u; i + 1u < len; i += 2u) {
        assert(desc[i + 1u] == 0x00u);
        out.push_back(static_cast<char>(desc[i]));
    }
    return out;
}

int main()
{
    // 1. Validate device descriptors and VID/PID patching.
    uint8_t devRear[18]{}, devFront[18]{};
    assert(buildDeviceDesc(kCamRear, devRear) == 18u);
    assert(buildDeviceDesc(kCamFront, devFront) == 18u);
    assert(devRear[0] == 18 && devRear[1] == 0x01);
    assert(devFront[0] == 18 && devFront[1] == 0x01);
    assert(uint16_t(devRear[2] | (devRear[3] << 8)) == 0x0200u);   // USB 2.00
    assert(devRear[4] == 0xEF && devRear[5] == 0x02 && devRear[6] == 0x01); // IAD
    assert(devRear[7] == 64);
    assert(uint16_t(devRear[8] | (devRear[9] << 8)) == kUsbVendorId);
    assert(uint16_t(devFront[8] | (devFront[9] << 8)) == kUsbVendorId);
    assert(uint16_t(devRear[10] | (devRear[11] << 8)) == kUsbProductRear);
    assert(uint16_t(devFront[10] | (devFront[11] << 8)) == kUsbProductFront);
    assert(kUsbProductRear != kUsbProductFront);

    // 2. Walk every sub-descriptor in kConfigDesc and verify exact lengths & UVC 1.1 totals.
    const uint16_t cfgTotal = uint16_t(kConfigDesc[2] | (kConfigDesc[3] << 8));
    assert(cfgTotal == sizeof(kConfigDesc));
    assert(cfgTotal == 182u);

    size_t off = 0;
    bool sawIad = false, sawVcHdr = false, sawVsHdr = false, sawYuy2 = false, sawFrame = false;
    bool sawBulkEp = false, sawIntrEp = false, sawColor = false;
    while (off < sizeof(kConfigDesc)) {
        const uint8_t bLen = kConfigDesc[off];
        const uint8_t bType = kConfigDesc[off + 1];
        assert(bLen >= 2 && off + bLen <= sizeof(kConfigDesc));
        if (bType == 0x0B) {
            sawIad = true;
            assert(kConfigDesc[off + 2] == 0 && kConfigDesc[off + 3] == 2);
            assert(kConfigDesc[off + 4] == 0x0E && kConfigDesc[off + 5] == 0x03);
        } else if (bType == 0x24 && kConfigDesc[off + 2] == 0x01 && bLen == 13) {
            sawVcHdr = true;
            const uint16_t vcTotal = uint16_t(kConfigDesc[off + 5] | (kConfigDesc[off + 6] << 8));
            assert(vcTotal == 13u + 18u + 11u + 9u);
            uint32_t clk = 0;
            memcpy(&clk, kConfigDesc + off + 7, 4);
            assert(clk == kClockHz);
        } else if (bType == 0x24 && kConfigDesc[off + 2] == 0x01 && bLen == 14) {
            sawVsHdr = true;
            const uint16_t vsTotal = uint16_t(kConfigDesc[off + 4] | (kConfigDesc[off + 5] << 8));
            assert(vsTotal == 14u + 27u + 30u + 6u);
            assert(kConfigDesc[off + 6] == 0x81u);
        } else if (bType == 0x24 && kConfigDesc[off + 2] == 0x04) {
            sawYuy2 = true;
            assert(bLen == 27);
            const uint8_t yuy2Guid[16] = {
                0x59, 0x55, 0x59, 0x32, 0x00, 0x00, 0x10, 0x00,
                0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71,
            };
            assert(memcmp(kConfigDesc + off + 5, yuy2Guid, 16) == 0);
            assert(kConfigDesc[off + 21] == 16);
        } else if (bType == 0x24 && kConfigDesc[off + 2] == 0x05 && bLen == 30) {
            sawFrame = true;
            const uint16_t w = uint16_t(kConfigDesc[off + 5] | (kConfigDesc[off + 6] << 8));
            const uint16_t h = uint16_t(kConfigDesc[off + 7] | (kConfigDesc[off + 8] << 8));
            uint32_t maxFb = 0, defInt = 0, minBr = 0;
            memcpy(&minBr, kConfigDesc + off + 9, 4);
            memcpy(&maxFb, kConfigDesc + off + 17, 4);
            memcpy(&defInt, kConfigDesc + off + 21, 4);
            assert(w == kFrameWidth && h == kFrameHeight);
            assert(maxFb == kFrameBytes);
            assert(minBr == kFrameWidth * kFrameHeight * 16u * 30u);
            assert(defInt == kFrameInterval100);
        } else if (bType == 0x24 && kConfigDesc[off + 2] == 0x0D) {
            sawColor = true;
            assert(bLen == 6 && kConfigDesc[off + 3] == 1 && kConfigDesc[off + 4] == 1 && kConfigDesc[off + 5] == 4);
        } else if (bType == 0x05 && kConfigDesc[off + 2] == 0x81) {
            sawBulkEp = true;
            assert((kConfigDesc[off + 3] & 0x03u) == 0x02u); // Bulk
            const uint16_t mps = uint16_t(kConfigDesc[off + 4] | (kConfigDesc[off + 5] << 8));
            assert(mps == 512u); // High-Speed Bulk max packet size
        } else if (bType == 0x05 && kConfigDesc[off + 2] == 0x82) {
            sawIntrEp = true;
            assert((kConfigDesc[off + 3] & 0x03u) == 0x03u); // Interrupt
        }
        off += bLen;
    }
    assert(off == sizeof(kConfigDesc));
    assert(sawIad && sawVcHdr && sawVsHdr && sawYuy2 && sawFrame && sawColor && sawBulkEp && sawIntrEp);

    // 3. Validate UTF-16LE string descriptors and exact pipa camera names.
    uint8_t str[256]{};
    assert(buildStringDesc(0, kCamRear, str, sizeof(str)) == 4u);
    assert(str[2] == 0x09 && str[3] == 0x04);

    const uint32_t mLen = buildStringDesc(1, kCamRear, str, sizeof(str));
    assert(decodeUtf16LeStringDesc(str, mLen) == "Xiaomi");

    const uint32_t rProdLen = buildStringDesc(2, kCamRear, str, sizeof(str));
    const std::string rProd = decodeUtf16LeStringDesc(str, rProdLen);
    assert(rProd == "Xiaomi Pad 6 Rear Camera (OV13B10)");

    const uint32_t fProdLen = buildStringDesc(2, kCamFront, str, sizeof(str));
    const std::string fProd = decodeUtf16LeStringDesc(str, fProdLen);
    assert(fProd == "Xiaomi Pad 6 Front Camera (Hi-846)");

    const uint32_t rSerLen = buildStringDesc(3, kCamRear, str, sizeof(str));
    const std::string rSer = decodeUtf16LeStringDesc(str, rSerLen);
    assert(rSer == "PIPA-OV13B10-REAR");

    const uint32_t fSerLen = buildStringDesc(3, kCamFront, str, sizeof(str));
    const std::string fSer = decodeUtf16LeStringDesc(str, fSerLen);
    assert(fSer == "PIPA-HI846-FRONT");

    assert(buildStringDesc(4, kCamRear, str, sizeof(str)) == 0u);
    // Clamped output buffer safety.
    assert(buildStringDesc(2, kCamRear, str, 6u) == 6u);
    assert(buildStringDesc(2, kCamRear, str, 1u) == 0u);

    // 4. Validate Probe/Commit defaults.
    const UvcProbeCommit pc = defaultProbeCommit();
    assert(sizeof(pc) == 34u);
    assert(pc.bFormatIndex == 1u && pc.bFrameIndex == 1u);
    assert(pc.dwMaxVideoFrameSize == kFrameBytes);
    assert(pc.dwMaxPayloadTransferSize == kMaxPayloadBytes);
    assert(pc.dwFrameInterval == kFrameInterval100);
    assert(pc.dwClockFrequency == kClockHz);
    assert(pc.bmFramingInfo == 0x03u);

    // 5. Simulate dual-camera USB enumeration order (Rear on port 1, Front on port 2 for LIFO default).
    struct VirtualPortEntry {
        uint32_t portNum;
        uint32_t camIdx;
        uint16_t pid;
        uint32_t locationId;
        std::string product;
        std::string serial;
    };
    const uint32_t order[kCamCount] = { kCamRear, kCamFront };
    std::vector<VirtualPortEntry> ports;
    for (uint32_t i = 0; i < kCamCount; ++i) {
        const uint32_t cam = order[i];
        uint8_t d[18]{};
        assert(buildDeviceDesc(cam, d) == 18u);
        const uint16_t pid = uint16_t(d[10] | (d[11] << 8));
        uint8_t sbuf[256]{};
        const uint32_t plen = buildStringDesc(2, cam, sbuf, sizeof(sbuf));
        std::string prod = decodeUtf16LeStringDesc(sbuf, plen);
        const uint32_t slen = buildStringDesc(3, cam, sbuf, sizeof(sbuf));
        std::string ser = decodeUtf16LeStringDesc(sbuf, slen);
        const uint32_t portNum = i + 1u;
        ports.push_back(VirtualPortEntry{ portNum, cam, pid, 0x05100000u + (portNum << 16), prod, ser });
    }
    assert(ports.size() == 2u);
    assert(ports[0].portNum == 1u && ports[0].camIdx == kCamRear && ports[0].pid == kUsbProductRear);
    assert(ports[1].portNum == 2u && ports[1].camIdx == kCamFront && ports[1].pid == kUsbProductFront);
    assert(ports[0].locationId != ports[1].locationId);
    assert(ports[0].product != ports[1].product);
    assert(ports[0].serial != ports[1].serial);

    // 6. Simulate full 1280x720 YUY2 frame packetization across 64 KiB Bulk-IN transfers.
    std::vector<uint8_t> src(kFrameBytes);
    for (size_t i = 0; i < src.size(); ++i) src[i] = static_cast<uint8_t>((i * 131u + 17u) & 0xffu);
    std::vector<uint8_t> dst;
    dst.reserve(kFrameBytes);

    uint32_t frameOff = 0, chunks = 0, eofCount = 0;
    while (frameOff < kFrameBytes) {
        bool isEof = false;
        const uint32_t payload = computeChunkSize(frameOff, kMaxPayloadBytes, &isEof);
        assert(payload > 0u && payload <= kMaxPayloadBytes - kHeaderBytes);
        uint8_t hdr[12]{};
        buildPayloadHeader(hdr, 1u, isEof, 0x12345678u, 0x03ABu);
        assert(hdr[0] == 12u);
        assert((hdr[1] & 0x8Du) == 0x8Du); // EOH | PTS | SCR | FID
        assert(((hdr[1] & 0x02u) != 0) == isEof);
        uint32_t pts = 0, scr = 0;
        uint16_t sof = 0;
        memcpy(&pts, hdr + 2, 4);
        memcpy(&scr, hdr + 6, 4);
        memcpy(&sof, hdr + 10, 2);
        assert(pts == 0x12345678u && scr == 0x12345678u && sof == 0x03ABu);
        if (isEof) eofCount++;
        dst.insert(dst.end(), src.begin() + frameOff, src.begin() + frameOff + payload);
        frameOff += payload;
        chunks++;
    }
    assert(chunks == 29u);
    assert(eofCount == 1u);
    assert(dst == src);

    // Edge case: tiny request buffer (< 12 bytes) yields 0 payload and no underflow.
    bool tinyEof = true;
    assert(computeChunkSize(0u, 8u, &tinyEof) == 0u && !tinyEof);

    printf("PASS pipa_uvc_tests\n");
    return 0;
}
