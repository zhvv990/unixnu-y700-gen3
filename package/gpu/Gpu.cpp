// Copyright (c) 2026, UniXNU contributors. All rights reserved.
// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/clock.h>
#include <kern/task.h>
#include <kern/thread.h>
#include <libkern/crypto/sha2.h>
#include <libkern/libkern.h>
#include <libkern/zlib.h>
#include <pexpert/pexpert.h>
#include "Gpu.h"
#include "GpuCurve.h"
#include "GpuRest.h"
#include "NativeAdrenoCpInit.h"
#include "NativeAdrenoGpuContext.h"
#include "NativeAdrenoSubmit.h"
#include "../power/Tb321fuTrace.h"

using namespace tb321fu;

static const uint64_t kGccVotePage = 0x00152000, kGccGpuPage = 0x00171000, kGpuCc = 0x03d90000, kSmmu = 0x03da0000;
static const uint64_t kRscDrv2 = 0x17a20000, kCmdDb = 0x81c60000, kGicd = 0x17100000;
static const uint64_t kPage = 0x1000, kGpuCcBytes = 0x9800, kRscBytes = 0x10000, kCmdDbBytes = 0x20000;
static const uint32_t kCfgAhb = 0x004, kMemnocGfx = 0x010, kSnocDvmGfx = 0x018, kGpll0Vote = 1u << 15;
static const uint32_t kCxGdscr = 0x9108, kCxHwCtrl = 0x9168, kGxGdscr = 0x905c, kCcAhb = 0x911c, kSmmuVote = 0x7000;
static const uint32_t kHubCmd = 0x93ec, kHubCfg = 0x93f0, kHubDiv = 0x942c;
static const uint32_t kCrcAhb = 0x9120, kHubAon = 0x93e8, kHubCxInt = 0x9148, kCxoAon = 0x9004, kDemet = 0x900c;
static const uint32_t kUpdate = 1u << 0, kRootEnable = 1u << 1, kRootOff = 1u << 31;
static const uint32_t kRcgFields = 0x1fu | (7u << 8) | (3u << 12) | (1u << 20), kHub200 = 5u | (5u << 8) | (1u << 20);
static const uint32_t kEnable = 1u << 0, kClockOff = 1u << 31, kHwcg = 1u << 1, kNocFsm = 7u << 28, kNocOn = 2u << 28;
static const uint32_t kCollapse = 1u << 0, kRetainFf = 1u << 11, kPowerOn = 1u << 31;
static const uint32_t kGdscFields = (1u << 1) | (1u << 2) | (0xfffu << 12);
static const uint32_t kGdscWaits = (2u << 20) | (8u << 16) | (8u << 12);
static const uint32_t kTcs = 0xd00, kIrqEnable = 0x00, kIrqStatus = 0x04, kIrqClear = 0x08;
static const uint32_t kControl = 0x24, kStatus = 0x28, kCmdEnable = 0x2c, kMsgId = 0x34, kAddr = 0x38, kData = 0x3c;
static const uint32_t kCmdStatus = 0x40, kAmcMode = 1u << 16, kAmcTrigger = 1u << 24;
static const uint32_t kMsgWrite = 8u | (1u << 8) | (1u << 16), kIssued = 1u << 8, kCompleted = 1u << 16;
static const uint32_t kCmdStride = 0x18, kRespReq = 1u << 8, kRscMajor = 3;
static const uint32_t kCxProxyLevel = 0x180, kArcSlave = 3, kIsEnabler1 = 0x104, kRscIrqs = 7u << 3;
static const uint32_t kIsEnabler22 = 0x158, kSmmuIrqs = (1u << 1) | (1u << 6), kIsEnabler10 = 0x128;
static const uint32_t kGmuIrqs = (1u << 16) | (1u << 17);
static const uint64_t kGmu = 0x03d6a000, kGmuBytes = 0x35000, kRscc = 0x03d50000, kRsccBytes = 0x10000;
static const uint64_t kGmuPdc = 0x0b280000, kPdcBytes = 0x10000, kCxMisc = 0x03d9e000, kCxMiscBytes = 0x2000;
static const uint64_t kGbifPage = 0x03d0f000, kSmmuBytes = 0x40000, kOutputLimit = 1ull << 36;
static const uint32_t kPll1 = 0x1000, kPllOpmode = 0x04, kPllL = 0x10, kPllAlpha = 0x14, kPllUser = 0x18;
static const uint32_t kPllOutctrl = 1u << 0, kPllResetN = 1u << 2, kPllLock = 1u << 31, kPllRun = 1, kPllStandby = 0;
static const uint32_t kPllOutputs = 7, kPllVoteRun = 1u << 25, kPll1L = 0x1b, kPll1Alpha = 0x1555;
static const uint32_t kPll1Config[][2] = {{kPllL, 0x1b | (0x44u << 16) | (0x44u << 24)}, {kPllAlpha, 0x1555},
                                          {0x20, 0x20485699}, {0x24, 0x00182261}, {0x28, 0x82aa299c},
                                          {0x1c, 0x00000005}, {0x30, 0x00000003}, {0x34, 0x00009000},
                                          {0x38, 0x00000034}};
static const uint32_t kGmuCmd = 0x9318, kGmuCfg = 0x931c, kGmu260 = 3u | (3u << 8) | (1u << 20);
static const uint32_t kCxGmu = 0x913c, kCxo = 0x9144, kGpuAxi = 0x154;
static const uint32_t kItcm = 0x3000, kDtcm = 0x7000, kFwVersion = 0xafe0, kHfiVersion = 0xaff0;
static const uint32_t kIcacheConfig = 0x13000, kDcacheConfig = 0x13004, kSysBusConfig = 0x1303c;
static const uint32_t kSysReset = 0x14000, kBootConfig = 0x14004, kInitResult = 0x14070, kCm3Cfg = 0x140b4;
static const uint32_t kFal = 0x143c0, kFalNext = 0x143c4, kHfiStatus = 0x14600, kQtblInfo = 0x14610;
static const uint32_t kQtblAddr = 0x14614, kHfiInit = 0x14618, kHostClear = 0x14644;
static const uint32_t kGeneral8 = 0x14734, kGeneral9 = 0x14738, kGeneral10 = 0x1473c;
static const uint32_t kAoClear = 0x24c10, kAoMask = 0x24c18, kFenceRange = 0x24c44;
static const uint32_t kHostMask = 0x1464c;
static const uint32_t kAoFaults = (1u << 0) | (1u << 3) | (1u << 5), kCm3Fault = 1u << 23;
static const uint32_t kRscStatus0 = 0x010, kRscSeqStart = 0x020, kRscMatchLo = 0x024, kRscMatchHi = 0x028;
static const uint32_t kRscSlaveId = 0x02c, kRscTcsAddr = 0x034, kRscTcsData = 0x038, kRscOverride = 0x400;
static const uint32_t kRscSeqBusy = 0x404, kRscSeqMem = 0x550, kPdcEnable = 0x4500, kPdcSeqStart = 0x4520;
static const uint32_t kRscSequence[] = {0xeaaae5a0, 0xe1a1ebab, 0xa2e0a581, 0xecac82e2, 0x0020edad};
static const uint32_t kTcmRet = 0xe4, kQsbSide0 = 0x00c, kQsbSide3 = 0x018, kGbifHalt = 0x114, kGbifHaltAck = 0x118;
extern "C" void tb321fu_gpu_requests(bool right);
extern "C" int tb321fu_llcc_set(int32_t wanted);             // power/Tb321fuSystemCache.cpp
extern "C" void tb321fu_gpu_translations(bool own);
static uint32_t requestsFound;
static const uint32_t kQsbValue = 0x00071620, kFence = (1u << 31) | (0x32u << 18) | 0x8a0, kChipId = 0x07090100;
static const uint32_t kSmr = 0x800, kS2cr = 0xc00, kSmrValid = 1u << 31, kSidMask = 0x7fff;
static const uint32_t kCbActlr = 0x04, kCbTtbr0 = 0x20, kCbTcr = 0x30;
static const uint32_t kActlr = 0x32b, kGmuSid = 5, kGmuBank = 1;
static const uint32_t kGpuPage = 0x1000, kCpuPage = 0x4000, kTableBytes = 0xd000;
static const uint32_t kFirmwareMode = 0644, kFirmwareBytes = 78588;
__attribute__((used)) static const char kFirmwareName[] = "firmware/gmu_gen70900.bin";
__attribute__((used)) static const char kFirmwareSha256[] =
    "9685f62c42543befcaee68d25355e16bf55cdb0d573bddcc9f6633f59eec3f72";
static const unsigned kMaxLevel = 10, kArcLevels = 32;

static const uint32_t kGxCfgGdscr = 0x9060, kGdscDone = 1u << 16;
static const uint32_t kOobSet = 1u << 30, kFenceCtrl = 0x24c40, kFenceStatus = 0x24c4c;
static const uint32_t kCxBusyStatus = 0x24c30, kCxBusyMask = 0x24c38, kUnmaskedStatus = 0x24c54, kSwFuse = 0x1000;
static const uint32_t kCgcMode = 0x24c24, kCgcDelay = 0x24c28, kCgcHyst = 0x24c2c;
static const uint32_t kPowerEnable = 0x14100, kPowerSelect0 = 0x14104, kPowerSelect1 = 0x14108;
static const uint32_t kHfiQueueDwords = 1024, kHfiAckDwords = 19, kHfiErrorId = 100, kHfiPerfTable = 4;
static const uint32_t kHfiBwTable = 3, kHfiCoreFwStart = 14, kHfiStart = 10, kHfiPerfVote = 30;
static const uint32_t kGpuLevels = 13, kGmuLevels = 3, kBwLevels = 8, kBcms = 4, kDdrBcms = 3, kAcv = 2, kBcmSlave = 5;
static const uint32_t kPerfDwords = 59, kBwDwords = 160, kPerfmode = 1u << 2, kPerfmodeBw = 10687500;
static const uint32_t kAbShare = 25, kMaxAbVote = 0xfffe, kAbEnable = 1u << 8;
static const uint32_t kGpuOpp[kGpuLevels][3] = {{0, 0, 0},
                                                {231000, 52, 2136718},
                                                {310000, 56, 2136718},
                                                {366000, 60, 6074218},
                                                {422000, 64, 8171875},
                                                {500000, 80, 8171875},
                                                {578000, 128, 8171875},
                                                {629000, 144, 10687500},
                                                {680000, 192, 12449218},
                                                {720000, 224, 12449218},
                                                {770000, 256, 12449218},
                                                {834000, 320, 16500000},
                                                {903000, 384, 16500000}};
static const uint32_t kGmuOpp[kGmuLevels][2] = {{0, 0}, {260000, 64}, {625000, 128}};
static const uint32_t kBandwidths[kBwLevels] = {0, 2136718, 6074218, 8171875, 10687500, 12449218, 14398437, 16500000};
// Adaptive clock: at a sudden load the clock gives way before the voltage does. From Lenovo's qcom,acd-level, level 1 to 12.
static const uint32_t kAcd[kGpuLevels - 1] = {0xc82f5ffd, 0xc82c5ffd, 0xc02e5ffd, 0xc02d5ffd, 0xc02a5ffd, 0x882c5ffd,
                                              0x882a5ffd, 0x882a5ffd, 0x882a5ffd, 0x882a5ffd, 0x882a5ffd, 0x882a5ffd};
static const uint32_t kHfiAcd = 7, kHfiFeature = 11, kFeatureAcd = 12;
extern "C" volatile uint32_t tb321fu_aoss_acd;      // audio/Tb710fuAdsp.cpp: the always-on processor was told
static bool gpuAcd, gpuUp;
static const uint32_t kBusWidths[kDdrBcms] = {16, 4, 1};
static const uint64_t kGpu = 0x03d00000, kGpuBytes = 0x40000, kTrapBase = 0x1fffffffff000ull;
static const uint32_t kRRbbmGbifHalt = 0x16, kRTsbCntl = 0xf803, kRTsbBase = 0xf800, kRTsbSize = 0xf802;
static const uint32_t kRClockGlobal = 0xad, kRCgcLoad = 0x11e, kRCgcTrig = 0x11f, kRCgcStatus = 0x122, kRQos = 0x11;
static const uint32_t kRUcheGbif = 0xe3a, kRBusyMasked = 0x50b, kRTrapBase = 0xe09, kRWriteThru = 0xe07;
static const uint32_t kRGmemMin = 0xe0b, kRGmemMax = 0xe0d, kRCacheWays = 0xe17, kRCpAhb = 0x98d, kRPerfCntl = 0x500;
static const uint32_t kRRbNc = 0x8e08, kRTpl1Nc = 0xb604, kRSpNc = 0xae02, kRAperture = 0xa00;
static const uint32_t kRGrasNc = 0x8602, kRUcheMode = 0xe01, kRRbbmNc = 0x534, kRHangCntl = 0x1f, kRClientPf = 0xe19;
static const uint32_t kRProtectCntl = 0x84f, kRProtect = 0x850, kRCmdqConfig = 0xe3c, kRApriv = 0x844;
static const uint32_t kRBvApriv = 0xad0, kRLpacApriv = 0xb31, kRRbCmpEco = 0x8e28, kRTpl1Eco = 0xb602;
static const uint32_t kRStatus3 = 0x213, kRSqeBase = 0x830, kRBvRptrAddr = 0xa98, kRSqeCntl = 0x808;
static const uint32_t kProtect[] = {0x13fc0000, 0x160050b, 0x8000050e, 0x80000510, 0x80000534, 0x27405fb, 0x87a40699,
                                    0x802008a0, 0x809008ab, 0x800408de, 0x52c08e7, 0x81340900, 0x82c8098d,
                                    0x86f80a41, 0x80040df0, 0x80000e01, 0x80200e07, 0x830c3c00, 0x7ffc3cc4,
                                    0x873c8630, 0x80008e00, 0x80008e08, 0x807c8e50, 0x8a008e80, 0x876c9624,
                                    0x80009e40, 0x80349e64, 0x861c9e78, 0x873ca630, 0x8000ae02, 0x803cae50,
                                    0x800cae66, 0x800cae6f, 0x800cb604, 0xbffcec00, 0x7ffcfc00, 0x814d8400, 0x118454,
                                    0xfffd8459, 0xfffda459, 0xfffdc459, 0x910df400, 0x1edf844, 0x8001f860,
                                    0x80a9f878, 0, 0, 0x8001f8c0};
static const uint32_t kPwrupRegs[] = {0xe09, 0xe0a, 0xe07, 0xe08, 0xe0b, 0xe0c, 0xe0d, 0xe0e, 0xe17, 0xe01, 0x8e08,
                                      0x8e28, 0x8e50, 0xe3a, 0xe19, 0xb602};
static const uint32_t kIfpcRegs[] = {0xb608, 0xb609, 0xb60a, 0xb60b, 0xb60c, 0x500, 0xb604, 0xae02, 0x843, 0x84f,
                                     0x850, 0x851, 0x852, 0x853, 0x854, 0x855, 0x856, 0x857, 0x858, 0x859, 0x85a,
                                     0x85b, 0x85c, 0x85d, 0x85e, 0x85f, 0x860, 0x861, 0x862, 0x863, 0x864, 0x865,
                                     0x866, 0x867, 0x868, 0x869, 0x86a, 0x86b, 0x86c, 0x86d, 0x86e, 0x86f, 0x870,
                                     0x871, 0x872, 0x873, 0x874, 0x875, 0x876, 0x877, 0x878, 0x879, 0x87a, 0x87b,
                                     0x87c, 0x87d, 0x87e, 0x87f};
static const uint32_t kCpInitDwords = 10, kCpAsid = 2, kCb0Irq = 1u << 5, kGpuIrq = 1u << 12;
static const size_t kCpBytes[kCpBuffers] = {0x15000, GpuRingBytes, GpuPageBytes, GpuPageBytes, GpuPageBytes};
static const uint64_t kScmGpuInitRegs = 0x42002801, kScmIsAvailable = 0x42000601, kScmApertureCall = 0x02000c1b;
static const uint64_t kScmSmc64 = 0x40000000, kScmInterrupted = 1, kGpuInitRegs = 0x9;
static const int64_t kScmBusy = -12;
static const uint64_t kScmInterruptedWaitNs = 30ull * 1000 * 1000 * 1000;
static const uint32_t kSqeMode = 0644, kSqeBytes = 85044;
__attribute__((used)) static const char kSqeName[] = "firmware/gen70900_sqe.fw";
__attribute__((used)) static const char kSqeSha256[] =
    "a739a1ef14e4418c5a1f1e1da444deb71aeeb4a31370ab41a4dddf378ab5683d";
static const uint32_t kZapMode = 0644, kZapBytes = 12088;
__attribute__((used)) static const char kZapName[] = "firmware/gen70900_zap.mbn";
__attribute__((used)) static const char kZapSha256[] =
    "8fde8e94ffede22c2435721994377d0053346b3073bb5c2236cf320036e972e9";
static const uint64_t kZapBase = 0x9b09a000, kScmPasInit = 0x42000201;
static const uint64_t kScmPasMem = 0x42000202, kScmPasAuth = 0x42000205, kScmPasAuthId = 0x02000205;
static const uint32_t kZapRegion = 0x2000, kZapPas = 13, kPtLoad = 1, kMdtType = 0x07000000, kMdtHash = 0x02000000;
static const uint32_t kMdtRelocatable = 1u << 27, kSecureMode = 0x70e60001, kSecureDwords = 12;
static const uint32_t kUnmaskedFaults = 0xffed7efe, kVoteMax = 0x3fff;

struct Arc {
    uint32_t address;
    uint16_t levels[kArcLevels];
    unsigned count;
};

struct Ladder {
    unsigned last;
    uint32_t cfg, memnoc, dvm, vote;
    bool ccReadable;
    uint32_t cx, cxHw, gx, ahb, smmuVote, hubCmd, hubCfg;
    uint32_t rscId, rscConfig, irqEnable, irqStatus, tcsControl, tcsStatus, tcsEnable;
    int cxFound, mxFound;
    Arc arc, mxArc;
    uint32_t cxIndex, mxIndex, rscIrqs;
};

struct Extent {
    uint32_t iova, bytes;
    bool cached;
    unsigned permissions;
};

static const unsigned kReadWriteExecute = ArmSmmu4KRead | ArmSmmu4KWrite | ArmSmmu4KExecute;
static const Extent kExtents[kBuffers] = {{0x00004000, 0x00ffc000, true, kReadWriteExecute | ArmSmmu4KPrivileged},
                                          {0x60000000, 0x4000, false, kReadWriteExecute | ArmSmmu4KPrivileged},
                                          {0x60004000, 0x4000, false, kReadWriteExecute},
                                          {0x60008000, 0x4000, false, kReadWriteExecute},
                                          {0x60400000, 0x7000, false, kReadWriteExecute | ArmSmmu4KPrivileged}};

struct Target {
    uint32_t base, bytes, tcm;
    int buffer;
};

static const Target kTargets[] = {{0x00000000, 0x4000, kItcm, -1}, {0x10004000, 0x4000, kDtcm, -1},
                                  {0x00004000, 0x00ffc000, 0, kIcache}, {0x60000000, 0x4000, 0, kDummy}};

struct Rail {
    const char *name, *step, *absent, *noProxy;
    int found;
    const Arc *arc;
    uint32_t index;
};

struct Rcg {
    uint32_t command, config, value;
    const char *rootOff, *noUpdate;
};

struct KitWords {
    const char *busy, *overlap, *mismatch, *fault;
};

struct Pin {
    const char *name;
    size_t nameBytes;
    uint32_t mode, bytes;
    const char *sha256, *absent, *notPinned;
};

struct Entry {
    uint32_t address;
    size_t length, aux;
};

struct Votes {
    unsigned gfx, sec, cx;
    uint32_t gx[kGpuLevels], cxVotes[kGmuLevels], bcm[kBcms], ddr[kBwLevels][kDdrBcms];
};

struct Command {
    uint32_t msgId, address, data;
};

struct Bcm {
    const char *name;
    uint32_t busWidth, enable;
};

struct Zap {
    uint32_t header, hash, hashOffset, span, base, paddr, filesz, memsz, flags, copy, zero;
    bool relocate;
};

struct Pas {
    unsigned calls;
    int64_t x0;
    uint64_t x1;
};

struct Vote {
    uint32_t done, y;
    unsigned bcm;
    bool low;
};

static const Pin kGmuPin = {kFirmwareName, sizeof(kFirmwareName), kFirmwareMode, kFirmwareBytes, kFirmwareSha256,
                            "refused (firmware absent)", "refused (firmware not pinned)"};
static const Pin kSqePin = {kSqeName, sizeof(kSqeName), kSqeMode, kSqeBytes, kSqeSha256, "refused (sqe absent)",
                            "refused (sqe not pinned)"};
static const Pin kZapPin = {kZapName, sizeof(kZapName), kZapMode, kZapBytes, kZapSha256, "refused (zap absent)",
                            "refused (zap not pinned)"};
static const unsigned kCryptoBcms = 7;
static const Bcm kCrypto[kCryptoBcms] = {{"CE0", 8, 0},  {"SN3", 16, 0}, {"SN0", 16, 0}, {"SH1", 0, 1},
                                         {"SH0", 16, 0}, {"ACV", 0, 1},  {"MC0", 4, 0}};

static Ladder ladder;

namespace tb321fu {
Gmu gmu;
NativeAdrenoRing cpRing;
unsigned ladderPause;
}

extern "C" int native_ram_block_gpu_addon(const uint8_t **data, uint64_t *bytes);
extern "C" void flush_dcache64(addr64_t addr, unsigned count, int phys);

static bool mmioWriteSync(const Window &window, uint32_t offset, uint32_t value)
{
    mmioWrite(window, offset, value);
    for (unsigned polls = 0; polls < 1000; polls++) {
        if (mmioRead(window, offset) == value) {
            return true;
        }
        IODelay(1);
    }
    return false;
}

static void unmapWindow(Window &window)
{
    OSSafeReleaseNULL(window.map);
    OSSafeReleaseNULL(window.descriptor);
    window.base = nullptr;
}

static bool mapWindow(Window &window, uint64_t physical, uint64_t bytes, bool writable)
{
    window.descriptor = IOMemoryDescriptor::withPhysicalAddress(physical, bytes,
                                                                writable ? kIODirectionInOut : kIODirectionIn);
    window.map = window.descriptor ? window.descriptor->map(kIOMapInhibitCache | (writable ? 0 : kIOMapReadOnly))
                                   : nullptr;
    window.base = window.map ? reinterpret_cast<volatile uint8_t *>(window.map->getVirtualAddress()) : nullptr;
    if (!window.base) {
        unmapWindow(window);
        return false;
    }
    return true;
}

static uint16_t le16(const uint8_t *bytes)
{
    return (uint16_t)(bytes[0] | bytes[1] << 8);
}

static uint32_t le32(const uint8_t *bytes)
{
    return (uint32_t)le16(bytes) | (uint32_t)le16(bytes + 2) << 16;
}

static uint64_t le64(const uint8_t *bytes)
{
    return (uint64_t)le32(bytes) | (uint64_t)le32(bytes + 4) << 32;
}

static int findArc(const uint8_t *db, size_t bytes, const char *name, Arc &arc)
{
    static const uint8_t magic[] = {0xdb, 0x30, 0x03, 0x0c};
    const size_t data = 144;
    if (bytes < data || memcmp(db + 4, magic, sizeof(magic)) != 0) {
        return -1;
    }
    char id[8] = {};
    strlcpy(id, name, sizeof(id));
    for (unsigned slave = 0; slave < 8; slave++) {
        const uint8_t *header = db + 8 + 16 * slave;
        if (!le16(header)) {
            break;
        }
        const size_t entries = data + le16(header + 2), aux = data + le16(header + 4), count = le16(header + 6);
        if (entries > bytes || count * 24 > bytes - entries) {
            return -3;
        }
        for (size_t index = 0; index < count; index++) {
            const uint8_t *entry = db + entries + 24 * index;
            if (memcmp(entry, id, sizeof(id)) != 0) {
                continue;
            }
            const size_t length = le16(entry + 20), at = aux + le16(entry + 22);
            arc.address = le32(entry + 16);
            if (!arc.address || at > bytes || length > bytes - at) {
                return -3;
            }
            if (length / 2 > kArcLevels) {
                return -5;
            }
            arc.count = 0;
            for (size_t slot = 0; slot < length / 2; slot++) {
                const uint16_t level = le16(db + at + 2 * slot);
                if (slot > 0 && !level) {
                    break;
                }
                arc.levels[arc.count++] = level;
            }
            return arc.count ? 0 : -4;
        }
    }
    return -2;
}

