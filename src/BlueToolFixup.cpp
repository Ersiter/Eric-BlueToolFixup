//
//  BlueToolFixup.cpp
//  BrcmPatchRAM
//
//  Created by Dhinak G on 6/11/21.
//

#include <Headers/plugin_start.hpp>
#include <Headers/kern_api.hpp>
#include <Headers/kern_user.hpp>
#include <Headers/kern_util.hpp>
#include <Headers/kern_version.hpp>
#include <Headers/kern_devinfo.hpp>
#include <Headers/kern_file.hpp>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLocks.h>
#include <IOKit/usb/IOUSBHostDevice.h>
#include <kern/clock.h>
#include <kern/thread_call.h>
#include <sys/ubc.h>
#include <sys/vnode.h>
#include "BtdAdvAddress.hpp"
#include "BtdIrk.hpp"
#include "BtdRuntime.hpp"
#include "BtdSiteTable.hpp"

#define MODULE_SHORT "btlfx"

class EXPORT BlueToolFixup : public IOService {
    OSDeclareDefaultStructors(BlueToolFixup)
public:
    IOService *probe(IOService *provider, SInt32 *score) override;
    bool start(IOService *provider) override;
};

OSDefineMetaClassAndStructors(BlueToolFixup, IOService)

IOService *BlueToolFixup::probe(IOService *provider, SInt32 *score) {
    return ADDPR(startSuccess) ? IOService::probe(provider, score) : nullptr;
}

bool BlueToolFixup::start(IOService *provider) {
    if (!IOService::start(provider)) {
        SYSLOG("init", "failed to start the parent");
        return false;
    }
    setProperty("VersionInfo", kextVersion);
    registerService();
    
    return true;
}

#pragma mark - Patches

static const uint8_t kSkipUpdateFilePathOriginal[] = "/etc/bluetool/SkipBluetoothAutomaticFirmwareUpdate";
static const uint8_t kSkipUpdateFilePathPatched[]  = "/System/Library/CoreServices/boot.efi";

// Workaround 12.4 Beta 3+ bug where macOS may detect the Bluetooth chipset twice
// Once as internal, and second as an external dongle:
// 'ERROR -- Third Party Dongle has the same address as the internal module'
// Mainly applicable for BCM2046 and BCM2070 chipsets (BT2.1)
static const uint8_t kSkipAddressCheckOriginal[] =
{
    0x48, 0x89, 0xF3,             // mov    rbx, rsi
    0xE8, 0x00, 0x00, 0x00, 0x00, // call   <somewhere>
    0x85, 0xC0,                   // test   eax, eax
    0x74, 0x1D,                   // je
};

static const uint8_t kSkipAddressCheckPatched[] =
{
    0x48, 0x89, 0xF3,             // mov        rbx, rsi
    0xE8, 0x00, 0x00, 0x00, 0x00, // call       <somewhere>
    0x85, 0xC0,                   // test       eax, eax
    0x72, 0x1D,                   // jb short
};

static const uint8_t kSkipAddressCheckMask[] =
{
    0xFF, 0xFF, 0xFF,
    0xFF, 0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF,
    0xFF, 0xFF,
};

static const uint8_t kVendorCheckOriginal[] =
{
    0x81, 0xFA,              // cmp edx
    0x5C, 0x0A, 0x00, 0x00,  // Vendor BRCM,
    0x74                     // jnz short
};

static const uint8_t kVendorCheckPatched[] =
{
    0x81, 0xFA,              // cmp edx
    0x5C, 0x0A, 0x00, 0x00,  // Vendor BRCM,
    0xEB                     // jmp short
};

// Workaround for bugged chipset range check that
// doesn't consider 0 "THIRD_PARTY_DONGLE" as valid.
// This patch allows bluetooth to turn back on after the first power cycle.
// See https://github.com/acidanthera/BrcmPatchRAM/pull/18 for more details.
static const uint8_t kBadChipsetCheckOriginal[] =
{
    0x81, 0xF9,              // cmp ecx
    0xCF, 0x07, 0x00, 0x00,  // int 1999
    0x72                     // jb short
};

static const uint8_t kBadChipsetCheckPatched[] =
{
    0x81, 0xF9,              // cmp ecx
    0xCF, 0x07, 0x00, 0x00,  // int 1999
    0xEB                     // jmp short
};

static const uint8_t kBadChipsetCheckOriginal13_3[] =
{
    0x81, 0xF9,              // cmp ecx
    0x9E, 0x0F, 0x00, 0x00,  // int 3998
    0x77, 0x1A               // ja short
};

static const uint8_t kBadChipsetCheckPatched13_3[] =
{
    0x90, 0x90,
    0x90, 0x90, 0x90, 0x90,
    0x90, 0x90
};

static const uint8_t kSkipInternalControllerNVRAMCheck13_3[] =
{
    0x41, 0x80, 0x00, 0x01, // xor     r15b, 1
    0x75, 0x00,             // jnz     short
    0x84, 0xDB,             // test    bl, bl
    0x75, 0x00              // jnz     short
};

static const uint8_t kSkipInternalControllerNVRAMCheckMask13_3[] =
{
    0xFF, 0xFF, 0x00, 0xFF,
    0xFF, 0x00,
    0xFF, 0xFF,
    0xFF, 0x00
};

static const uint8_t kSkipInternalControllerNVRAMCheckPatched13_3[] =
{
    0x90, 0x90, 0x90, 0x90,
    0x90, 0x90,
    0x90, 0x90,
    0x90, 0x90
};

static const uint8_t kBadChipsetCheckOriginal15_4[] =
{
    0x81, 0xF9,              // cmp ecx
    0x6F, 0x17, 0x00, 0x00,  // int 5999
    0x77, 0x30               // ja short
};

static const uint8_t kBadChipsetCheckPatched15_4[] =
{
    0x90, 0x90,
    0x90, 0x90, 0x90, 0x90,
    0x90, 0x90
};

// Optional universal workaround for bluetoothd Read Clock failures.
// Many third-party Bluetooth controllers (like Intel) fail Apple's HCI_Read_Clock check.
// When connecting to modern Apple headphones with W1/H1/H2 chips (e.g., AirPods Pro 2),
// this causes bluetoothd to abort A2DP audio bring-up in the Fast-Connect reconnect path.
// This results in the infamous "connected but no sound" issue for these devices.
// See: https://github.com/OpenIntelWireless/IntelBluetoothFirmware/issues/462
// We patch the Fast-Connect A2DP gate to unconditionally force the success path.
// -btlfxa2dpcheck re-enables it separately when -btlfxnointel is set.

// Read Stored Link Key (0x0C0D) command descriptor as built on 26.4 (25E246):
// require an unavailable capability, using bluetoothd's existing nonfatal local fallback.
// Opt-in only, activated by boot-arg -btlfxstoredkey.
static const uint8_t kStoredKeyOriginal[] = {0x02, 0x00, 0x0D, 0x0C, 0x20, 0x06, 0x07, 0x00};
static const uint8_t kStoredKeyPatched[]  = {0x02, 0x00, 0x0D, 0x0C, 0xFF, 0xFF, 0x07, 0x00};
static bool shouldPatchStoredKey = false;

static bool shouldPatchBoardId = false;
static bool shouldPatchAddress = false;
static bool shouldPatchNvramCheck = false;
static bool shouldPatchA2DPCheck = false;
static bool loggedA2DPCheckMiss = false;

static bool shouldPatchSpecAdvSets = false;
static bool shouldPatchScanDuplicates = false;
static bool shouldPatchAdvAddresses = false;
static bool shouldPatchSpatialAudio = false;
static bool shouldPatchLocalKeys = false;
static bool shouldPatchIrkList = false;

// Build-dependent sites (IRK wrapper jumps, VSC port/chip patches, string-anchored
// advCap vtable queries, string-anchored localKeys calls, and al-family scan dedupe)
// are derived from on-disk /usr/sbin/bluetoothd after rootfs mounts (BtdRuntime.hpp);
// constant-shape sites use zero-maintenance static masked tables (BtdSiteTable.hpp).
static btd::runtime::Layout btdRuntime;
static bool btdRuntimeReady = false;
static thread_call_t btdDeriveCall = nullptr;
static constexpr uint32_t kDeriveIdle = 0;
static constexpr uint32_t kDeriveScheduled = 1;
static constexpr uint32_t kDeriveScanning = 2;
static constexpr uint32_t kDeriveDone = 3;
static uint32_t btdDeriveState = kDeriveIdle;
static bool loggedRuntimeNotReady = false;

