#ifndef BtdRuntime_hpp
#define BtdRuntime_hpp

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace btd {
namespace runtime {

static constexpr size_t kMaxSiteSize = 96;

struct Site {
    const char *name;
    uint8_t find[kMaxSiteSize];
    uint8_t replace[kMaxSiteSize];
    size_t size;
};

struct Layout {
    bool valid;
    uint64_t bcm[3];
    Site wrappers[3];
    size_t wrapperCount;
    Site vsc[3];
    size_t vscCount;
    Site advCap[2];
    size_t advCapCount;
    Site localKeys[2];
    size_t localKeyCount;
    Site dedupeAl;
    bool hasDedupeAl;
};

namespace detail {

static inline uint32_t le32(const uint8_t *p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

static inline int32_t le32s(const uint8_t *p) {
    return int32_t(le32(p));
}

static inline uint64_t le64(const uint8_t *p) {
    return uint64_t(le32(p)) | (uint64_t(le32(p + 4)) << 32);
}

static inline uint32_t be32(const uint8_t *p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

struct Image {
    const uint8_t *text;
    size_t textSize;
    uint64_t textVA;
};

static inline bool parseMachO(const uint8_t *data, size_t size, Image &img) {
    if (!data || size < 32 || le32(data) != 0xfeedfacf)
        return false;
    const uint32_t ncmds = le32(data + 16);
    const uint32_t sizeofcmds = le32(data + 20);
    if (ncmds == 0 || sizeofcmds > size - 32)
        return false;

    size_t off = 32;
    for (uint32_t i = 0; i < ncmds; ++i) {
        if (off + 8 > 32 + sizeofcmds)
            return false;
        const uint32_t cmd = le32(data + off);
        const uint32_t cmdsize = le32(data + off + 4);
        if (cmdsize < 8 || off + cmdsize > 32 + sizeofcmds)
            return false;
        if (cmd == 0x19 && cmdsize >= 72 && memcmp(data + off + 8, "__TEXT", 6) == 0) {
            const uint64_t vmaddr = le64(data + off + 24);
            const uint64_t fileoff = le64(data + off + 40);
            const uint64_t filesize = le64(data + off + 48);
            if (fileoff > size || filesize > size - fileoff)
                return false;
            img.text = data + fileoff;
            img.textSize = size_t(filesize);
            img.textVA = vmaddr;
            return true;
        }
        off += cmdsize;
    }
    return false;
}

static inline size_t findBytes(const uint8_t *hay, size_t length, const uint8_t *needle, size_t needleSize) {
    if (!hay || !needle || needleSize == 0 || length < needleSize)
        return (size_t)-1;
    for (size_t i = 0; i + needleSize <= length; ++i)
        if (memcmp(hay + i, needle, needleSize) == 0)
            return i;
    return (size_t)-1;
}

static inline bool contains(const uint8_t *hay, size_t length, const uint8_t *needle, size_t needleSize) {
    return findBytes(hay, length, needle, needleSize) != (size_t)-1;
}

static inline size_t findMasked(const uint8_t *hay, size_t length, const uint8_t *needle, const uint8_t *mask,
                                size_t needleSize) {
    if (!hay || !needle || !mask || needleSize == 0 || length < needleSize)
        return (size_t)-1;
    for (size_t i = 0; i + needleSize <= length; ++i) {
        size_t j = 0;
        for (; j < needleSize; ++j)
            if (mask[j] != 0 && hay[i + j] != needle[j])
                break;
        if (j == needleSize)
            return i;
    }
    return (size_t)-1;
}

static inline size_t countBytes(const uint8_t *hay, size_t length, const uint8_t *needle, size_t needleSize) {
    size_t count = 0;
    size_t pos = 0;
    while (pos + needleSize <= length) {
        size_t hit = findBytes(hay + pos, length - pos, needle, needleSize);
        if (hit == (size_t)-1)
            break;
        ++count;
        pos += hit + 1;
    }
    return count;
}

static const uint8_t kAddPrologue[] = {
    0x55, 0x48, 0x89, 0xE5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xEC, 0x28,
};
static const uint8_t kRemovePrologue[] = {
    0x55, 0x48, 0x89, 0xE5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x48, 0x83, 0xEC, 0x18,
};
static const uint8_t kClearPrologue[] = {
    0x55, 0x48, 0x89, 0xE5, 0x53, 0x48, 0x83, 0xEC, 0x18,
};
static const uint8_t kVendorId[] = { 0xBF, 0xE9, 0x00, 0x00, 0x00 };

// The three BCM IRK builders are adjacent and each stores its sub-op byte before
// sending vendor command 0xFCxx with id 0xE9: add=2, remove=3, clear=4.
struct Candidate {
    uint64_t va;
    size_t offset;
};

static constexpr size_t kMaxCandidates = 16;
static constexpr size_t kBuilderWindow = 0x400;

static inline bool collectBuilders(const Image &img, const uint8_t *prologue, size_t prologueSize, uint8_t subOp,
                                   Candidate *out, size_t &count) {
    count = 0;
    const uint8_t store[4] = { 0xC6, 0x04, 0x01, subOp };
    size_t pos = 0;
    while (pos + prologueSize <= img.textSize) {
        size_t hit = findBytes(img.text + pos, img.textSize - pos, prologue, prologueSize);
        if (hit == (size_t)-1)
            break;
        pos += hit;
        const size_t window = img.textSize - pos < kBuilderWindow ? img.textSize - pos : kBuilderWindow;
        if (contains(img.text + pos, window, kVendorId, sizeof(kVendorId)) &&
            contains(img.text + pos, window, store, sizeof(store))) {
            if (count >= kMaxCandidates)
                return false;
            out[count].va = img.textVA + pos;
            out[count].offset = pos;
            ++count;
        }
        ++pos;
    }
    return count != 0;
}

static inline bool findBuilders(const Image &img, uint64_t bcm[3]) {
    Candidate add[kMaxCandidates], remove[kMaxCandidates], clear[kMaxCandidates];
    size_t addCount = 0, removeCount = 0, clearCount = 0;
    if (!collectBuilders(img, kAddPrologue, sizeof(kAddPrologue), 2, add, addCount) ||
        !collectBuilders(img, kRemovePrologue, sizeof(kRemovePrologue), 3, remove, removeCount) ||
        !collectBuilders(img, kClearPrologue, sizeof(kClearPrologue), 4, clear, clearCount))
        return false;

    int matches = 0;
    for (size_t a = 0; a < addCount; ++a) {
        for (size_t r = 0; r < removeCount; ++r) {
            if (remove[r].va <= add[a].va || remove[r].va - add[a].va < 0x80 ||
                remove[r].va - add[a].va > 0x400)
                continue;
            for (size_t c = 0; c < clearCount; ++c) {
                if (clear[c].va <= remove[r].va || clear[c].va - remove[r].va < 0x80 ||
                    clear[c].va - remove[r].va > 0x400)
                    continue;
                bcm[0] = add[a].va;
                bcm[1] = remove[r].va;
                bcm[2] = clear[c].va;
                ++matches;
                break;
            }
        }
    }
    return matches == 1;
}

static inline bool isWrapperSite(const uint8_t *p, uint8_t je) {
    return p[0] == 0x48 && p[1] == 0x8B && p[2] == 0x05 &&
        p[7] == 0x48 && p[8] == 0x85 && p[9] == 0xC0 && p[10] == 0x74 && p[11] == je;
}

// The BT_VSC_LE{Add,Remove,Clear}Irk wrappers are three adjacent functions that load
// consecutive 8-byte function slots. Their site instructions are 0x82 and 0x81 bytes
// apart, with conditional branches 0x13, 0x17 and 0x0C bytes forward.
static inline bool findWrapperSites(const Image &img, const uint64_t bcm[3], Site sites[3]) {
    size_t found = (size_t)-1;
    int matches = 0;
    for (size_t i = 0; i + 0x82 + 0x81 + 12 <= img.textSize; ++i) {
        if (!isWrapperSite(img.text + i, 0x13))
            continue;
        const size_t removeOff = i + 0x82;
        const size_t clearOff = removeOff + 0x81;
        if (!isWrapperSite(img.text + removeOff, 0x17) || !isWrapperSite(img.text + clearOff, 0x0C))
            continue;
        const uint64_t addVA = img.textVA + i;
        const uint64_t removeVA = img.textVA + removeOff;
        const uint64_t clearVA = img.textVA + clearOff;
        const uint64_t addSlot = addVA + 7 + int64_t(le32s(img.text + i + 3));
        const uint64_t removeSlot = removeVA + 7 + int64_t(le32s(img.text + removeOff + 3));
        const uint64_t clearSlot = clearVA + 7 + int64_t(le32s(img.text + clearOff + 3));
        if (removeSlot != addSlot + 8 || clearSlot != addSlot + 16)
            continue;
        found = i;
        ++matches;
    }
    if (matches != 1)
        return false;

    const size_t offsets[3] = { found, found + 0x82, found + 0x82 + 0x81 };
    static const char *const names[3] = { "irkAdd", "irkRemove", "irkClear" };
    for (int i = 0; i < 3; ++i) {
        const uint64_t va = img.textVA + offsets[i];
        const int64_t displacement = int64_t(bcm[i]) - int64_t(va + 7);
        if (displacement < INT32_MIN || displacement > INT32_MAX)
            return false;
        memcpy(sites[i].find, img.text + offsets[i], 12);
        memcpy(sites[i].replace, sites[i].find, 12);
        sites[i].name = names[i];
        sites[i].replace[1] = 0x8D;
        const uint32_t value = uint32_t(int32_t(displacement));
        sites[i].replace[3] = uint8_t(value);
        sites[i].replace[4] = uint8_t(value >> 8);
        sites[i].replace[5] = uint8_t(value >> 16);
        sites[i].replace[6] = uint8_t(value >> 24);
        sites[i].size = 12;
    }
    return true;
}

// Port-family VSC flag injection: the original block probes the USB pipe and builds
// a vendor-command descriptor. The patch inserts capability flags and skips the probe.
// The r15 family is the one bluetoothd 15.8.3 (24H241) uses; it matches the reference
// Port5 site byte for byte.
static const uint8_t kPortR15Prefix[] = {
    0x45, 0x85, 0xF6, 0x75, 0x12, 0x66, 0x41, 0xC7, 0x87, 0x7C, 0x01, 0x00,
    0x00, 0x01, 0x01, 0x41, 0xC6, 0x87, 0x7E, 0x01, 0x00, 0x00, 0x01,
};
static const uint8_t kPortR15Base[] = {
    0x4C, 0x8D, 0x3D, 0x32, 0xDB, 0x74, 0x00, 0x49, 0x8B, 0x1F, 0x48, 0x89, 0xDF, 0x31, 0xF6, 0xE8,
    0xE5, 0x8B, 0x4C, 0x00, 0x84, 0xC0, 0x74, 0x35, 0x44, 0x89, 0xF6, 0xE8, 0x95, 0xEA, 0xFF, 0xFF,
    0x4C, 0x8D, 0x45, 0xC0, 0x41, 0xC7, 0x00, 0x02, 0x01, 0x22, 0x08, 0x49, 0x89, 0x40, 0x04, 0x48,
    0x8D, 0x3D, 0xCB, 0x40, 0xCE, 0xFF, 0x48, 0x8D, 0x0D, 0xD4, 0x56, 0x5F, 0x00, 0x48, 0x89, 0xDE,
    0x31, 0xD2, 0x41, 0xB9, 0x0C, 0x00, 0x00, 0x00, 0xE8, 0xAA, 0x84, 0x4C, 0x00,
};
static const uint8_t kPortR15Mask[] = {
    0xFF, 0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF,
};
static const uint8_t kPortR12Prefix[] = {
    0x45, 0x85, 0xF6, 0x75, 0x10, 0x66, 0xC7, 0x83, 0x72, 0x01, 0x00, 0x00,
    0x01, 0x01, 0xC6, 0x83, 0x74, 0x01, 0x00, 0x00, 0x01,
};
static const uint8_t kPortR12ABase[] = {
    0x4C, 0x8D, 0x25, 0x90, 0x69, 0x69, 0x00, 0x4D, 0x8B, 0x3C, 0x24, 0x4C, 0x89, 0xFF, 0x31, 0xF6,
    0xE8, 0x9A, 0x79, 0x46, 0x00, 0x84, 0xC0, 0x74, 0x35, 0x44, 0x89, 0xF6, 0xE8, 0xA6, 0xEE, 0xFF,
    0xFF, 0x4C, 0x8D, 0x45, 0xB0, 0x41, 0xC7, 0x00, 0x02, 0x01, 0x22, 0x08, 0x49, 0x89, 0x40, 0x04,
    0x48, 0x8D, 0x3D, 0x00, 0xA8, 0xD3, 0xFF, 0x48, 0x8D, 0x0D, 0x89, 0x50, 0x56, 0x00, 0x4C, 0x89,
    0xFE, 0x31, 0xD2, 0x41, 0xB9, 0x0C, 0x00, 0x00, 0x00, 0xE8, 0xEB, 0x73, 0x46, 0x00,
};
static const uint8_t kPortR12AMask[] = {
    0xFF, 0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF,
};
static const uint8_t kPortR12BBase[] = {
    0x4C, 0x8D, 0x25, 0x70, 0x69, 0x69, 0x00, 0x4D, 0x8B, 0x3C, 0x24, 0x4C, 0x89, 0xFF, 0x31, 0xF6,
    0xE8, 0x9A, 0x79, 0x46, 0x00, 0x84, 0xC0, 0x74, 0x35, 0x44, 0x89, 0xF6, 0xE8, 0xA6, 0xEE, 0xFF,
    0xFF, 0x4C, 0x8D, 0x45, 0xB0, 0x41, 0xC7, 0x00, 0x02, 0x01, 0x22, 0x08, 0x49, 0x89, 0x40, 0x04,
    0x48, 0x8D, 0x3D, 0xE0, 0xA7, 0xD3, 0xFF, 0x48, 0x8D, 0x0D, 0x69, 0x50, 0x56, 0x00, 0x4C, 0x89,
    0xFE, 0x31, 0xD2, 0x41, 0xB9, 0x0C, 0x00, 0x00, 0x00, 0xE8, 0xEB, 0x73,
};
static const uint8_t kPortR12BMask[] = {
    0xFF, 0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF,
};

static const uint8_t kPortLeaR15[] = { 0x4C, 0x8D, 0x3D };
static const uint8_t kPortLeaR12[] = { 0x4C, 0x8D, 0x25 };
static const uint8_t kPortLoadR15[] = { 0x49, 0x8B, 0x1F };
static const uint8_t kPortLoadR12[] = { 0x4D, 0x8B, 0x3C, 0x24 };

struct PortPattern {
    const uint8_t *base;
    const uint8_t *mask;
    size_t size;
    const uint8_t *prefix;
    size_t prefixSize;
    const uint8_t *lea;
    const uint8_t *load;
    size_t loadSize;
    const char *name;
};

static inline bool buildPortPatch(const Image &img, size_t offset, const PortPattern &pattern, Site &site) {
    const size_t size = pattern.size;
    if (offset == (size_t)-1 || offset + size > img.textSize || size > kMaxSiteSize)
        return false;
    if (pattern.prefixSize + 7 > size)
        return false;
    const int32_t oldDisplacement = le32s(img.text + offset + 3);
    const int32_t newDisplacement = oldDisplacement - int32_t(pattern.prefixSize);

    memcpy(site.find, img.text + offset, size);
    memset(site.replace, 0x90, size);
    memcpy(site.replace, pattern.prefix, pattern.prefixSize);
    memcpy(site.replace + pattern.prefixSize, pattern.lea, 3);
    memcpy(site.replace + pattern.prefixSize + 3, &newDisplacement, sizeof(newDisplacement));
    memcpy(site.replace + pattern.prefixSize + 7, pattern.load, pattern.loadSize);
    site.name = pattern.name;
    site.size = size;
    return countBytes(img.text, img.textSize, site.find, site.size) == 1;
}

static inline bool findVscSites(const Image &img, Site sites[3], size_t &count) {
    count = 0;
    static const uint8_t cmpAnchor[] = { 0x41, 0x81, 0xFE, 0x70, 0x17, 0x00, 0x00, 0x0F, 0x85 };
    size_t anchor = findBytes(img.text, img.textSize, cmpAnchor, sizeof(cmpAnchor));
    if (anchor != (size_t)-1 && countBytes(img.text, img.textSize, cmpAnchor, sizeof(cmpAnchor)) == 1) {
        size_t dword = (size_t)-1;
        for (size_t i = anchor + 13; i + 11 <= img.textSize && i < anchor + 0x40; ++i) {
            if (memcmp(img.text + i, "\x41\xC7\x87", 3) == 0 &&
                memcmp(img.text + i + 7, "\x01\x01\x01\x01", 4) == 0) {
                dword = i;
                break;
            }
        }
        if (dword != (size_t)-1 && dword + 11 <= img.textSize) {
            const size_t size = dword + 11 - anchor;
            const int shortJump = int(dword - (anchor + 9));
            if (shortJump >= 0 && shortJump <= 0x7F && size <= kMaxSiteSize) {
                memcpy(sites[count].find, img.text + anchor, size);
                memcpy(sites[count].replace, sites[count].find, size);
                sites[count].replace[7] = 0x75;
                sites[count].replace[8] = uint8_t(shortJump);
                memset(sites[count].replace + 9, 0x90, 4);
                sites[count].replace[dword - anchor + 7] = 0x00;
                sites[count].name = "vscChip";
                sites[count].size = size;
                if (countBytes(img.text, img.textSize, sites[count].find, size) == 1)
                    ++count;
            }
        }
    }

    const PortPattern patterns[] = {
        { kPortR15Base, kPortR15Mask, sizeof(kPortR15Base), kPortR15Prefix, sizeof(kPortR15Prefix),
          kPortLeaR15, kPortLoadR15, sizeof(kPortLoadR15), "vscPortR15" },
        { kPortR12ABase, kPortR12AMask, sizeof(kPortR12ABase), kPortR12Prefix, sizeof(kPortR12Prefix),
          kPortLeaR12, kPortLoadR12, sizeof(kPortLoadR12), "vscPortR12" },
        { kPortR12BBase, kPortR12BMask, sizeof(kPortR12BBase), kPortR12Prefix, sizeof(kPortR12Prefix),
          kPortLeaR12, kPortLoadR12, sizeof(kPortLoadR12), "vscPortR12" },
    };
    for (const auto &pattern : patterns) {
        if (count >= 3)
            break;
        size_t offset = findMasked(img.text, img.textSize, pattern.base, pattern.mask, pattern.size);
        if (offset == (size_t)-1)
            continue;
        Site candidate {};
        if (!buildPortPatch(img, offset, pattern, candidate))
            continue;
        bool duplicate = false;
        for (size_t i = 0; i < count; ++i) {
            const size_t common = sites[i].size < candidate.size ? sites[i].size : candidate.size;
            if (common >= 16 && memcmp(sites[i].find, candidate.find, common) == 0)
                duplicate = true;
        }
        if (!duplicate)
            sites[count++] = candidate;
    }
    return count != 0;
}

static inline size_t findLeaXref(const Image &img, uint64_t target) {
    for (size_t i = 0; i + 7 <= img.textSize; ++i) {
        size_t prefix = 0;
        if (img.text[i] >= 0x40 && img.text[i] <= 0x4F)
            prefix = 1;
        if (i + prefix + 6 > img.textSize)
            continue;
        const uint8_t *p = img.text + i + prefix;
        if (p[0] != 0x8D)
            continue;
        const uint8_t modrm = p[1];
        if ((modrm & 0xC7) != 0x05)
            continue;
        const uint64_t va = img.textVA + i;
        const int32_t disp = le32s(p + 2);
        if (uint64_t(int64_t(va) + int64_t(prefix + 6) + disp) == target)
            return i;
    }
    return (size_t)-1;
}

// Extended advertising / scanning capability queries anchored by their log
// strings so vtable slots never need per-version tables and never collide with
// the other ~15 initCoreStack capability queries.
static const uint8_t kAdvCapShape[] = {
    0x84, 0xC0, 0x0F, 0x84, 0, 0, 0, 0, 0xE8, 0, 0, 0, 0,
    0x48, 0x8B, 0x08, 0x48, 0x89, 0xC7, 0xFF, 0x91, 0, 0, 0, 0, 0x41, 0x89, 0xC6,
};
static const uint8_t kAdvCapMask[] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0, 0xFF, 0, 0, 0, 0,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF,
};

static inline bool findAdvCapSites(const Image &img, Site sites[2], size_t &count) {
    count = 0;
    struct Anchor { const char *text; const char *name; };
    static const Anchor anchors[] = {
        { "BT chip support for extended advertisingsets : %s", "advCapSets" },
        { "BT chip support for extended scans : %s", "advCapScan" },
    };
    static const uint8_t movEaxOne[] = { 0xB8, 0x01, 0x00, 0x00, 0x00, 0x90 };
    for (const auto &anchor : anchors) {
        const size_t strOff = findBytes(img.text, img.textSize,
            reinterpret_cast<const uint8_t *>(anchor.text), strlen(anchor.text));
        if (strOff == (size_t)-1)
            continue;
        const size_t xref = findLeaXref(img, img.textVA + strOff);
        if (xref == (size_t)-1)
            continue;
        const size_t winStart = xref > 0x100 ? xref - 0x100 : 0;
        const size_t rel = findMasked(img.text + winStart, xref - winStart,
            kAdvCapShape, kAdvCapMask, sizeof(kAdvCapShape));
        if (rel == (size_t)-1)
            continue;
        const size_t hit = winStart + rel;
        Site &site = sites[count];
        memcpy(site.find, img.text + hit, sizeof(kAdvCapShape));
        memcpy(site.replace, site.find, sizeof(kAdvCapShape));
        memset(site.replace + 2, 0x90, 6);
        memcpy(site.replace + 19, movEaxOne, sizeof(movEaxOne));
        site.size = sizeof(kAdvCapShape);
        site.name = anchor.name;
        if (countBytes(img.text, img.textSize, site.find, site.size) == 1)
            ++count;
    }
    return count != 0;
}

static inline size_t movzxEcxBefore(const Image &img, size_t callOffset, size_t &length) {
    for (size_t back = 2; back <= 0x20 && back <= callOffset; ++back) {
        size_t q = callOffset - back;
        size_t rex = 0;
        if (q > 0 && img.text[q - 1] >= 0x40 && img.text[q - 1] <= 0x4F)
            rex = 1;
        const size_t at = rex ? q - 1 : q;
        if (at + 3 > img.textSize || img.text[at + rex] != 0x0F || img.text[at + rex + 1] != 0xB6)
            continue;
        const uint8_t modrm = img.text[at + rex + 2];
        if (((modrm >> 3) & 7) != 1)
            continue;
        const uint8_t mod = modrm >> 6;
        const uint8_t rm = modrm & 7;
        size_t len = 3 + rex;
        if (mod == 0 && rm == 5)
            len += 4;
        else if (mod == 1)
            len += 1;
        else if (mod == 2)
            len += 4;
        if (at + len > img.textSize)
            continue;
        if (memchr(img.text + at + len, 0xE8, callOffset - (at + len)) != nullptr)
            continue;
        length = len;
        return at;
    }
    return (size_t)-1;
}

static inline bool findSyncedCall(const Image &img, size_t xrefOffset, size_t &movzxOffset, size_t &movzxLength) {
    for (size_t back = 1; back <= 0x80 && back <= xrefOffset; ++back) {
        const size_t at = xrefOffset - back;
        if (img.text[at] != 0xE8)
            continue;
        size_t len = 0;
        size_t movzx = movzxEcxBefore(img, at, len);
        if (movzx == (size_t)-1)
            continue;
        movzxOffset = movzx;
        movzxLength = len;
        return true;
    }
    return false;
}

static inline bool buildLocalKeySite(const Image &img, size_t movzxOffset, size_t movzxLength, const char *name,
                                     Site &site) {
    if (movzxOffset < 8 || movzxOffset + movzxLength + 12 > img.textSize)
        return false;
    size_t size = 8 + movzxLength + 12;
    size_t start = movzxOffset - 8;
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (start + size > img.textSize || size > kMaxSiteSize)
            return false;
        memcpy(site.find, img.text + start, size);
        memcpy(site.replace, site.find, size);
        const size_t at = movzxOffset - start;
        site.replace[at] = 0x31;
        site.replace[at + 1] = 0xC9;
        memset(site.replace + at + 2, 0x90, movzxLength - 2);
        if (countBytes(img.text, img.textSize, site.find, size) == 1)
            break;
        if (attempt == 2)
            return false;
        size += 8;
        if (start >= 4)
            start -= 4;
        else
            size -= 4;
    }
    site.name = name;
    site.size = size;
    return true;
}

static inline bool findLocalKeySites(const Image &img, Site sites[2], size_t &count) {
    count = 0;
    struct Anchor { const char *text; const char *name; };
    static const Anchor anchors[] = {
        { "BTKCSetLEData calling _BTKCGetDataCopy, returned %d", "localKeysSet" },
        { "_BTKCCopyLEData calling _BTKCGetDataCopy, returned %d", "localKeysCopy" },
    };
    for (const auto &anchor : anchors) {
        const size_t strOff = findBytes(img.text, img.textSize,
            reinterpret_cast<const uint8_t *>(anchor.text), strlen(anchor.text));
        if (strOff == (size_t)-1)
            continue;
        const size_t xref = findLeaXref(img, img.textVA + strOff);
        if (xref == (size_t)-1)
            continue;
        size_t movzxOffset = 0, movzxLength = 0;
        if (!findSyncedCall(img, xref, movzxOffset, movzxLength))
            continue;
        Site site {};
        if (!buildLocalKeySite(img, movzxOffset, movzxLength, anchor.name, site))
            continue;
        bool duplicate = false;
        for (size_t i = 0; i < count; ++i)
            if (sites[i].size == site.size && memcmp(sites[i].find, site.find, site.size) == 0)
                duplicate = true;
        if (!duplicate && count < 2)
            sites[count++] = site;
    }
    return count != 0;
}

// Extended scan duplicate filtering (al family, Sonoma/Sequoia): replacement
// duplicates the build's mov eax,[rbp+disp32] instruction, so derive it from
// the binary instead of keeping per-build stack-offset tables.
struct StoreInfo {
    size_t length;
    uint8_t rex;
    uint8_t modrm;
};

static inline bool parseStore(const uint8_t *t, size_t size, size_t at, bool second, StoreInfo &info) {
    size_t p = at;
    uint8_t rex = 0;
    if (p < size && t[p] >= 0x40 && t[p] <= 0x4F)
        rex = t[p++];
    if (p + 2 > size || t[p] != 0x88)
        return false;
    const uint8_t modrm = t[p + 1];
    if (((modrm >> 3) & 7) != 0)
        return false;
    const uint8_t mod = modrm >> 6;
    const uint8_t rm = modrm & 7;
    if (!second) {
        if (mod != 0 || rm == 4 || rm == 5)
            return false;
        info.length = size_t(rex ? 1 : 0) + 2;
    } else {
        if (mod != 1)
            return false;
        info.length = size_t(rex ? 1 : 0) + 3;
    }
    info.rex = rex;
    info.modrm = modrm;
    return true;
}

static inline bool findDedupeAlSite(const Image &img, Site &site) {
    size_t found = 0;
    size_t count = 0;
    for (size_t i = 0; i + 8 < img.textSize && count <= 1; ++i) {
        if (img.text[i] != 0x34 || img.text[i + 1] != 0x01)
            continue;
        StoreInfo s1 {};
        if (!parseStore(img.text, img.textSize, i + 2, false, s1))
            continue;
        const size_t mpos = i - 6;
        if (mpos < 22)
            continue;
        const size_t o2 = mpos - 13;
        const size_t j1 = mpos - 15;
        const size_t start = mpos - 22;
        const bool testFamily = img.text[start] == 0xF6 && img.text[start + 1] == 0x85;
        const bool cmpFamily = img.text[start] == 0x80 && img.text[start + 1] == 0xBD;
        if (!testFamily && !cmpFamily)
            continue;
        if (img.text[o2] != img.text[start] || img.text[o2 + 1] != img.text[start + 1])
            continue;
        if (img.text[j1] != 0x75 || img.text[mpos - 6] != 0x74)
            continue;
        if (img.text[mpos] != 0x8B || img.text[mpos + 1] != 0x85)
            continue;
        if (img.text[mpos - 4] != 0x31 || img.text[mpos - 3] != 0xC0 || img.text[mpos - 2] != 0xEB)
            continue;
        StoreInfo s2 {};
        if (!parseStore(img.text, img.textSize, i + 2 + s1.length, true, s2))
            continue;
        if (((s2.modrm & 7) != (s1.modrm & 7)) || img.text[i + 2 + s1.length + s2.length - 1] != 0x03)
            continue;
        found = start;
        ++count;
    }
    if (count != 1)
        return false;
    StoreInfo s1 {}, s2 {};
    const size_t tail = found + 28;
    const size_t mpos = tail - 6;
    if (!parseStore(img.text, img.textSize, tail + 2, false, s1) ||
        !parseStore(img.text, img.textSize, tail + 2 + s1.length, true, s2))
        return false;
    const size_t size = tail + 2 + s1.length + s2.length - found;
    if (size > kMaxSiteSize)
        return false;
    memcpy(site.find, img.text + found, size);
    const bool sonoma = img.text[found] == 0x80;
    const size_t prefix = 8 + s1.length + s1.length + 2;
    const size_t jumpRel = size - prefix - 2;
    uint8_t *out = site.replace;
    size_t o = 0;
    memcpy(out + o, site.find + (mpos - found), 8);
    o += 8;
    memcpy(out + o, site.find + (tail + 2 - found), s1.length);
    o += s1.length;
    if (s1.rex)
        out[o++] = s1.rex;
    out[o++] = 0xC6;
    out[o++] = uint8_t(s1.modrm + 0x40);
    out[o++] = 0x03;
    out[o++] = 0x00;
    out[o++] = 0xEB;
    out[o++] = uint8_t(jumpRel);
    if (sonoma) {
        out[o++] = 0x74;
        out[o++] = img.text[mpos - 5];
    }
    out[o++] = 0x31;
    out[o++] = 0xC0;
    out[o++] = 0xEB;
    out[o++] = img.text[mpos - 1];
    memcpy(out + o, site.find + (mpos - found), 8);
    o += 8;
    memcpy(out + o, site.find + (tail + 2 - found), s1.length);
    o += s1.length;
    memcpy(out + o, site.find + (tail + 2 - found) + s1.length, s2.length);
    o += s2.length;
    if (o != size)
        return false;
    site.size = size;
    site.name = "scanDedup (al)";
    return true;
}

} // namespace detail

static inline bool parseFatX86_64(const uint8_t *header, size_t headerSize, uint64_t fileSize,
                                  uint64_t &sliceOffset, uint64_t &sliceSize) {
    using detail::be32;
    if (!header || headerSize < 8 || fileSize < 32)
        return false;
    const uint32_t magic = be32(header);
    if (magic != 0xcafebabe && magic != 0xcafebabf) {
        sliceOffset = 0;
        sliceSize = fileSize;
        return true;
    }
    const bool fat64 = magic == 0xcafebabf;
    const uint32_t count = be32(header + 4);
    if (count == 0 || count > 32)
        return false;
    const size_t entrySize = fat64 ? 32 : 20;
    if (8 + size_t(count) * entrySize > headerSize)
        return false;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *entry = header + 8 + size_t(i) * entrySize;
        if (be32(entry) != 0x01000007)
            continue;
        const uint64_t offset = fat64 ? (uint64_t(be32(entry + 8)) << 32 | be32(entry + 12)) : be32(entry + 8);
        const uint64_t length = fat64 ? (uint64_t(be32(entry + 16)) << 32 | be32(entry + 20)) : be32(entry + 12);
        if (offset > fileSize || length > fileSize - offset || length < 32)
            return false;
        sliceOffset = offset;
        sliceSize = length;
        return true;
    }
    return false;
}

static inline bool parseMachOTextRange(const uint8_t *header, size_t headerSize, uint64_t sliceSize,
                                       uint64_t &textFileOff, uint64_t &textSize, uint64_t &textVA) {
    using detail::le32;
    using detail::le64;
    if (!header || headerSize < 32 || le32(header) != 0xfeedfacf)
        return false;
    const uint32_t ncmds = le32(header + 16);
    const uint32_t sizeofcmds = le32(header + 20);
    if (ncmds == 0 || sizeofcmds > headerSize - 32)
        return false;

    size_t off = 32;
    for (uint32_t i = 0; i < ncmds; ++i) {
        if (off + 8 > 32 + sizeofcmds)
            return false;
        const uint32_t cmd = le32(header + off);
        const uint32_t cmdsize = le32(header + off + 4);
        if (cmdsize < 8 || off + cmdsize > 32 + sizeofcmds)
            return false;
        if (cmd == 0x19 && cmdsize >= 72 && memcmp(header + off + 8, "__TEXT", 6) == 0) {
            const uint64_t vmaddr = le64(header + off + 24);
            const uint64_t fileoff = le64(header + off + 40);
            const uint64_t filesize = le64(header + off + 48);
            if (fileoff > sliceSize || filesize > sliceSize - fileoff || filesize < 32)
                return false;
            textFileOff = fileoff;
            textSize = filesize;
            textVA = vmaddr;
            return true;
        }
        off += cmdsize;
    }
    return false;
}

static inline bool deriveText(const uint8_t *text, size_t textSize, uint64_t textVA, Layout &out,
                              bool wantIrk = true, bool wantAdvCap = true,
                              bool wantLocalKeys = true, bool wantDedupeAl = true) {
    memset(&out, 0, sizeof(out));
    if (!text || textSize < 32)
        return false;

    detail::Image img { text, textSize, textVA };
    if (wantIrk) {
        out.valid = detail::findBuilders(img, out.bcm) &&
            detail::findWrapperSites(img, out.bcm, out.wrappers);
        if (out.valid)
            out.wrapperCount = 3;
        detail::findVscSites(img, out.vsc, out.vscCount);
    }
    if (wantAdvCap)
        detail::findAdvCapSites(img, out.advCap, out.advCapCount);
    if (wantLocalKeys)
        detail::findLocalKeySites(img, out.localKeys, out.localKeyCount);
    if (wantDedupeAl)
        out.hasDedupeAl = detail::findDedupeAlSite(img, out.dedupeAl);

    return out.valid || out.vscCount != 0 || out.advCapCount != 0 ||
        out.localKeyCount != 0 || out.hasDedupeAl;
}

static inline bool derive(const uint8_t *file, size_t size, Layout &out,
                          bool wantIrk = true, bool wantAdvCap = true,
                          bool wantLocalKeys = true, bool wantDedupeAl = true) {
    memset(&out, 0, sizeof(out));
    if (!file || size < 32)
        return false;
    uint64_t sliceOffset = 0, sliceSize = 0;
    if (!parseFatX86_64(file, size, size, sliceOffset, sliceSize))
        return false;
    uint64_t textFileOff = 0, textSize = 0, textVA = 0;
    if (!parseMachOTextRange(file + sliceOffset, size_t(sliceSize), sliceSize,
                             textFileOff, textSize, textVA))
        return false;
    return deriveText(file + sliceOffset + textFileOff, size_t(textSize), textVA, out,
                      wantIrk, wantAdvCap, wantLocalKeys, wantDedupeAl);
}

} // namespace runtime
} // namespace btd

#endif /* BtdRuntime_hpp */