static uint32_t arcIndex(const Arc &arc, uint32_t level)
{
    for (unsigned index = 0; index < arc.count; index++) {
        if (level <= arc.levels[index]) {
            return index;
        }
    }
    return arc.count - 1;
}

static bool readCc(Ladder &state)
{
    Window cc = {};
    if (!mapWindow(cc, kGpuCc, kGpuCcBytes, false)) {
        return false;
    }
    state.cx = mmioRead(cc, kCxGdscr);
    state.cxHw = mmioRead(cc, kCxHwCtrl);
    state.gx = mmioRead(cc, kGxGdscr);
    state.ahb = mmioRead(cc, kCcAhb);
    state.smmuVote = mmioRead(cc, kSmmuVote);
    state.hubCmd = mmioRead(cc, kHubCmd);
    state.hubCfg = mmioRead(cc, kHubCfg);
    unmapWindow(cc);
    return true;
}

static bool cfgOn(uint32_t branch)
{
    return branch != UINT32_MAX && (branch & kEnable) && ((branch & kHwcg) || !(branch & kClockOff));
}

static void ccText(const Ladder &state, char *text, size_t size)
{
    if (!state.ccReadable) {
        strlcpy(text, "off", size);
        return;
    }
    snprintf(text, size, "%08x %08x %08x %08x %08x %08x %08x", state.cx, state.cxHw, state.gx, state.ahb,
             state.smmuVote, state.hubCmd, state.hubCfg);
}

static uint32_t gicEnabled(uint32_t offset, uint32_t bits)
{
    Window gic = {};
    const uint32_t enabled = mapWindow(gic, kGicd, kPage, false) ? mmioRead(gic, offset) & bits : UINT32_MAX;
    unmapWindow(gic);
    return enabled;
}

static const char *levelOne(Ladder &state, char *fields, size_t size)
{
    Window gpu = {}, vote = {}, rsc = {}, db = {};
    const char *verdict = "ok";
    if (mapWindow(gpu, kGccGpuPage, kPage, false) && mapWindow(vote, kGccVotePage, kPage, false)) {
        state.cfg = mmioRead(gpu, kCfgAhb);
        state.memnoc = mmioRead(gpu, kMemnocGfx);
        state.dvm = mmioRead(gpu, kSnocDvmGfx);
        state.vote = mmioRead(vote, 0);
        state.ccReadable = cfgOn(state.cfg) && readCc(state);
    } else {
        verdict = "refused (gcc unmapped)";
    }
    unmapWindow(gpu);
    unmapWindow(vote);
    if (mapWindow(rsc, kRscDrv2, kRscBytes, false)) {
        state.rscId = mmioRead(rsc, 0);
        state.rscConfig = mmioRead(rsc, 0x0c);
        state.irqEnable = mmioRead(rsc, kTcs + kIrqEnable);
        state.irqStatus = mmioRead(rsc, kTcs + kIrqStatus);
        state.tcsControl = mmioRead(rsc, kTcs + kControl);
        state.tcsStatus = mmioRead(rsc, kTcs + kStatus);
        state.tcsEnable = mmioRead(rsc, kTcs + kCmdEnable);
    }
    unmapWindow(rsc);
    state.rscIrqs = gicEnabled(kIsEnabler1, kRscIrqs);
    state.cxFound = -1;
    uint8_t *copy = nullptr;
    if (mapWindow(db, kCmdDb, kCmdDbBytes, false)) {
        copy = static_cast<uint8_t *>(IOMallocData(kCmdDbBytes));
    }
    if (copy) {
        for (uint32_t offset = 0; offset < kCmdDbBytes; offset += sizeof(uint32_t)) {
            const uint32_t word = mmioRead(db, offset);
            memcpy(copy + offset, &word, sizeof(word));
        }
        state.cxFound = findArc(copy, kCmdDbBytes, "cx.lvl", state.arc);
        IOFreeData(copy, kCmdDbBytes);
    }
    unmapWindow(db);
    state.cxIndex = state.cxFound ? 0 : arcIndex(state.arc, kCxProxyLevel);
    char cc[72];
    ccText(state, cc, sizeof(cc));
    snprintf(fields, size, "gcc %08x %08x %08x %08x, cc %s, rsc %08x %08x %08x %08x %08x %08x %08x, gic %x, cx %d %05x "
             "%u/%u %04x",
             state.cfg, state.memnoc, state.dvm, state.vote, cc, state.rscId, state.rscConfig, state.irqEnable,
             state.irqStatus, state.tcsControl, state.tcsStatus, state.tcsEnable, state.rscIrqs, state.cxFound,
             state.arc.address, state.cxIndex, state.arc.count, state.cxFound ? 0u : state.arc.levels[state.cxIndex]);
    return verdict;
}

static const char *levelTwo(Ladder &state, char *fields, size_t size)
{
    Window gpu = {};
    if (!mapWindow(gpu, kGccGpuPage, kPage, true)) {
        strlcpy(fields, "nothing read", size);
        return "refused (gcc unmapped)";
    }
    state.ccReadable = false;
    state.cfg = mmioRead(gpu, kCfgAhb);
    if (state.cfg != UINT32_MAX && !(state.cfg & kEnable)) {
        mmioWrite(gpu, kCfgAhb, state.cfg | kEnable);
        for (unsigned polls = 0; polls < 200 && !cfgOn(state.cfg = mmioRead(gpu, kCfgAhb)); polls++) {
            IODelay(1);
        }
    }
    const char *verdict = nullptr;
    uint32_t again = 0;
    if (state.cfg == UINT32_MAX || !(state.cfg & kEnable)) {
        verdict = "refused (cfg ahb off)";
    } else if (!(state.ccReadable = readCc(state))) {
        verdict = "refused (cc unmapped)";
    } else {
        again = mmioRead(gpu, kCfgAhb);
        if (state.cx == UINT32_MAX || again == UINT32_MAX) {
            verdict = "refused (reads ffffffff)";
        }
    }
    unmapWindow(gpu);
    if (!state.ccReadable) {
        snprintf(fields, size, "cfg %08x", state.cfg);
        return verdict;
    }
    char words[72];
    ccText(state, words, sizeof(words));
    snprintf(fields, size, "cfg %08x, cc %s, cfg again %08x", state.cfg, words, again);
    return verdict ? verdict : "ok";
}

enum Halt { kHaltDelay, kHaltVoted, kHaltVotedHwcg };

static bool branchWait(const Window &window, uint32_t offset, Halt halt, uint32_t &value)
{
    for (unsigned polls = 0; polls < 200; polls++) {
        value = mmioRead(window, offset);
        if (value == UINT32_MAX) {
            return false;
        }
        if ((halt == kHaltVotedHwcg && (value & kHwcg)) || !(value & kClockOff) || (value & kNocFsm) == kNocOn) {
            return true;
        }
        IODelay(1);
    }
    return false;
}

static bool branchOn(const Window &window, uint32_t offset, uint32_t bit, Halt halt, uint32_t &value)
{
    mmioWrite(window, offset, mmioRead(window, offset) | bit);
    if (halt == kHaltDelay) {
        IODelay(10);
        value = mmioRead(window, offset);
        return true;
    }
    return branchWait(window, offset, halt, value);
}

static bool rscLayout(const Ladder &state, unsigned count)
{
    const uint32_t major = (state.rscId >> 16) & 0xff, tcsCount = (state.rscConfig >> 12) & 0x3f;
    const uint32_t commands = (state.rscConfig >> 27) & 0x1f;
    return major == kRscMajor && tcsCount && commands >= count;
}

static bool commandDone(const Command &command, uint32_t status)
{
    const uint32_t needed = kIssued | ((command.msgId & kRespReq) ? kCompleted : 0);
    return (status & needed) == needed;
}

extern "C" void native_tb321fu_rsc_lock(bool take);

// Held for a whole vote: the audio DSP's votes turn the RSC's interrupt line on while they wait.
struct RscGuard {
    RscGuard() { native_tb321fu_rsc_lock(true); }
    ~RscGuard() { native_tb321fu_rsc_lock(false); }
};

static const char *tcsSend(Ladder &state, const Window &rsc, const Command *commands, unsigned count, uint32_t &irq,
                           uint32_t *status)
{
    const RscGuard guard;
    state.rscIrqs = gicEnabled(kIsEnabler1, kRscIrqs);
    if (state.rscIrqs) {
        return state.rscIrqs == UINT32_MAX ? "refused (gicd unmapped)" : "refused (apps_rsc irq enabled)";
    }
    state.irqEnable = mmioRead(rsc, kTcs + kIrqEnable);
    state.irqStatus = mmioRead(rsc, kTcs + kIrqStatus);
    state.tcsControl = mmioRead(rsc, kTcs + kControl);
    state.tcsStatus = mmioRead(rsc, kTcs + kStatus);
    state.tcsEnable = mmioRead(rsc, kTcs + kCmdEnable);
    if (!(state.irqEnable & 1u) || (state.irqStatus & 1u) || !state.tcsStatus || (state.tcsControl & kAmcTrigger) ||
        state.tcsEnable) {
        return "refused (tcs0 busy)";
    }
    uint32_t enable = 0;
    for (unsigned index = 0; index < count; index++) {
        const uint32_t slot = kTcs + kCmdStride * index;
        mmioWrite(rsc, slot + kMsgId, commands[index].msgId);
        mmioWrite(rsc, slot + kAddr, commands[index].address);
        mmioWrite(rsc, slot + kData, commands[index].data);
        enable |= 1u << index;
    }
    enable |= mmioRead(rsc, kTcs + kCmdEnable);
    mmioWrite(rsc, kTcs + kCmdEnable, enable);
    bool same = mmioRead(rsc, kTcs + kCmdEnable) == enable;
    for (unsigned index = 0; same && index < count; index++) {
        same = mmioRead(rsc, kTcs + kCmdStride * index + kAddr) == commands[index].address;
    }
    if (!same) {
        mmioWrite(rsc, kTcs + kCmdEnable, 0);
        return "refused (tcs0 readback)";
    }
    uint32_t control = mmioRead(rsc, kTcs + kControl) & ~kAmcTrigger;
    if (!mmioWriteSync(rsc, kTcs + kControl, control) || !mmioWriteSync(rsc, kTcs + kControl, control & ~kAmcMode) ||
        !mmioWriteSync(rsc, kTcs + kControl, kAmcMode)) {
        mmioWrite(rsc, kTcs + kCmdEnable, 0);
        return "refused (tcs0 control stuck)";
    }
    mmioWrite(rsc, kTcs + kControl, kAmcMode | kAmcTrigger);
    for (unsigned waited = 0; waited < 1000000 && !((irq = mmioRead(rsc, kTcs + kIrqStatus)) & 1u); waited += 10) {
        IODelay(10);
    }
    for (unsigned index = 0; index < count; index++) {
        status[index] = mmioRead(rsc, kTcs + kCmdStatus + kCmdStride * index);
    }
    if (!(irq & 1u)) {
        return "refused (vote no done)";
    }
    control = mmioRead(rsc, kTcs + kControl) & ~kAmcTrigger;
    mmioWriteSync(rsc, kTcs + kControl, control);
    mmioWriteSync(rsc, kTcs + kControl, control & ~kAmcMode);
    mmioWrite(rsc, kTcs + kCmdEnable, 0);
    mmioWrite(rsc, kTcs + kIrqClear, 1u);
    for (unsigned index = 0; index < count; index++) {
        if (!commandDone(commands[index], status[index])) {
            return "refused (vote not completed)";
        }
    }
    return nullptr;
}

static const char *voteArc(Ladder &state, const Rail &rail, unsigned level, uint32_t &irq, uint32_t &status)
{
    if (!rscLayout(state, 1)) {
        return "refused (rsc layout)";
    }
    if (rail.found || ((rail.arc->address >> 16) & 0x7) != kArcSlave) {
        return rail.absent;
    }
    if (rail.arc->levels[rail.index] != kCxProxyLevel) {
        return rail.noProxy;
    }
    Window rsc = {};
    if (!mapWindow(rsc, kRscDrv2, kRscBytes, true)) {
        return "refused (rsc unmapped)";
    }
    char text[96];
    snprintf(text, sizeof(text), "%s.lvl %05x index %u, gic %x", rail.name, rail.arc->address, rail.index,
             state.rscIrqs);
    stepLine(level, 1, rail.step, text);
    const Command command = {kMsgWrite, rail.arc->address, rail.index};
    const char *verdict = tcsSend(state, rsc, &command, 1, irq, &status);
    unmapWindow(rsc);
    return verdict;
}

static const char *rcgOn(const Window &cc, const Rcg &rcg, uint32_t &command, uint32_t &config)
{
    mmioWrite(cc, rcg.command, mmioRead(cc, rcg.command) | kRootEnable);
    for (unsigned polls = 0; ((command = mmioRead(cc, rcg.command)) & kRootOff) && polls < 500; polls++) {
        IODelay(1);
    }
    if (command & kRootOff) {
        config = mmioRead(cc, rcg.config);
        mmioWrite(cc, rcg.command, mmioRead(cc, rcg.command) & ~kRootEnable);
        return rcg.rootOff;
    }
    mmioWrite(cc, rcg.config, (mmioRead(cc, rcg.config) & ~kRcgFields) | rcg.value);
    mmioWrite(cc, rcg.command, mmioRead(cc, rcg.command) | kUpdate);
    for (unsigned polls = 0; ((command = mmioRead(cc, rcg.command)) & kUpdate) && polls < 500; polls++) {
        IODelay(1);
    }
    const bool updated = !(command & kUpdate);
    mmioWrite(cc, rcg.command, mmioRead(cc, rcg.command) & ~kRootEnable);
    command = mmioRead(cc, rcg.command);
    config = mmioRead(cc, rcg.config);
    return updated ? nullptr : rcg.noUpdate;
}

static const char *levelThree(Ladder &state, char *fields, size_t size)
{
    uint32_t irq = 0, status = 0, gdscr = 0, hw = 0, elapsed = 0, hlos = 0, memnoc = 0, dvm = 0, vote = 0, ahb = 0;
    uint32_t hubCmd = 0, hubCfg = 0, smmu[5] = {};
    char text[96];
    const Rail cx = {"cx", "cx vote", "refused (cx.lvl absent)", "refused (cx.lvl has no 0x180)", state.cxFound,
                     &state.arc, state.cxIndex};
    const char *verdict = voteArc(state, cx, 3, irq, status);
    Window cc = {}, gpu = {}, gcc = {}, mmu = {};
    if (!verdict && !(mapWindow(cc, kGpuCc, kGpuCcBytes, true) && mapWindow(gpu, kGccGpuPage, kPage, true) &&
                      mapWindow(gcc, kGccVotePage, kPage, true))) {
        verdict = "refused (windows unmapped)";
    }
    if (!verdict) {
        gdscr = mmioRead(cc, kCxGdscr);
        snprintf(text, sizeof(text), "gdscr %08x hw %08x", gdscr, mmioRead(cc, kCxHwCtrl));
        stepLine(3, 2, "cx gdsc", text);
        mmioWrite(cc, kCxGdscr, (gdscr & ~kGdscFields) | kGdscWaits);
        mmioWrite(cc, kCxGdscr, mmioRead(cc, kCxGdscr) & ~kCollapse);
        IODelay(1);
        while (!((hw = mmioRead(cc, kCxHwCtrl)) & kPowerOn) && elapsed < 2000) {
            IODelay(1);
            elapsed++;
        }
        IODelay(1);
        if (hw != UINT32_MAX && (hw & kPowerOn)) {
            mmioWrite(cc, kCxGdscr, mmioRead(cc, kCxGdscr) | kRetainFf);
        } else {
            verdict = "refused (gdsc off)";
        }
        gdscr = mmioRead(cc, kCxGdscr);
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "hlos %08x memnoc %08x dvm %08x", mmioRead(cc, kSmmuVote),
                 mmioRead(gpu, kMemnocGfx), mmioRead(gpu, kSnocDvmGfx));
        stepLine(3, 3, "smmu clocks", text);
        const bool voted = branchOn(cc, kSmmuVote, kEnable, kHaltVoted, hlos);
        const bool memnocOn = branchOn(gpu, kMemnocGfx, kEnable, kHaltVotedHwcg, memnoc);
        branchOn(gpu, kSnocDvmGfx, kEnable, kHaltDelay, dvm);
        if (!voted) {
            verdict = "refused (smmu vote off)";
        } else if (!memnocOn) {
            verdict = "refused (memnoc off)";
        }
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "vote %08x", mmioRead(gcc, 0));
        stepLine(3, 4, "gpll0 vote", text);
        branchOn(gcc, 0, kGpll0Vote, kHaltDelay, vote);
        snprintf(text, sizeof(text), "cmd %08x cfg %08x div %08x", mmioRead(cc, kHubCmd), mmioRead(cc, kHubCfg),
                 mmioRead(cc, kHubDiv));
        stepLine(3, 5, "hub", text);
        const Rcg hub = {kHubCmd, kHubCfg, kHub200, "refused (hub root off)", "refused (hub no update)"};
        verdict = rcgOn(cc, hub, hubCmd, hubCfg);
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "ahb %08x, crc %08x aon %08x cxint %08x cxo %08x demet %08x", mmioRead(cc, kCcAhb),
                 mmioRead(cc, kCrcAhb), mmioRead(cc, kHubAon), mmioRead(cc, kHubCxInt), mmioRead(cc, kCxoAon),
                 mmioRead(cc, kDemet));
        stepLine(3, 6, "ahb", text);
        branchOn(cc, kCcAhb, kEnable, kHaltDelay, ahb);
        if (ahb == UINT32_MAX || (ahb & kClockOff)) {
            verdict = "refused (ahb off)";
        }
    }
    unmapWindow(cc);
    unmapWindow(gpu);
    unmapWindow(gcc);
    if (!verdict && mapWindow(mmu, kSmmu, kPage, false)) {
        snprintf(text, sizeof(text), "ahb %08x hlos %08x", ahb, hlos);
        stepLine(3, 7, "smmu ids", text);
        smmu[1] = mmioRead(mmu, 0x20);
        if (!smmu[1] || smmu[1] == UINT32_MAX) {
            verdict = "refused (smmu no id)";
        } else {
            smmu[2] = mmioRead(mmu, 0x24);
            smmu[3] = mmioRead(mmu, 0x28);
            tb321fu_gpu_translations(true);
            smmu[0] = mmioRead(mmu, 0x00);
            smmu[4] = mmioRead(mmu, 0x48);
        }
    } else if (!verdict) {
        verdict = "refused (smmu unmapped)";
    }
    unmapWindow(mmu);
    snprintf(fields, size, "vote %08x %08x, gdsc %08x %08x %u us, clocks %08x %08x %08x %08x, hub %08x %08x, ahb %08x, "
             "smmu %08x %08x %08x %08x %08x", irq, status, gdscr, hw, elapsed, hlos, memnoc, dvm, vote, hubCmd, hubCfg,
             ahb, smmu[0], smmu[1], smmu[2], smmu[3], smmu[4]);
    return verdict ? verdict : "ok";
}

static bool branchUp(const Window &window, uint32_t offset, Halt halt, uint32_t &value)
{
    value = mmioRead(window, offset);
    if (value == UINT32_MAX) {
        return false;
    }
    if (!(value & kEnable)) {
        return branchOn(window, offset, kEnable, halt, value);
    }
    return halt == kHaltDelay || branchWait(window, offset, halt, value);
}

static const char *readMx(Ladder &state)
{
    Window db = {};
    uint8_t *copy = mapWindow(db, kCmdDb, kCmdDbBytes, false) ? static_cast<uint8_t *>(IOMallocData(kCmdDbBytes))
                                                              : nullptr;
    if (!copy) {
        unmapWindow(db);
        return "refused (cmd-db unmapped)";
    }
    for (uint32_t offset = 0; offset < kCmdDbBytes; offset += sizeof(uint32_t)) {
        const uint32_t word = mmioRead(db, offset);
        memcpy(copy + offset, &word, sizeof(word));
    }
    state.mxFound = findArc(copy, kCmdDbBytes, "mx.lvl", state.mxArc);
    IOFreeData(copy, kCmdDbBytes);
    unmapWindow(db);
    state.mxIndex = state.mxFound ? 0 : arcIndex(state.mxArc, kCxProxyLevel);
    return nullptr;
}

static const char *pllOn(const Window &cc, uint32_t &mode, uint32_t &opmode, uint32_t &l, uint32_t &alpha,
                         uint32_t &user, uint32_t &elapsed)
{
    if ((opmode & kPllRun) && (mode & kPllOutctrl) && (mode & kPllLock)) {
        return (l & 0xffff) == kPll1L && alpha == kPll1Alpha ? nullptr : "refused (pll1 other rate)";
    }
    if (user & kPllVoteRun) {
        return "refused (pll1 fsm)";
    }
    for (const auto &word : kPll1Config) {
        mmioWrite(cc, kPll1 + word[0], word[1]);
    }
    mmioWrite(cc, kPll1, mmioRead(cc, kPll1) & ~kPllOutctrl);
    mmioWrite(cc, kPll1 + kPllOpmode, kPllStandby);
    mmioWrite(cc, kPll1, mmioRead(cc, kPll1) | kPllResetN);
    mmioWrite(cc, kPll1, mmioRead(cc, kPll1) | kPllResetN);
    mmioWrite(cc, kPll1 + kPllOpmode, kPllRun);
    for (elapsed = 0; !((mode = mmioRead(cc, kPll1)) & kPllLock) && elapsed < 1500; elapsed++) {
        IODelay(1);
    }
    const char *verdict = nullptr;
    if (mode & kPllLock) {
        mmioWrite(cc, kPll1 + kPllUser, mmioRead(cc, kPll1 + kPllUser) | kPllOutputs);
        mmioWrite(cc, kPll1, mmioRead(cc, kPll1) | kPllOutctrl);
    } else {
        mmioWrite(cc, kPll1 + kPllOpmode, kPllStandby);
        verdict = "refused (pll1 no lock)";
    }
    barrier();
    mode = mmioRead(cc, kPll1);
    opmode = mmioRead(cc, kPll1 + kPllOpmode);
    l = mmioRead(cc, kPll1 + kPllL);
    alpha = mmioRead(cc, kPll1 + kPllAlpha);
    user = mmioRead(cc, kPll1 + kPllUser);
    return verdict;
}