static void deriveBluetoothdWorker(thread_call_param_t, thread_call_param_t) {
    static constexpr size_t kHeaderReadSize = 16384;
    static constexpr size_t kMaxFileSize = 64 * 1024 * 1024;
    static constexpr size_t kMaxTextSize = 32 * 1024 * 1024;
    const char *stage = "context";
    int err = 0;
    uint8_t *textBuf = nullptr;
    uint64_t textSize = 0;
    uint64_t textVA = 0;

    vfs_context_t ctxt = vfs_context_create(nullptr);
    if (ctxt) {
        vnode_t vp = NULLVP;
        stage = "open";
        err = vnode_open("/usr/sbin/bluetoothd", FREAD, 0, 0, &vp, ctxt);
        if (err == 0 && vp != NULLVP) {
            stage = "size";
            const size_t fileSize = FileIO::readFileSize(vp, ctxt);
            if (fileSize >= 32 && fileSize <= kMaxFileSize) {
                stage = "header-alloc";
                uint8_t *hdr = Buffer::create<uint8_t>(kHeaderReadSize);
                if (hdr) {
                    const size_t fatRead = fileSize < kHeaderReadSize ? fileSize : kHeaderReadSize;
                    stage = "fat-read";
                    err = FileIO::readFileData(hdr, 0, fatRead, vp, ctxt);
                    uint64_t sliceOffset = 0, sliceSize = 0;
                    if (err == 0 && btd::runtime::parseFatX86_64(hdr, fatRead, fileSize, sliceOffset, sliceSize)) {
                        const size_t machRead = sliceSize < kHeaderReadSize ? size_t(sliceSize) : kHeaderReadSize;
                        stage = "macho-read";
                        if (sliceOffset != 0)
                            err = FileIO::readFileData(hdr, static_cast<off_t>(sliceOffset), machRead, vp, ctxt);
                        uint64_t textFileOff = 0;
                        if (err == 0 && btd::runtime::parseMachOTextRange(hdr, machRead, sliceSize,
                                                                          textFileOff, textSize, textVA) &&
                            textSize <= kMaxTextSize &&
                            sliceOffset + textFileOff + textSize <= fileSize) {
                            stage = "text-alloc";
                            textBuf = Buffer::create<uint8_t>(size_t(textSize));
                            if (textBuf) {
                                stage = "text-read";
                                err = FileIO::readFileData(textBuf,
                                    static_cast<off_t>(sliceOffset + textFileOff), size_t(textSize), vp, ctxt);
                                if (err != 0) {
                                    Buffer::deleter(textBuf);
                                    textBuf = nullptr;
                                }
                            } else {
                                err = ENOMEM;
                            }
                        } else if (err == 0) {
                            stage = "macho-parse";
                            err = EINVAL;
                        }
                    } else if (err == 0) {
                        stage = "fat-parse";
                        err = EINVAL;
                    }
                    Buffer::deleter(hdr);
                } else {
                    err = ENOMEM;
                }
            } else {
                err = EINVAL;
            }
            vnode_close(vp, FREAD, ctxt);
        }
        vfs_context_rele(ctxt);
    } else {
        err = ENOMEM;
    }

    // Vnode is closed before scanning so bluetoothd cs_validate_page can safely wait for scan completion.
    __atomic_store_n(&btdDeriveState, kDeriveScanning, __ATOMIC_RELEASE);

    bool ok = false;
    if (textBuf) {
        stage = "derive";
        ok = btd::runtime::deriveText(textBuf, size_t(textSize), textVA, btdRuntime,
            shouldPatchIrkList, shouldPatchSpecAdvSets, shouldPatchLocalKeys, shouldPatchScanDuplicates);
        Buffer::deleter(textBuf);
    }

    __atomic_store_n(&btdRuntimeReady, ok, __ATOMIC_RELEASE);
    __atomic_store_n(&btdDeriveState, kDeriveDone, __ATOMIC_RELEASE);

    if (ok)
        SYSLOG(MODULE_SHORT, "[runtime] layout: wrappers=%zu vsc=%zu advCap=%zu localKeys=%zu dedupeAl=%d",
               btdRuntime.wrapperCount, btdRuntime.vscCount, btdRuntime.advCapCount,
               btdRuntime.localKeyCount, btdRuntime.hasDedupeAl);
    else
        SYSLOG(MODULE_SHORT, "[runtime] bluetoothd site derivation failed (stage=%s err=%d)", stage, err);
}

static mach_vm_address_t orig_device_request {};
static IOLock *advAddressLock = nullptr;
static btd::adv::State advAddressState {};
static void *advAddressOwner = nullptr;
static uint32_t advAddressSetCount = 0;
static uint32_t advAddressReassertCount = 0;
static uint32_t advAddressFailureCount = 0;
static bool advAddressHookLogged = false;
static constexpr uint32_t kAdvAddressTimeoutMs = 1000;

static mach_vm_address_t orig_pipe_io {};
static mach_vm_address_t orig_init_pipe {};
static mach_vm_address_t orig_init_pipe_config {};
static void *irkInterruptPipe = nullptr;
static IOSimpleLock *irkLock = nullptr;
static constexpr uint8_t kIrkMarkerQueueCap = 16;
static constexpr uint64_t kIrkMarkerExpiryNs = 2000000000ULL;
static uint8_t irkMarkerQueue[kIrkMarkerQueueCap] {};
static uint8_t irkMarkerHead = 0;
static uint8_t irkMarkerCount = 0;
static uint64_t irkMarkerSinceNs = 0;
static bool irkResolutionOn = false;
static int32_t irkLastAddStatus = -1;
static int32_t irkLastResolutionStatus = -1;
static uint32_t localKeysPageCount = 0;
static uint32_t irkPatchPageCount = 0;
static uint32_t irkAdds = 0;
static uint32_t irkRemoves = 0;
static uint32_t irkClears = 0;
static uint32_t irkUnknown = 0;
static uint32_t irkSendFailures = 0;
static uint32_t irkResolutionSent = 0;
static uint32_t irkMarkers = 0;
static uint32_t irkMarkersRewritten = 0;
static uint32_t irkMarkersExpired = 0;
static uint32_t irkEventPipes = 0;
static uint32_t irkEventMaskFixed = 0;

static uint64_t nowNanoseconds() {
    uint64_t now = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &now);
    return now;
}

static constexpr size_t kBoardIdSize = sizeof("Mac-F60DEB81FF30ACF6");
static constexpr size_t kBoardIdSizeLegacy = sizeof("Mac-F22586C8");

static const char boardIdsWithUSBBluetooth[][kBoardIdSize] = {
    "Mac-F60DEB81FF30ACF6",
    "Mac-9F18E312C5C2BF0B",
    "Mac-937CB26E2E02BB01",
    "Mac-E43C1C25D4880AD6",
    "Mac-06F11FD93F0323C5",
    "Mac-06F11F11946D27C5",
    "Mac-A369DDC4E67F1C45",
    "Mac-FFE5EF870D7BA81A",
    "Mac-DB15BD556843C820",
    "Mac-B809C3757DA9BB8D",
    "Mac-65CE76090165799A",
    "Mac-4B682C642B45593E",
    "Mac-77F17D7DA9285301",
    "Mac-BE088AF8C5EB4FA2"
};

static mach_vm_address_t orig_cs_validate {};

// IntelBTUnified v1.0.1 identified the compressed-block SIGBUS and the page-in workaround.
// Drop patched neighbours so APFS can validate the original 64 KiB block on Tahoe.
static constexpr off_t kApfsCompressionBlockSize = 64 * 1024;
static constexpr size_t kMaxPatchedPages = 32;

struct PatchedExecutable {
    vnode_t vnode;
    uint32_t vid;
    size_t count;
    off_t offsets[kMaxPatchedPages];
};

