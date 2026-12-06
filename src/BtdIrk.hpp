#ifndef BtdIrk_hpp
#define BtdIrk_hpp

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace btd {
namespace irk {

// Broadcom vendor HCI command (0xFCE9, LE meta IRK sub-ops 0x02/0x03/0x04) vs
// standard Bluetooth LE resolving-list opcodes supported by Intel controllers.
enum : uint16_t {
    kOpHciReset = 0x0c03,
    kOpReadLocalVersion = 0x1001,
    kOpLeEventMask = 0x2001,
    kOpResolvingAdd = 0x2027,
    kOpResolvingRemove = 0x2028,
    kOpResolvingClear = 0x2029,
    kOpResolutionEnable = 0x202d,
    kOpVendorLeMeta = 0xfce9,
};

enum : uint8_t {
    kSubAdd = 0x02,
    kSubRemove = 0x03,
    kSubClear = 0x04,
};

enum : uint8_t {
    kEvtCommandComplete = 0x0e,
};

enum : uint8_t {
    kKindNone = 0,
    kKindAdd = 1,
    kKindRemove = 2,
    kKindClear = 3,
    kKindUnknown = 4,
};

struct Translation {
    uint8_t kind;
    uint8_t command[3 + 39];
    size_t length;
};

inline uint16_t hciOpcode(const uint8_t *command, size_t length) {
    return length >= 2 ? uint16_t(command[0] | (command[1] << 8)) : 0;
}

inline Translation translateCommand(const uint8_t *command, size_t length) {
    Translation out {};
    if (!command || length < 3 || hciOpcode(command, length) != kOpVendorLeMeta)
        return out;
    const size_t paramLength = command[2];
    out.kind = kKindUnknown;
    if (paramLength < 1 || length < 3 + paramLength)
        return out;

    const uint8_t *params = command + 3;
    switch (params[0]) {
    case kSubAdd:
        if (paramLength != 24)
            return out;
        // 0xFCE9 sub-op 0x02: [02 | peer_irk(16) | addr_type(1) | addr(6)]
        // -> 0x2027 LE Add Device To Resolving List:
        //    [peer_id_type(1) | peer_id_addr(6) | peer_irk(16) | local_irk(16=0)]
        out.command[0] = uint8_t(kOpResolvingAdd & 0xff);
        out.command[1] = uint8_t(kOpResolvingAdd >> 8);
        out.command[2] = 39;
        out.command[3] = params[17] ? 1 : 0;
        memcpy(out.command + 4, params + 18, 6);
        memcpy(out.command + 10, params + 1, 16);
        memset(out.command + 26, 0, 16);
        out.length = 3 + 39;
        out.kind = kKindAdd;
        return out;

    case kSubRemove:
        if (paramLength != 8)
            return out;
        out.command[0] = uint8_t(kOpResolvingRemove & 0xff);
        out.command[1] = uint8_t(kOpResolvingRemove >> 8);
        out.command[2] = 7;
        out.command[3] = params[1] ? 1 : 0;
        memcpy(out.command + 4, params + 2, 6);
        out.length = 3 + 7;
        out.kind = kKindRemove;
        return out;

    case kSubClear:
        if (paramLength != 1)
            return out;
        out.command[0] = uint8_t(kOpResolvingClear & 0xff);
        out.command[1] = uint8_t(kOpResolvingClear >> 8);
        out.command[2] = 0;
        out.length = 3;
        out.kind = kKindClear;
        return out;

    default:
        return out;
    }
}

static constexpr uint8_t kMarkerCommand[3] = {
    uint8_t(kOpReadLocalVersion & 0xff),
    uint8_t(kOpReadLocalVersion >> 8),
    0,
};

inline size_t rewriteMarkerEvent(uint8_t *event, size_t length, uint8_t status, bool *matched = nullptr) {
    if (matched)
        *matched = false;
    if (!event || length < 6 || event[0] != kEvtCommandComplete || event[1] < 4)
        return length;
    if (uint16_t(event[3] | (event[4] << 8)) != kOpReadLocalVersion)
        return length;
    event[1] = 4;
    event[3] = uint8_t(kOpVendorLeMeta & 0xff);
    event[4] = uint8_t(kOpVendorLeMeta >> 8);
    event[5] = status;
    if (matched)
        *matched = true;
    return 6;
}

inline int completionStatus(const uint8_t *event, size_t length, uint16_t opcode) {
    if (!event || length < 6 || event[0] != kEvtCommandComplete || event[1] < 4)
        return -1;
    return uint16_t(event[3] | (event[4] << 8)) == opcode ? event[5] : -1;
}

} // namespace irk
} // namespace btd

#endif