static const char *levelFour(Ladder &state, char *fields, size_t size)
{
    uint32_t irq = 0, status = 0, mode = 0, opmode = 0, l = 0, alpha = 0, user = 0, elapsed = 0;
    uint32_t command = 0, config = 0, cxGmu = 0, cxo = 0, axi = 0, cxInt = 0, demet = 0;
    char text[96];
    const char *verdict = readMx(state);
    if (!verdict) {
        const Rail mx = {"mx", "mx vote", "refused (mx.lvl absent)", "refused (mx.lvl has no 0x180)", state.mxFound,
                         &state.mxArc, state.mxIndex};
        verdict = voteArc(state, mx, 4, irq, status);
    }
    Window cc = {}, gpu = {};
    if (!verdict && !(mapWindow(cc, kGpuCc, kGpuCcBytes, true) && mapWindow(gpu, kGccGpuPage, kPage, true))) {
        verdict = "refused (windows unmapped)";
    }
    if (!verdict) {
        mode = mmioRead(cc, kPll1);
        opmode = mmioRead(cc, kPll1 + kPllOpmode);
        l = mmioRead(cc, kPll1 + kPllL);
        alpha = mmioRead(cc, kPll1 + kPllAlpha);
        user = mmioRead(cc, kPll1 + kPllUser);
        snprintf(text, sizeof(text), "mode %08x opmode %08x l %08x user %08x", mode, opmode, l, user);
        stepLine(4, 2, "pll1", text);
        verdict = pllOn(cc, mode, opmode, l, alpha, user, elapsed);
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "cmd %08x cfg %08x", mmioRead(cc, kGmuCmd), mmioRead(cc, kGmuCfg));
        stepLine(4, 3, "gmu rcg", text);
        const Rcg rcg = {kGmuCmd, kGmuCfg, kGmu260, "refused (gmu rcg root off)", "refused (gmu rcg no update)"};
        verdict = rcgOn(cc, rcg, command, config);
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "cxgmu %08x cxo %08x axi %08x memnoc %08x cxint %08x demet %08x",
                 mmioRead(cc, kCxGmu), mmioRead(cc, kCxo), mmioRead(gpu, kGpuAxi), mmioRead(gpu, kMemnocGfx),
                 mmioRead(cc, kHubCxInt), mmioRead(cc, kDemet));
        stepLine(4, 4, "gmu branches", text);
        const bool gmuOn = branchUp(cc, kCxGmu, kHaltVoted, cxGmu);
        const bool cxoOn = branchUp(cc, kCxo, kHaltVoted, cxo);
        branchUp(gpu, kGpuAxi, kHaltDelay, axi);
        cxInt = mmioRead(cc, kHubCxInt);
        demet = mmioRead(cc, kDemet);
        if (!gmuOn) {
            verdict = "refused (cx gmu off)";
        } else if (!cxoOn) {
            verdict = "refused (cxo off)";
        }
    }
    unmapWindow(cc);
    unmapWindow(gpu);
    snprintf(fields, size, "mx %08x %08x, pll1 %08x %08x %08x %08x %08x %u us, gmu rcg %08x %08x, branches %08x %08x "
             "%08x %08x %08x", irq, status, mode, opmode, l, alpha, user, elapsed, command, config, cxGmu, cxo, axi,
             cxInt, demet);
    return verdict ? verdict : "ok";
}

static const char *kitRefusal(ArmSmmu4KStatus status, const KitWords &words)
{
    switch (status) {
    case ArmSmmu4KSuccess:
        return nullptr;
    case ArmSmmu4KBusy:
        return words.busy;
    case ArmSmmu4KOverlap:
        return words.overlap;
    case ArmSmmu4KStateMismatch:
        return words.mismatch;
    case ArmSmmu4KFault:
        return words.fault;
    case ArmSmmu4KTimeout:
        return "refused (smmu sync timeout)";
    case ArmSmmu4KIoError:
        return "refused (smmu io)";
    default:
        return "refused (smmu layout)";
    }
}

static bool bufferOn(Buffer &buffer, uint32_t bytes, bool cached)
{
    const uint32_t capacity = (bytes + kCpuPage - 1) & ~(kCpuPage - 1);
    const IOOptionBits cache = cached ? kIOMapDefaultCache : kIOMapWriteCombineCache;
    const IOOptionBits options = static_cast<IOOptionBits>(kIODirectionInOut) |
                                 static_cast<IOOptionBits>(kIOMemoryMapperNone) |
                                 static_cast<IOOptionBits>(kIOMemoryPageable) | cache;
    buffer.memory = IOBufferMemoryDescriptor::inTaskWithOptions(nullptr, options, capacity, kCpuPage);
    if (buffer.memory && buffer.memory->prepare() != kIOReturnSuccess) {
        OSSafeReleaseNULL(buffer.memory);
    }
    if (!buffer.memory) {
        return false;
    }
    buffer.map = buffer.memory->createMappingInTask(kernel_task, 0, kIOMapAnywhere | cache);
    buffer.cpu = buffer.map ? reinterpret_cast<uint8_t *>(buffer.map->getVirtualAddress()) : nullptr;
    if (!buffer.cpu || buffer.map->getLength() != capacity) {
        return false;
    }
    for (uint32_t offset = 0; offset < capacity; offset += kGpuPage) {
        IOByteCount segment = 0;
        const uint64_t page = buffer.memory->getPhysicalSegment(offset, &segment, kIOMemoryMapperNone);
        if (!page || (page & (kGpuPage - 1)) || segment < kGpuPage || page > kOutputLimit - kGpuPage) {
            return false;
        }
        if (!cached) {
            flush_dcache64(page, kGpuPage, true);
        }
    }
    memset(buffer.cpu, 0, capacity);
    barrier();
    return true;
}

static bool tablesOn(Buffer &tables, uint32_t bytes, uint64_t limit)
{
    const IOOptionBits options = static_cast<IOOptionBits>(kIODirectionInOut) |
                                 static_cast<IOOptionBits>(kIOMemoryMapperNone) |
                                 static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous);
    tables.memory = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, options, bytes,
                                                                     (limit - 1) & ~(uint64_t)(kCpuPage - 1));
    if (tables.memory && tables.memory->prepare() != kIOReturnSuccess) {
        OSSafeReleaseNULL(tables.memory);
    }
    if (!tables.memory) {
        return false;
    }
    IOByteCount contiguous = 0;
    tables.cpu = static_cast<uint8_t *>(tables.memory->getBytesNoCopy());
    tables.physical = tables.memory->getPhysicalSegment(0, &contiguous, kIOMemoryMapperNone);
    if (!tables.cpu || !tables.physical || (tables.physical & (kGpuPage - 1)) || contiguous < bytes ||
        tables.physical > limit - bytes) {
        return false;
    }
    memset(tables.cpu, 0, bytes);
    return true;
}

static void bufferOff(Buffer &buffer)
{
    OSSafeReleaseNULL(buffer.map);
    if (buffer.memory) {
        buffer.memory->complete();
        OSSafeReleaseNULL(buffer.memory);
    }
    buffer = {};
}

static void gmuOff()
{
    for (auto &buffer : gmu.buffers) {
        bufferOff(buffer);
    }
    bufferOff(gmu.tables);
    unmapWindow(gmu.core);
    unmapWindow(gmu.rscc);
    unmapWindow(gmu.misc);
    unmapWindow(gmu.smmu);
}

static void firmwareOff()
{
    if (gmu.firmware) {
        IOFreeData(gmu.firmware, kFirmwareBytes);
        gmu.firmware = nullptr;
    }
}

static const char *memoryOn(Buffer *buffers, const Extent *extents, unsigned extentCount, Buffer &tables,
                            uint32_t tableBytes, unsigned inputBits, ArmSmmu4KConfig &config, ArmSmmu4KResult &result)
{
    size_t capacity = 0, count = 0, leaves = 0;
    for (unsigned index = 0; index < extentCount; index++) {
        capacity += extents[index].bytes / kGpuPage;
    }
    for (unsigned index = 0; index < extentCount; index++) {
        if (!bufferOn(buffers[index], extents[index].bytes, extents[index].cached)) {
            return "refused (no memory)";
        }
    }
    auto *ranges = static_cast<ArmSmmu4KRange *>(IOMallocData(capacity * sizeof(ArmSmmu4KRange)));
    if (!ranges || !tablesOn(tables, tableBytes, kOutputLimit)) {
        if (ranges) {
            IOFreeData(ranges, capacity * sizeof(ArmSmmu4KRange));
        }
        return "refused (no memory)";
    }
    for (unsigned index = 0; index < extentCount; index++) {
        const Extent &extent = extents[index];
        const size_t first = count;
        for (uint32_t offset = 0; offset < extent.bytes; offset += kGpuPage) {
            IOByteCount segment = 0;
            const uint64_t page = buffers[index].memory->getPhysicalSegment(offset, &segment, kIOMemoryMapperNone);
            if (count > first && ranges[count - 1].physical + ranges[count - 1].bytes == page) {
                ranges[count - 1].bytes += kGpuPage;
            } else {
                ranges[count++] = {extent.iova + offset, page, kGpuPage, extent.permissions, 0, 2};
            }
            leaves++;
        }
    }
    config = {inputBits, 36, tables.physical, leaves};
    const ArmSmmu4KStatus built = ArmSmmu4KBuild(&config, ranges, count, reinterpret_cast<uint64_t *>(tables.cpu),
                                                 tableBytes / kGpuPage, &result);
    IOFreeData(ranges, capacity * sizeof(ArmSmmu4KRange));
    if (built != ArmSmmu4KSuccess) {
        return "refused (tables)";
    }
    flush_dcache64(reinterpret_cast<addr64_t>(tables.cpu), tableBytes, false);
    barrier();
    return nullptr;
}

static const char *levelFive(Ladder &, char *fields, size_t size)
{
    static const KitWords check = {"refused (smmu busy)", "refused (sid 5 routed)", "refused (smmu policy)",
                                   "refused (smmu global fault)"};
    static const KitWords program = {"refused (cb1 enabled)", "refused (sid 5 routed)", "refused (cb1 readback)",
                                     "refused (gmu smmu fault)"};
    static const KitWords attach = {"refused (smmu busy)", "refused (sid 5 routed)", "refused (route readback)",
                                    "refused (gmu smmu fault)"};
    char text[128];
    uint32_t id0 = 0, id1 = 0, id2 = 0, smr = 0, s2cr = 0, sgfsr = 0, sctlr = 0, tcr = 0, actlr = 0, fsr = 0;
    uint64_t ttbr0 = 0, far = 0;
    unsigned slot = 0, slots = 0, kitStatus = 0, kitPhase = 0;
    bool bankRead = false, programmed = false;
    const char *verdict = nullptr;
    if (!(mapWindow(gmu.core, kGmu, kGmuBytes, true) && mapWindow(gmu.rscc, kRscc, kRsccBytes, true) &&
          mapWindow(gmu.misc, kCxMisc, kCxMiscBytes, true))) {
        verdict = "refused (gmu unmapped)";
    }
    if (!verdict) {
        const uint32_t reset = mmioRead(gmu.core, kSysReset), hfi = mmioRead(gmu.core, kHfiStatus);
        const uint32_t init = mmioRead(gmu.core, kInitResult), tcm = mmioRead(gmu.misc, kTcmRet);
        const uint32_t busy = mmioRead(gmu.rscc, kRscSeqBusy);
        snprintf(text, sizeof(text), "reset %08x hfi %08x init %08x tcm %08x ao %08x info %08x busy %08x", reset, hfi,
                 init, tcm, mmioRead(gmu.core, kAoStatus), mmioRead(gmu.core, kHostInfo), busy);
        stepLine(5, 1, "gmu hold", text);
        if (reset > 1 || (hfi & 1) || init || tcm == 1 || busy) {
            verdict = "refused (gmu busy)";
        } else {
            mmioWrite(gmu.core, kSysReset, 1);
            barrier();
            if (mmioRead(gmu.core, kSysReset) != 1) {
                verdict = "refused (cm3 not held)";
            }
        }
    }
    if (!verdict && !mapWindow(gmu.smmu, kSmmu, kSmmuBytes, true)) {
        verdict = "refused (smmu unmapped)";
    }
    bool routed = false;
    if (!verdict) {
        id0 = mmioRead(gmu.smmu, 0x20);
        id1 = mmioRead(gmu.smmu, 0x24);
        id2 = mmioRead(gmu.smmu, 0x28);
        slots = id0 & 0xff;
        slot = slots;
        for (unsigned index = 0; index < slots; index++) {
            const uint32_t entry = mmioRead(gmu.smmu, kSmr + 4 * index);
            if (!(entry & kSmrValid)) {
                slot = slot == slots ? index : slot;
            } else if (!((kGmuSid ^ (entry & kSidMask)) & ~((entry >> 16) & kSidMask) & kSidMask)) {
                routed = true;
            }
        }
        smr = slot < slots ? mmioRead(gmu.smmu, kSmr + 4 * slot) : 0;
        s2cr = slot < slots ? mmioRead(gmu.smmu, kS2cr + 4 * slot) : 0;
        sgfsr = mmioRead(gmu.smmu, kSgfsr);
        const uint32_t irqs = gicEnabled(kIsEnabler22, kSmmuIrqs);
        snprintf(text, sizeof(text), "slot %u smr %08x s2cr %08x, sgfsr %08x", slot, smr, s2cr, sgfsr);
        stepLine(5, 2, "smmu bank", text);
        const uint32_t pages = 1u << (((id1 >> 28) & 7) + 1), stride = (id1 >> 31) ? 0x10000 : 0x1000;
        gmu.cb1 = (pages + kGmuBank) * stride;
        if (irqs == UINT32_MAX) {
            verdict = "refused (gicd unmapped)";
        } else if (routed) {
            verdict = "refused (sid 5 routed)";
        } else if (slot == slots) {
            verdict = "refused (no free slot)";
        } else if (irqs) {
            verdict = "refused (smmu irq enabled)";
        } else if ((id1 & 0xff) <= kGmuBank || gmu.cb1 > kSmmuBytes - 0x1000) {
            verdict = "refused (smmu layout)";
        } else {
            bankRead = true;
            if (mmioRead(gmu.smmu, gmu.cb1) & 1) {
                verdict = "refused (cb1 enabled)";
            }
        }
    }
    if (!verdict) {
        gmu.mmio = {gmu.smmu.base, kSmmuBytes};
        gmu.stream = {slot, static_cast<uint16_t>(kGmuSid)};
        ArmSmmu4KStreamResult streams = {};
        ArmSmmu4KStatus status = ArmSmmu4KBindMmio(&gmu.mmio, &gmu.io);
        if (status == ArmSmmu4KSuccess) {
            status = ArmSmmu4KCheckFaultedStreams(&gmu.io, &gmu.stream, 1, kGmuBank, &streams);
        }
        kitStatus = status;
        kitPhase = streams.phase;
        verdict = kitRefusal(status, check);
    }
    if (!verdict) {
        uint32_t total = 0;
        for (const auto &extent : kExtents) {
            total += extent.bytes;
        }
        snprintf(text, sizeof(text), "buffers %u bytes %08x, tables %u", (unsigned)kBuffers, total,
                 kTableBytes / kGpuPage);
        stepLine(5, 3, "gmu memory", text);
        verdict = memoryOn(gmu.buffers, kExtents, kBuffers, gmu.tables, kTableBytes, 32, gmu.tableConfig,
                           gmu.tableResult);
    }
    ArmSmmu4KContextImage image = {};
    if (!verdict) {
        gmu.context = {&gmu.tableConfig, nullptr, &gmu.tableResult, nullptr, id0, id2, 1, 1, 0, 1, 0};
        if (ArmSmmu4KEncodeContext(&gmu.context, &image) != ArmSmmu4KSuccess) {
            verdict = "refused (smmu layout)";
        }
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "ttbr0 %016llx tcr %08x mair %08x, actlr %08x, fsr %08x far %016llx",
                 (unsigned long long)image.ttbr0, image.tcr, image.mair0, mmioRead(gmu.smmu, gmu.cb1 + kCbActlr),
                 mmioRead(gmu.smmu, gmu.cb1 + kCbFsr), (unsigned long long)mmioRead64(gmu.smmu, gmu.cb1 + kCbFar));
        stepLine(5, 4, "cb1 program", text);
        programmed = true;
        mmioWrite(gmu.smmu, gmu.cb1 + kCbActlr, kActlr);
        barrier();
        ArmSmmu4KProgramResult result = {};
        const ArmSmmu4KStatus status = ArmSmmu4KProgramDisabledContext(&gmu.io, kGmuBank, &gmu.context, 100000,
                                                                       &result);
        kitStatus = status;
        kitPhase = result.phase;
        verdict = kitRefusal(status, program);
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "slot %u smr %08x s2cr %08x", slot, mmioRead(gmu.smmu, kSmr + 4 * slot),
                 mmioRead(gmu.smmu, kS2cr + 4 * slot));
        stepLine(5, 5, "sid route", text);
        ArmSmmu4KStreamResult result = {};
        const ArmSmmu4KStatus status = ArmSmmu4KAttachStreams(&gmu.io, &gmu.route, &gmu.stream, 1, kGmuBank,
                                                              &gmu.context, &result);
        kitStatus = status;
        kitPhase = result.phase;
        verdict = kitRefusal(status, attach);
        if (!verdict && ((mmioRead(gmu.smmu, gmu.cb1 + kCbFsr) & kFsrFault) || mmioRead(gmu.smmu, kSgfsr))) {
            verdict = "refused (gmu smmu fault)";
        }
    }
    if (gmu.smmu.base) {
        sgfsr = mmioRead(gmu.smmu, kSgfsr);
        smr = slot < slots ? mmioRead(gmu.smmu, kSmr + 4 * slot) : 0;
        s2cr = slot < slots ? mmioRead(gmu.smmu, kS2cr + 4 * slot) : 0;
    }
    if (bankRead) {
        sctlr = mmioRead(gmu.smmu, gmu.cb1);
        tcr = mmioRead(gmu.smmu, gmu.cb1 + kCbTcr);
        ttbr0 = mmioRead64(gmu.smmu, gmu.cb1 + kCbTtbr0);
        actlr = mmioRead(gmu.smmu, gmu.cb1 + kCbActlr);
        fsr = mmioRead(gmu.smmu, gmu.cb1 + kCbFsr);
        far = mmioRead64(gmu.smmu, gmu.cb1 + kCbFar);
    }
    if (verdict && !programmed) {
        gmuOff();
    }
    snprintf(fields, size, "cb1 %08x %08x %016llx, actlr %08x, slot %u smr %08x s2cr %08x, fsr %08x far %016llx "
             "sgfsr %08x, kit %u %u", sctlr, tcr, (unsigned long long)ttbr0, actlr, slot, smr, s2cr, fsr,
             (unsigned long long)far, sgfsr, kitStatus, kitPhase);
    return verdict ? verdict : "ok";
}

static voidpf inflateAlloc(voidpf, uInt items, uInt size)
{
    const size_t bytes = (size_t)items * size + 16;
    uint8_t *block = static_cast<uint8_t *>(IOMalloc(bytes));
    if (!block) {
        return Z_NULL;
    }
    memcpy(block, &bytes, sizeof(bytes));
    return block + 16;
}

static void inflateFree(voidpf, voidpf address)
{
    uint8_t *block = static_cast<uint8_t *>(address) - 16;
    size_t bytes = 0;
    memcpy(&bytes, block, sizeof(bytes));
    IOFree(block, bytes);
}

static bool inflateEntry(const uint8_t *packed, uint64_t packedBytes, uint8_t *data, uint32_t bytes)
{
    z_stream stream = {};
    stream.zalloc = inflateAlloc;
    stream.zfree = inflateFree;
    stream.next_in = const_cast<Bytef *>(packed);
    stream.avail_in = (uInt)packedBytes;
    stream.next_out = data;
    stream.avail_out = bytes;
    if (inflateInit(&stream) != Z_OK) {
        return false;
    }
    const int result = inflate(&stream, Z_FINISH);
    inflateEnd(&stream);
    return result == Z_STREAM_END && stream.total_out == bytes && !stream.avail_in;
}

static const char *firmwareRead(const uint8_t *addon, uint64_t bytes, uint32_t entries, const Pin &pin,
                                uint8_t *&out)
{
    uint64_t at = 24;
    for (uint32_t index = 0; index < entries; index++) {
        if (at > bytes || bytes - at < 24) {
            return pin.absent;
        }
        const uint32_t length = le32(addon + at), mode = le32(addon + at + 4);
        const uint64_t size = le64(addon + at + 8), packed = le64(addon + at + 16), name = at + 24;
        const uint64_t data = name + ((length + 7ull) & ~7ull);
        if (length < 2 || data > bytes || packed > bytes - data) {
            return pin.absent;
        }
        at = data + ((packed + 7) & ~7ull);
        if (length != pin.nameBytes || memcmp(addon + name, pin.name, pin.nameBytes) != 0) {
            continue;
        }
        if (mode != pin.mode || size != pin.bytes) {
            return pin.notPinned;
        }
        out = static_cast<uint8_t *>(IOMallocData(pin.bytes));
        if (!out) {
            return "refused (no memory)";
        }
        uint8_t digest[SHA256_DIGEST_LENGTH];
        char hex[2 * SHA256_DIGEST_LENGTH + 1] = {};
        if (inflateEntry(addon + data, packed, out, pin.bytes)) {
            SHA256_CTX hash;
            SHA256_Init(&hash);
            SHA256_Update(&hash, out, pin.bytes);
            SHA256_Final(digest, &hash);
            for (unsigned byte = 0; byte < SHA256_DIGEST_LENGTH; byte++) {
                snprintf(hex + 2 * byte, 3, "%02x", digest[byte]);
            }
        }
        if (strcmp(hex, pin.sha256) != 0) {
            IOFreeData(out, pin.bytes);
            out = nullptr;
            return pin.notPinned;
        }
        return nullptr;
    }
    return pin.absent;
}

static bool addonFind(const uint8_t *&addon, uint64_t &bytes, uint32_t &entries)
{
    const bool found = native_ram_block_gpu_addon(&addon, &bytes) && addon && bytes >= 24 &&
                       memcmp(addon, "NGPUADD2", 8) == 0 && le64(addon + 16) == bytes;
    entries = found ? le32(addon + 8) : 0;
    return found;
}

static bool firmwareBlocks(bool load)
{
    for (uint32_t at = 0; at < kFirmwareBytes;) {
        if (kFirmwareBytes - at < 16) {
            return false;
        }
        const uint32_t address = le32(gmu.firmware + at), bytes = le32(gmu.firmware + at + 4);
        const uint8_t *data = gmu.firmware + at + 16;
        if (bytes > kFirmwareBytes - at - 16) {
            return false;
        }
        at += 16 + bytes;
        if (!bytes) {
            continue;
        }
        const Target *target = nullptr;
        for (const auto &candidate : kTargets) {
            if (address >= candidate.base && (uint64_t)address + bytes <= (uint64_t)candidate.base + candidate.bytes) {
                target = &candidate;
                break;
            }
        }
        if (!target || (target->buffer < 0 && (address & 3))) {
            return false;
        }
        if (!load) {
            continue;
        }
        const uint32_t offset = address - target->base;
        if (target->buffer < 0) {
            for (uint32_t word = 0; word + 4 <= bytes; word += 4) {
                mmioWrite(gmu.core, target->tcm + offset + word, le32(data + word));
            }
            if (bytes & 3) {
                uint8_t tail[4] = {};
                memcpy(tail, data + (bytes & ~3u), bytes & 3);
                mmioWrite(gmu.core, target->tcm + offset + (bytes & ~3u), le32(tail));
            }
        } else {
            memcpy(gmu.buffers[target->buffer].cpu + offset, data, bytes);
        }
    }
    return true;
}

static void rscOn()
{
    mmioWrite(gmu.rscc, kRscStatus0, 1u << 24);
    mmioWrite(gmu.rscc, kRscSlaveId, 1);
    mmioWrite(gmu.rscc, kRscTcsData, 0);
    mmioWrite(gmu.rscc, kRscTcsAddr, 0);
    mmioWrite(gmu.rscc, kRscTcsData + 8, 0);
    mmioWrite(gmu.rscc, kRscTcsAddr + 8, 0);
    mmioWrite(gmu.rscc, kRscTcsData + 16, 0x80000021);
    mmioWrite(gmu.rscc, kRscTcsAddr + 16, 0);
    mmioWrite(gmu.rscc, kRscOverride, 0);
    mmioWrite(gmu.rscc, kRscSeqStart, 0x4520);
    mmioWrite(gmu.rscc, kRscMatchLo, 0x4510);
    mmioWrite(gmu.rscc, kRscMatchHi, 0x4514);
    for (unsigned word = 0; word < sizeof(kRscSequence) / sizeof(kRscSequence[0]); word++) {
        mmioWrite(gmu.rscc, kRscSeqMem + 4 * word, kRscSequence[word]);
    }
    mmioWrite(gmu.pdc, kPdcSeqStart, 0);
    mmioWrite(gmu.pdc, kPdcEnable, 0x80000001);
    barrier();
}