static PatchedExecutable patchedBlueTool {};
static PatchedExecutable patchedBluetoothd {};
static IOSimpleLock *patchedExecutablesLock = nullptr;
static mach_vm_address_t orig_vnode_pagein {};
static errno_t (*invalidateFilePages)(vnode_t, off_t, off_t, off_t *, int) = nullptr;
static uint32_t (*getVnodeId)(vnode_t) = nullptr;
static bool loggedEviction = false;

static void rememberPatchedPage(PatchedExecutable &file, vnode_t vp, off_t offset) {
    if (!patchedExecutablesLock)
        return;

    const uint32_t vid = getVnodeId(vp);
    IOSimpleLockLock(patchedExecutablesLock);
    if (__atomic_load_n(&file.vnode, __ATOMIC_RELAXED) != vp || file.vid != vid) {
        file.vid = vid;
        file.count = 0;
        __atomic_store_n(&file.vnode, vp, __ATOMIC_RELEASE);
    }
    size_t i = 0;
    while (i < file.count && file.offsets[i] != offset)
        ++i;
    if (i == file.count && file.count < kMaxPatchedPages)
        file.offsets[file.count++] = offset;
    IOSimpleLockUnlock(patchedExecutablesLock);
}

static void invalidatePatchedNeighbours(PatchedExecutable &file, vnode_t vp, off_t start, off_t end) {
    const off_t firstBlock = start / kApfsCompressionBlockSize;
    const off_t lastBlock = (end - 1) / kApfsCompressionBlockSize;
    const uint32_t vid = getVnodeId(vp);
    off_t neighbours[kMaxPatchedPages];
    size_t count = 0;

    IOSimpleLockLock(patchedExecutablesLock);
    if (__atomic_load_n(&file.vnode, __ATOMIC_RELAXED) == vp && file.vid == vid) {
        for (size_t i = 0; i < file.count; ++i) {
            const off_t offset = file.offsets[i];
            const off_t block = offset / kApfsCompressionBlockSize;
            // APFS already owns the requested range for this page-in.
            if (block >= firstBlock && block <= lastBlock && (offset < start || offset >= end))
                neighbours[count++] = offset;
        }
    }
    IOSimpleLockUnlock(patchedExecutablesLock);

    for (size_t i = 0; i < count; ++i) {
        const off_t offset = neighbours[i];
        const errno_t error = invalidateFilePages(vp, offset, offset + PAGE_SIZE, nullptr, UBC_INVALIDATE);
        if (!__atomic_exchange_n(&loggedEviction, true, __ATOMIC_RELAXED))
            SYSLOG(MODULE_SHORT, "[pagein] invalidated patched page at 0x%llx (error %d)",
                   static_cast<unsigned long long>(offset), error);
        DBGLOG(MODULE_SHORT, "[pagein] invalidate 0x%llx (error %d)", static_cast<unsigned long long>(offset), error);
    }
}

static int patched_vnode_pagein(vnode_t vp, upl_t upl, upl_offset_t uplOffset, vm_object_offset_t fileOffset,
                                upl_size_t size, int flags, int *error) {
    if (size) {
        if (__atomic_load_n(&patchedBluetoothd.vnode, __ATOMIC_ACQUIRE) == vp)
            invalidatePatchedNeighbours(patchedBluetoothd, vp, fileOffset, fileOffset + size);
        else if (__atomic_load_n(&patchedBlueTool.vnode, __ATOMIC_ACQUIRE) == vp)
            invalidatePatchedNeighbours(patchedBlueTool, vp, fileOffset, fileOffset + size);
    }
    return FunctionCast(patched_vnode_pagein, orig_vnode_pagein)(vp, upl, uplOffset, fileOffset, size, flags, error);
}

static void routePageinInvalidation(KernelPatcher &patcher) {
    invalidateFilePages = reinterpret_cast<decltype(invalidateFilePages)>(patcher.solveSymbol(KernelPatcher::KernelID, "_ubc_msync"));
    if (!invalidateFilePages)
        patcher.clearError();
    getVnodeId = reinterpret_cast<decltype(getVnodeId)>(patcher.solveSymbol(KernelPatcher::KernelID, "_vnode_vid"));
    if (!getVnodeId)
        patcher.clearError();
    if (!invalidateFilePages || !getVnodeId) {
        SYSLOG(MODULE_SHORT, "[pagein] missing ubc_msync or vnode_vid");
        return;
    }

    patchedExecutablesLock = IOSimpleLockAlloc();
    if (!patchedExecutablesLock) {
        SYSLOG(MODULE_SHORT, "[pagein] could not allocate tracking lock");
        return;
    }
    KernelPatcher::RouteRequest route("_vnode_pagein", patched_vnode_pagein, orig_vnode_pagein);
    if (!patcher.routeMultipleLong(KernelPatcher::KernelID, &route, 1)) {
        patcher.clearError();
        IOSimpleLockFree(patchedExecutablesLock);
        patchedExecutablesLock = nullptr;
        SYSLOG(MODULE_SHORT, "[pagein] failed to route vnode_pagein");
        return;
    }
    SYSLOG(MODULE_SHORT, "[pagein] patched-page invalidation enabled (Tahoe and later)");
}

#pragma mark - Kernel patching code

static inline bool searchAndPatch(const void *haystack, size_t haystackSize, const char *path, const void *needle, size_t findSize, const void *patch, size_t replaceSize) {
    if (!KernelPatcher::findAndReplace(const_cast<void *>(haystack), haystackSize, needle, findSize, patch, replaceSize))
        return false;
    DBGLOG(MODULE_SHORT, "found string to patch at %s!", path);
    return true;
}

template <size_t findSize, size_t replaceSize, typename T>
static inline bool searchAndPatch(const void *haystack, size_t haystackSize, const char *path, const T (&needle)[findSize], const T (&patch)[replaceSize]) {
    return searchAndPatch(haystack, haystackSize, path, needle, findSize * sizeof(T), patch, replaceSize * sizeof(T));
}

static inline bool searchAndPatchWithMask(const void *haystack, size_t haystackSize, const char *path, const void *needle, size_t findSize, const void *findMask, size_t findMaskSize, const void *patch, size_t replaceSize, const void *patchMask, size_t replaceMaskSize) {
    if (!KernelPatcher::findAndReplaceWithMask(const_cast<void *>(haystack), haystackSize, needle, findSize, findMask, findMaskSize, patch, replaceSize, patchMask, replaceMaskSize))
        return false;
    DBGLOG(MODULE_SHORT, "found string to patch at %s!", path);
    return true;
}

template <size_t findSize, size_t findMaskSize, size_t replaceSize, size_t replaceMaskSize, typename T>
static inline bool searchAndPatchWithMask(const void *haystack, size_t haystackSize, const char *path, const T (&needle)[findSize], const T (&findMask)[findMaskSize], const T (&patch)[replaceSize], const T (&patchMask)[replaceMaskSize]) {
    return searchAndPatchWithMask(haystack, haystackSize, path, needle, findSize * sizeof(T), findMask, findMaskSize * sizeof(T), patch, replaceSize * sizeof(T), patchMask, replaceMaskSize * sizeof(T));
}

static bool applyDerivedSite(const btd::runtime::Site &site, void *data, const char *tag, const char *path) {
    if (!KernelPatcher::findAndReplace(data, PAGE_SIZE, site.find, site.size, site.replace, site.size))
        return false;
    SYSLOG(MODULE_SHORT, "[%s] patched %s in %s", tag, site.name, path);
    return true;
}

template <size_t N>
static bool applyMaskedGroup(const btd::sites::MaskedPatch (&patches)[N], void *data, const char *tag, const char *path) {
    bool hit = false;
    for (size_t i = 0; i < N; ++i) {
        const auto &p = patches[i];
        const bool ok = (p.findMask || p.replaceMask)
            ? KernelPatcher::findAndReplaceWithMask(data, PAGE_SIZE, p.find, p.size,
                p.findMask, p.findMask ? p.size : 0, p.replace, p.size,
                p.replaceMask, p.replaceMask ? p.size : 0)
            : KernelPatcher::findAndReplace(data, PAGE_SIZE, p.find, p.size, p.replace, p.size);
        if (ok) {
            SYSLOG(MODULE_SHORT, "[%s] patched %s in %s", tag, p.name, path);
            hit = true;
        }
    }
    return hit;
}

