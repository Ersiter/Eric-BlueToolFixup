#ifndef BtdAdvAddress_hpp
#define BtdAdvAddress_hpp

#include <stddef.h>
#include <stdint.h>

namespace btd {
namespace adv {

enum : uint16_t {
    kReset = 0x0c03,
    kLeSetRandomAddress = 0x2005,
    kLeSetScanParameters = 0x200b,
    kLeSetAdvertisingSetRandomAddress = 0x2035,
    kLeSetExtendedAdvertisingParameters = 0x2036,
    kLeSetExtendedAdvertisingEnable = 0x2039,
    kLeRemoveAdvertisingSet = 0x203c,
    kLeClearAdvertisingSets = 0x203d,
};

constexpr unsigned kMaxSets = 32;
constexpr unsigned kMaxBefore = kMaxSets;

struct State {
    uint8_t fallback[6];
    uint8_t setAddress[kMaxSets][6];
    uint32_t knownSets;
    uint32_t existingSets;
    uint32_t randomSets;
    uint32_t addressedSets;
    uint32_t needReassert;
    bool haveFallback;
    bool legacyScanAddressSent;
};

struct Action {
    bool sendLegacyScanAddress;
    bool sendAfter;
    uint8_t after[10];
    uint8_t afterLength;
    uint8_t before[kMaxBefore][10];
    uint8_t beforeHandle[kMaxBefore];
    uint8_t beforeCount;
};

inline bool sameAddress(const uint8_t *left, const uint8_t *right)
{
    for (unsigned i = 0; i < 6; ++i)
        if (left[i] != right[i])
            return false;
    return true;
}

inline bool usableAddress(const uint8_t *address)
{
    static constexpr uint8_t fixedPatcherAddress[6] = {0x94, 0x50, 0x64, 0xd0, 0x78, 0x6b};
    static constexpr uint8_t zero[6] = {};
    return !sameAddress(address, fixedPatcherAddress) && !sameAddress(address, zero);
}

inline void encodeSetAddress(uint8_t *command, uint8_t handle, const uint8_t *address)
{
    command[0] = kLeSetAdvertisingSetRandomAddress & 0xff;
    command[1] = kLeSetAdvertisingSetRandomAddress >> 8;
    command[2] = 7;
    command[3] = handle;
    for (unsigned i = 0; i < 6; ++i)
        command[4 + i] = address[i];
}

inline Action observe(State &state, const uint8_t *command, size_t length)
{
    Action action = {};
    if (!command || length < 3 || size_t(command[2]) + 3 > length)
        return action;
    length = size_t(command[2]) + 3;

    const uint16_t opcode = uint16_t(command[0] | command[1] << 8);
    switch (opcode) {
    case kReset:
        state = State{};
        break;

    case kLeSetScanParameters:
        if (!state.legacyScanAddressSent) {
            state.legacyScanAddressSent = true;
            action.sendLegacyScanAddress = true;
        }
        break;

    case kLeSetRandomAddress:
        if (length >= 9 && usableAddress(command + 3)) {
            const bool changed = !state.haveFallback || !sameAddress(state.fallback, command + 3);
            for (unsigned i = 0; i < 6; ++i)
                state.fallback[i] = command[3 + i];
            state.haveFallback = true;
            // Existing fallback sets must follow bluetoothd's next privacy address.
            if (changed)
                state.needReassert |= state.randomSets & ~state.knownSets;
        }
        break;

    case kLeSetAdvertisingSetRandomAddress:
        if (length >= 10 && command[3] < kMaxSets && usableAddress(command + 4)) {
            const uint8_t handle = command[3];
            for (unsigned i = 0; i < 6; ++i)
                state.setAddress[handle][i] = command[4 + i];
            state.knownSets |= 1U << handle;
            if (state.existingSets & (1U << handle))
                state.needReassert &= ~(1U << handle);
        }
        break;

    case kLeSetExtendedAdvertisingParameters:
        if (length >= 14 && command[3] < kMaxSets) {
            const uint32_t bit = 1U << command[3];
            state.existingSets |= bit;
            if (command[13] == 1)
                state.randomSets |= bit;
            else {
                state.randomSets &= ~bit;
                state.addressedSets &= ~bit;
                state.needReassert &= ~bit;
            }
        }
        if (length >= 14 && command[3] < kMaxSets && command[13] == 1 &&
            !(state.addressedSets & (1U << command[3]))) {
            const uint8_t handle = command[3];
            const uint8_t *address = nullptr;
            if (state.knownSets & (1U << handle))
                address = state.setAddress[handle];
            else if (state.haveFallback)
                address = state.fallback;
            if (address) {
                state.addressedSets |= 1U << handle;
                state.needReassert |= 1U << handle;
                encodeSetAddress(action.after, handle, address);
                action.afterLength = 10;
                action.sendAfter = true;
            }
        }
        break;

    case kLeSetExtendedAdvertisingEnable:
        if (length >= 5 && command[3] == 1 && size_t(command[4]) * 4 + 5 <= length) {
            const unsigned count = command[4];
            for (unsigned i = 0; i < count && 5 + 4 * i < length && action.beforeCount < kMaxBefore; ++i) {
                const uint8_t handle = command[5 + 4 * i];
                if (handle >= kMaxSets || !(state.needReassert & (1U << handle)))
                    continue;
                const uint8_t *address = nullptr;
                if (state.knownSets & (1U << handle))
                    address = state.setAddress[handle];
                else if (state.haveFallback)
                    address = state.fallback;
                if (!address)
                    continue;
                state.needReassert &= ~(1U << handle);
                encodeSetAddress(action.before[action.beforeCount], handle, address);
                action.beforeHandle[action.beforeCount] = handle;
                ++action.beforeCount;
            }
        }
        break;

    case kLeRemoveAdvertisingSet:
        if (length >= 4 && command[3] < kMaxSets) {
            const uint8_t handle = command[3];
            state.knownSets &= ~(1U << handle);
            state.existingSets &= ~(1U << handle);
            state.randomSets &= ~(1U << handle);
            state.addressedSets &= ~(1U << handle);
            state.needReassert &= ~(1U << handle);
            for (unsigned i = 0; i < 6; ++i)
                state.setAddress[handle][i] = 0;
        }
        break;

    case kLeClearAdvertisingSets:
        state.knownSets = 0;
        state.existingSets = 0;
        state.randomSets = 0;
        state.addressedSets = 0;
        state.needReassert = 0;
        for (auto &address : state.setAddress)
            for (unsigned i = 0; i < 6; ++i)
                address[i] = 0;
        break;
    }

    return action;
}

} // namespace adv
} // namespace btd

#endif