static void hfiTable()
{
    const uint32_t iova = kExtents[kHfi].iova;
    const uint32_t words[] = {0, 6 * 4 + 3 * 12 * 4, 6, 12, 3, 3,
                              1, iova + 0x1000, 10u << 8, 0x1000 >> 2, 0, 0, 1, 1, 1, 0, 0, 0,
                              1, iova + 0x2000, (10u << 8) | 1, 0x1000 >> 2, 0, 0, 1, 1, 1, 0, 0, 0,
                              1, iova + 0x3000, (10u << 8) | 2, 0x1000 >> 2, 0, 0, 1, 1, 1, 0, 0, 0};
    memcpy(gmu.buffers[kHfi].cpu, words, sizeof(words));
    barrier();
}

static void loadOn()
{
    mmioWrite(gmu.core, kFalNext, 1);
    mmioWrite(gmu.core, kFal, 1);
    mmioWrite(gmu.misc, kTcmRet, 1);
    firmwareBlocks(true);
    flush_dcache64(reinterpret_cast<addr64_t>(gmu.buffers[kIcache].cpu), kExtents[kIcache].bytes, false);
    barrier();
    mmioWrite(gmu.core, kInitResult, 0);
    mmioWrite(gmu.core, kBootConfig, 2);
    hfiTable();
    mmioWrite(gmu.core, kQtblAddr, kExtents[kHfi].iova);
    mmioWrite(gmu.core, kQtblInfo, 1);
    mmioWrite(gmu.core, kFenceRange, kFence);
    mmioWrite(gmu.core, kCm3Cfg, 0x4052);
    mmioWrite(gmu.core, kGeneral10, kChipId);
    mmioWrite(gmu.core, kGeneral8,
              (kExtents[kLog].iova & 0xfffff000u) | ((kExtents[kLog].bytes / kGpuPage - 1) & 0xff));
    barrier();
}

// The controller's processor out of its reset; false: its firmware did not say that it is ready.
static bool cm3Start(uint32_t version, uint32_t &init, uint32_t &elapsed)
{
    mmioWrite(gmu.core, kSysBusConfig, 1);
    mmioWrite(gmu.core, kIcacheConfig, 1);
    mmioWrite(gmu.core, kDcacheConfig, 1);
    const bool old = version <= 0x20010004;
    const uint32_t mask = old ? UINT32_MAX : 0x1ff, value = old ? 0xbabeface : 0x100;
    mmioWrite(gmu.core, kAoMask, UINT32_MAX);
    mmioWrite(gmu.core, kHostMask, UINT32_MAX);
    mmioWrite(gmu.core, kAoClear, UINT32_MAX);
    mmioWrite(gmu.core, kHostClear, UINT32_MAX);
    mmioWrite(gmu.core, kSysReset, 1);
    mmioWrite(gmu.core, kGeneral9, 0);
    barrier();
    mmioWrite(gmu.core, kSysReset, 0);
    barrier();
    for (unsigned waited = 0; ((init = mmioRead(gmu.core, kInitResult)) & mask) != value && waited < 100000;
         waited += 100) {
        IODelay(100);
        elapsed += 100;
    }
    return (init & mask) == value;
}

// Its message queues; false: they did not start.
static bool hfiOpen(uint32_t &status, uint32_t &elapsed)
{
    mmioWrite(gmu.core, kHfiInit, 1);
    barrier();
    for (unsigned waited = 0; !((status = mmioRead(gmu.core, kHfiStatus)) & 1) && waited < 10000; waited += 100) {
        IODelay(100);
        elapsed += 100;
    }
    return status & 1;
}

static const char *levelSix(Ladder &, char *fields, size_t size)
{
    char text[96];
    uint32_t version = 0, hfiVersion = 0, init = 0, status = 0, elapsed = 0, halt = 0, ack = 0;
    uint32_t early[5] = {}, late[5] = {};
    bool released = false, noInit = false, noStart = false;
    const uint8_t *addon = nullptr;
    uint64_t addonBytes = 0;
    uint32_t entries = 0;
    const bool found = addonFind(addon, addonBytes, entries);
    snprintf(text, sizeof(text), "addon %u bytes, entries %u", (unsigned)addonBytes, entries);
    stepLine(6, 1, "firmware", text);
    const char *verdict = found ? firmwareRead(addon, addonBytes, entries, kGmuPin, gmu.firmware) : kGmuPin.absent;
    if (!verdict && !firmwareBlocks(false)) {
        firmwareOff();
        verdict = "refused (firmware block)";
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "status0 %08x seq busy %08x", mmioRead(gmu.rscc, kRscStatus0),
                 mmioRead(gmu.rscc, kRscSeqBusy));
        stepLine(6, 2, "rscc", text);
        if (mapWindow(gmu.pdc, kGmuPdc, kPdcBytes, true)) {
            rscOn();
        } else {
            firmwareOff();
            verdict = "refused (pdc unmapped)";
        }
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "reset %08x tcm %08x init %08x", mmioRead(gmu.core, kSysReset),
                 mmioRead(gmu.misc, kTcmRet), mmioRead(gmu.core, kInitResult));
        stepLine(6, 3, "load", text);
        loadOn();
        firmwareOff();
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "qtbl %08x info %08x fence %08x cfg %08x", mmioRead(gmu.core, kQtblAddr),
                 mmioRead(gmu.core, kQtblInfo), mmioRead(gmu.core, kFenceRange), mmioRead(gmu.core, kCm3Cfg));
        stepLine(6, 4, "gbif", text);
        if (mapWindow(gmu.gbif, kGbifPage, kPage, true)) {
            halt = mmioRead(gmu.gbif, kGbifHalt);
            ack = mmioRead(gmu.gbif, kGbifHaltAck);
            for (uint32_t side = kQsbSide0; side <= kQsbSide3; side += 4) {
                mmioWrite(gmu.gbif, side, kQsbValue);
            }
            requestsFound = mmioRead(gmu.gbif, 0) >> 29;
            tb321fu_gpu_requests(true);
            (void)tb321fu_llcc_set(130);                          // the memory network serves the GPU's table walks first; without it the tablet stops
            printf("tb321fu gpu: requests under way, size %u found, now %08x\n", requestsFound, mmioRead(gmu.gbif, 0));
            barrier();
        } else {
            verdict = "refused (gbif unmapped)";
        }
    }
    uint32_t irqs = 0;
    if (!verdict) {
        version = mmioRead(gmu.core, kFwVersion);
        irqs = gicEnabled(kIsEnabler10, kGmuIrqs);
        snprintf(text, sizeof(text), "halt %08x ack %08x, side0 %08x side3 %08x, version %08x, gic %x", halt, ack,
                 mmioRead(gmu.gbif, kQsbSide0), mmioRead(gmu.gbif, kQsbSide3), version, irqs);
        stepLine(6, 5, "cm3 start", text);
        if (irqs == UINT32_MAX) {
            verdict = "refused (gicd unmapped)";
        } else if (irqs) {
            verdict = "refused (gmu irq enabled)";
        }
    }
    if (!verdict) {
        released = true;
        noInit = !cm3Start(version, init, elapsed);
    }
    if (released && !noInit) {
        snprintf(text, sizeof(text), "init %08x ao %08x info %08x", init, mmioRead(gmu.core, kAoStatus),
                 mmioRead(gmu.core, kHostInfo));
        stepLine(6, 6, "hfi start", text);
        noStart = !hfiOpen(status, elapsed);
    }
    if (released) {
        faultReads(early);
        IOSleep(ladderPause ? 1000 : 20);
        faultReads(late);
        hfiVersion = mmioRead(gmu.core, kHfiVersion);
        const bool smmuFault = (early[2] & kFsrFault) || early[4] || (late[2] & kFsrFault) || late[4];
        const bool gmuFault = (early[0] & kAoFaults) || (early[1] & kCm3Fault) || (late[0] & kAoFaults) ||
                              (late[1] & kCm3Fault);
        if (smmuFault) {
            verdict = "refused (gmu smmu fault)";
        } else if (gmuFault) {
            verdict = "refused (gmu fault)";
        } else if (noInit) {
            verdict = "refused (cm3 no init)";
        } else if (noStart) {
            verdict = "refused (hfi no start)";
        }
    }
    snprintf(fields, size, "fw %08x hfi %08x, init %08x status %08x, gmu %08x %08x, smmu %08x %08x %08x, 1 s gmu %08x "
             "%08x, smmu %08x %08x %08x, %u us", version, hfiVersion, init, status, early[0], early[1], early[2],
             early[3], early[4], late[0], late[1], late[2], late[3], late[4], elapsed);
    return verdict ? verdict : "ok";
}

static uint32_t hfiQueue(unsigned queue, unsigned word)
{
    return reinterpret_cast<volatile uint32_t *>(gmu.buffers[kHfi].cpu)[6 + 12 * queue + word];
}

static void hfiQueueSet(unsigned queue, unsigned word, uint32_t value)
{
    reinterpret_cast<volatile uint32_t *>(gmu.buffers[kHfi].cpu)[6 + 12 * queue + word] = value;
}

static volatile uint32_t *hfiData(unsigned queue)
{
    return reinterpret_cast<volatile uint32_t *>(gmu.buffers[kHfi].cpu + 0x1000 * (queue + 1));
}

static bool faulted(uint32_t *set)
{
    faultReads(set);
    return (set[2] & kFsrFault) || set[4] || (set[0] & kAoFaults) || (set[1] & kCm3Fault);
}

static void (*hfiWatch)(void);                                  // for the measurement of a change of speed (curveMeasure): called while the answer is awaited
static const char *hfiSend(uint32_t id, uint32_t *message, uint32_t dwords, uint32_t *set, unsigned pause = 100)
{
    const uint32_t seq = gmu.seq % 0xfff + 1;
    message[0] = seq << 20 | dwords << 8 | id;
    const uint32_t read = hfiQueue(0, 10), write = hfiQueue(0, 11);
    const uint32_t padded = (dwords + 3) & ~3u;
    if (((read - write - 1) & (kHfiQueueDwords - 1)) < padded) {
        return "refused (hfi queue full)";
    }
    volatile uint32_t *data = hfiData(0);
    for (uint32_t word = 0; word < padded; word++) {
        data[(write + word) & (kHfiQueueDwords - 1)] = word < dwords ? message[word] : 0xfafafafa;
    }
    barrier();
    hfiQueueSet(0, 11, (write + padded) & (kHfiQueueDwords - 1));
    barrier();
    gmu.seq = seq;
    mmioWrite(gmu.core, kHostSet, 1);
    for (unsigned polls = 0; polls < 1000000 / pause; polls++) {
        if (faulted(set)) {
            return "refused (hfi no ack)";
        }
        if (hfiWatch) {
            hfiWatch();
        }
        if (!(mmioRead(gmu.core, kHostInfo) & 1)) {
            IODelay(pause);
            continue;
        }
        mmioWrite(gmu.core, kHostClear, 1);
        barrier();
        const uint32_t head = hfiQueue(1, 10) & (kHfiQueueDwords - 1);
        if (head == (hfiQueue(1, 11) & (kHfiQueueDwords - 1))) {
            IODelay(pause);
            continue;
        }
        volatile uint32_t *reply = hfiData(1);
        uint32_t ack[kHfiAckDwords] = {};
        ack[0] = reply[head];
        const uint32_t size = (ack[0] >> 8) & 0xff;
        if (!size || size > kHfiAckDwords) {
            gmu.hfiError = ack[0];
            return "refused (hfi error)";
        }
        for (uint32_t word = 1; word < size; word++) {
            ack[word] = reply[(head + word) & (kHfiQueueDwords - 1)];
        }
        barrier();
        hfiQueueSet(1, 10, ((head + size + 3) & ~3u) & (kHfiQueueDwords - 1));
        if ((ack[0] & 0xff) == kHfiErrorId) {
            gmu.hfiError = ack[1];
            return "refused (hfi error)";
        }
        if ((ack[1] >> 20) != seq) {
            gmu.hfiError = ack[1];
            return "refused (hfi seqnum)";
        }
        gmu.hfiError = ack[2];
        if (ack[2]) {
            return "refused (hfi error)";
        }
        gmu.acks |= seq <= 32 ? 1u << (seq - 1) : 0;
        return nullptr;
    }
    return "refused (hfi no ack)";
}

static int findEntry(const uint8_t *db, size_t bytes, const char *name, uint16_t slave, Entry &entry)
{
    static const uint8_t magic[] = {0xdb, 0x30, 0x03, 0x0c};
    const size_t data = 144;
    if (bytes < data || memcmp(db + 4, magic, sizeof(magic)) != 0) {
        return -1;
    }
    char id[8] = {};
    strlcpy(id, name, sizeof(id));
    for (unsigned header = 0; header < 8; header++) {
        const uint8_t *rsc = db + 8 + 16 * header;
        if (!le16(rsc)) {
            break;
        }
        const size_t entries = data + le16(rsc + 2), aux = data + le16(rsc + 4), count = le16(rsc + 6);
        if (entries > bytes || count * 24 > bytes - entries) {
            return -1;
        }
        for (size_t index = 0; index < count; index++) {
            const uint8_t *found = db + entries + 24 * index;
            if (memcmp(found, id, sizeof(id)) != 0) {
                continue;
            }
            entry.address = le32(found + 16);
            entry.length = le16(found + 20);
            entry.aux = aux + le16(found + 22);
            const bool good = le16(rsc) == slave && ((entry.address >> 16) & 0xf) == slave && entry.aux <= bytes &&
                              entry.length <= bytes - entry.aux;
            return good ? 0 : -1;
        }
    }
    return 1;
}

static int readLevels(const uint8_t *db, size_t bytes, const char *name, Arc &arc)
{
    Entry entry = {};
    const int found = findEntry(db, bytes, name, kArcSlave, entry);
    if (found) {
        return found;
    }
    if (entry.length / 2 > kArcLevels) {
        return -1;
    }
    arc.address = entry.address;
    arc.count = static_cast<unsigned>(entry.length / 2);
    for (unsigned index = 0; index < arc.count; index++) {
        arc.levels[index] = le16(db + entry.aux + 2 * index);
    }
    while (arc.count && !arc.levels[arc.count - 1]) {
        arc.count--;
    }
    return arc.count ? 0 : -1;
}

static bool arcVote(const Arc &primary, const Arc &secondary, uint32_t level, uint32_t &vote)
{
    unsigned pindex = 0;
    while (pindex < primary.count && primary.levels[pindex] < level) {
        pindex++;
    }
    if (pindex == primary.count) {
        return false;
    }
    unsigned sindex = 0;
    while (sindex + 1 < secondary.count && secondary.levels[sindex] < primary.levels[pindex]) {
        sindex++;
    }
    vote = (uint32_t)primary.levels[pindex] << 16 | sindex << 8 | pindex;
    return true;
}

static bool bandwidthWord(uint32_t peak, uint32_t &word)
{
    unsigned index = 1;
    while (index < kBwLevels && kBandwidths[index] != peak) {
        index++;
    }
    if (index == kBwLevels) {
        return false;
    }
    uint64_t ab = (uint64_t)peak * kAbShare / 100 * kMaxAbVote / kBandwidths[kBwLevels - 1];
    ab = ab < 1 ? 1 : ab > kMaxAbVote ? kMaxAbVote : ab;
    word = (uint32_t)ab << 16 | kAbEnable | index;
    return true;
}

static uint32_t bcmCommand(bool commit, bool valid, uint32_t x, uint32_t y)
{
    return (commit ? 1u << 30 : 0) | (valid ? 1u << 29 : 0) | (x & 0x3fff) << 14 | (y & 0x3fff);
}

static const char *buildVotes(const uint8_t *db, size_t bytes, Votes &votes)
{
    Arc gfx = {}, sec = {}, cx = {}, mx = {};
    if (readLevels(db, bytes, "gfx.lvl", gfx) || readLevels(db, bytes, "cx.lvl", cx) ||
        readLevels(db, bytes, "mx.lvl", mx)) {
        return "refused (gfx.lvl absent)";
    }
    const int gmxc = readLevels(db, bytes, "gmxc.lvl", sec);
    if (gmxc < 0) {
        return "refused (gfx.lvl absent)";
    }
    if (gmxc > 0) {
        sec = mx;
    }
    votes.gfx = gfx.count;
    votes.sec = sec.count;
    votes.cx = cx.count;
    for (unsigned index = 0; index < kGpuLevels; index++) {
        if (!arcVote(gfx, sec, kGpuOpp[index][1], votes.gx[index])) {
            return "refused (vote no level)";
        }
    }
    for (unsigned index = 0; index < kGmuLevels; index++) {
        if (!arcVote(cx, mx, kGmuOpp[index][1], votes.cxVotes[index])) {
            return "refused (vote no level)";
        }
    }
    static const char *const names[kBcms] = {"SH0", "MC0", "ACV", "CN0"};
    uint32_t unit[kBcms] = {}, width[kBcms] = {}, vcd[kBcms] = {};
    for (unsigned index = 0; index < kBcms; index++) {
        Entry entry = {};
        if (findEntry(db, bytes, names[index], kBcmSlave, entry) || entry.length < 8) {
            return "refused (bcm absent)";
        }
        votes.bcm[index] = entry.address;
        unit[index] = le32(db + entry.aux);
        width[index] = le16(db + entry.aux + 4);
        vcd[index] = db[entry.aux + 6];
        if (index < kAcv && !unit[index]) {
            return "refused (bcm absent)";
        }
    }
    for (unsigned level = 0; level < kBwLevels; level++) {
        for (unsigned index = 0; index < kDdrBcms; index++) {
            const bool commit = index + 1 == kDdrBcms || vcd[index] != vcd[index + 1];
            const uint64_t bw = kBandwidths[level];
            uint32_t &word = votes.ddr[level][index];
            if (!bw) {
                word = bcmCommand(commit, false, 0, 0);
            } else if (index == kAcv) {
                word = bcmCommand(commit, true, 0, bw >= kPerfmodeBw ? kPerfmode : 0);
            } else {
                uint64_t peak = bw * width[index] / kBusWidths[index];
                peak = peak * 1000 / unit[index];
                const uint32_t vote = peak < 1 ? 1 : peak > 0x3fff ? 0x3fff : (uint32_t)peak;
                word = bcmCommand(commit, true, vote, vote);
            }
        }
    }
    return nullptr;
}

static bool gxWords(uint32_t &status, uint32_t &gdscr, uint32_t &fence)
{
    Window cc = {};
    const bool mapped = mapWindow(cc, kGpuCc, kGpuCcBytes, false);
    status = mmioRead(gmu.core, kSptprac);
    gdscr = mapped ? mmioRead(cc, kGxCfgGdscr) : UINT32_MAX;
    unmapWindow(cc);
    fence = mmioRead(gmu.core, kFenceCtrl);
    return mapped;
}

static bool portFailure(const char *verdict)
{
    static const char *const failures[] = {"refused (cmd-db unmapped)",    "refused (hfi queue full)",
                                           "refused (gpucc unmapped)",     "refused (gicd unmapped)",
                                           "refused (gpu unmapped)",       "refused (no memory)",
                                           "refused (tables)",             "refused (smmu layout)",
                                           "refused (smmu io)",            "refused (sqe absent)",
                                           "refused (sqe not pinned)",     "refused (gpu smmu fault)",
                                           "refused (gmu smmu fault)",     "refused (zap absent)",
                                           "refused (zap not pinned)",     "refused (zap format)",
                                           "refused (zap unmapped)",       "refused (zap readback)",
                                           "refused (rsc unmapped)",       "refused (bcm word)",
                                           "refused (tcs0 readback)",      "refused (gpu vm)",
                                           "refused (ring rptr)",          "refused (ring attach)",
                                           "refused (cp init base)",       "refused (cp init)",
                                           "refused (secure mode submit)", "refused (gpu level)",
                                           "refused (gpu bandwidth)"};
    for (const char *failure : failures) {
        if (verdict && !strcmp(verdict, failure)) {
            return true;
        }
    }
    return false;
}

// The tables of speeds and the start, as the controller wants them after every reset.
static uint32_t keptPerf[kPerfDwords], keptBw[kBwDwords];
static void acdOn(uint32_t *set)
{
    uint32_t feature[4] = {0, kFeatureAcd, 1, 0}, acd[37] = {0, 1, ((1u << kGpuLevels) - 1) & ~1u, 1, kGpuLevels - 1};
    memcpy(acd + 5, kAcd, sizeof(kAcd));
    const char *answer = hfiSend(kHfiFeature, feature, 4, set);
    answer = answer ? answer : hfiSend(kHfiAcd, acd, 37, set);
    gpuAcd = !answer;
    printf("tb321fu gpu: adaptive clock %s, error %08x\n", answer ? answer : "on", gmu.hfiError);
}

// The request to keep the core on, and its answer; false: none came.
static bool oobTake(uint32_t &info, uint32_t &elapsed, uint32_t *set)
{
    mmioWrite(gmu.core, kHostSet, kOobSet);
    bool acked = false;
    for (; elapsed < 10000 && !faulted(set); elapsed += 100) {
        if ((info = mmioRead(gmu.core, kHostInfo)) & kOobAck) {
            acked = true;
            break;
        }
        IODelay(100);
    }
    mmioWrite(gmu.core, kHostClear, kOobAck);
    gmu.oobHeld = acked;
    return acked;
}