static bool isIntelBluetoothController(void *object)
{
    auto *entry = static_cast<IORegistryEntry *>(object);
    auto *vendor = OSDynamicCast(OSNumber, entry->getProperty("idVendor"));
    if (!vendor || vendor->unsigned32BitValue() != 0x8087)
        return false;
    if (auto *name = OSDynamicCast(OSString, entry->getProperty("USB Product Name")))
        return name->isEqualTo("Bluetooth USB Host Controller");
    auto *deviceClass = OSDynamicCast(OSNumber, entry->getProperty("bDeviceClass"));
    return deviceClass && deviceClass->unsigned32BitValue() == 0xe0;
}

static void setRootProperty32(const char *key, uint32_t value)
{
    if (auto *root = IORegistryEntry::getRegistryRoot())
        root->setProperty(key, value, 32);
}

static uint32_t bumpCounter32(uint32_t &counter)
{
    return __atomic_add_fetch(&counter, 1, __ATOMIC_RELAXED);
}

static bool routeAlreadyShortJumped(mach_vm_address_t address)
{
    if (!address)
        return false;
    return *reinterpret_cast<const uint8_t *>(address) == 0xe9;
}

static void publishAdvAddressCounters()
{
    auto *root = IORegistryEntry::getRegistryRoot();
    if (!root)
        return;
    root->setProperty("BlueToolAdvSetAddresses",
        __atomic_load_n(&advAddressSetCount, __ATOMIC_RELAXED), 32);
    root->setProperty("BlueToolAdvReassertAddresses",
        __atomic_load_n(&advAddressReassertCount, __ATOMIC_RELAXED), 32);
    root->setProperty("BlueToolAdvAddressFailures",
        __atomic_load_n(&advAddressFailureCount, __ATOMIC_RELAXED), 32);
}

static IOReturn patched_device_request(void *that, IOService *provider,
    StandardUSB::DeviceRequest &request, void *data, IOMemoryDescriptor *descriptor,
    unsigned int &length, IOUSBHostCompletion *completion, uint32_t timeout);

static IOReturn sendAdvHciCommand(void *that, IOService *provider,
    const StandardUSB::DeviceRequest &request, const uint8_t *bytes, size_t size,
    uint32_t timeout)
{
    auto *buffer = IOBufferMemoryDescriptor::withBytes(bytes, size, kIODirectionOut);
    if (!buffer)
        return kIOReturnNoMemory;

    StandardUSB::DeviceRequest extraRequest = request;
    extraRequest.wLength = uint16_t(size);
    unsigned int extraLength = static_cast<unsigned int>(size);
    const uint32_t boundedTimeout = !timeout || timeout > kAdvAddressTimeoutMs ?
        kAdvAddressTimeoutMs : timeout;

    IOReturn result = buffer->prepare(kIODirectionOut);
    if (result == kIOReturnSuccess) {
        result = FunctionCast(patched_device_request, orig_device_request)(
            that, provider, extraRequest, nullptr, buffer, extraLength, nullptr,
            boundedTimeout);
        buffer->complete(kIODirectionOut);
    }
    buffer->release();
    return result;
}

struct IrkMarkerCompletion {
    IOUSBHostCompletion original;
    IOBufferMemoryDescriptor *buffer;
    IOUSBHostCompletion wrapped;
    uint32_t originalLength;
};

static void irkMarkerDone(void *owner, void *, IOReturn status, uint32_t bytesTransferred)
{
    auto *ctx = static_cast<IrkMarkerCompletion *>(owner);
    IOUSBHostCompletion original = ctx->original;
    const uint32_t reported = status == kIOReturnSuccess ? ctx->originalLength : bytesTransferred;
    if (ctx->buffer) {
        ctx->buffer->complete(kIODirectionOut);
        ctx->buffer->release();
    }
    IOFree(ctx, sizeof(*ctx));
    if (original.action)
        original.action(original.owner, original.parameter, status, reported);
}

static IOReturn sendIrkTranslation(void *that, IOService *provider,
    StandardUSB::DeviceRequest &request, unsigned int &length,
    IOUSBHostCompletion *completion, uint32_t timeout,
    const uint8_t *hci, size_t hciLength)
{
    const btd::irk::Translation t = btd::irk::translateCommand(hci, hciLength);
    uint8_t status = 0x11;
    if (t.length) {
        const IOReturn sent = sendAdvHciCommand(that, provider, request, t.command, t.length, timeout);
        status = sent == kIOReturnSuccess ? 0x00 : 0x1f;
        if (sent != kIOReturnSuccess)
            setRootProperty32("BlueToolIrkSendFailures", bumpCounter32(irkSendFailures));
        else if (t.kind == btd::irk::kKindAdd)
            setRootProperty32("BlueToolIrkAdds", bumpCounter32(irkAdds));
        else if (t.kind == btd::irk::kKindRemove)
            setRootProperty32("BlueToolIrkRemoves", bumpCounter32(irkRemoves));
        else
            setRootProperty32("BlueToolIrkClears", bumpCounter32(irkClears));

        if (sent == kIOReturnSuccess && t.kind == btd::irk::kKindAdd &&
            !__atomic_load_n(&irkResolutionOn, __ATOMIC_RELAXED)) {
            static const uint8_t enable[4] = {
                uint8_t(btd::irk::kOpResolutionEnable & 0xff),
                uint8_t(btd::irk::kOpResolutionEnable >> 8),
                1,
                1
            };
            if (sendAdvHciCommand(that, provider, request, enable, sizeof(enable), timeout) == kIOReturnSuccess) {
                __atomic_store_n(&irkResolutionOn, true, __ATOMIC_RELAXED);
                setRootProperty32("BlueToolIrkResolutionSent", bumpCounter32(irkResolutionSent));
            } else {
                setRootProperty32("BlueToolIrkSendFailures", bumpCounter32(irkSendFailures));
            }
        }
    } else {
        setRootProperty32("BlueToolIrkUnknown", bumpCounter32(irkUnknown));
    }

    auto *markerBuf = IOBufferMemoryDescriptor::withBytes(
        btd::irk::kMarkerCommand, sizeof(btd::irk::kMarkerCommand), kIODirectionOut);
    const bool prepared = markerBuf && markerBuf->prepare(kIODirectionOut) == kIOReturnSuccess;
    IrkMarkerCompletion *ctx = (prepared && completion) ?
        static_cast<IrkMarkerCompletion *>(IOMalloc(sizeof(IrkMarkerCompletion))) : nullptr;
    if (!prepared || (completion && !ctx)) {
        if (prepared)
            markerBuf->complete(kIODirectionOut);
        if (markerBuf)
            markerBuf->release();
        setRootProperty32("BlueToolIrkSendFailures", bumpCounter32(irkSendFailures));
        return kIOReturnNoMemory;
    }

    bool queued = false;
    if (irkLock) {
        IOSimpleLockLock(irkLock);
        if (irkMarkerCount < kIrkMarkerQueueCap) {
            if (!irkMarkerCount)
                irkMarkerSinceNs = nowNanoseconds();
            irkMarkerQueue[(irkMarkerHead + irkMarkerCount) % kIrkMarkerQueueCap] = status;
            ++irkMarkerCount;
            queued = true;
        }
        IOSimpleLockUnlock(irkLock);
    }
    if (!queued) {
        markerBuf->complete(kIODirectionOut);
        markerBuf->release();
        if (ctx)
            IOFree(ctx, sizeof(*ctx));
        setRootProperty32("BlueToolIrkSendFailures", bumpCounter32(irkSendFailures));
        return kIOReturnNoResources;
    }

    StandardUSB::DeviceRequest markerRequest = request;
    markerRequest.wLength = sizeof(btd::irk::kMarkerCommand);
    unsigned int markerLength = sizeof(btd::irk::kMarkerCommand);
    IOUSBHostCompletion *markerCompletion = nullptr;
    if (completion) {
        ctx->original = *completion;
        ctx->buffer = markerBuf;
        ctx->originalLength = uint32_t(hciLength);
        ctx->wrapped = {ctx, irkMarkerDone, nullptr};
        markerCompletion = &ctx->wrapped;
    }

    setRootProperty32("BlueToolIrkMarkers", bumpCounter32(irkMarkers));
    const IOReturn result = FunctionCast(patched_device_request, orig_device_request)(
        that, provider, markerRequest, nullptr, markerBuf, markerLength, markerCompletion, timeout);
    if (!completion) {
        markerBuf->complete(kIODirectionOut);
        markerBuf->release();
    } else if (result != kIOReturnSuccess) {
        markerBuf->complete(kIODirectionOut);
        markerBuf->release();
        IOFree(ctx, sizeof(*ctx));
    }
    if (result != kIOReturnSuccess && irkLock) {
        IOSimpleLockLock(irkLock);
        if (irkMarkerCount) {
            --irkMarkerCount;
            if (!irkMarkerCount)
                irkMarkerSinceNs = 0;
        }
        IOSimpleLockUnlock(irkLock);
    }
    if (result == kIOReturnSuccess && !completion)
        length = uint32_t(hciLength);
    return result;
}

