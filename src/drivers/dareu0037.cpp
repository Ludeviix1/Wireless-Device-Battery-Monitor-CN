// DAREU 2.4 GHz receiver 260D:0037 (PID 0037), the newer "TG" protocol used by dr.dareu.com.
// Verified on hardware 2026-12-02: reads the keyboard battery as a percentage, matching the
// official web driver exactly (27% vs 27% in the browser).
//
// Protocol (reverse engineered from https://dr.dareu.com/js/device/tgdevice.js, v1.3.26):
//   * 65-byte feature report on the IF with FeatureReportByteLength == 65 (USB interface 3,
//     usage page 0x000C / usage 0x0001). Report id 0 (unnumbered).
//   * GetBatteryStatus request (64-byte payload after the report-id byte):
//       [0] = TargetId (paired sub-device; (index+1)<<4, so 0x10 for the first one)
//       [1] = HDR_SIZE  = 3
//       [2] = HDR_CLASS = CMD_CLASS.CLASS_POWER (7)
//       [3] = HDR_CMD   = PWR_CMD_BAT_STATUS(0) | GET_CMD(0x80) = 0x80
//       [4..] = 0
//   * Reply: data[0] (first payload byte) low nibble == 2 marks a valid response;
//       payload[6] = status, payload[7] = level (percent), payload[8] = max level (100),
//       payload[9] = critical flag. With hid.h's GetFeature (out[0] = report id) these are
//       out[1] (&0x0F == 2), out[7]/out[8]/out[9]/out[10].
//   * The receiver does not strictly validate TargetId for this GET, so trying a few common
//     values is enough; no device writes, no DFU/vendor commands are used.
#include "drivers.h"

namespace {

// Last level that was actually read from the receiver. An idling 2.4 GHz keyboard can leave the
// receiver returning no valid reply for a whole poll round; without this the widget would drop
// the device and bring it back on the next round (a visible flicker). Keep the last known value
// for a bounded time instead, like the AirPods path does for rotated addresses.
int g_lastPercent = -1;
ULONGLONG g_lastOkTick = 0;
constexpr ULONGLONG kStaleLimitMs = 10ULL * 60 * 1000;  // stop showing a value 10 min after the last real read

}  // namespace

void PollDareu0037(PollContext& ctx) {
    const USHORT vid = 0x260D, pid = 0x0037;
    if (ctx.IsClaimed(vid, pid)) return;

    // The battery GET lives on the collection exposing a 65-byte feature report.
    auto feats = ctx.Find(vid, pid, [](const HidColl& c) { return c.featLen() == 65; });
    if (feats.empty()) {
        g_lastPercent = -1;  // receiver unplugged: forget the cached value
        return;
    }

    int percent = -1;
    for (const HidColl* c : feats) {
        // Two attempts with a fresh handle: reopening the collection resets any bad state left
        // behind by an aborted control transfer (observed as rare intermittent failures).
        for (int attempt = 0; attempt < 2 && percent < 0; attempt++) {
            HidDev d;
            if (!d.OpenFeatureOnly(*c)) continue;

            // TargetId candidates: first paired device ((0+1)<<4 = 0x10) is tried first since
            // it is the one that answers; the rest cover receiver (0) and neighbouring slots.
            // The GET is read-only, so probing is safe.
            for (BYTE tid : { BYTE(0x10), BYTE(0x00), BYTE(0x20), BYTE(0x01), BYTE(0x11) }) {
                std::vector<BYTE> req(65, 0);
                req[0] = 0;      // report id (unnumbered)
                req[1] = tid;    // HDR_STATUS = TargetId
                req[2] = 3;      // HDR_SIZE
                req[3] = 7;      // HDR_CLASS = CLASS_POWER
                req[4] = 0x80;   // HDR_COMMAND = GET_CMD | PWR_CMD_BAT_STATUS
                if (!d.SetFeature(req)) continue;

                // Generous window: an idling 2.4 GHz keyboard may need a moment to wake up
                // before the receiver can fetch its battery level.
                std::vector<BYTE> resp;
                bool got = false;
                for (int retry = 0; retry < 50; retry++) {
                    Sleep(10);
                    if (!d.GetFeature(0, resp) || resp.size() < 11) continue;
                    if ((resp[1] & 0x0F) != 2) continue;  // valid-response marker
                    got = true;
                    break;
                }
                if (!got) continue;

                BYTE level = resp[8];   // percent
                BYTE maxLv = resp[9];   // normally 100
                if (level > 100 || maxLv == 0) continue;
                percent = (maxLv == 100) ? level : Clamp100((int)level * 100 / maxLv);
                break;
            }
        }
        if (percent >= 0) break;
    }

    if (percent >= 0) {
        g_lastPercent = percent;
        g_lastOkTick = GetTickCount64();
    } else if (g_lastPercent >= 0 && GetTickCount64() - g_lastOkTick < kStaleLimitMs) {
        percent = g_lastPercent;  // transient miss: keep the last known level
    } else {
        return;  // nothing readable and no recent value to fall back on
    }

    DeviceStatus s;
    s.key = L"dareu:" + Hex4(vid) + L":" + Hex4(pid);
    s.name = L"DAREU keyboard (2.4 GHz)";
    s.kind = DeviceKind::Keyboard;
    s.via = L"2.4 GHz receiver";
    s.percent = percent;
    ctx.Add(s, vid, pid);
}