static const char *levelSeven(Ladder &, char *fields, size_t size)
{
    char text[128];
    uint32_t set[5] = {}, info = 0, elapsed = 0, status = 0, gdscr = 0, fence = 0;
    Votes votes = {};
    Window db = {};
    uint8_t *copy = mapWindow(db, kCmdDb, kCmdDbBytes, false) ? static_cast<uint8_t *>(IOMallocData(kCmdDbBytes))
                                                              : nullptr;
    const char *verdict = copy ? nullptr : "refused (cmd-db unmapped)";
    if (copy) {
        for (uint32_t offset = 0; offset < kCmdDbBytes; offset += sizeof(uint32_t)) {
            const uint32_t word = mmioRead(db, offset);
            memcpy(copy + offset, &word, sizeof(word));
        }
        verdict = buildVotes(copy, kCmdDbBytes, votes);
        IOFreeData(copy, kCmdDbBytes);
    }
    unmapWindow(db);
    bool reads = false;
    if (!verdict) {
        snprintf(text, sizeof(text), "gfx %u sec %u cx %u, bcm %05x %05x %05x %05x, vote %08x", votes.gfx, votes.sec,
                 votes.cx, votes.bcm[0], votes.bcm[1], votes.bcm[2], votes.bcm[3], votes.gx[1]);
        stepLine(7, 1, "cmd-db votes", text);
        snprintf(text, sizeof(text), "perf %u %u, bw %u, queue %08x %08x", kGpuLevels, kGmuLevels, kBwLevels,
                 hfiQueue(0, 10), hfiQueue(0, 11));
        stepLine(7, 2, "hfi tables", text);
        reads = true;
        uint32_t perf[kPerfDwords] = {0, kGpuLevels, kGmuLevels};
        for (unsigned index = 0; index < kGpuLevels; index++) {
            perf[3 + 3 * index] = votes.gx[index];
            perf[4 + 3 * index] = UINT32_MAX;
            perf[5 + 3 * index] = kGpuOpp[index][0];
        }
        for (unsigned index = 0; index < kGmuLevels; index++) {
            perf[51 + 2 * index] = votes.cxVotes[index];
            perf[52 + 2 * index] = kGmuOpp[index][0];
        }
        memcpy(keptPerf, perf, sizeof(perf));
        verdict = hfiSend(kHfiPerfTable, perf, kPerfDwords, set);
    }
    if (!verdict) {
        uint32_t bw[kBwDwords] = {0, kBwLevels, 1, kDdrBcms, 1};
        for (unsigned index = 0; index < kDdrBcms; index++) {
            bw[5] |= (votes.ddr[0][index] & (1u << 30)) ? 1u << index : 0;
            bw[24 + index] = votes.bcm[index];
        }
        bw[6] = votes.bcm[kBcms - 1];
        bw[12] = bcmCommand(true, false, 0, 0);
        bw[18] = bcmCommand(true, true, 0, 1);
        for (unsigned level = 0; level < kBwLevels; level++) {
            for (unsigned index = 0; index < kDdrBcms; index++) {
                bw[32 + 8 * level + index] = votes.ddr[level][index];
            }
        }
        memcpy(keptBw, bw, sizeof(bw));
        verdict = hfiSend(kHfiBwTable, bw, kBwDwords, set);
    }
    if (!verdict && tb321fu_aoss_acd) {
        acdOn(set);
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "acks %04x seq %u", gmu.acks, gmu.seq);
        stepLine(7, 3, "hfi start", text);
        uint32_t start[2] = {0, 0};
        verdict = hfiSend(kHfiCoreFwStart, start, 2, set);
        if (!verdict) {
            verdict = hfiSend(kHfiStart, start, 1, set);
        }
    }
    if (!verdict) {
        unsigned row = 1;
        PE_parse_boot_argn("tb321fu-gpu-level", &row, sizeof(row));
        uint32_t word = 0;
        if (!row || row >= kGpuLevels) {
            verdict = "refused (gpu level)";
        } else if (!bandwidthWord(kGpuOpp[row][2], word)) {
            verdict = "refused (gpu bandwidth)";
        } else {
            snprintf(text, sizeof(text), "level %u bw %08x, vote %08x", row, word, votes.gx[row]);
            stepLine(7, 4, "perf vote", text);
            native_gpu_dcvs[1] = row;
            uint32_t vote[4] = {0, 1, row, word};
            verdict = hfiSend(kHfiPerfVote, vote, 4, set);
        }
    }
    if (!verdict) {
        info = mmioRead(gmu.core, kHostInfo);
        const bool mapped = gxWords(status, gdscr, fence);
        snprintf(text, sizeof(text), "info %08x status %08x gdscr %08x fence %08x", info, status, gdscr, fence);
        stepLine(7, 5, "gx on", text);
        if (!mapped) {
            verdict = "refused (gpucc unmapped)";
        } else if (info & kOobAck) {
            verdict = "refused (gx oob stale)";
        } else {
            const bool acked = oobTake(info, elapsed, set);
            const bool again = gxWords(status, gdscr, fence);
            if (!again) {
                verdict = "refused (gpucc unmapped)";
            } else if (!acked) {
                verdict = "refused (gx oob no ack)";
            } else if ((status & kGxOff) || gdscr == UINT32_MAX || !(gdscr & kGdscDone)) {
                verdict = "refused (gx off)";
            } else if (fence) {
                verdict = "refused (fence closed)";
            }
        }
    }
    if (reads) {
        faultReads(set);
        if ((set[2] & kFsrFault) || set[4]) {
            verdict = "refused (gmu smmu fault)";
        } else if (!portFailure(verdict) && ((set[0] & kAoFaults) || (set[1] & kCm3Fault))) {
            verdict = "refused (gmu fault)";
        }
        if (verdict) {
            oobClear();
        }
    }
    snprintf(fields, size, "acks %04x seq %u err %08x, oob %08x %u us, gx %08x gdscr %08x fence %08x, gmu %08x %08x, "
             "smmu %08x %08x %08x", gmu.acks, gmu.seq, gmu.hfiError, info, elapsed, status, gdscr, fence, set[0],
             set[1], set[2], set[3], set[4]);
    return verdict ? verdict : "ok";
}

struct Smc {
    uint64_t x0, x1;
};

static Smc smcOnce(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t &a6)
{
    uint64_t regs[8] = {a0, a1, a2, a3, a4, a5, a6, 0};
    __asm__ volatile("ldp x0, x1, [%0]\n"
                     "ldp x2, x3, [%0, #16]\n"
                     "ldp x4, x5, [%0, #32]\n"
                     "ldp x6, x7, [%0, #48]\n"
                     "smc #0\n"
                     "stp x0, x1, [%0]\n"
                     "str x6, [%0, #48]"
                     :
                     : "r"(regs)
                     : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14",
                       "x15", "x16", "x17", "memory");
    a6 = regs[6];
    return {regs[0], regs[1]};
}

static int64_t smcCall(uint64_t function, uint64_t arguments, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5,
                       uint64_t &result)
{
    for (unsigned retries = 0;; retries++) {
        uint64_t cookie = 0, first = function;
        Smc answer = {};
        const uint64_t began = mach_absolute_time();
        // PAS_INIT_IMAGE hashes and authenticates the zap in TrustZone, which can take many
        // interrupted resumes. Bound by wall time rather than an attempt count.
        bool interrupted = false;
        for (unsigned resumes = 0;; resumes++) {
            answer = smcOnce(first, arguments, a2, a3, a4, a5, cookie);
            first = kScmInterrupted;
            if (answer.x0 != kScmInterrupted) {
                break;
            }
            if ((resumes & 0x3f) == 0x3f) {
                IOSleep(1);
            }
            uint64_t waited = 0;
            absolutetime_to_nanoseconds(mach_absolute_time() - began, &waited);
            if (waited >= kScmInterruptedWaitNs) {
                interrupted = true;
                break;
            }
        }
        if (interrupted) {
            result = answer.x1;
            return static_cast<int64_t>(kScmBusy);
        }
        if (static_cast<int64_t>(answer.x0) == kScmBusy && retries <= 20) {
            IOSleep(30);
            continue;
        }
        result = answer.x1;
        return static_cast<int64_t>(answer.x0);
    }
}

static void gpuWrite64(uint32_t reg, uint64_t value)
{
    gpuWrite(reg, static_cast<uint32_t>(value));
    gpuWrite(reg + 1, static_cast<uint32_t>(value >> 32));
}

static void gpuInit(uint32_t &p2s)
{
    mmioWrite(gmu.gbif, kGbifHalt, 0);
    mmioRead(gmu.gbif, kGbifHalt);
    gpuWrite(kRRbbmGbifHalt, 0);
    gpuRead(kRRbbmGbifHalt);
    gpuWrite(kRTsbCntl, 0);
    gpuWrite64(kRTsbBase, 0);
    gpuWrite(kRTsbSize, 0);
    mmioWrite(gmu.core, kCgcMode, 0x00020202);
    mmioWrite(gmu.core, kCgcDelay, 0x10111);
    mmioWrite(gmu.core, kCgcHyst, 0x5555);
    gpuWrite(kRClockGlobal, 1);
    gpuWrite(kRCgcLoad, 1);
    gpuWrite(kRCgcTrig, 1);
    for (unsigned polls = 0; polls <= 10 && !((p2s = gpuRead(kRCgcStatus)) & 1); polls++) {
        IODelay(1);
    }
    if (p2s & 1) {
        gpuWrite(kRClockGlobal, 0);
    }
    gpuWrite(kRQos, 0x2120212);
    gpuWrite(kRUcheGbif, 0x10240e0);
    gpuWrite(kRBusyMasked, 0xffffffff);
    gpuWrite64(kRTrapBase, kTrapBase);
    gpuWrite64(kRWriteThru, kTrapBase);
    gpuWrite64(kRGmemMin, 0x1000000);
    gpuWrite64(kRGmemMax, 0x12fffff);
    gpuWrite(kRCacheWays, 1u << 23);
    gpuWrite(kRCpAhb, 1);
    gpuWrite(kRPerfCntl, 1);
    mmioWrite(gmu.core, kPowerSelect1, 4);
    gpuWrite(kRCpSel, 0);
    gpuWrite(kRRbNc, 0x816);
    gpuWrite(kRTpl1Nc, 0x6);
    gpuWrite(kRSpNc, 0x26);
    for (uint32_t pipe = 1; pipe <= 2; pipe++) {
        gpuWrite(kRAperture, pipe << 12);
        gpuWrite(kRGrasNc, 0x60);
    }
    gpuWrite(kRAperture, 0);
    gpuWrite(kRUcheMode, 0x600000);
    gpuWrite(kRRbbmNc, 1);
    gpuWrite(kRHangCntl, 0x40cfffff);
    gpuWrite(kRClientPf, 0x81);
    mmioWrite(gmu.core, kCxBusyMask, 0xff000000);
    mmioWrite(gmu.core, kPowerSelect0, (mmioRead(gmu.core, kPowerSelect0) & ~0xffu) | 0x20);
    mmioWrite(gmu.core, kPowerEnable, 1);
    gpuWrite(kRProtectCntl, 0xb);
    for (unsigned index = 0; index + 1 < sizeof(kProtect) / sizeof(kProtect[0]); index++) {
        if (kProtect[index]) {
            gpuWrite(kRProtect + index, kProtect[index]);
        }
    }
    gpuWrite(kRProtect + 47, kProtect[47]);
    gpuWrite(kRCmdqConfig, 0x6690e);
    gpuWrite(kRApriv, 0x6f);
    gpuWrite(kRBvApriv, 0xf);
    gpuWrite(kRLpacApriv, 0xf);
    gpuWrite(kRRbCmpEco, gpuRead(kRRbCmpEco) | 1u << 19);
    gpuWrite(kRTpl1Eco, 0xc0700);
    gpuWrite(kRIntMask, 0);
    barrier();
}

static void pwrupList()
{
    volatile uint32_t *list = reinterpret_cast<volatile uint32_t *>(gmu.cp[kPwrup]);
    const unsigned ifpc = sizeof(kIfpcRegs) / sizeof(kIfpcRegs[0]), pwrup = sizeof(kPwrupRegs) / sizeof(kPwrupRegs[0]);
    list[0] = 0;
    list[1] = 0;
    list[2] = 0;
    list[3] = ifpc | pwrup << 8 | 2u << 16;
    unsigned at = 4;
    for (unsigned index = 0; index < ifpc; index++) {
        list[at++] = kIfpcRegs[index];
        list[at++] = gpuRead(kIfpcRegs[index]);
    }
    for (unsigned index = 0; index < pwrup; index++) {
        list[at++] = kPwrupRegs[index];
        list[at++] = gpuRead(kPwrupRegs[index]);
    }
    for (uint32_t pipe = 1; pipe <= 2; pipe++) {
        gpuWrite(kRAperture, pipe << 12);
        list[at++] = pipe << 12;
        list[at++] = kRGrasNc;
        list[at++] = gpuRead(kRGrasNc);
    }
    gpuWrite(kRAperture, 0);
    barrier();
}

static void wptrFenced(uint32_t value)
{
    for (unsigned window = 0; window < 2; window++) {
        gpuWrite(kRRbWptr, value);
        barrier();
        for (unsigned waited = 0; waited < 1000; waited += 10) {
            if (!(mmioRead(gmu.core, kFenceStatus) & 1)) {
                return;
            }
            IODelay(10);
            gpuWrite(kRRbWptr, value);
            barrier();
        }
    }
}

static bool cpIdle(uint32_t rptr, uint32_t &elapsed)
{
    volatile uint32_t *shadow = reinterpret_cast<volatile uint32_t *>(gmu.cp[kShadow]);
    for (unsigned waited = 0; shadow[0] != rptr; waited += 100, elapsed += 100) {
        if (waited >= 1000000) {
            return false;
        }
        IODelay(100);
    }
    for (unsigned waited = 0; mmioRead(gmu.core, kCxBusyStatus) & (1u << 23); waited += 100, elapsed += 100) {
        if (waited >= 1000000) {
            return false;
        }
        IODelay(100);
    }
    for (unsigned waited = 0; gpuRead(kRStatus) & ~1u; waited += 100, elapsed += 100) {
        if (waited >= 1000000) {
            return false;
        }
        IODelay(100);
    }
    return true;
}

static const char *sqeLoad()
{
    const uint8_t *addon = nullptr;
    uint64_t addonBytes = 0;
    uint32_t entries = 0;
    uint8_t *sqe = nullptr;
    const char *verdict = addonFind(addon, addonBytes, entries) ? firmwareRead(addon, addonBytes, entries, kSqePin, sqe)
                                                                : kSqePin.absent;
    if (!verdict) {
        memcpy(gmu.cp[kSqe], sqe + 4, kSqeBytes - 4);
        flush_dcache64(reinterpret_cast<addr64_t>(gmu.cp[kSqe]), kSqeBytes - 4, false);
        barrier();
    }
    if (sqe) {
        IOFreeData(sqe, kSqeBytes);
    }
    return verdict;
}

static void curveJob(void);
static int ringWrite(void *, uint32_t reg, uint32_t value)
{
    if (reg == kRRbWptr) {
        curveJob();                                             // before the job itself, so that the clock is already on its way
        wptrFenced(value);
    } else {
        gpuWrite(reg, value);
    }
    return 0;
}

static int ringRead(void *, uint32_t reg, uint32_t *value)
{
    *value = gpuRead(reg);
    return 0;
}

static int ringBarrier(void *)
{
    barrier();
    return 0;
}

static int ringPublish(void *, const volatile uint32_t *, size_t)
{
    __asm__ volatile("dsb oshst" ::: "memory");
    return 0;
}

static int ringAcquire(void *, volatile uint32_t *, size_t)
{
    __asm__ volatile("dmb oshld" ::: "memory");
    return 0;
}

static const NativeAdrenoRingIo kRingIo = {nullptr, ringWrite, ringRead, ringBarrier, nullptr, nullptr};
static const NativeAdrenoRingCache kRingCache = {nullptr, ringPublish, ringAcquire};

static const char *contextOn(const unsigned *slots, NativeAdrenoGmuContextReport &report)
{
    static const KitWords program = {"refused (cb0 enabled)", "refused (sid 0 routed)", "refused (cb0 readback)",
                                     "refused (cb0 fault)"};
    static const KitWords attach = {"refused (smmu busy)", "refused (sid 0 routed)", "refused (route readback)",
                                    "refused (cb0 fault)"};
    const IOReturn status = NativeAdrenoGpuContextBringup(gmu.smmu.base, kSmmuBytes, 0, kCpAsid, slots[0], 0, slots[1],
                                                          1, nullptr, &report);
    const char *verdict = nullptr;
    if (status) {
        switch (report.step) {
        case NativeAdrenoGpuContext::Prepare:
            return "refused (tables)";
        case NativeAdrenoGpuContext::Program:
            verdict = kitRefusal(static_cast<ArmSmmu4KStatus>(report.program_status), program);
            return verdict ? verdict : "refused (smmu layout)";
        case NativeAdrenoGpuContext::Attach:
            verdict = kitRefusal(static_cast<ArmSmmu4KStatus>(report.route_status), attach);
            return verdict ? verdict : "refused (smmu layout)";
        case NativeAdrenoGpuContext::VmAttach:
        case NativeAdrenoGpuContext::Map:
            return "refused (gpu vm)";
        default:
            if (!report.output_bits) {
                return status == kIOReturnIOError ? "refused (smmu io)" : "refused (smmu layout)";
            }
            return "refused (no memory)";
        }
    }
    NativeAdrenoGpuContext *context = NativeAdrenoGpuContextObject();
    if (!context || context->inputBits() != kCpInputBits || report.output_bits != kCpOutputBits) {
        return "refused (smmu layout)";
    }
    for (unsigned index = 0; index < kCpBuffers; index++) {
        const NativeAdrenoMemory &buffer = context->buffer(index);
        gmu.cp[index] = static_cast<uint8_t *>(buffer.mapping());
        if (!gmu.cp[index] || buffer.bytes() != kCpBytes[index]) {
            return "refused (gpu vm)";
        }
    }
    return nullptr;
}

static const char *levelEight(Ladder &, char *fields, size_t size)
{
    static const KitWords check = {"refused (smmu busy)", "refused (sid 0 routed)", "refused (smmu policy)",
                                   "refused (gmu smmu fault)"};
    char text[128], aperture[3][24] = {"none", "none", "none"};
    uint32_t slots[2] = {}, s2cr[2] = {}, sgfsr = 0, gic = 0, p2s = 0, elapsed = 0, status = 0, gdscr = 0, fence = 0;
    uint64_t result = 0;
    bool idle = true;
    NativeAdrenoGmuContextReport report = {};
    gmu.aperture[0] = 0;
    gmu.aperture[1] = UINT32_MAX;
    const uint32_t layout = mmioRead(gmu.smmu, 0x24);
    gmu.cb0 = (1u << (((layout >> 28) & 7) + 1)) * ((layout >> 31) ? 0x10000 : 0x1000);
    snprintf(text, sizeof(text), "fuse %08x", mmioRead(gmu.misc, kSwFuse));
    stepLine(8, 1, "gpu scm", text);
    const int64_t scm = smcCall(kScmGpuInitRegs, 1, kGpuInitRegs, 0, 0, 0, result);
    const char *verdict = scm ? "refused (scm init regs)" : nullptr;
    gmu.scmDead = scm != 0;
    if (!verdict) {
        const uint32_t id0 = mmioRead(gmu.smmu, 0x20), id1 = mmioRead(gmu.smmu, 0x24);
        const unsigned count = id0 & 0xff;
        unsigned found = 0;
        bool routed = false;
        for (unsigned index = 0; index < count; index++) {
            const uint32_t entry = mmioRead(gmu.smmu, kSmr + 4 * index);
            if (!(entry & kSmrValid)) {
                if (found < 2) {
                    slots[found++] = index;
                }
                continue;
            }
            for (uint32_t sid = 0; sid <= 1; sid++) {
                routed |= !((sid ^ (entry & kSidMask)) & ~((entry >> 16) & kSidMask) & kSidMask);
            }
        }
        for (unsigned index = 0; index < found; index++) {
            s2cr[index] = mmioRead(gmu.smmu, kS2cr + 4 * slots[index]);
        }
        sgfsr = mmioRead(gmu.smmu, kSgfsr);
        const uint32_t bank = gicEnabled(kIsEnabler22, kCb0Irq), cp = gicEnabled(kIsEnabler10, kGpuIrq);
        gic = bank == UINT32_MAX || cp == UINT32_MAX ? UINT32_MAX : bank | cp;
        snprintf(text, sizeof(text), "scm %d fuse %08x, slots %u %u s2cr %08x %08x, sgfsr %08x, gic %x", (int)scm,
                 mmioRead(gmu.misc, kSwFuse), slots[0], slots[1], s2cr[0], s2cr[1], sgfsr, gic);
        stepLine(8, 2, "gpu bank", text);
        if (gic == UINT32_MAX) {
            verdict = "refused (gicd unmapped)";
        } else if (routed) {
            verdict = "refused (sid 0 routed)";
        } else if (found < 2) {
            verdict = "refused (no free slot)";
        } else if (bank) {
            verdict = "refused (smmu irq enabled)";
        } else if (cp) {
            verdict = "refused (gpu irq enabled)";
        } else if (!(id1 & 0xff) || gmu.cb0 > kSmmuBytes - 0x1000) {
            verdict = "refused (smmu layout)";
        } else if (mmioRead(gmu.smmu, gmu.cb0) & 1) {
            verdict = "refused (cb0 enabled)";
        }
        if (!verdict) {
            gmu.cpStreams[0] = {slots[0], 0};
            gmu.cpStreams[1] = {slots[1], 1};
            ArmSmmu4KStreamResult streams = {};
            verdict = kitRefusal(ArmSmmu4KCheckFaultedStreams(&gmu.io, gmu.cpStreams, 2, 0, &streams), check);
        }
        if (!verdict) {
            mmioWrite(gmu.smmu, gmu.cb0 + kCbActlr, kActlr);
            barrier();
            verdict = contextOn(slots, report);
        }
    }
    if (!verdict && (mmioRead(gmu.core, kSptprac) & kGxOff)) {
        verdict = "refused (gx off)";
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "gx %08x, gbif %08x %08x, ctx %u %u %u", mmioRead(gmu.core, kSptprac),
                 mmioRead(gmu.gbif, kGbifHalt), mmioRead(gmu.gbif, kGbifHaltAck), report.spans,
                 NativeAdrenoGpuContextInputBits(), report.output_bits);
        stepLine(8, 3, "gpu init", text);
        if (!mapWindow(gmu.gpu, kGpu, kGpuBytes, true)) {
            verdict = "refused (gpu unmapped)";
        } else {
            gpuInit(p2s);
            if (!gmu.scmDead) {
                const int64_t available = smcCall(kScmIsAvailable, 1, kScmApertureCall, 0, 0, 0, result);
                snprintf(aperture[0], sizeof(aperture[0]), "%d", (int)available);
                snprintf(aperture[1], sizeof(aperture[1]), "%u", (unsigned)result);
                gmu.scmDead = available != 0;
                gmu.aperture[0] = !available && result == 1;
                if (!available && result) {
                    const int64_t applied = smcCall(kScmApertureCall | kScmSmc64, 4, 0xffff0000, 0xffffffff,
                                                    0xffffffff, 0xffffffff, result);
                    snprintf(aperture[2], sizeof(aperture[2]), "%d", (int)applied);
                    gmu.aperture[1] = static_cast<uint32_t>(applied);
                    gmu.scmDead = applied != 0;
                }
            }
        }
    }
    if (!verdict && (mmioRead(gmu.core, kSptprac) & kGxOff)) {
        verdict = "refused (gx off)";
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "gx %08x, sqe %u bytes, ring %08x rptr %08x, p2s %08x, aperture %s %s %s",
                 mmioRead(gmu.core, kSptprac), kSqeBytes, static_cast<uint32_t>(GpuRingIova),
                 static_cast<uint32_t>(GpuMemptrsIova), p2s, aperture[0], aperture[1], aperture[2]);
        stepLine(8, 4, "sqe", text);
        verdict = sqeLoad();
    }
    if (!verdict) {
        gpuWrite64(kRSqeBase, GpuSqeIova);
        const IOReturn ringStatus = cpRing.attach(&kRingIo, &kRingCache, gmu.cp[kRing], GpuRingBytes, GpuRingIova,
                                                  gmu.cp[kShadow], GpuPageBytes, GpuMemptrsIova);
        if (ringStatus == kIOReturnIOError) {
            verdict = "refused (ring rptr)";
        } else if (ringStatus) {
            verdict = "refused (ring attach)";
        }
    }
    if (!verdict) {
        gpuWrite64(kRBvRptrAddr, GpuMemptrsIova + 8);
        gpuWrite(kRSqeCntl, 1);
        barrier();
        gmu.cpStarted = true;
    }
    if (!verdict && (mmioRead(gmu.core, kSptprac) & kGxOff)) {
        verdict = "refused (gx off)";
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "gx %08x, rptr %08x wptr %08x, status %08x int %08x", mmioRead(gmu.core, kSptprac),
                 gpuRead(kRRbRptr), gpuRead(kRRbWptr), gpuRead(kRStatus), gpuRead(kRIntStatus));
        stepLine(8, 5, "cp init", text);
        pwrupList();
        NativeAdrenoCpInit init;
        const NativeAdrenoCpInitConfig config = {GpuSqeIova, GpuPwrupIova, 1};
        uint32_t unfenced = 0;
        if (init.run(&kRingIo, &cpRing, &config, &unfenced, false)) {
            const uint64_t base = (uint64_t)gpuRead(kRSqeBase + 1) << 32 | gpuRead(kRSqeBase);
            verdict = base != GpuSqeIova ? "refused (cp init base)" : "refused (cp init)";
        } else {
            idle = cpIdle(kCpInitDwords, elapsed);
        }
    }
    uint32_t set[5] = {};
    if (!gxWords(status, gdscr, fence) && !portFailure(verdict)) {
        verdict = "refused (gpucc unmapped)";
    }
    faultReads(set);
    snprintf(text, sizeof(text), "gx %08x %08x %08x, gmu %08x %08x, cb1 %08x", status, gdscr, fence, set[0], set[1],
             set[2]);
    stepLine(8, 6, "after", text);
    // cb0 is read only once the layout check above took it, as level five reads cb1 under bankRead.
    const bool cb0Read = gmu.cb0 <= kSmmuBytes - 0x1000;
    const uint32_t fsr = cb0Read ? mmioRead(gmu.smmu, gmu.cb0 + kCbFsr) : 0;
    const uint64_t far = cb0Read ? mmioRead64(gmu.smmu, gmu.cb0 + kCbFar) : 0;
    sgfsr = mmioRead(gmu.smmu, kSgfsr);
    const uint32_t unmasked = mmioRead(gmu.core, kUnmaskedStatus), busy = mmioRead(gmu.core, kCxBusyStatus);
    if (!verdict && (mmioRead(gmu.core, kSptprac) & kGxOff)) {
        verdict = "refused (gx off)";
    }
    uint32_t words[8] = {};
    const bool gx = !verdict;
    if (gx) {
        const uint32_t regs[8] = {kRRbRptr, kRRbWptr, kRStatus, kRStatus3, kRIntStatus, kRHwFault, kRProtectStatus,
                                  kRCpInterrupt};
        for (unsigned index = 0; index < 8; index++) {
            words[index] = gpuRead(regs[index]);
        }
    }
    const char *own = verdict;
    if (gmu.cpStarted && (fsr & kFsrFault)) {
        verdict = "refused (gpu smmu fault)";
    } else if ((set[2] & kFsrFault) || sgfsr) {
        verdict = "refused (gmu smmu fault)";
    } else if (portFailure(own)) {
        verdict = own;
    } else if ((set[0] & kAoFaults) || (set[1] & kCm3Fault)) {
        verdict = "refused (gmu fault)";
    } else if (!own && (words[5] || words[6] || words[7] || (unmasked & kUnmaskedFaults))) {
        verdict = "refused (cp fault)";
    } else if (!own && !idle) {
        verdict = "refused (cp init no idle)";
    }
    if (verdict) {
        oobClear();
    }
    if (gx) {
        snprintf(fields, size, "scm %d, rptr %08x wptr %08x, status %08x %08x int %08x %08x, busy %08x, fault %08x "
                 "protect %08x cp %08x, cb0 %08x %016llx, sgfsr %08x, %u us", (int)scm, words[0], words[1], words[2],
                 words[3], words[4], unmasked, busy, words[5], words[6], words[7], fsr, (unsigned long long)far, sgfsr,
                 elapsed);
    } else {
        snprintf(fields, size, "scm %d, rptr none wptr none, status none none int none %08x, busy %08x, fault none "
                 "protect none cp none, cb0 %08x %016llx, sgfsr %08x, %u us", (int)scm, unmasked, busy, fsr,
                 (unsigned long long)far, sgfsr, elapsed);
    }
    return verdict ? verdict : "ok";
}