static IOReturn patched_device_request(void *that, IOService *provider,
    StandardUSB::DeviceRequest &request, void *data, IOMemoryDescriptor *descriptor,
    unsigned int &length, IOUSBHostCompletion *completion, uint32_t timeout)
{
    uint8_t command[3 + UINT8_MAX] = {};
    size_t commandLength = 0;
    if ((advAddressLock || shouldPatchIrkList) &&
        (request.bmRequestType == 0x20 || request.bmRequestType == 0x21) &&
        isIntelBluetoothController(that)) {
        if (data) {
            commandLength = min(size_t(request.wLength), sizeof(command));
            lilu_os_memcpy(command, data, commandLength);
        } else if (descriptor &&
            descriptor->prepare(kIODirectionOut) == kIOReturnSuccess) {
            commandLength = min(size_t(descriptor->getLength()), sizeof(command));
            descriptor->readBytes(0, command, commandLength);
            descriptor->complete(kIODirectionOut);
        }
    }

    if (shouldPatchIrkList && commandLength >= 3) {
        const uint16_t op = btd::irk::hciOpcode(command, commandLength);
        if (op == btd::irk::kOpHciReset) {
            __atomic_store_n(&irkResolutionOn, false, __ATOMIC_RELAXED);
            if (irkLock) {
                IOSimpleLockLock(irkLock);
                irkMarkerHead = 0;
                irkMarkerCount = 0;
                irkMarkerSinceNs = 0;
                IOSimpleLockUnlock(irkLock);
            }
        } else if (op == btd::irk::kOpVendorLeMeta) {
            return sendIrkTranslation(that, provider, request, length, completion, timeout,
                command, commandLength);
        }
    }

    btd::adv::Action action = {};
    if (commandLength >= 3 && advAddressLock) {
        IOLockLock(advAddressLock);
        if (advAddressOwner != that) {
            advAddressState = btd::adv::State{};
            advAddressOwner = that;
            if (irkLock) {
                __atomic_store_n(&irkResolutionOn, false, __ATOMIC_RELAXED);
                IOSimpleLockLock(irkLock);
                irkMarkerHead = 0;
                irkMarkerCount = 0;
                irkMarkerSinceNs = 0;
                IOSimpleLockUnlock(irkLock);
            }
        }
        if (shouldPatchAdvAddresses)
            action = btd::adv::observe(advAddressState, command, commandLength);
        IOLockUnlock(advAddressLock);
    }

    if (action.sendLegacyScanAddress) {
        static constexpr uint8_t fixedAddress[6] = {0x94, 0x50, 0x64, 0xd0, 0x78, 0x6b};
        uint8_t resetAddress[9] = {0x05, 0x20, 0x06};
        lilu_os_memcpy(resetAddress + 3, fixedAddress, sizeof(fixedAddress));
        if (sendAdvHciCommand(that, provider, request, resetAddress,
                sizeof(resetAddress), timeout) != kIOReturnSuccess)
            __atomic_add_fetch(&advAddressFailureCount, 1, __ATOMIC_RELAXED);
    }

    for (unsigned i = 0; i < action.beforeCount; ++i) {
        const IOReturn addressResult = sendAdvHciCommand(that, provider, request,
            action.before[i], sizeof(action.before[i]), timeout);
        if (addressResult == kIOReturnSuccess) {
            __atomic_add_fetch(&advAddressReassertCount, 1, __ATOMIC_RELAXED);
        } else {
            IOLockLock(advAddressLock);
            if (advAddressOwner == that)
                advAddressState.needReassert |= 1U << action.beforeHandle[i];
            IOLockUnlock(advAddressLock);
            __atomic_add_fetch(&advAddressFailureCount, 1, __ATOMIC_RELAXED);
        }
    }

    const IOReturn result = FunctionCast(patched_device_request, orig_device_request)(
        that, provider, request, data, descriptor, length, completion, timeout);

    if (shouldPatchIrkList && result == kIOReturnSuccess && commandLength >= 11 &&
        btd::irk::hciOpcode(command, commandLength) == btd::irk::kOpLeEventMask &&
        (command[4] & 0x02) == 0) {
        // Bit 9 (byte 1 bit 1 = 0x02): LE Enhanced Connection Complete, required for
        // resolved Peer_Address_Type 0x02/0x03 events when hardware resolving list is active.
        uint8_t maskCmd[11];
        lilu_os_memcpy(maskCmd, command, sizeof(maskCmd));
        maskCmd[4] |= 0x02;
        if (sendAdvHciCommand(that, provider, request, maskCmd, sizeof(maskCmd), timeout) == kIOReturnSuccess) {
            setRootProperty32("BlueToolIrkEventMaskFixed", bumpCounter32(irkEventMaskFixed));
        } else {
            setRootProperty32("BlueToolIrkSendFailures", bumpCounter32(irkSendFailures));
        }
    }

    if (action.sendAfter) {
        const IOReturn addressResult = result == kIOReturnSuccess ?
            sendAdvHciCommand(that, provider, request, action.after,
                action.afterLength, timeout) : result;
        if (addressResult == kIOReturnSuccess) {
            __atomic_add_fetch(&advAddressSetCount, 1, __ATOMIC_RELAXED);
        } else {
            IOLockLock(advAddressLock);
            if (advAddressOwner == that)
                advAddressState.addressedSets &= ~(1U << action.after[3]);
            IOLockUnlock(advAddressLock);
            __atomic_add_fetch(&advAddressFailureCount, 1, __ATOMIC_RELAXED);
        }
    }

    if (action.sendLegacyScanAddress || action.beforeCount || action.sendAfter) {
        publishAdvAddressCounters();
        if (!__atomic_exchange_n(&advAddressHookLogged, true, __ATOMIC_RELAXED))
            SYSLOG(MODULE_SHORT, "[advaddr] per-set LE random addresses active");
    }
    return result;
}

static void captureInterruptPipe(void *that, const void *descriptor, IOUSBHostDevice *device)
{
    if (!descriptor || !device || !isIntelBluetoothController(device))
        return;
    // Parse 7-byte USB EndpointDescriptor directly so we avoid StandardUSB::getEndpoint* exports.
    const auto *bytes = static_cast<const uint8_t *>(descriptor);
    if ((bytes[2] & 0x80) && (bytes[3] & 0x03) == 0x03) {
        __atomic_store_n(&irkInterruptPipe, that, __ATOMIC_RELAXED);
        setRootProperty32("BlueToolIrkEventPipes", bumpCounter32(irkEventPipes));
    }
}

static bool patched_init_pipe(void *that, const void *descriptor, const void *companion, void *controller,
    IOUSBHostDevice *device, void *interface, unsigned char a7, unsigned short a8)
{
    const bool result = FunctionCast(patched_init_pipe, orig_init_pipe)(
        that, descriptor, companion, controller, device, interface, a7, a8);
    if (result)
        captureInterruptPipe(that, descriptor, device);
    return result;
}

static bool patched_init_pipe_config(void *that, const void *descriptor, const void *config, void *controller,
    IOUSBHostDevice *device, void *interface, unsigned char a7, unsigned short a8)
{
    const bool result = FunctionCast(patched_init_pipe_config, orig_init_pipe_config)(
        that, descriptor, config, controller, device, interface, a7, a8);
    if (result)
        captureInterruptPipe(that, descriptor, device);
    return result;
}

struct DelayedIrkCompletion {
    IOUSBHostCompletion original;
    IOMemoryDescriptor *buffer;
    IOUSBHostCompletion wrapped;
};

static void rewriteIrkCompletion(void *owner, void *parameter, IOReturn status, uint32_t bytesTransferred)
{
    auto *delayed = static_cast<DelayedIrkCompletion *>(owner);
    IOMemoryDescriptor *buffer = delayed->buffer;
    if (status == kIOReturnSuccess && buffer && irkLock && bytesTransferred >= 6 &&
        buffer->getLength() >= 6 && buffer->prepare(kIODirectionInOut) == kIOReturnSuccess) {
        uint8_t event[32] = {};
        const size_t size = min(size_t(bytesTransferred), sizeof(event));
        buffer->readBytes(0, event, size);

        IOSimpleLockLock(irkLock);
        size_t rewritten = size;
        bool irkRewrote = false;
        int irkAdd = -1;
        int irkRes = -1;
        if (irkMarkerCount) {
            const uint8_t markerStatus = irkMarkerQueue[irkMarkerHead];
            rewritten = btd::irk::rewriteMarkerEvent(event, size, markerStatus, &irkRewrote);
            if (irkRewrote) {
                irkMarkerHead = uint8_t((irkMarkerHead + 1) % kIrkMarkerQueueCap);
                --irkMarkerCount;
                irkMarkerSinceNs = irkMarkerCount ? nowNanoseconds() : 0;
            }
        }
        if (!irkRewrote) {
            irkAdd = btd::irk::completionStatus(event, size, btd::irk::kOpResolvingAdd);
            irkRes = btd::irk::completionStatus(event, size, btd::irk::kOpResolutionEnable);
            if (irkRes > 0)
                __atomic_store_n(&irkResolutionOn, false, __ATOMIC_RELAXED);
        }
        IOSimpleLockUnlock(irkLock);

        if (irkRewrote) {
            setRootProperty32("BlueToolIrkMarkersRewritten", bumpCounter32(irkMarkersRewritten));
            if (buffer->writeBytes(0, event, rewritten) == rewritten)
                bytesTransferred = uint32_t(rewritten);
        }
        if (irkAdd >= 0) {
            __atomic_store_n(&irkLastAddStatus, irkAdd, __ATOMIC_RELAXED);
            setRootProperty32("BlueToolIrkLastAddStatus", uint32_t(irkAdd));
        }
        if (irkRes >= 0) {
            __atomic_store_n(&irkLastResolutionStatus, irkRes, __ATOMIC_RELAXED);
            setRootProperty32("BlueToolIrkResolutionStatus", uint32_t(irkRes));
        }
        buffer->complete(kIODirectionInOut);
    }

    const IOUSBHostCompletion original = delayed->original;
    IOFree(delayed, sizeof(*delayed));
    if (original.action)
        original.action(original.owner, parameter, status, bytesTransferred);
}

static IOReturn patched_pipe_io(void *that, IOMemoryDescriptor *dataBuffer, uint32_t bytesTransferred,
    IOUSBHostCompletion *completion, uint32_t completionTimeoutMs)
{
    bool wrap = false;
    if (shouldPatchIrkList && completion && dataBuffer && irkLock &&
        that == __atomic_load_n(&irkInterruptPipe, __ATOMIC_RELAXED)) {
        const uint64_t now = nowNanoseconds();
        bool irkExpired = false;
        IOSimpleLockLock(irkLock);
        if (irkMarkerCount && now - irkMarkerSinceNs > kIrkMarkerExpiryNs) {
            irkMarkerHead = 0;
            irkMarkerCount = 0;
            irkMarkerSinceNs = 0;
            irkExpired = true;
        }
        if (dataBuffer->getLength() >= 6)
            wrap = true;
        IOSimpleLockUnlock(irkLock);
        if (irkExpired)
            setRootProperty32("BlueToolIrkMarkersExpired", bumpCounter32(irkMarkersExpired));
    }
    if (wrap) {
        auto *delayed = static_cast<DelayedIrkCompletion *>(IOMalloc(sizeof(DelayedIrkCompletion)));
        if (delayed) {
            delayed->original = *completion;
            delayed->buffer = dataBuffer;
            delayed->wrapped = *completion;
            delayed->wrapped.action = rewriteIrkCompletion;
            delayed->wrapped.owner = delayed;
            const IOReturn result = FunctionCast(patched_pipe_io, orig_pipe_io)(
                that, dataBuffer, bytesTransferred, &delayed->wrapped, completionTimeoutMs);
            if (result != kIOReturnSuccess)
                IOFree(delayed, sizeof(*delayed));
            return result;
        }
    }
    return FunctionCast(patched_pipe_io, orig_pipe_io)(
        that, dataBuffer, bytesTransferred, completion, completionTimeoutMs);
}

#pragma mark - Patched functions