static uint64_t bwDiv(uint64_t value, uint32_t base)
{
    return value && value < base ? 1 : value / base;
}

static bool zapLoadable(const uint8_t *phdr)
{
    return le32(phdr) == kPtLoad && (le32(phdr + 24) & kMdtType) != kMdtHash && le32(phdr + 20);
}

static bool zapFormat(const uint8_t *file, Zap &zap)
{
    static const uint8_t magic[] = {0x7f, 'E', 'L', 'F'};
    if (memcmp(file, magic, sizeof(magic)) != 0 || le16(file + 42) != 32) {
        return false;
    }
    const uint64_t phoff = le32(file + 28), phnum = le16(file + 44), shoff = le32(file + 32);
    const uint64_t shentsize = le16(file + 46), shnum = le16(file + 48);
    const bool sections = shentsize || shnum;
    if (phoff + 32 * phnum > kZapBytes || (sections && (shentsize != 40 || shoff + 40 * shnum > kZapBytes)) ||
        phnum < 2 || le32(file + phoff) == kPtLoad) {
        return false;
    }
    const uint8_t *phdrs = file + phoff;
    unsigned hash = 0;
    for (unsigned index = 1; index < phnum && !hash; index++) {
        if ((le32(phdrs + 32 * index + 24) & kMdtType) == kMdtHash) {
            hash = index;
        }
    }
    if (!hash) {
        return false;
    }
    zap.header = le32(phdrs + 16);
    zap.hash = le32(phdrs + 32 * hash + 16);
    const uint64_t hashAt = le32(phdrs + 32 * hash + 4);
    if (zap.header > kZapBytes || (uint64_t)zap.header + zap.hash > kCpuPage) {
        return false;
    }
    if ((uint64_t)zap.header + zap.hash == kZapBytes) {
        zap.hashOffset = zap.header;
    } else if (hashAt + zap.hash <= kZapBytes) {
        zap.hashOffset = static_cast<uint32_t>(hashAt);
    } else {
        return false;
    }
    uint64_t low = UINT64_MAX, high = 0;
    unsigned loads = 0;
    for (unsigned index = 0; index < phnum; index++) {
        const uint8_t *phdr = phdrs + 32 * index;
        if (!zapLoadable(phdr)) {
            continue;
        }
        zap.relocate |= (le32(phdr + 24) & kMdtRelocatable) != 0;
        const uint64_t paddr = le32(phdr + 12), end = paddr + le32(phdr + 20);
        low = paddr < low ? paddr : low;
        if (end > high) {
            high = (end + kGpuPage - 1) & ~(uint64_t)(kGpuPage - 1);
        }
        if (!loads++) {
            zap.paddr = le32(phdr + 12);
            zap.filesz = le32(phdr + 16);
            zap.memsz = le32(phdr + 20);
            zap.flags = le32(phdr + 24);
        }
    }
    if (low >= high || high - low > kZapRegion) {
        return false;
    }
    zap.span = static_cast<uint32_t>(high - low);
    zap.base = zap.relocate ? static_cast<uint32_t>(low) : static_cast<uint32_t>(kZapBase);
    for (unsigned index = 0; index < phnum; index++) {
        const uint8_t *phdr = phdrs + 32 * index;
        if (!zapLoadable(phdr)) {
            continue;
        }
        const int64_t offset = (int64_t)le32(phdr + 12) - zap.base;
        const uint64_t at = le32(phdr + 4), filesz = le32(phdr + 16), memsz = le32(phdr + 20);
        if (offset < 0 || (uint64_t)offset + memsz > zap.span || filesz > memsz ||
            (filesz && at + filesz > kZapBytes) || ((filesz | memsz) & 3)) {
            return false;
        }
        zap.copy += static_cast<uint32_t>(filesz);
        zap.zero += static_cast<uint32_t>(memsz - filesz);
    }
    return true;
}

static bool zapWords(const uint8_t *file, const Zap &zap, const Window &span, bool check)
{
    const uint8_t *phdrs = file + le32(file + 28);
    const unsigned count = le16(file + 44);
    for (unsigned index = 0; index < count; index++) {
        const uint8_t *phdr = phdrs + 32 * index;
        if (!zapLoadable(phdr)) {
            continue;
        }
        const uint32_t offset = le32(phdr + 12) - zap.base, at = le32(phdr + 4);
        const uint32_t filesz = le32(phdr + 16), memsz = le32(phdr + 20);
        for (uint32_t word = 0; word < memsz; word += 4) {
            const uint32_t value = word < filesz ? le32(file + at + word) : 0;
            if (!check) {
                mmioWrite(span, offset + word, value);
            } else if (mmioRead(span, offset + word) != value) {
                return false;
            }
        }
    }
    return true;
}

static const char *cryptoVote(Ladder &state, Vote &vote)
{
    Window db = {};
    uint8_t *copy = mapWindow(db, kCmdDb, kCmdDbBytes, false) ? static_cast<uint8_t *>(IOMallocData(kCmdDbBytes))
                                                              : nullptr;
    if (!copy) {
        unmapWindow(db);
        return "refused (cmd-db unmapped)";
    }
    for (uint32_t offset = 0; offset < kCmdDbBytes; offset += sizeof(uint32_t)) {
        const uint32_t word = mmioRead(db, offset);
        memcpy(copy + offset, &word, sizeof(word));
    }
    unmapWindow(db);
    Command found[kCryptoBcms] = {};
    uint32_t vcd[kCryptoBcms] = {};
    const char *verdict = nullptr;
    for (unsigned index = 0; index < kCryptoBcms; index++) {
        const Bcm &bcm = kCrypto[index];
        Entry entry = {};
        if (findEntry(copy, kCmdDbBytes, bcm.name, kBcmSlave, entry) || entry.length < 8) {
            verdict = "refused (bcm absent)";
            break;
        }
        const uint32_t unit = le32(copy + entry.aux), width = le16(copy + entry.aux + 4);
        vcd[index] = copy[entry.aux + 6];
        if (!bcm.enable && !unit) {
            verdict = "refused (bcm absent)";
            break;
        }
        uint64_t y = bcm.enable;
        if (!y) {
            y = bwDiv(bwDiv((uint64_t)UINT32_MAX * width, bcm.busWidth) * 1000, unit);
            y = y > kVoteMax ? kVoteMax : y;
            if (y < vote.y) {
                vote.y = static_cast<uint32_t>(y);
                vote.bcm = index;
            }
        }
        found[index] = {0, entry.address, static_cast<uint32_t>(y)};
    }
    IOFreeData(copy, kCmdDbBytes);
    if (verdict) {
        return verdict;
    }
    unsigned order[kCryptoBcms] = {};
    for (unsigned index = 0; index < kCryptoBcms; index++) {
        unsigned at = index;
        while (at && vcd[order[at - 1]] > vcd[index]) {
            order[at] = order[at - 1];
            at--;
        }
        order[at] = index;
    }
    Command list[kCryptoBcms] = {};
    for (unsigned index = 0; index < kCryptoBcms; index++) {
        const unsigned pick = order[index];
        const bool commit = index + 1 == kCryptoBcms || vcd[pick] != vcd[order[index + 1]];
        const uint32_t y = found[pick].data;
        const uint32_t msgId = commit ? kMsgWrite : kMsgWrite & ~kRespReq;
        list[index] = {msgId, found[pick].address, bcmCommand(commit, y != 0, 0, y)};
    }
    for (unsigned index = 0; index < kCryptoBcms; index++) {
        if (!kCrypto[order[index]].enable && (list[index].data & kVoteMax) != kVoteMax) {
            vote.low = true;
            return "refused (bcm low)";
        }
    }
    for (unsigned index = 0; index < kCryptoBcms; index++) {
        if (!(list[index].data & (1u << 29)) || !(list[index].data & kVoteMax)) {
            return "refused (bcm word)";
        }
    }
    if (!rscLayout(state, kCryptoBcms)) {
        return "refused (rsc layout)";
    }
    Window rsc = {};
    if (!mapWindow(rsc, kRscDrv2, kRscBytes, true)) {
        return "refused (rsc unmapped)";
    }
    uint32_t irq = 0, status[kCryptoBcms] = {};
    verdict = tcsSend(state, rsc, list, kCryptoBcms, irq, status);
    unmapWindow(rsc);
    for (unsigned index = 0; index < kCryptoBcms; index++) {
        vote.done |= commandDone(list[index], status[index]) ? 1u << index : 0u;
    }
    return verdict;
}

static bool metaOn(const uint8_t *file, const Zap &zap)
{
    if (!tablesOn(gmu.meta, kCpuPage, kOutputLimit)) {
        return false;
    }
    memcpy(gmu.meta.cpu, file, zap.header);
    memcpy(gmu.meta.cpu + zap.header, file + zap.hashOffset, zap.hash);
    flush_dcache64(static_cast<addr64_t>(gmu.meta.physical), kCpuPage, true);
    barrier();
    return true;
}

static const char *pasCall(Pas &pas, uint64_t function, uint64_t arguments, uint64_t a2, uint64_t a3, uint64_t a4,
                           const char *refusal)
{
    pas.x0 = smcCall(function, arguments, a2, a3, a4, 0, pas.x1);
    pas.calls++;
    gmu.scmDead = pas.x0 != 0;
    return pas.x0 || pas.x1 ? refusal : nullptr;
}

static const char *levelNine(Ladder &state, char *fields, size_t size)
{
    char text[128];
    uint32_t set[5] = {}, elapsed = 0, status = 0, gdscr = 0, fence = 0, entries = 0;
    const uint8_t *addon = nullptr;
    uint64_t addonBytes = 0;
    uint8_t *file = nullptr;
    Zap zap = {};
    Pas pas = {};
    Vote vote = {0, kVoteMax, 0, false};
    Window span = {};
    bool idle = true;
    const char *verdict = kZapPin.absent;
    if (addonFind(addon, addonBytes, entries)) {
        verdict = firmwareRead(addon, addonBytes, entries, kZapPin, file);
    }
    if (!verdict && !zapFormat(file, zap)) {
        verdict = "refused (zap format)";
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "zap %u bytes, meta %u %u, load %08x %08x %08x %08x, size %08x", kZapBytes,
                 zap.header, zap.hash, zap.paddr, zap.filesz, zap.memsz, zap.flags, zap.span);
        stepLine(9, 1, "zap", text);
        if (gmu.scmDead) {
            verdict = "refused (scm closed)";
        }
    }
    if (!verdict) {
        pas.x0 = smcCall(kScmIsAvailable, 1, kScmPasAuthId, 0, 0, 0, pas.x1);
        pas.calls = 1;
        gmu.scmDead = pas.x0 != 0;
        if (pas.x0 || !pas.x1) {
            verdict = "refused (pas unavailable)";
        }
    }
    if (!verdict) {
        verdict = cryptoVote(state, vote);
    }
    if (!verdict && !metaOn(file, zap)) {
        verdict = "refused (no memory)";
    }
    if (!verdict && (mmioRead(gmu.core, kSptprac) & kGxOff)) {
        verdict = "refused (gx off)";
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "avail %d %d, bcm %u %08x y %04x, gx %08x, meta %016llx %u", (int)pas.x0,
                 (int)pas.x1, kCryptoBcms, vote.done, vote.y, mmioRead(gmu.core, kSptprac),
                 (unsigned long long)gmu.meta.physical, kCpuPage);
        stepLine(9, 2, "pas init", text);
        verdict = pasCall(pas, kScmPasInit, 0x82, kZapPas, gmu.meta.physical, 0, "refused (pas init)");
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "init %d %d, region %016llx %08x", (int)pas.x0, (int)pas.x1,
                 (unsigned long long)kZapBase, zap.span);
        stepLine(9, 3, "pas mem", text);
        if (zap.relocate) {
            verdict = pasCall(pas, kScmPasMem, 3, kZapPas, kZapBase, zap.span, "refused (pas mem)");
        }
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "mem %d %d, copy %u zero %u", (int)pas.x0, (int)pas.x1, zap.copy, zap.zero);
        stepLine(9, 4, "zap copy", text);
        span.descriptor = IOMemoryDescriptor::withPhysicalAddress(kZapBase, zap.span, kIODirectionInOut);
        const IOOptionBits cache = static_cast<IOOptionBits>(kIOMapWriteCombineCache);
        span.map = span.descriptor ? span.descriptor->map(cache) : nullptr;
        span.base = span.map ? reinterpret_cast<volatile uint8_t *>(span.map->getVirtualAddress()) : nullptr;
        if (!span.base || span.map->getLength() < zap.span ||
            (span.map->getVirtualAddress() & page_mask) != (kZapBase & page_mask)) {
            verdict = "refused (zap unmapped)";
        } else {
            zapWords(file, zap, span, false);
            barrier();
            if (!zapWords(file, zap, span, true)) {
                verdict = "refused (zap readback)";
            }
        }
    }
    if (!verdict && (mmioRead(gmu.core, kSptprac) & kGxOff)) {
        verdict = "refused (gx off)";
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "copied %u bytes, gx %08x", zap.copy + zap.zero, mmioRead(gmu.core, kSptprac));
        stepLine(9, 5, "pas auth", text);
        verdict = pasCall(pas, kScmPasAuth, 1, kZapPas, 0, 0, "refused (pas auth)");
    }
    unmapWindow(span);
    if (!verdict && (mmioRead(gmu.core, kSptprac) & kGxOff)) {
        verdict = "refused (gx off)";
    }
    if (!verdict) {
        snprintf(text, sizeof(text), "auth %d %d, gx %08x, rptr %08x wptr %08x, status %08x", (int)pas.x0, (int)pas.x1,
                 mmioRead(gmu.core, kSptprac), gpuRead(kRRbRptr), gpuRead(kRRbWptr), gpuRead(kRStatus));
        stepLine(9, 6, "secure mode", text);
        const uint32_t secure[2] = {kSecureMode, 0};
        if (cpRing.submitUnfenced(secure, 2)) {
            verdict = "refused (secure mode submit)";
        } else {
            idle = cpIdle(kSecureDwords, elapsed);
        }
    }
    if (!gxWords(status, gdscr, fence) && !portFailure(verdict)) {
        verdict = "refused (gpucc unmapped)";
    }
    faultReads(set);
    const uint32_t unmasked = mmioRead(gmu.core, kUnmaskedStatus);
    snprintf(text, sizeof(text), "gx %08x %08x %08x, gmu %08x %08x, cb1 %08x, unmasked %08x", status, gdscr, fence,
             set[0], set[1], set[2], unmasked);
    stepLine(9, 7, "after", text);
    const uint32_t fsr = mmioRead(gmu.smmu, gmu.cb0 + kCbFsr);
    const uint64_t far = mmioRead64(gmu.smmu, gmu.cb0 + kCbFar);
    const uint32_t sgfsr = mmioRead(gmu.smmu, kSgfsr), busy = mmioRead(gmu.core, kCxBusyStatus);
    if (!verdict && (mmioRead(gmu.core, kSptprac) & kGxOff)) {
        verdict = "refused (gx off)";
    }
    uint32_t words[8] = {};
    const bool gx = !verdict;
    if (gx) {
        const uint32_t regs[8] = {kRRbRptr, kRRbWptr, kRStatus, kRStatus3, kRIntStatus, kRHwFault, kRProtectStatus,
                                  kRCpInterrupt};
        for (unsigned index = 0; index < 8; index++) {
            words[index] = gpuRead(regs[index]);
        }
    }
    const char *own = verdict;
    if (fsr & kFsrFault) {
        verdict = "refused (gpu smmu fault)";
    } else if ((set[2] & kFsrFault) || sgfsr) {
        verdict = "refused (gmu smmu fault)";
    } else if (portFailure(own)) {
        verdict = own;
    } else if ((set[0] & kAoFaults) || (set[1] & kCm3Fault)) {
        verdict = "refused (gmu fault)";
    } else if (!own && (words[5] || words[6] || words[7] || (unmasked & kUnmaskedFaults))) {
        verdict = "refused (cp fault)";
    } else if (!own && !idle) {
        verdict = "refused (secure mode no idle)";
    }
    if (verdict) {
        oobClear();
    }
    if (file) {
        IOFreeData(file, kZapBytes);
    }
    if (gx) {
        snprintf(fields, size, "pas %u %d %d, rptr %08x wptr %08x, status %08x %08x int %08x, busy %08x, fault %08x "
                 "protect %08x cp %08x, cb0 %08x %016llx, sgfsr %08x, %u us", pas.calls, (int)pas.x0, (int)pas.x1,
                 words[0], words[1], words[2], words[3], words[4], busy, words[5], words[6], words[7], fsr,
                 (unsigned long long)far, sgfsr, elapsed);
    } else {
        char x0[16] = "none", x1[16] = "none", low[24] = "";
        if (pas.calls) {
            snprintf(x0, sizeof(x0), "%d", (int)pas.x0);
            snprintf(x1, sizeof(x1), "%d", (int)pas.x1);
        }
        if (vote.low) {
            snprintf(low, sizeof(low), ", bcm %s y %04x", kCrypto[vote.bcm].name, vote.y);
        }
        snprintf(fields, size, "pas %u %s %s%s, rptr none wptr none, status none none int none, busy %08x, fault none "
                 "protect none cp none, cb0 %08x %016llx, sgfsr %08x, %u us", pas.calls, x0, x1, low, busy, fsr,
                 (unsigned long long)far, sgfsr, elapsed);
    }
    return verdict ? verdict : "ok";
}

static void restKeep(void);
static void runLadder(void *, wait_result_t)
{
    static const char *(*const levels[kMaxLevel])(Ladder &, char *, size_t) = {
        levelOne, levelTwo, levelThree, levelFour, levelFive, levelSix, levelSeven, levelEight, levelNine, levelTen};
    char fields[224];
    // The slow way, ten seconds first and then a pause at each line, is for finding a step that hangs. Every day it only lets the audio DSP and
    // the Wi-Fi do their votes first; the compositor waits for this.
    unsigned slow = 0;
    PE_parse_boot_argn("tb321fu-gpu-slow", &slow, sizeof(slow));
    ladderPause = slow == 1 ? 100 : 0;
    IOSleep(ladderPause ? 10000 : 2500);
    for (unsigned level = 1; level <= ladder.last; level++) {
        if (level != 3) {
            printf("tb321fu gpu: level %u start\n", level);
            if (ladderPause) {
                IOSleep(ladderPause);
            }
        }
        fields[0] = '\0';
        const char *verdict = levels[level - 1](ladder, fields, sizeof(fields));
        printf("tb321fu gpu: level %u %s, %s\n", level, verdict, fields);
        if (strncmp(verdict, "ok", 3) != 0) {
            break;
        }
        if (level == kMaxLevel) {
            restKeep();
            gpuUp = true;
        }
    }
    oobClear();
    thread_terminate(current_thread());
}

// The GPU's address translation forgets entries only on its own registers' orders (sCR0 PTM and VMIDPNE), as Linux and Android set it. As the
// firmware leaves it, it also takes every core's broadcast invalidations, and a core that waits for those (dsb) then waits for a busy GPU.
extern "C" void tb321fu_gpu_translations(bool own)
{
    Window mmu = {};
    if (!mapWindow(mmu, kSmmu, kPage, true)) {
        return;
    }
    const uint32_t old = mmioRead(mmu, 0), bits = 3u << 11, wanted = own ? old | bits : old & ~bits;
    if (wanted != old) {
        mmioWrite(mmu, 0, wanted);
        barrier();
        printf("tb321fu gpu: translations on their own %d, %08x to %08x\n", own, old, mmioRead(mmu, 0));
    }
    unmapWindow(mmu);
}

// Who looks at or sets the graphics' registers beside the driver (reports, the shared cache's switch, the time) says so here: they stay away while the
// graphics go down for a sleep, rest and come back, and those who are inside end first. restState: 0 up, 1 on its way down, 2 at rest, 3 on its way up, 4 lost.
static volatile uint32_t restState, touching;
static volatile uint32_t mending;                               // 1 the graphics are started again after a hang, 2 that failed: they are lost
extern "C" bool tb321fu_gpu_touch(void)
{
    __atomic_add_fetch(&touching, 1u, __ATOMIC_SEQ_CST);
    if (!__atomic_load_n(&restState, __ATOMIC_SEQ_CST) && !__atomic_load_n(&mending, __ATOMIC_SEQ_CST)) {
        return true;
    }
    __atomic_sub_fetch(&touching, 1u, __ATOMIC_SEQ_CST);
    return false;
}
extern "C" void tb321fu_gpu_touched(void)
{
    __atomic_sub_fetch(&touching, 1u, __ATOMIC_SEQ_CST);
}

// How many requests the GPU may have under way at once (GBIF_CX_CONFIG 31:29). Qualcomm's and Lenovo's drivers set 1 for the Adreno 750 and
// Linux says nothing about it. The rest of the register, its clock gating, stays as found. false: back to what was found, for tests only.
extern "C" void tb321fu_gpu_requests(bool right)
{
    if (gmu.gbif.base && tb321fu_gpu_touch()) {
        mmioWrite(gmu.gbif, 0, (mmioRead(gmu.gbif, 0) & 0x1fffffffu) | (right ? 1u : requestsFound) << 29);
        barrier();
        tb321fu_gpu_touched();
    }
}

// The GPU's reads and writes go through this slice of the system cache (power/Tb321fuSystemCache.cpp); 0: past it, as at the start.
static uint32_t cachedWords[2];                                 // what a rest has to put back
extern "C" bool tb321fu_gpu_cached(uint32_t slice)
{
    if (!gpuUp || !tb321fu_gpu_touch()) {
        return false;
    }
    gpuWrite(0x3c02, slice * 0x02108421u);                      // GBIF_SCACHE_CNTL1: six kinds of access, five bits each
    gpuWrite(0x3c01, slice ? slice << 10 | 1u << 8 : 0);
    barrier();
    cachedWords[0] = gpuRead(0x3c01);
    cachedWords[1] = gpuRead(0x3c02);
    tb321fu_gpu_touched();
    printf("tb321fu gpu: system cache %08x %08x\n", cachedWords[0], cachedWords[1]);
    return true;
}

// The controller has one message queue: the speed thread, the curve's thread and the way into a sleep keep apart with these two.
static volatile uint32_t tickBusy;
static bool tickEnters()
{
    if (__atomic_exchange_n(&tickBusy, 1, __ATOMIC_SEQ_CST)) {
        return false;
    }
    if (!__atomic_load_n(&restState, __ATOMIC_SEQ_CST) && !__atomic_load_n(&mending, __ATOMIC_SEQ_CST)) {
        return true;
    }
    __atomic_store_n(&tickBusy, 0, __ATOMIC_RELEASE);
    return false;
}

// Speed while macOS runs, with the curve off: the level the computer or the usual settings want, less while the GPU is hot (Display.cpp's speed thread, every 100 ms;
// nobody else talks to the GMU then). The top one only with the adaptive clock.
extern "C" {
volatile uint32_t tb321fu_gpu_wanted;                           // 0: as at the start
void tb321fu_gpu_tick(unsigned hottest);
}
static volatile uint32_t heatCap = kGpuLevels - 1;
static bool curveRules(void);
static void curveTick(uint32_t now, uint32_t cap);
void tb321fu_gpu_tick(unsigned hottest)
{
    static uint32_t cap = kGpuLevels - 1, cool, failed, first;
    if (!gpuUp || failed > 3) {
        return;
    }
    for (unsigned tries = 0; !tickEnters(); tries++) {          // the curve's thread may be inside for a moment; the heat is looked at every time
        if (tries >= 20 || !curveRules()) {
            return;
        }
        IOSleep(1);
    }
    if (hottest >= 950) {                                       // Android's limits: gpu0_tj_cfg, 95 C and 5 less to go up again
        cap = cap > 5 ? cap - 1 : 5;
        cool = 0;
    } else if (cap < kGpuLevels - 1 && hottest < 900 && ++cool >= 3) {
        cap++;
        cool = 0;
    }
    const uint32_t now = native_gpu_dcvs[1], most = gpuAcd ? kGpuLevels - 1 : kGpuLevels - 2;
    first = first ? first : now;
    heatCap = cap;
    if (curveRules()) {                                         // the curve's thread sends the requests, within the same limit
        __atomic_store_n(&tickBusy, 0, __ATOMIC_RELEASE);
        curveTick(now, cap < most ? cap : most);
        return;
    }
    uint32_t row = tb321fu_gpu_wanted ? tb321fu_gpu_wanted : first, word = 0;
    row = row > most ? most : row;
    row = row > cap ? cap : row;
    if (!row || row == now || !bandwidthWord(kGpuOpp[row][2], word)) {
        __atomic_store_n(&tickBusy, 0, __ATOMIC_RELEASE);
        return;
    }
    uint32_t vote[4] = {0, 1, row, word}, set[5] = {};
    const char *verdict = hfiSend(kHfiPerfVote, vote, 4, set);
    failed = verdict ? failed + 1 : 0;
    if (!verdict) {
        native_gpu_dcvs[1] = row;
    }
    __atomic_store_n(&tickBusy, 0, __ATOMIC_RELEASE);
    static uint32_t changes;
    if (verdict || ++changes <= 20 || changes % 100 == 0) {
        printf("tb321fu gpu: %u to %u MHz %s, error %08x, %u.%u C, change %u\n", kGpuOpp[now][0] / 1000, kGpuOpp[row][0] / 1000,
               verdict ? verdict : "ok", gmu.hfiError, hottest / 10, hottest % 10, changes);
    }
}

// ---- the curve: how fast, while nothing or little happens (GpuCurve.h decides) ----
// Off at first: its thread is not even there. It needs the usual setting, the highest level, in tb321fu_gpu_wanted; any other one (a test, the way into a
// sleep: Tb321fuNight.cpp) counts more, and the thread stays away until it is back. Whoever hands over a job or touches the screen wakes the thread, but
// only when the graphics are not at the top. There it looks at the counters now and then, and comes down when nothing runs.
extern "C" {
extern volatile uint32_t native_legacy_swap_accepted_count;     // Display.cpp
bool tb321fu_bl_screen_off(void);
bool tb321fu_full_now(void);                                    // power/Tb321fuClocks.cpp: full performance is asked for (a game, a program, the menu)
void tb321fu_gpu_input(void);
bool tb321fu_gpu_curve_set(uint32_t which, uint32_t value);
int tb321fu_gpu_curve_text(char *text, size_t size);
void tb321fu_gpu_curve_counts(uint32_t counts[4]);
}
[[clang::require_constant_initialization]] static struct {
    volatile uint32_t mode, low = gpu_curve::kMoving, test, thread;                       // the switches
    volatile uint32_t armed, kicked, jobs, parked;
    volatile uint64_t job, input;                                                       // mach time
    uint32_t failed, ups, downs, why[gpu_curve::kWhys], looks;
    uint64_t since, busySince, busyLast, busySum, at[kGpuLevels];                       // us, since the last report
    uint64_t sum[2];
    uint32_t most[2], waited;                                                           // us from the vote to its answer: [0] down, [1] up; a job to the vote
    char trial[200];
} curve = {};
static char curveEvent;
static uint64_t micros(uint64_t mach)
{
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach, &ns);
    return ns / 1000;
}
static bool curveRules(void)
{
    return __atomic_load_n(&curve.mode, __ATOMIC_SEQ_CST) >= gpu_curve::kGentle && curve.thread && tb321fu_gpu_wanted >= kGpuLevels - 1;
}
extern "C" void _disable_preemption(void), _enable_preemption(void);
// One wake is enough until the thread has looked again. Nobody may take the core between the flag and the wake: every other kick counts on this one.
static void curveKick(void)                                     // from anywhere, also from an interrupt; never waits
{
    _disable_preemption();
    if (!__atomic_exchange_n(&curve.kicked, 1, __ATOMIC_SEQ_CST)) {
        thread_wakeup(&curveEvent);
    }
    _enable_preemption();
}
static void curveWake(void)                                     // the same, only while the graphics are not at the top
{
    if (__atomic_load_n(&curve.armed, __ATOMIC_SEQ_CST)) {
        curveKick();
    }
}
// Every 100 ms from tb321fu_gpu_tick: what no job and no finger tells the thread.
static void curveTick(uint32_t now, uint32_t cap)
{
    static uint32_t before;
    if (cap != before || now > cap || __atomic_load_n(&curve.parked, __ATOMIC_SEQ_CST) ||
        (now < cap && (!__atomic_load_n(&curve.armed, __ATOMIC_SEQ_CST) || tb321fu_full_now()))) {      // not armed though slow: a sleep came and went unseen
        curveKick();
    }
    before = cap;
}
extern "C" int proc_selfpid(void);
static void curveJob(void)
{
    if (tb321fu_trace_on) {
        tb321fu_trace_add(kTraceJob, (uint32_t)proc_selfpid());
    }
    __atomic_store_n(&curve.job, mach_absolute_time(), __ATOMIC_RELAXED);
    __atomic_add_fetch(&curve.jobs, 1u, __ATOMIC_SEQ_CST);
    curveWake();
}
void tb321fu_gpu_input(void)
{
    __atomic_store_n(&curve.input, mach_absolute_time(), __ATOMIC_SEQ_CST);
    curveWake();
}
// How long the graphics worked, in us: the controller's own counter, on while the core rests.
static uint64_t curveBusy(void)
{
    uint32_t high = mmioRead(gmu.core, 0x14114), low = mmioRead(gmu.core, 0x14110);
    const uint32_t again = mmioRead(gmu.core, 0x14114);
    if (again != high) {
        low = mmioRead(gmu.core, 0x14110);
    }
    return ((uint64_t)again << 32 | low) * 10 / 192;
}
// Under the lock of tickEnters.
static void curveCount(uint64_t now)
{
    if (curve.since && now > curve.since) {
        curve.at[native_gpu_dcvs[1] < kGpuLevels ? native_gpu_dcvs[1] : 0] += now - curve.since;
    }
    curve.since = now;
    if (gpuUp && tb321fu_gpu_touch()) {
        const uint64_t busy = curveBusy();
        tb321fu_gpu_touched();
        curve.busySum += busy >= curve.busyLast && curve.busyLast ? busy - curve.busyLast : 0;
        curve.busyLast = busy;
    }
}
// false: not now; the caller looks again.
static bool curveVote(uint32_t row, bool always = false)
{
    if (!tickEnters()) {
        return false;
    }
    const uint32_t now = native_gpu_dcvs[1], most = gpuAcd ? kGpuLevels - 1 : kGpuLevels - 2;
    row = row > heatCap ? heatCap : row;                        // looked at again here, inside the lock: the heat and the way into a sleep come first
    row = row > most ? most : row;
    uint32_t word = 0;
    bool done = false;
    if ((always || curveRules()) && row >= gpu_curve::kLowest && row != now && bandwidthWord(kGpuOpp[row][2], word)) {
        uint32_t vote[4] = {0, 1, row, word}, set[5] = {};
        const uint64_t began = micros(mach_absolute_time());
        curveCount(began);
        const char *verdict = hfiSend(kHfiPerfVote, vote, 4, set, 10);
        const uint32_t took = (uint32_t)(micros(mach_absolute_time()) - began);
        if (!verdict) {
            native_gpu_dcvs[1] = row;
            const unsigned up = row > now;
            (up ? curve.ups : curve.downs)++;
            curve.sum[up] += took;
            curve.most[up] = took > curve.most[up] ? took : curve.most[up];
            curve.failed = 0;
            done = true;
        } else {
            curve.failed++;
            printf("tb321fu gpu: curve, %u to %u MHz %s, error %08x\n", kGpuOpp[now][0] / 1000, kGpuOpp[row][0] / 1000, verdict, gmu.hfiError);
        }
    }
    __atomic_store_n(&tickBusy, 0, __ATOMIC_RELEASE);
    return done;
}

// How long a change takes and whether the graphics stand still meanwhile: their own cycle counter, read as often as possible while the answer is awaited.
static struct { uint32_t count; uint64_t at[400], cycles[400]; } *curveSamples;
static void curveSample(void)
{
    if (curveSamples->count < 400) {
        const uint32_t n = curveSamples->count++, high = gpuRead(0x301), low = gpuRead(0x300);
        curveSamples->cycles[n] = (uint64_t)gpuRead(0x301) << 32 | (high == gpuRead(0x301) ? low : gpuRead(0x300));
        curveSamples->at[n] = mach_absolute_time();
    }
}
static void curveMeasure(void)
{
    uint32_t good = 0, still[2] = {}, stillMost[2] = {}, reached[2] = {}, gap = 0;
    curveSamples = static_cast<decltype(curveSamples)>(IOMallocZeroData(sizeof(*curveSamples)));
    for (unsigned n = 0; curveSamples && n < 64 && curveRules(); n++) {
        const uint32_t from = native_gpu_dcvs[1], to = from > curve.low ? curve.low : kGpuLevels - 1;
        if (!tb321fu_gpu_touch()) {
            break;
        }
        curveSamples->count = 0;
        for (unsigned k = 0; k < 10; k++) {
            curveSample();
            IODelay(10);
        }
        const uint64_t asked = mach_absolute_time();
        hfiWatch = curveSample;
        const bool done = curveVote(to);
        hfiWatch = nullptr;
        for (unsigned k = 0; done && k < 60; k++) {
            curveSample();
            IODelay(5);
        }
        tb321fu_gpu_touched();
        const unsigned up = to > from;
        uint64_t lost = 0, last = 0;                            // ns the slower of the two clocks would have needed less than the time that passed
        const uint64_t slow = kGpuOpp[up ? from : to][0] / 1000, fast = kGpuOpp[up ? to : from][0] / 1000;
        for (uint32_t k = 1; done && k < curveSamples->count; k++) {
            uint64_t ns = 0;
            absolutetime_to_nanoseconds(curveSamples->at[k] - curveSamples->at[k - 1], &ns);
            const uint64_t cycles = curveSamples->cycles[k] - curveSamples->cycles[k - 1];
            if (curveSamples->cycles[k] < curveSamples->cycles[k - 1] || cycles > ns) {       // a job set the counter back
                continue;
            }
            const uint64_t needs = cycles * 1000 / slow, mhz = ns ? cycles * 1000 / ns : 0;
            lost += ns > needs + needs / 50 ? ns - needs : 0;
            gap = ns / 1000 > gap ? (uint32_t)(ns / 1000) : gap;
            if (up ? mhz < (slow + fast) / 2 : mhz > (slow + fast) / 2) {
                last = curveSamples->at[k];
            }
        }
        if (done) {
            const uint32_t us = (uint32_t)(lost / 1000), when = last > asked ? (uint32_t)micros(last - asked) : 0;
            good++;
            still[up] += us;
            stillMost[up] = us > stillMost[up] ? us : stillMost[up];
            reached[up] = when > reached[up] ? when : reached[up];
        }
        IOSleep(20);
    }
    if (curveSamples) {
        IOFreeData(curveSamples, sizeof(*curveSamples));
        curveSamples = nullptr;
    }
    snprintf(curve.trial, sizeof(curve.trial), "; measured %u of 64: still up %u mean %u most, down %u mean %u most, new speed after %u up %u down at most, longest look %u (us)", good,
             still[1] / (good / 2 ? good / 2 : 1), stillMost[1], still[0] / (good / 2 ? good / 2 : 1), stillMost[0], reached[1], reached[0], gap);
}
// Any step to any other, all the time, whatever runs: for the test that the memory's queue (the freeze of December) stays in order under changes.
static void curveSwing(uint32_t seconds)
{
    uint32_t random = (uint32_t)mach_absolute_time() | 1, good = 0, tried = 0;
    const uint64_t end = micros(mach_absolute_time()) + seconds * 1000000ull;
    while (micros(mach_absolute_time()) < end && curveRules() && curve.failed < 4) {
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        tried++;
        good += curveVote(gpu_curve::kLowest + random % (kGpuLevels - gpu_curve::kLowest));
        IOSleep(2 + (random >> 8) % 30);
    }
    snprintf(curve.trial, sizeof(curve.trial), "; swung %u s, %u changes in %u tries", seconds, good, tried);
    printf("tb321fu gpu: curve%s\n", curve.trial);
}

static void curveThread(void *, wait_result_t)
{
    static gpu_curve::Policy policy;
    thread_set_thread_name(current_thread(), "tb321fu-gpu-curve");
    thread_precedence_policy_data_t before = {63};              // ahead of whatever hands over jobs
    thread_policy_set(current_thread(), THREAD_PRECEDENCE_POLICY, reinterpret_cast<thread_policy_t>(&before), THREAD_PRECEDENCE_POLICY_COUNT);
    uint32_t seen = 0;
    for (bool first = true;;) {
        uint64_t next = 0;
        __atomic_store_n(&curve.kicked, 0, __ATOMIC_SEQ_CST);
        const bool rules = curveRules() && gpuUp;
        if (curve.failed >= 4) {
            curve.failed = 0;
            curve.mode = gpu_curve::kOff;                       // the fixed speed again, at the next tick
            printf("tb321fu gpu: curve off, the controller refuses\n");
            continue;
        }
        if (!rules) {
            first = true;                                       // the tick asks for the fixed speed and wakes this thread when the curve rules again
        } else if (const uint32_t test = __atomic_exchange_n(&curve.test, 0, __ATOMIC_SEQ_CST)) {
            test == 1 ? curveMeasure() : curveSwing(test);
            continue;
        } else if (!tb321fu_gpu_touch()) {
            next = 20000;                                       // on the way down for a sleep, or started again after a hang
        } else {
            if (first) {
                policy.reset();
                first = false;
            }
            const uint32_t most = gpuAcd ? kGpuLevels - 1 : kGpuLevels - 2, cap = heatCap < most ? heatCap : most;
            gpu_curve::Look look = {};
            look.jobs = seen = __atomic_load_n(&curve.jobs, __ATOMIC_SEQ_CST);
            look.job = micros(__atomic_load_n(&curve.job, __ATOMIC_RELAXED));
            look.input = micros(__atomic_load_n(&curve.input, __ATOMIC_RELAXED));
            look.pictures = native_legacy_swap_accepted_count;
            look.running = mmioRead(gmu.core, gpu_rest::kBusy) & gpu_rest::kGpuBusy;
            look.busy = curveBusy();
            tb321fu_gpu_touched();
            look.us = micros(mach_absolute_time());
            look.row = native_gpu_dcvs[1];
            look.cap = cap;
            look.low = curve.low;
            look.lit = !tb321fu_bl_screen_off();
            look.full = tb321fu_full_now();
            const gpu_curve::Answer answer = policy.next(look, curve.mode);
            curve.looks++;
            next = answer.us;
            if (answer.row != look.row) {
                if (answer.row > look.row && look.job && look.us > look.job && look.us - look.job < 100000) {
                    const uint32_t waited = (uint32_t)(look.us - look.job);
                    curve.waited = waited > curve.waited ? waited : curve.waited;
                }
                if (curveVote(answer.row)) {
                    curve.why[answer.why]++;
                    next = answer.us ? answer.us : 1;           // one look more: something may have come in meanwhile
                } else {
                    next = 1000;
                }
            }
            __atomic_store_n(&curve.armed, native_gpu_dcvs[1] < cap, __ATOMIC_SEQ_CST);
        }
        if (!rules) {
            __atomic_store_n(&curve.armed, 0, __ATOMIC_SEQ_CST);
        }
        __atomic_store_n(&curve.parked, !rules, __ATOMIC_SEQ_CST);
        if (next) {
            uint64_t end = 0;
            clock_interval_to_deadline((uint32_t)next, NSEC_PER_USEC, &end);
            assert_wait_deadline(&curveEvent, THREAD_UNINT, end);
        } else {
            assert_wait(&curveEvent, THREAD_UNINT);
        }
        // A job may have come in before this thread was armed: then nobody woke it.
        const bool missed = rules && __atomic_load_n(&curve.armed, __ATOMIC_SEQ_CST) && __atomic_load_n(&curve.jobs, __ATOMIC_SEQ_CST) != seen;
        if (__atomic_load_n(&curve.kicked, __ATOMIC_SEQ_CST) || missed) {
            clear_wait(current_thread(), THREAD_AWAKENED);
        }
        thread_block(THREAD_CONTINUE_NULL);
    }
}

// The switches (Tb321fuClocks.cpp): 0 the mode, 1 the lowest step for rest, 2 a test: 1 the measurement, 5 to 60 seconds of changes.
bool tb321fu_gpu_curve_set(uint32_t which, uint32_t value)
{
    if (which > 2 || (which == 0 && value > gpu_curve::kSaving) || (which == 1 && (value < gpu_curve::kLowest || value >= kGpuLevels)) ||
        (which == 2 && value != 1 && (value < 5 || value > 60))) {
        return false;
    }
    if (which == 2 && !curveRules()) {
        return false;
    }
    if (which == 0 && value && !__atomic_exchange_n(&curve.thread, 1, __ATOMIC_SEQ_CST)) {
        thread_t thread = nullptr;
        if (kernel_thread_start(curveThread, nullptr, &thread) != KERN_SUCCESS) {
            curve.thread = 0;
            return false;
        }
        thread_deallocate(thread);
    }
    if (which == 0 && tickEnters()) {                           // the report starts anew with every mode
        const uint64_t now = micros(mach_absolute_time());
        curveCount(now);
        bzero(curve.at, sizeof(curve.at));
        bzero(curve.why, sizeof(curve.why));
        bzero(curve.sum, sizeof(curve.sum));
        bzero(curve.most, sizeof(curve.most));
        curve.busySince = now;
        curve.busySum = 0;
        curve.ups = curve.downs = curve.looks = curve.waited = 0;
        __atomic_store_n(&tickBusy, 0, __ATOMIC_RELEASE);
    }
    __atomic_store_n(which == 0 ? &curve.mode : which == 1 ? &curve.low : &curve.test, value, __ATOMIC_SEQ_CST);
    curveKick();
    return true;
}
int tb321fu_gpu_curve_text(char *text, size_t size)
{
    const uint64_t now = micros(mach_absolute_time());
    for (unsigned tries = 0; tries < 20; tries++) {
        if (tickEnters()) {
            curveCount(now);
            __atomic_store_n(&tickBusy, 0, __ATOMIC_RELEASE);
            break;
        }
        IOSleep(1);
    }
    uint64_t all = 0;
    for (uint64_t at : curve.at) {
        all += at;
    }
    all = all ? all : 1;
    const uint64_t passed = now > curve.busySince && curve.busySince ? now - curve.busySince : 1;
    int n = snprintf(text, size, "curve %u low %u%s, at %u MHz, heat limit %u, full %d; %llu s, busy %llu.%llu %%; share", curve.mode, curve.low, curveRules() ? "" : " (not in charge)",
                     kGpuOpp[native_gpu_dcvs[1] < kGpuLevels ? native_gpu_dcvs[1] : 0][0] / 1000, kGpuOpp[heatCap][0] / 1000, tb321fu_full_now(), all / 1000000,
                     curve.busySum * 100 / passed, curve.busySum * 1000 / passed % 10);
    for (unsigned row = 1; row < kGpuLevels && n > 0 && (size_t)n < size; row++) {
        if (curve.at[row]) {
            n += snprintf(text + n, size - (size_t)n, " %u:%llu.%llu", kGpuOpp[row][0] / 1000, curve.at[row] * 100 / all, curve.at[row] * 1000 / all % 10);
        }
    }
    if (n > 0 && (size_t)n < size) {
        n += snprintf(text + n, size - (size_t)n, "; up %u (finger %u job %u load %u full %u) down %u (rest %u light %u heat %u), answer up %llu mean %u most, down %llu mean %u most, "
                      "job to thread %u most (us), %u looks%s", curve.ups, curve.why[gpu_curve::kInput], curve.why[gpu_curve::kJob], curve.why[gpu_curve::kLoad],
                      curve.why[gpu_curve::kFull], curve.downs, curve.why[gpu_curve::kCalm], curve.why[gpu_curve::kLight], curve.why[gpu_curve::kHeat],
                      curve.ups ? curve.sum[1] / curve.ups : 0, curve.most[1], curve.downs ? curve.sum[0] / curve.downs : 0, curve.most[0], curve.waited, curve.looks, curve.trial);
    }
    return n;
}
void tb321fu_gpu_curve_counts(uint32_t counts[4])
{
    counts[0] = native_gpu_dcvs[1];
    counts[1] = curve.jobs;
    counts[2] = curve.ups;
    counts[3] = curve.downs;
}