static void patched_cs_validate_page(vnode_t vp, memory_object_t pager, memory_object_offset_t page_offset, const void *data, int *validated_p, int *tainted_p, int *nx_p) {
    char path[PATH_MAX];
    int pathlen = PATH_MAX;
    FunctionCast(patched_cs_validate_page, orig_cs_validate)(vp, pager, page_offset, data, validated_p, tainted_p, nx_p);
    static constexpr size_t dirLength = sizeof("/usr/sbin/")-1;
    if (vn_getpath(vp, path, &pathlen) == 0) {
        // Trigger one-shot background derivation on the first userspace binary after rootfs mounts (e.g. /sbin/launchd).
        if (UNLIKELY(__atomic_load_n(&btdDeriveState, __ATOMIC_ACQUIRE) == kDeriveIdle) &&
            btdDeriveCall && strcmp(path, "/usr/sbin/bluetoothd") != 0) {
            uint32_t expected = kDeriveIdle;
            if (__atomic_compare_exchange_n(&btdDeriveState, &expected, kDeriveScheduled, false,
                                            __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
                thread_call_enter(btdDeriveCall);
        }
        if (UNLIKELY(strncmp(path, "/usr/sbin/", dirLength) == 0)) {
        if (strcmp(path + dirLength, "BlueTool") == 0) {
            bool patched = searchAndPatch(data, PAGE_SIZE, path, kSkipUpdateFilePathOriginal, kSkipUpdateFilePathPatched);
            if (shouldPatchBoardId)
                patched |= searchAndPatch(data, PAGE_SIZE, path, boardIdsWithUSBBluetooth[0], kBoardIdSize, BaseDeviceInfo::get().boardIdentifier, kBoardIdSize);
            if (patched)
                rememberPatchedPage(patchedBlueTool, vp, page_offset);
        }
        else if (strcmp(path + dirLength, "bluetoothd") == 0) {
            // If the worker has already closed the vnode and is only scanning RAM, wait briefly for completion.
            if (UNLIKELY(__atomic_load_n(&btdDeriveState, __ATOMIC_ACQUIRE) == kDeriveScanning)) {
                for (int waited = 0; waited < 200 &&
                     __atomic_load_n(&btdDeriveState, __ATOMIC_ACQUIRE) == kDeriveScanning; ++waited)
                    IOSleep(1);
            }
            const bool runtimeReady = __atomic_load_n(&btdRuntimeReady, __ATOMIC_ACQUIRE);
            if (!runtimeReady && btdDeriveCall &&
                __atomic_load_n(&btdDeriveState, __ATOMIC_ACQUIRE) != kDeriveDone &&
                !loggedRuntimeNotReady) {
                loggedRuntimeNotReady = true;
                SYSLOG(MODULE_SHORT, "[runtime] bluetoothd validated before deferred derivation completed (state=%u)",
                       __atomic_load_n(&btdDeriveState, __ATOMIC_RELAXED));
            }
            bool patched = false;
            if (shouldPatchStoredKey && KernelPatcher::findAndReplace(const_cast<void *>(data), PAGE_SIZE,
                kStoredKeyOriginal, sizeof(kStoredKeyOriginal), kStoredKeyPatched, sizeof(kStoredKeyPatched))) {
                patched = true;
                SYSLOG(MODULE_SHORT, "stored-key descriptor patched for native unsupported-command fallback");
            }
            patched |= searchAndPatch(data, PAGE_SIZE, path, kVendorCheckOriginal, kVendorCheckPatched);
            patched |= searchAndPatch(data, PAGE_SIZE, path, kBadChipsetCheckOriginal, kBadChipsetCheckPatched);
            if (getKernelVersion() >= KernelVersion::Ventura && getKernelVersion() < KernelVersion::Sequoia)
                patched |= searchAndPatch(data, PAGE_SIZE, path, kBadChipsetCheckOriginal13_3, kBadChipsetCheckPatched13_3);
            if (getKernelVersion() >= KernelVersion::Sequoia)
                patched |= searchAndPatch(data, PAGE_SIZE, path, kBadChipsetCheckOriginal15_4, kBadChipsetCheckPatched15_4);
            if (shouldPatchNvramCheck)
                patched |= searchAndPatchWithMask(data, PAGE_SIZE, path, kSkipInternalControllerNVRAMCheck13_3, sizeof(kSkipInternalControllerNVRAMCheck13_3), kSkipInternalControllerNVRAMCheckMask13_3, sizeof(kSkipInternalControllerNVRAMCheckMask13_3), kSkipInternalControllerNVRAMCheckPatched13_3, sizeof(kSkipInternalControllerNVRAMCheckPatched13_3), nullptr, 0);
            if (shouldPatchBoardId)
                patched |= searchAndPatch(data, PAGE_SIZE, path, boardIdsWithUSBBluetooth[0], kBoardIdSize, BaseDeviceInfo::get().boardIdentifier, kBoardIdSize);
            if (shouldPatchAddress)
                patched |= searchAndPatchWithMask(data, PAGE_SIZE, path, kSkipAddressCheckOriginal, kSkipAddressCheckMask, kSkipAddressCheckPatched, kSkipAddressCheckMask);
            if (shouldPatchScanDuplicates) {
                bool dedupPatched = applyMaskedGroup(btd::sites::kScanDedupe, const_cast<void *>(data), "scan", path);
                if (runtimeReady && btdRuntime.hasDedupeAl)
                    dedupPatched |= applyDerivedSite(btdRuntime.dedupeAl, const_cast<void *>(data), "scan", path);
                if (dedupPatched) {
                    SYSLOG(MODULE_SHORT, "[scan] disabled extended scan duplicate filtering in %s", path);
                    patched = true;
                }
            }
            if (shouldPatchA2DPCheck) {
                const bool a2dpPatched = applyMaskedGroup(btd::sites::kA2dpFastConnect, const_cast<void *>(data), "a2dpcheck", path);
                patched |= a2dpPatched;
                if (!a2dpPatched && !loggedA2DPCheckMiss) {
                    loggedA2DPCheckMiss = true;
                    SYSLOG(MODULE_SHORT, "[a2dpcheck] enabled for bluetoothd, but no known FastConnect Gate pattern was seen yet");
                }
            }
            if (shouldPatchSpecAdvSets) {
                if (runtimeReady) {
                    for (size_t i = 0; i < btdRuntime.advCapCount; ++i)
                        patched |= applyDerivedSite(btdRuntime.advCap[i], const_cast<void *>(data), "advsets", path);
                }
                patched |= applyMaskedGroup(btd::sites::kAdvSets, const_cast<void *>(data), "advsets", path);
            }
            if (shouldPatchLocalKeys && runtimeReady) {
                bool pageHadKeys = false;
                for (size_t i = 0; i < btdRuntime.localKeyCount; ++i)
                    pageHadKeys |= applyDerivedSite(btdRuntime.localKeys[i], const_cast<void *>(data), "localkeys", path);
                if (pageHadKeys) {
                    patched = true;
                    setRootProperty32("BlueToolLocalKeys", bumpCounter32(localKeysPageCount));
                }
            }
            if (shouldPatchIrkList && runtimeReady) {
                bool pageHadIrk = false;
                for (size_t i = 0; i < btdRuntime.wrapperCount; ++i)
                    pageHadIrk |= applyDerivedSite(btdRuntime.wrappers[i], const_cast<void *>(data), "irklist", path);
                for (size_t i = 0; i < btdRuntime.vscCount; ++i)
                    pageHadIrk |= applyDerivedSite(btdRuntime.vsc[i], const_cast<void *>(data), "irklist", path);
                if (pageHadIrk) {
                    patched = true;
                    setRootProperty32("BlueToolIrkPatches", bumpCounter32(irkPatchPageCount));
                }
            }
            if (shouldPatchSpatialAudio)
                patched |= applyMaskedGroup(btd::sites::kSpatialAudio, const_cast<void *>(data), "spatial", path);
            if (patched)
                rememberPatchedPage(patchedBluetoothd, vp, page_offset);
        }
        }
    }
}

#pragma mark - Patches on start/stop

static const char *usbHostPaths[] {
    "/System/Library/Extensions/IOUSBHostFamily.kext/Contents/MacOS/IOUSBHostFamily"
};
static KernelPatcher::KextInfo usbHostInfo {
    "com.apple.iokit.IOUSBHostFamily", usbHostPaths, 1, {true}, {},
    KernelPatcher::KextInfo::Unloaded
};

static void pluginStart() {
    SYSLOG(MODULE_SHORT, "start");
    // There is no point in routing cs_validate_range, because this kext should only be running on Monterey+
    if (getKernelVersion() < KernelVersion::Monterey)
        return;

    const bool intelAirDrop = !checkKernelArgument("-btlfxnointel");
    const bool irkSitesAvailable = getKernelVersion() >= KernelVersion::Sonoma;
    const bool noIrkList = checkKernelArgument("-btlfxnoirklist");
    const bool explicitIrk = checkKernelArgument("-btleadvirklist") || checkKernelArgument("-btlfxirklist");

    shouldPatchAdvAddresses = !checkKernelArgument("-btlfxnoadvaddr") &&
        (intelAirDrop || checkKernelArgument("-btlfxadvaddr"));
    shouldPatchLocalKeys = irkSitesAvailable && !checkKernelArgument("-btlfxnolocalkeys") &&
        (intelAirDrop || checkKernelArgument("-btleadvlocalkeys") || checkKernelArgument("-btlfxlocalkeys"));
    shouldPatchIrkList = irkSitesAvailable && !noIrkList && (explicitIrk || intelAirDrop);

    if (shouldPatchIrkList)
        irkLock = IOSimpleLockAlloc();
    if (shouldPatchAdvAddresses || shouldPatchIrkList)
        advAddressLock = IOLockAlloc();

    if ((shouldPatchAdvAddresses || shouldPatchIrkList) && advAddressLock) {
        lilu.onKextLoadForce(&usbHostInfo, 1,
            [](void *, KernelPatcher &patcher, size_t index,
                mach_vm_address_t address, size_t size) {
            if (index != usbHostInfo.loadIndex)
                return;
            static const char *const kUsbTargets[] = {
                "__ZN15IOUSBHostDevice13deviceRequestEP9IOServiceRN11StandardUSB13DeviceRequestEPvP18IOMemoryDescriptorRjP19IOUSBHostCompletionj",
                "__ZN13IOUSBHostPipe2ioEP18IOMemoryDescriptorjP19IOUSBHostCompletionj",
                "__ZN13IOUSBHostPipe28initWithDescriptorsAndOwnersEPKN11StandardUSB18EndpointDescriptorEPKNS0_23ConfigurationDescriptorEP22AppleUSBHostControllerP15IOUSBHostDeviceP18IOUSBHostInterfaceht",
                "__ZN13IOUSBHostPipe28initWithDescriptorsAndOwnersEPKN11StandardUSB18EndpointDescriptorEPKNS0_37SuperSpeedEndpointCompanionDescriptorEP22AppleUSBHostControllerP15IOUSBHostDeviceP18IOUSBHostInterfaceht",
            };
            const size_t targetCount = shouldPatchIrkList ? arrsize(kUsbTargets) : 1;
            for (size_t i = 0; i < targetCount; ++i) {
                const mach_vm_address_t at = patcher.solveSymbol(index, kUsbTargets[i], address, size);
                patcher.clearError();
                if (routeAlreadyShortJumped(at)) {
                    SYSLOG(MODULE_SHORT, "[usb] skipping USB HCI hooks: another plugin (IntelBTPatcher?) already routes %s", kUsbTargets[i]);
                    setRootProperty32("BlueToolAdvAddressHook", 2);
                    if (shouldPatchIrkList)
                        setRootProperty32("BlueToolIrkPipeHooks", 0);
                    return;
                }
            }
            KernelPatcher::RouteRequest route(kUsbTargets[0], patched_device_request, orig_device_request);
            const bool routed = patcher.routeMultiple(index, &route, 1, address, size);
            if (!routed) {
                SYSLOG(MODULE_SHORT, "[advaddr] failed to route USB HCI requests");
                patcher.clearError();
            } else {
                SYSLOG(MODULE_SHORT, "[advaddr] USB HCI hook routed");
            }
            setRootProperty32("BlueToolAdvAddressHook", routed ? 1 : 0);

            if (shouldPatchIrkList && irkLock) {
                KernelPatcher::RouteRequest ioRoute(kUsbTargets[1], patched_pipe_io, orig_pipe_io);
                const bool ioRouted = patcher.routeMultiple(index, &ioRoute, 1, address, size);
                if (!ioRouted) {
                    SYSLOG(MODULE_SHORT, "[irklist] failed to route IOUSBHostPipe::io");
                    patcher.clearError();
                }
                KernelPatcher::RouteRequest configRoute(kUsbTargets[2], patched_init_pipe_config, orig_init_pipe_config);
                const bool configRouted = patcher.routeMultiple(index, &configRoute, 1, address, size);
                if (!configRouted)
                    patcher.clearError();
                KernelPatcher::RouteRequest initRoute(kUsbTargets[3], patched_init_pipe, orig_init_pipe);
                const bool initRouted = patcher.routeMultiple(index, &initRoute, 1, address, size);
                if (!initRouted)
                    patcher.clearError();
                if (!configRouted && !initRouted)
                    SYSLOG(MODULE_SHORT, "[irklist] failed to route IOUSBHostPipe::initWithDescriptorsAndOwners");
                const uint32_t pipeMask = (configRouted ? 1U : 0U) | (initRouted ? 2U : 0U) | (ioRouted ? 4U : 0U);
                setRootProperty32("BlueToolIrkPipeHooks", pipeMask);
                SYSLOG(MODULE_SHORT, "[irklist] USB pipe hooks status=%u", pipeMask);
            }
        });
    } else if (shouldPatchAdvAddresses || shouldPatchIrkList) {
        SYSLOG(MODULE_SHORT, "[usb] no lock for USB HCI hooks");
    }

    lilu.onPatcherLoadForce([](void *user, KernelPatcher &patcher) {
        // The Intel AirDrop patches (advertising sets, local keys, hardware IRK) are on by default:
        // every one of them only fires on a bluetoothd page whose bytes match, so an unrecognized build is left alone.
        // -btlfxnointel turns them all off; the single -btlfx/-btleadv flags still work on their own with it.
        const bool intelAirDrop = !checkKernelArgument("-btlfxnointel");
        shouldPatchStoredKey = checkKernelArgument("-btlfxstoredkey");
        if (shouldPatchStoredKey)
            SYSLOG(MODULE_SHORT, "stored-key fallback descriptor enabled; patches only where the 25E246 descriptor matches");
        if (getKernelVersion() >= KernelVersion::Sonoma) {
            shouldPatchBoardId = checkKernelArgument("-btlfxboardid");
        } else {
            auto boardId = BaseDeviceInfo::get().boardIdentifier;
            auto boardIdSize = strlen(boardId) + 1;
            shouldPatchBoardId = boardIdSize == kBoardIdSize || boardIdSize == kBoardIdSizeLegacy;
            if (shouldPatchBoardId)
                for (size_t i = 0; i < arrsize(boardIdsWithUSBBluetooth); i++)
                    if (strcmp(boardIdsWithUSBBluetooth[i], boardId) == 0) {
                        shouldPatchBoardId = false;
                        break;
                    }
        }
        if ((getKernelVersion() == KernelVersion::Monterey && getKernelMinorVersion() >= 5) || getKernelVersion() > KernelVersion::Monterey)
            // 12.4 Beta 3+, XNU 21.5
            shouldPatchAddress = checkKernelArgument("-btlfxallowanyaddr");
        if (getKernelVersion() <= KernelVersion::Sonoma)
            shouldPatchNvramCheck = checkKernelArgument("-btlfxnvramcheck");
        shouldPatchA2DPCheck = intelAirDrop || checkKernelArgument("-btlfxa2dpcheck");
        shouldPatchSpecAdvSets = intelAirDrop || checkKernelArgument("-btlfxadvsets");
        shouldPatchScanDuplicates = shouldPatchSpecAdvSets &&
            (intelAirDrop || checkKernelArgument("-btlfxnodup"));
        shouldPatchSpatialAudio = (intelAirDrop && !checkKernelArgument("-btlfxnospatial")) ||
            checkKernelArgument("-btlfxspatial");
        if (shouldPatchSpecAdvSets)
            SYSLOG(MODULE_SHORT, "[advsets] extended LE advertising and scanning patches enabled");
        if (shouldPatchA2DPCheck)
            SYSLOG(MODULE_SHORT, "[a2dpcheck] bluetoothd Read Clock workaround enabled (fast-connect A2DP bypass)");
        if (shouldPatchLocalKeys)
            setRootProperty32("BlueToolLocalKeys", 0);
        if (shouldPatchIrkList)
            setRootProperty32("BlueToolIrkPatches", 0);
        if (shouldPatchIrkList || shouldPatchSpecAdvSets || shouldPatchLocalKeys || shouldPatchScanDuplicates) {
            // Do NOT read /usr/sbin/bluetoothd here: onPatcherLoadForce runs before rootfs is mounted
            // (rootvnode is NULL) and vnode_open hangs/panics in earliest boot. Defer to a thread_call
            // triggered once rootfs is live on the first cs_validate_page call.
            btdDeriveCall = thread_call_allocate(deriveBluetoothdWorker, nullptr);
            if (btdDeriveCall)
                SYSLOG(MODULE_SHORT, "[runtime] deferred bluetoothd site derivation until rootfs mount");
            else
                SYSLOG(MODULE_SHORT, "[runtime] failed to allocate derivation thread call");
        }
        if (shouldPatchLocalKeys)
            SYSLOG(MODULE_SHORT, "[localkeys] local System keychain fallback enabled for signature-matched builds");
        if (shouldPatchIrkList)
            SYSLOG(MODULE_SHORT, "[irklist] hardware IRK resolving list translation enabled for signature-matched builds");
        if (shouldPatchSpatialAudio)
            SYSLOG(MODULE_SHORT, "[spatial] macOS spatial audio & head tracking bypass enabled");
        if (getKernelVersion() >= KernelVersion::Tahoe)
            routePageinInvalidation(patcher);
        KernelPatcher::RouteRequest csRoute = KernelPatcher::RouteRequest("_cs_validate_page", patched_cs_validate_page, orig_cs_validate);
        if (!patcher.routeMultipleLong(KernelPatcher::KernelID, &csRoute, 1))
            SYSLOG(MODULE_SHORT, "failed to route cs validation pages");
    });
}

// Boot args.
static const char *bootargOff[] {
    "-btlfxoff"
};
static const char *bootargDebug[] {
    "-btlfxdbg"
};
static const char *bootargBeta[] {
    "-btlfxbeta"
};

// Plugin configuration.
PluginConfiguration ADDPR(config) {
    xStringify(PRODUCT_NAME),
    parseModuleVersion(xStringify(MODULE_VERSION)),
    LiluAPI::AllowNormal | LiluAPI::AllowInstallerRecovery | LiluAPI::AllowSafeMode,
    bootargOff,
    arrsize(bootargOff),
    bootargDebug,
    arrsize(bootargDebug),
    bootargBeta,
    arrsize(bootargBeta),
    KernelVersion::Monterey,
    static_cast<KernelVersion>(27),   // Lilu's enum ends at Tahoe (25); macOS 27 is Darwin 27
    pluginStart
};