extern "C" void native_tb321fu_gpu_start(void)
{
    unsigned level = 0;
    if (!PE_parse_boot_argn("tb321fu-gpu", &level, sizeof(level)) || !level) {
        return;
    }
    if (level > kMaxLevel) {
        printf("tb321fu gpu: tb321fu-gpu=%u is not a level of 1 to %u\n", level, kMaxLevel);
        return;
    }
    ladder.last = level;
    thread_t thread = nullptr;
    if (kernel_thread_start(runLadder, nullptr, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    } else {
        printf("tb321fu gpu: no ladder thread\n");
    }
}

// ---- off for a sleep, and back (GpuRest.h: the registers' part) ----
// A thread of its own takes the driver's lock, so that nobody submits, takes the graphics down and waits; at the end it starts them again as after a hang.
// `remote.py set gpurest N`: 0 a sleep leaves them on, 1 it takes them down; 128 + S: now, awake, for S seconds (at most 20), a test: the picture stands still meanwhile.
// 160: started again as after a hang, but with nothing under way; 161: the same as if the controller did not answer. Both are tests of tb321fu_gpu_mend below.
extern "C" IOReturn native_adreno_rest(uint32_t wait_ms);       // NativeAdrenoPublish.cpp
extern "C" IOReturn native_adreno_rest_over(NativeAdrenoRestart restart, void *cookie);
extern "C" bool tb321fu_gpu_line_off(bool off);                 // Metal.cpp: the graphics' interrupt; off: nobody is in its handler any more. false: it did not work
static const uint32_t kRIntClear = 0x37, kGpuInterrupts = 0x33d283c2;      // as Metal.cpp has them
static const uint32_t kRSwReset = 0x43, kCbResume = 0x08;     // RBBM_SW_RESET_CMD; the bank's RESUME, bit 0: end the request that waits
static volatile uint32_t restWanted, restEnds;
static uint8_t *restFirmware;
static uint32_t restMs[2], restTries;
static const char *restVerdict = "";
static gpu_rest::Report restReport;
static bool restSlow, restCoreOn;

static uint64_t restClock(void *)
{
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000;
}
static const NativeAdrenoRingClock kRestClock = {nullptr, restClock, nullptr};

struct RestIo {
    uint32_t rd(uint32_t at) { return mmioRead(gmu.core, at); }
    void wr(uint32_t at, uint32_t value) { mmioWrite(gmu.core, at, value); barrier(); }
    uint32_t rscc(uint32_t at) { return mmioRead(gmu.rscc, at); }
    void wait(unsigned us) { IODelay(us); }
    bool slumber()
    {
        uint32_t message[3] = {}, set[5] = {};
        const char *answer = hfiSend(33, message, 3, set);
        if (answer) {
            printf("tb321fu gpu: rest, slumber %s, error %08x\n", answer, gmu.hfiError);
        }
        return !answer;
    }
};

static void restStep(const char *what)
{
    if (restSlow) {
        printf("tb321fu gpu: rest, %s\n", what);
        IOSleep(60);                                            // so that this line is out should the next step end everything
    }
}

// The core's own address table bank (faultReads has the controller's): state, fault, table.
static void restBank(const char *when)
{
    printf("tb321fu gpu: rest, %s, bank on %08x fault %08x at %016llx syndrome %08x, table %016llx id %08x, all %08x\n", when, mmioRead(gmu.smmu, gmu.cb0),
           mmioRead(gmu.smmu, gmu.cb0 + kCbFsr), (unsigned long long)mmioRead64(gmu.smmu, gmu.cb0 + kCbFar), mmioRead(gmu.smmu, gmu.cb0 + 0x68),
           (unsigned long long)mmioRead64(gmu.smmu, gmu.cb0 + 0x20), mmioRead(gmu.smmu, gmu.cb0 + 0x34), mmioRead(gmu.smmu, kSgfsr));
}

// The way to the memory (GBIF) is set once, at the start, but a deep sleep takes the base supply away and with it these words: afterwards large reads
// were a fifth to a quarter slower until the next start (found 2026-12-31). Written again before the core runs; what was lost is counted for the log.
static uint32_t roadLost, roadFirst;
static void restRoad(void)
{
    roadLost = roadFirst = 0;
    if (!gmu.gbif.base) {
        return;
    }
    for (uint32_t side = kQsbSide0; side <= kQsbSide3; side += 4) {
        const uint32_t old = mmioRead(gmu.gbif, side);
        if (old != kQsbValue) {
            roadFirst = roadLost++ ? roadFirst : old;
            mmioWrite(gmu.gbif, side, kQsbValue);
        }
    }
    const uint32_t config = mmioRead(gmu.gbif, 0), wanted = (config & 0x1fffffffu) | 1u << 29;
    if (config != wanted) {
        roadFirst = roadLost++ ? roadFirst : config;
        mmioWrite(gmu.gbif, 0, wanted);
    }
    barrier();
}

// From the controller's reset to a ring that takes work, as levels six to nine did it; what stayed on is not touched again.
static const char *restCore(NativeAdrenoRing *ring, uint32_t completed)
{
    RestIo io;
    uint32_t set[5] = {}, init = 0, status = 0, elapsed = 0, info = 0, p2s = 0, row = native_gpu_dcvs[1], word = 0;
    restStep("sequencer");
    if (!gpu_rest::wake(io, restReport)) {
        return restReport.step;
    }
    restStep("firmware");
    gmu.firmware = restFirmware;
    loadOn();
    gmu.firmware = nullptr;
    if (!cm3Start(mmioRead(gmu.core, kFwVersion), init, elapsed)) {
        return "the controller does not start";
    }
    if (!hfiOpen(status, elapsed)) {
        return "no messages";
    }
    restStep("tables");
    const char *verdict = hfiSend(kHfiPerfTable, keptPerf, kPerfDwords, set);
    verdict = verdict ? verdict : hfiSend(kHfiBwTable, keptBw, kBwDwords, set);
    if (!verdict && gpuAcd) {
        acdOn(set);
    }
    uint32_t start[2] = {0, 0};
    verdict = verdict ? verdict : hfiSend(kHfiCoreFwStart, start, 2, set);
    start[0] = start[1] = 0;
    verdict = verdict ? verdict : hfiSend(kHfiStart, start, 1, set);
    if (verdict) {
        return verdict;
    }
    const uint32_t most = gpuAcd ? kGpuLevels - 1 : kGpuLevels - 2;       // the top one only with the adaptive clock, and that may just have failed
    row = !row ? 1 : row > most ? most : row;
    if (!bandwidthWord(kGpuOpp[row][2], word)) {
        return "no bandwidth";
    }
    uint32_t vote[4] = {0, 1, row, word};
    if ((verdict = hfiSend(kHfiPerfVote, vote, 4, set))) {
        return verdict;
    }
    restStep("core");
    elapsed = 0;
    if (!oobTake(info, elapsed, set)) {
        return "the core is not granted";
    }
    uint32_t core = 0, gdscr = 0, fence = 0;
    if (!gxWords(core, gdscr, fence) || (core & kGxOff) || gdscr == UINT32_MAX || !(gdscr & kGdscDone) || fence) {
        return "the core stays off";
    }
    restCoreOn = true;
    restRoad();
    gpuInit(p2s);
    if (cachedWords[0]) {
        gpuWrite(0x3c02, cachedWords[1]);
        gpuWrite(0x3c01, cachedWords[0]);
    }
    restStep("ring");
    gpuWrite64(kRSqeBase, GpuSqeIova);
    if (ring->restart(completed)) {
        return "the ring does not start";
    }
    gpuWrite64(kRBvRptrAddr, GpuMemptrsIova + 8);
    gpuWrite(kRSqeCntl, 1);
    barrier();
    pwrupList();
    NativeAdrenoCpInit first;
    const NativeAdrenoCpInitConfig config = {GpuSqeIova, GpuPwrupIova, 1};
    uint32_t unfenced = 0;
    if (first.run(&kRingIo, ring, &config, &unfenced, false) || ring->idle(&kRestClock, 100000)) {
        return "the core's processor does not start";
    }
    const uint32_t secure[2] = {kSecureMode, 0};
    if (ring->submitUnfenced(secure, 2) || ring->idle(&kRestClock, 100000)) {
        return "it does not leave the secure mode";
    }
    if (gpuRead(kRHwFault) || gpuRead(kRProtectStatus) || (mmioRead(gmu.smmu, gmu.cb0 + kCbFsr) & kFsrFault)) {
        printf("tb321fu gpu: rest, the core: hardware %08x, protection %08x, status %08x %08x, interrupts %08x, cp %08x, ring %x of %x\n", gpuRead(kRHwFault), gpuRead(kRProtectStatus),
               gpuRead(kRStatus), gpuRead(kRStatus3), gpuRead(kRIntStatus), gpuRead(kRCpInterrupt), gpuRead(kRRbRptr), gpuRead(kRRbWptr));
        restBank("at the fault");
        return "a fault";
    }
    gpuWrite(kRIntClear, kGpuInterrupts);
    gpuWrite(kRIntMask, kGpuInterrupts);
    barrier();
    oobClear();
    native_gpu_dcvs[1] = row;
    return nullptr;
}

// Before another try: what the core still had under way must have ended, else the reset would cut it off in the middle. false: then no more tries.
static bool restDrained(void)
{
    if (!restCoreOn || (mmioRead(gmu.core, kSptprac) & kGxOff)) {
        return true;
    }
    uint32_t answer[2] = {};
    for (unsigned n = 0; n < 2; n++) {
        gpuWrite(kRRbbmGbifHalt, n ? 3 : 1);
        barrier();
        for (unsigned waited = 0; waited < 20000 && !((answer[n] = gpuRead(kRRbbmGbifHalt + 1)) & (1u << n)); waited += 10) {
            IODelay(10);
        }
    }
    gpuWrite(kRRbbmGbifHalt, 0);
    barrier();
    if (!gpu_rest::drained(answer)) {
        printf("tb321fu gpu: rest, the core does not let go of the memory (%x %x)\n", answer[0], answer[1]);
        return false;
    }
    return true;
}

static IOReturn restBack(void *, NativeAdrenoRing *ring, uint32_t completed)
{
    restBank("back");
    const uint32_t stale = mmioRead(gmu.smmu, gmu.cb0 + kCbFsr);
    if (stale & kFsrFault) {                                    // from before: it is not this start's
        mmioWrite(gmu.smmu, gmu.cb0 + kCbFsr, stale);
        barrier();
    }
    for (restTries = 1;; restTries++) {
        restVerdict = restCore(ring, completed);
        if (!restVerdict) {
            restVerdict = "ok";
            return kIOReturnSuccess;
        }
        uint32_t set[5] = {};
        faultReads(set);
        printf("tb321fu gpu: rest, try %u: %s (%08x), gmu %08x %08x, smmu %08x %08x %08x, core %08x\n", restTries, restVerdict, restReport.word, set[0], set[1], set[2],
               set[3], set[4], mmioRead(gmu.core, kSptprac));
        const bool drained = restTries < 3 && restDrained();
        oobClear();
        if (!drained) {
            return kIOReturnIOError;
        }
        RestIo io;
        restReport = {};
        if (!gpu_rest::still(io, restReport)) {
            printf("tb321fu gpu: rest, %s (%08x)\n", restReport.step, restReport.word);
        }
        IOSleep(restTries < 2 ? 5 : 200);
    }
}

// ---- started again after a hang ----
// NativeAdrenoSubmit::recover calls this through Metal.cpp's hook, on the hang check's thread, which holds the driver's lock: nobody submits, and the thread of a
// rest waits for that lock before it touches anything. The core loses its power and comes back the way it does after every sleep (restBack); the job that hung is
// skipped, the others are given to the ring again by recover(). Any answer but success means the graphics are lost until the tablet starts again.
struct MendIo : RestIo {
    NativeAdrenoRing *ring = nullptr;
    bool deaf = false;                                          // a test: the controller is not asked
    IOReturn bus = kIOReturnSuccess;
    uint32_t cfg = 0;
    bool dark() { return mmioRead(gmu.core, kSptprac) & kGxOff; }                      // nothing of the core may be touched any more
    bool off() { return (mmioRead(gmu.core, kSptprac) & kGxOff) == kGxOff; }            // clock and supply are both gone
    bool slumber() { oobClear(); return !deaf && RestIo::slumber(); }
    void stop()
    {
        if (!dark()) {
            gpuWrite(kRIntMask, 0);
            gpuWrite(kRSqeCntl, 3);
            (void)gpuRead(kRSqeCntl);
            barrier();
        }
    }
    // The last requests end, and what the core asks for now waits outside. A request that waits for our word on a missing page would never end: it is refused.
    bool halt()
    {
        for (unsigned tries = 0; !dark() && tries < 3; tries++) {
            if (!(bus = ring->busHalt(true, 200000))) {
                return true;
            }
            const uint32_t fault = mmioRead(gmu.smmu, gmu.cb0 + kCbFsr);
            if (fault & kFsrFault) {
                if (fault & 1u << 30) {
                    mmioWrite(gmu.smmu, gmu.cb0 + kCbResume, 1);
                }
                mmioWrite(gmu.smmu, gmu.cb0 + kCbFsr, fault);
                barrier();
            }
        }
        return dark();
    }
    // Linux's a6xx_gpu_sw_reset and, for a core its controller left on, the switch of its supply (gdsc.c), which then stands as at the first start.
    void reset()
    {
        gpuWrite(kRSwReset, 1);
        (void)gpuRead(kRSwReset);
        IODelay(110);
        gpuWrite(kRSwReset, 0);
        (void)gpuRead(kRSwReset);
        barrier();
        Window cc = {};
        if (!mapWindow(cc, kGpuCc, kGpuCcBytes, true)) {
            return;
        }
        mmioWrite(cc, kGxGdscr, mmioRead(cc, kGxGdscr) | kCollapse);
        barrier();
        for (unsigned waited = 0; ((cfg = mmioRead(cc, kGxCfgGdscr)) & kGdscDone) && waited < 2000; waited += 10) {
            IODelay(10);
        }
        unmapWindow(cc);
    }
};
static const char *const kCutWords[] = {"NOT cut", "cut", "cut by force"};

static IOReturn mend(NativeAdrenoRing *ring, uint32_t completed, bool deaf)
{
    const uint64_t began = restClock(nullptr);
    const char *verdict = !gpuUp || __atomic_load_n(&restState, __ATOMIC_ACQUIRE) == 4 || __atomic_load_n(&mending, __ATOMIC_ACQUIRE) ? "they are not up"
                          : !restFirmware ? "no firmware was kept" : nullptr;
    __atomic_store_n(&mending, 1, __ATOMIC_SEQ_CST);
    for (unsigned waited = 0; !verdict && (__atomic_load_n(&tickBusy, __ATOMIC_SEQ_CST) || __atomic_load_n(&touching, __ATOMIC_SEQ_CST)); waited++) {
        IOSleep(1);
        verdict = waited > 2500 ? "somebody else is at their registers" : nullptr;
    }
    if (!verdict && !tb321fu_gpu_line_off(true)) {
        verdict = "their interrupt does not go off";
    }
    IOReturn status = kIOReturnNotReady;
    if (!verdict) {
        MendIo io;
        io.ring = ring;
        io.deaf = deaf;
        restSlow = false;
        const gpu_rest::Cut how = gpu_rest::cut(io, restReport);
        printf("tb321fu gpu: mend, %s in %u ms, %s (%08x), bus %x, controller %x before %x, core %08x supply %08x, sequencer %08x\n", kCutWords[how],
               static_cast<uint32_t>((restClock(nullptr) - began) / 1000), restReport.step ? restReport.step : "clean", restReport.word, static_cast<uint32_t>(io.bus),
               restReport.state, restReport.before, mmioRead(gmu.core, kSptprac), io.cfg, mmioRead(gmu.rscc, kRscStatus0));
        restCoreOn = false;
        status = how == gpu_rest::kCutNot ? static_cast<IOReturn>(kIOReturnTimeout) : restBack(nullptr, ring, completed);
        verdict = how == gpu_rest::kCutNot ? restReport.step : status ? restVerdict : nullptr;
        if (!status && !tb321fu_gpu_line_off(false)) {
            printf("tb321fu gpu: mend, their interrupt did NOT come back\n");
        }
    }
    printf("tb321fu gpu: mend, %s after %u ms, fence %u, %s, answer %x\n", status ? "the graphics are LOST" : "the graphics run again",
           static_cast<uint32_t>((restClock(nullptr) - began) / 1000), completed, verdict ? verdict : "ok", static_cast<uint32_t>(status));
    __atomic_store_n(&mending, status ? 2 : 0, __ATOMIC_SEQ_CST);
    return status;
}

// At once when a hang is found, before anything is printed: what the core has finished until then stays finished.
extern "C" void tb321fu_gpu_stop(void)
{
    MendIo io;
    if (gpuUp && !io.dark()) {
        gpuWrite(kRSqeCntl, 3);
        barrier();
    }
}
extern "C" IOReturn tb321fu_gpu_mend(NativeAdrenoRing *ring, uint32_t completed)
{
    return mend(ring, completed, false);
}

static IOReturn mendTried(void *deaf, NativeAdrenoRing *ring, uint32_t completed)
{
    return mend(ring, completed, deaf != nullptr);
}
static void mendThread(void *argument, wait_result_t)
{
    const IOReturn ready = native_adreno_rest(1500);
    if (ready) {
        printf("tb321fu gpu: mend, NOT tried: there was always work\n");
    } else {
        const IOReturn status = native_adreno_rest_over(mendTried, argument);
        printf("tb321fu gpu: mend, tried%s, answer %x\n", argument ? " by force" : "", static_cast<uint32_t>(status));
    }
    thread_terminate(current_thread());
}
static int mendTry(bool deaf)
{
    static uint8_t yes;
    thread_t thread = nullptr;
    if (!gpuUp || __atomic_load_n(&restState, __ATOMIC_ACQUIRE) || __atomic_load_n(&mending, __ATOMIC_ACQUIRE) ||
        kernel_thread_start(mendThread, deaf ? &yes : nullptr, &thread) != KERN_SUCCESS) {
        return 16;                                              // EBUSY
    }
    thread_deallocate(thread);
    return 0;
}

// The controller's firmware is kept from the start on: after a hang is no time to look for it.
static void restKeep(void)
{
    const uint8_t *addon = nullptr;
    uint64_t bytes = 0;
    uint32_t entries = 0;
    const char *verdict = addonFind(addon, bytes, entries) ? firmwareRead(addon, bytes, entries, kGmuPin, restFirmware) : kGmuPin.absent;
    if (verdict) {
        printf("tb321fu gpu: mend, no firmware kept: %s\n", verdict);
    }
}

static void restThread(void *argument, wait_result_t)
{
    const uint32_t seconds = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(argument));
    const uint64_t began = restClock(nullptr);
    RestIo io;
    restReport = {};
    restSlow = seconds != 0;
    const char *verdict = nullptr;
    if (!restFirmware) {                                        // once, and kept: the way back should not need to unpack it
        const uint8_t *addon = nullptr;
        uint64_t bytes = 0;
        uint32_t entries = 0;
        verdict = addonFind(addon, bytes, entries) ? firmwareRead(addon, bytes, entries, kGmuPin, restFirmware) : kGmuPin.absent;
    }
    for (unsigned waited = 0; !verdict && __atomic_load_n(&tickBusy, __ATOMIC_SEQ_CST); waited++) {
        IOSleep(1);
        verdict = waited > 2000 ? "the speed thread does not let go" : nullptr;
    }
    if (!verdict && native_adreno_rest(1500)) {
        verdict = "there was always work";
    }
    if (verdict) {
        printf("tb321fu gpu: rest, NOT down: %s\n", verdict);
        __atomic_store_n(&restState, 0, __ATOMIC_SEQ_CST);
        thread_terminate(current_thread());
    }
    // From here on the driver's lock is ours. Everything that can say no comes before the first step that is not taken back by itself.
    restStep("quiet");
    uint32_t acknowledged[2] = {};
    for (unsigned waited = 0; !verdict && __atomic_load_n(&touching, __ATOMIC_SEQ_CST); waited++) {
        IOSleep(1);
        verdict = waited > 1000 ? "somebody else is at its registers" : nullptr;
    }
    if (!verdict && !gpu_rest::quiet(io, restReport)) {
        verdict = restReport.step;
    }
    if (!verdict && !tb321fu_gpu_line_off(true)) {
        verdict = "its interrupt does not go off";
    }
    if (!verdict && (cpRing.drainBus(acknowledged) || !gpu_rest::drained(acknowledged))) {
        verdict = "its way to the memory is not empty";
    }
    if (verdict) {
        (void)tb321fu_gpu_line_off(false);
        (void)native_adreno_rest_over(nullptr, nullptr);
        printf("tb321fu gpu: rest, NOT down: %s (%08x, bus %x %x)\n", verdict, restReport.word, acknowledged[0], acknowledged[1]);
        __atomic_store_n(&restState, 0, __ATOMIC_SEQ_CST);
        thread_terminate(current_thread());
    }
    restStep("down");
    restCoreOn = false;
    restBank("before");
    const bool clean = gpu_rest::down(io, restReport);
    restMs[0] = static_cast<uint32_t>((restClock(nullptr) - began) / 1000);
    printf("tb321fu gpu: rest, down in %u ms, %s%s (%08x), controller %x before %x, core %08x, sequencer %08x, bus %x %x\n", restMs[0], clean ? "clean" : "NOT clean: ",
           restReport.step ? restReport.step : "", restReport.word, restReport.state, restReport.before, mmioRead(gmu.core, kSptprac), mmioRead(gmu.rscc, kRscStatus0), acknowledged[0], acknowledged[1]);
    if (clean) {                                                // otherwise back at once: nobody knows what it still asks for
        __atomic_store_n(&restState, 2, __ATOMIC_SEQ_CST);
    }
    for (uint32_t waited = 0; clean && !__atomic_load_n(&restEnds, __ATOMIC_ACQUIRE) && (!seconds || waited < seconds * 1000); waited += 2) {
        IOSleep(2);
    }
    const uint64_t back = restClock(nullptr);
    __atomic_store_n(&restState, 3, __ATOMIC_SEQ_CST);
    const IOReturn status = native_adreno_rest_over(restBack, nullptr);
    if (!status && !tb321fu_gpu_line_off(false)) {
        printf("tb321fu gpu: rest, its interrupt did NOT come back\n");
    }
    restMs[1] = static_cast<uint32_t>((restClock(nullptr) - back) / 1000);
    printf("tb321fu gpu: rest, %s in %u ms, tries %u, %s, answer %x; bus limits lost %u (first %08x)\n", status ? "did NOT come back" : "back", restMs[1], restTries,
           restVerdict, static_cast<uint32_t>(status), roadLost, roadFirst);
    __atomic_store_n(&restState, status ? 4 : 0, __ATOMIC_SEQ_CST);
    thread_terminate(current_thread());
}

static bool restGoes(uint32_t seconds)
{
    uint32_t up = 0;
    if (!gpuUp || __atomic_load_n(&mending, __ATOMIC_ACQUIRE) || !__atomic_compare_exchange_n(&restState, &up, 1, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        return false;
    }
    restEnds = 0;
    thread_t thread = nullptr;
    if (kernel_thread_start(restThread, reinterpret_cast<void *>(static_cast<uintptr_t>(seconds)), &thread) != KERN_SUCCESS) {
        __atomic_store_n(&restState, 0, __ATOMIC_SEQ_CST);
        return false;
    }
    thread_deallocate(thread);
    return true;
}

// Tb321fuNight.cpp: a thread, about to sleep and back. false: they are still on their way, and nothing they need may go down.
static bool restSettled(void)
{
    const uint32_t now = __atomic_load_n(&restState, __ATOMIC_ACQUIRE);
    return now != 1 && now != 3 && __atomic_load_n(&mending, __ATOMIC_ACQUIRE) != 1;
}
extern "C" bool tb321fu_gpu_rest_going(bool sleeping)
{
    if (sleeping) {
        for (unsigned n = 0; n < 2500 && restWanted; n++) {     // a test that still runs ends first
            const uint32_t now = __atomic_load_n(&restState, __ATOMIC_ACQUIRE);
            if (!now || now == 4) {
                break;
            }
            IOSleep(10);
        }
        if (restWanted && restGoes(0)) {
            for (unsigned n = 0; n < 2500 && __atomic_load_n(&restState, __ATOMIC_ACQUIRE) == 1; n++) {
                IOSleep(2);
            }
            for (unsigned n = 0; n < 1500 && !restSettled(); n++) {        // it did not go cleanly and is on its way back
                IOSleep(2);
            }
        }
        if (!restSettled()) {
            printf("tb321fu gpu: rest, still on its way\n");
        }
        return restSettled();
    }
    __atomic_store_n(&restEnds, 1, __ATOMIC_RELEASE);
    for (unsigned n = 0; n < 1500; n++) {
        const uint32_t now = __atomic_load_n(&restState, __ATOMIC_ACQUIRE);
        if (!now || now == 4) {
            return true;
        }
        IOSleep(2);
    }
    printf("tb321fu gpu: rest, NOT back in 3 s, it goes on by itself\n");
    return false;
}

extern "C" bool tb321fu_gpu_resting(void)
{
    return __atomic_load_n(&restState, __ATOMIC_ACQUIRE) == 2;
}

extern "C" int tb321fu_gpu_rest_set(uint32_t value)
{
    if (value < 2) {
        restWanted = value;
        return 0;
    }
    if (value == 160 || value == 161) {
        return mendTry(value == 161);
    }
    return value > 128 && value <= 148 ? restGoes(value - 128) ? 0 : 16 : 22;      // EBUSY, EINVAL
}
