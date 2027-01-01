#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later AND BSD-2-Clause-Patent
import os
import argparse
import hashlib
import json
import plistlib
import re
import struct
import sys
import tempfile
import tomllib
import zlib
from pathlib import Path
from xml.parsers.expat import ExpatError

sys.path.insert(0, str(Path(__file__).resolve().parent))
from tb321fu_maps import adt_child, adt_node, payload_efi

PREPARED_PROBE = ['--no-reset']
PREPARED_STAGES = ('3', '4', '4-smp', '4b', '5a-hc', '5a-smmu', '5a', '5c', '6a', '6b', '6c-first', '6c', '7c-first',
                   '7c', '7f-first', '7f', '7g-first', '7g', '7i-first', '7i', '7j-first', '7j', '7k-first', '7k',
                   '7l-first', '7l', '7m-first', '7m', '7n-first', '7n', '7o-first', '7o', '7p-first', '7p')
STAGES = ('2', '3', '4', '4-smp', '4b', '5a-hc', '5a-smmu', '5a', '5c', '6a', '6b', '6c-first', '6c', '7c-first', '7c',
          '7f-first', '7f', '7g-first', '7g', '7i-first', '7i', '7j-first', '7j', '7k-first', '7k', '7l-first', '7l',
          '7m-first', '7m', '7n-first', '7n', '7o-first', '7o', '7p-first', '7p', 'routine')
PROBES = {'5a-hc': '2', '5a-smmu': '7', '5a': '10', '5c': '11'}
ONE_CORE = ('native-ufs-probe', 'native-ufs-root', 'native-source-storage', 'sheng-log', 'sheng-data-persist')
AUTORESET_MAX = 2400
PING_PERIOD = 10
INPUTS = {'kernel': 'kernel.macho', 'trust_cache': 'kernel.macho.trustcache', 'data_ramdisk': 'scratch-data.img',
          'root_policies': 'kernel.macho.vroot', 'gpu_addon': 'kernel.macho.gpuaddon'}
DEVICE = Path(__file__).resolve().parents[1]
WINDOWS = ('OS', 'SystemOS', 'App')
ENTRY_KEYS = {'id', 'title', 'type', 'path', 'initrd', 'args', 'enabled'}
RAMDISK_RECORDS = {'packed': ['PackedRAMDisk'], 'dense': ['RAMDisk'], 'none': []}
RAM_PATH_MAX, RAM_SEED_MAX, RAM_STAGES = 0x80000000, 0x40000000, ('6a', '6b')
TRACE_STAGES = ('7c-first', '7c', '7f-first', '7f', '7g-first', '7g', '7i-first', '7i', '7j-first', '7j', '7k-first',
                '7k', '7l-first', '7l', '7m-first', '7m', '7n-first', '7n', '7o-first', '7o', '7p-first', '7p')
HELD_STAGES = ('7n-first', '7n')
SMP_STAGES = ('7o-first', '7o', '7p-first', '7p')
LEVEL_STAGES = AWAKE_STAGES = ('7p-first', '7p')
ROW_STAGES = ('7m-first', '7m', *HELD_STAGES, *SMP_STAGES)
OPTIONAL = {'exec-log': (('1',), ('6a', '6b', '6c-first', '6c', *TRACE_STAGES)),
            'initproc-trace': (('1',), TRACE_STAGES),
            'crash-trace': (('1',), TRACE_STAGES),
            'tb321fu-gpu': (('1', '2', '3'), ('7f-first', '7f', '7g-first', '7g')),
            'fb-half-rows': (('0',), ROW_STAGES),
            'fb-half-rate': (('0',), HELD_STAGES),
            'tb321fu-pointer': (('1', '2'), LEVEL_STAGES),
            'tb321fu-remote': (('1',), LEVEL_STAGES),
            'acm_fastsim': (('1',), LEVEL_STAGES),  # AppleCredentialManager without a secure chip
            # 7p is the stage for daily use: the log stream keeps a core busy and can hold up loginwindow.
            'tb321fu-logstream': (('0', '1'), ('7p',)),
            'tb321fu-touch': (('1', '2', '3', '4'), LEVEL_STAGES),
            'wifi': (('0', '1', '2', '3', '4', '5'), LEVEL_STAGES),
            'fb-half-helpers': (('0', '1', '2', '3', '4'), LEVEL_STAGES),
            'dpu-scanout': (('0', '1', '2'), LEVEL_STAGES),
            'tb321fu-fast-cores': (('0', '1'), LEVEL_STAGES),
            'tb321fu-touch-screen': (('0', '1', '2'), LEVEL_STAGES),
            'tb321fu-motion': (('0', '1'), LEVEL_STAGES),
            'tb321fu-bluetooth': (('0', '1'), LEVEL_STAGES),
            'tb321fu-backlight': (('0', '1', '3'), LEVEL_STAGES),
            'tb321fu-battery': (('0', '1', '2'), LEVEL_STAGES),
            'tb-sleep': (('1',), LEVEL_STAGES),   # the deep sleep's settings at the start
            'tb-curve': (('0', '1', '2', '3'), LEVEL_STAGES),   # the graphics' speed curve (package/gpu/GpuCurve.h)
            'tb-clock': (('0', '1'), LEVEL_STAGES),   # the whole system counts at Apple's 24 MHz (patches/xnu-12377/tb321fu-timebase-switch.patch)
            'tb-gfault': (('0', '1'), LEVEL_STAGES),   # for finding faults: each finished graphics job looks for a wrong address (package/gpu/Metal.cpp)
            'diag': (('0', '1'), LEVEL_STAGES),        # for measuring: more lines on the console
            'aks-grace': (('-1',), LEVEL_STAGES),
            'cs-lazy': (('0', '1'), LEVEL_STAGES),
            'bt_pcie_srs': (('2',), LEVEL_STAGES),
            'bt-transport-override': (('3',), LEVEL_STAGES),
            'tb321fu-fast-cache': (('0', '1'), LEVEL_STAGES),
            'tb321fu-gpu-slow': (('0', '1'), LEVEL_STAGES),
            'dpu-early': (('0', '1'), LEVEL_STAGES),
            'vsync-fixed': (('1',), LEVEL_STAGES),
            'vmm-hide': (('WindowServer', 'WindowServer,bluetoothd,BlueTool',
                          'WindowServer,bluetoothd,BlueTool,corebrightnessd,ControlCenter'), LEVEL_STAGES),
            'adsp': (('1', '2'), LEVEL_STAGES),
            'audio': (('1', '2', '3', '4'), LEVEL_STAGES)}
METAL_STAGES = ('7l-first', '7l', *ROW_STAGES)
METAL_NAMED = ', '.join(METAL_STAGES[:-1]) + f' and {METAL_STAGES[-1]}'
REQUIRED = {'tb321fu-gpu': ((('4', '5', '6'), ('7i-first', '7i')), (('7', '8'), ('7j-first', '7j')),
                           (('9',), ('7k-first', '7k')), (('10',), METAL_STAGES)),
            'gpu-addon': ((('1',), METAL_STAGES),),
            'fb-half-rate': ((('10',), ('7o-first', '7o')), (('20', '60'), LEVEL_STAGES)),
            'tb321fu-gpu-level': ((('8', '9', '10', '11'), LEVEL_STAGES),)}
DISPLAY_STAGES = ('7f-first', '7f', '7g-first', '7g', '7i-first', '7i', '7j-first', '7j', '7k-first', '7k', '7l-first',
                  '7l', *ROW_STAGES)
# The panel refreshes at 120 Hz; only the direct scanout keeps up with it.
REQUIRED['vsync'] = ((('60',), tuple(s for s in DISPLAY_STAGES if s not in LEVEL_STAGES)), (('60', '120'), LEVEL_STAGES))
DISPLAY_AUTORESET, ROW_AUTORESET = '480', '900'
LOG_STAGES = ('7g-first', '7g', *ROW_STAGES)
GMU_FIRMWARE = ('firmware/gmu_gen70900.bin', 0o644, 78588,
                '9685f62c42543befcaee68d25355e16bf55cdb0d573bddcc9f6633f59eec3f72')
SQE_FIRMWARE = ('firmware/gen70900_sqe.fw', 0o644, 85044,
                'a739a1ef14e4418c5a1f1e1da444deb71aeeb4a31370ab41a4dddf378ab5683d')
# This tablet's own Lenovo-signed file from /vendor/firmware; the ZUXOS 1.1.10.308
# units differ in this one from the tablet the port was developed on.
ZAP_FIRMWARE = ('firmware/gen70900_zap.mbn', 0o644, 12088,
                '8fde8e94ffede22c2435721994377d0053346b3073bb5c2236cf320036e972e9')
FIRMWARE_STAGES = {'7i-first': (GMU_FIRMWARE,), '7i': (GMU_FIRMWARE,), '7j-first': (GMU_FIRMWARE, SQE_FIRMWARE),
                   '7j': (GMU_FIRMWARE, SQE_FIRMWARE), '7k-first': (GMU_FIRMWARE, SQE_FIRMWARE, ZAP_FIRMWARE),
                   '7k': (GMU_FIRMWARE, SQE_FIRMWARE, ZAP_FIRMWARE),
                   '7l-first': (GMU_FIRMWARE, SQE_FIRMWARE, ZAP_FIRMWARE),
                   '7l': (GMU_FIRMWARE, SQE_FIRMWARE, ZAP_FIRMWARE),
                   '7m-first': (GMU_FIRMWARE, SQE_FIRMWARE, ZAP_FIRMWARE),
                   '7m': (GMU_FIRMWARE, SQE_FIRMWARE, ZAP_FIRMWARE),
                   '7n-first': (GMU_FIRMWARE, SQE_FIRMWARE, ZAP_FIRMWARE),
                   '7n': (GMU_FIRMWARE, SQE_FIRMWARE, ZAP_FIRMWARE),
                   '7o-first': (GMU_FIRMWARE, SQE_FIRMWARE, ZAP_FIRMWARE),
                   '7o': (GMU_FIRMWARE, SQE_FIRMWARE, ZAP_FIRMWARE),
                   '7p-first': (GMU_FIRMWARE, SQE_FIRMWARE, ZAP_FIRMWARE),
                   '7p': (GMU_FIRMWARE, SQE_FIRMWARE, ZAP_FIRMWARE)}
PIN_STAGES = {pin[0]: tuple(stage for stage, pins in FIRMWARE_STAGES.items() if pin in pins)
              for pin in (GMU_FIRMWARE, SQE_FIRMWARE, ZAP_FIRMWARE)}
DISPLAY = {'offline-mobile-graphics-load': '1', 'offline-legacy-register': '1', 'offline-legacy-gop': '1',
           'offline-legacy-unit-scale': '2', 'offline-legacy-pm': '1', 'offline-legacy-validate': '1',
           'offline-legacy-transfer': '1', 'offline-legacy-phase': '4', 'offline-legacy-cpu-present': '1',
           'fb-half': '2'}
ROOT_RECORDS = ('RootPolicies', 'GpuAddon')
MAXVNODES, CONFIG_VNODES = 32768, 1024
CORES = 8
SHIM, SHIM_MODE = 'bootshim/apfs_boot_util', 0o755
BUNDLES, BUNDLE = 'GPUBundles/', 'GPUBundles/NativeAdrenoMetal.bundle/'
BUNDLE_PLIST, BUNDLE_EXECUTABLE = f'{BUNDLE}Contents/Info.plist', f'{BUNDLE}Contents/MacOS/NativeAdrenoMetal'
BUNDLE_CLASS, MARKER, MARKER_MODE = 'NativeAdrenoMetalDevice', 'GPUBundles/NativeAdrenoMetal.publish', 0o644
LOGS, LOGS_MODE = {'Library/LaunchDaemons/org.unixnu.tb321fu.logstream.plist':
                   'package/LaunchDaemons/org.unixnu.tb321fu.logstream.plist',
                   'logstream/logstream.sh': 'package/logstream/logstream.sh'}, 0o644
AWAKE = {f'Library/LaunchDaemons/org.unixnu.tb321fu.{job}.plist': f'package/LaunchDaemons/org.unixnu.tb321fu.{job}.plist'
         for job in ('awake', 'growdata', 'webcam')}
LOGINTURN, LOGINTURN_JOB = 'bin/tb321fu-loginturn', 'Library/LaunchAgents/org.unixnu.tb321fu.loginturn.plist'
AWAKE[LOGINTURN_JOB] = 'package/LaunchAgents/org.unixnu.tb321fu.loginturn.plist'
# What the boot stage may carry of the awake job: the loginturn program is not open (lab/pack-metal.sh
# takes it from a build the port does not hold), so the boot shim cannot pair its agent with its program,
# and the pair check below refuses an agent alone. The account and root stages take it from the package.
BOOT_AWAKE = {name: path for name, path in AWAKE.items() if name != LOGINTURN_JOB}
# The one-time job that puts the owner's account on the tablet, with the files account-files.py makes.
ACCOUNT = {'Library/LaunchDaemons/org.unixnu.tb321fu.account.plist': 'package/LaunchDaemons/org.unixnu.tb321fu.account.plist',
           'account/account.sh': 'package/account/account.sh', 'account/hash.js': 'package/account/hash.js'}
ACCOUNT_MADE = ('account/names', 'account/hash.plist', 'account/skip.plist')
WIFI_FIRMWARE = {'EFI/UniXNU/firmware/Wifi/amss.bin': '43aadfd3', 'EFI/UniXNU/firmware/Wifi/m3.bin': '0e72f44d',
                 'EFI/UniXNU/firmware/Wifi/board-2.bin': '1abee713', 'EFI/UniXNU/firmware/Wifi/board.bin': '0ef5f6f3'}
SPEAKER = 'audio/Tb321fuAudio.driver/'
SPEAKER_CODE = f'{SPEAKER}Contents/MacOS/Tb321fuAudio'
SPEAKER_FILES = {f'{SPEAKER}Contents/Info.plist': 0o644, SPEAKER_CODE: 0o755, f'{SPEAKER}Contents/_CodeSignature/CodeResources': 0o644}
SOUND_FIRMWARE = {'EFI/UniXNU/firmware/Adsp/adsp.mbn': 'c232fbcc', 'EFI/UniXNU/firmware/Adsp/adsp_dtb.mbn': '74b4a6ce',
                  'EFI/UniXNU/firmware/Adsp/aw88461_tb321fu.bin': 'e68eaaa7'}
BLUETOOTH_FIRMWARE = {'EFI/UniXNU/firmware/Bluetooth/hmtbtfw20.tlv': 'b4e7f61e',
                      'EFI/UniXNU/firmware/Bluetooth/hmtnv20.bin': '513bef77'}
VIDEO_FIRMWARE = {'EFI/UniXNU/firmware/Video/vpu33_4v.mbn': '1837026a'}
VIDEO_TEST = 'bin/tb321fu-video-test'
WEBCAM = 'bin/tb321fu-webcam'
STAND_IN = 'bin/unixnu-absentd'  # answers for the daemons the kernel refuses (deny-exec)
RAY_APPS = 'bin/raytracing'  # the user's list of apps that get ray tracing; a script, so nothing for the trust cache
RAY_APPS_SOURCE = 'apps/raytracing/raytracing'
WIFI_HELPER, WIFI_HELPER_MODE = 'bin/unixnu-wpa_supplicant', 0o755
WIFI_TEXTS = {'etc/wifi/wpa_supplicant.conf': 'package/wifi/wpa_supplicant.conf',
              'Library/LaunchDaemons/org.unixnu.wifi.supplicant.plist':
              'package/LaunchDaemons/org.unixnu.wifi.supplicant.plist'}
LC_CODE_SIGNATURE, SUPERBLOB, CODEDIRECTORY, SHA256, SHA384 = 0x1d, 0xfade0cc0, 0xfade0c02, 2, 4


def expected(stage):
    at = STAGES.index(stage)
    wanted = {} if stage == 'routine' else {'uefi-watchdog': '1'}
    if STAGES.index('4') <= at < STAGES.index('routine'):
        wanted['usb-console'] = '1'
    if stage == '4-smp' or stage in SMP_STAGES:
        wanted['smp'] = '0' if os.environ.get('NAP_TEST') else '1'   # nap-image.sh: one processor, for the sleep test alone
    if stage in SMP_STAGES:
        wanted.update({'armcpu-spi-ipi': '1', 'armcpu-self-ipi': '1'})
    if stage in PROBES:
        wanted['native-ufs-probe'] = PROBES[stage]
    if at >= STAGES.index('6a'):
        wanted.update({'native-ufs-root': '1', 'native-source-storage': '1', 'disable-watchdogd': '1',
                       'sched_preemption_disable_debug_mode': '0', 'interrupt-masked-debug-mode': '0',
                       'apfs-boot-shim': '1'})
    if at >= STAGES.index('6b'):
        wanted['sheng-log'] = '1'
    if at >= STAGES.index('6c-first'):
        wanted['sheng-data-persist'] = '2'
    if stage in ('6c-first', '7c-first', '7f-first', '7g-first', '7i-first', '7j-first', '7k-first', '7l-first',
                 '7m-first', '7n-first', '7o-first', '7p-first'):
        wanted['data-reset'] = '1'
    if at >= STAGES.index('7c-first'):
        wanted.update({'aks': '1', 'offline-key-events': '1'})
    if stage in DISPLAY_STAGES:
        wanted.update(DISPLAY, autoreset=ROW_AUTORESET if stage in ROW_STAGES else DISPLAY_AUTORESET)
    if stage in LOG_STAGES:
        if stage != '7p':
            wanted['tb321fu-logstream'] = '1'
    return wanted


def argument_failures(arguments, stage):
    values = {}
    for argument in arguments:
        name, _, value = argument.partition('=')
        values.setdefault(name, []).append(value)
    wanted = expected(stage)
    optional = {name: wants for name, (wants, stages) in OPTIONAL.items() if stage in stages}
    required = {name: wants for name, pairs in REQUIRED.items() for wants, stages in pairs if stage in stages}
    allowed = {'-v', 'vc-text', *wanted, *optional, *required} | (set() if stage == 'routine' else {'autoreset'}) | (
        {'uefi-watchdog-hang'} if stage == '3' else set())
    failures = [f'{name} given {len(found)} times' for name, found in values.items() if len(found) > 1]
    if os.environ.get('NAP_TEST'):                              # nap-image.sh: parts left out on purpose, started from memory alone
        return failures
    failures += [f'{name} is not an argument of stage {stage}' for name in values if name not in allowed]
    failures += [f'{name}={values.get(name, [None])[0]} where stage {stage} needs {want}'
                 for name, want in wanted.items() if values.get(name, [None])[0] != want]
    failures += [f'{name}={values[name][0]} where stage {stage} takes only ' +
                 ' or '.join(f'{name}={want}' for want in wants)
                 for name, wants in optional.items() if name in values and values[name][0] not in wants]
    failures += [f'{name}={values.get(name, [None])[0]} where stage {stage} needs ' +
                 ' or '.join(f'{name}={want}' for want in wants)
                 for name, wants in required.items() if values.get(name, [None])[0] not in wants]
    failures += [f'smp={values["smp"][0]} beside {name}, where storage runs on the boot core alone'
                 for name in ONE_CORE if name in values and 'smp' in values and stage not in SMP_STAGES]
    if values.get('vc-text', ['1'])[0] != '1':
        failures.append(f'vc-text={values["vc-text"][0]} where only vc-text=1 is known')
    autoreset = values.get('autoreset', [None])[0]
    seconds = decimal(autoreset)
    if stage != 'routine' and (seconds is None or not seconds <= AUTORESET_MAX):
        failures.append(f'autoreset={autoreset} where stage {stage} needs 1 to {AUTORESET_MAX}, no leading zero')
    hang = values.get('uefi-watchdog-hang', [None])[0]
    if hang is not None and (seconds is None or decimal(hang) is None or not decimal(hang) <= seconds - PING_PERIOD):
        failures.append(f'uefi-watchdog-hang={hang} where stage {stage} needs 1 to the autoreset less {PING_PERIOD}, '
                        'no leading zero')
    return failures


def policy_failures(bundle, report):
    build = tomllib.loads((DEVICE / 'board.toml').read_text())['board']['os_profile'].rsplit('-', 1)[1]
    committed = [(DEVICE / 'scripts/policies' / build / name / 'manifest.header.bin').read_bytes() for name in WINDOWS]
    keys = {hashlib.sha256((DEVICE / 'scripts/policies' / build / name / 'trusted-key.bin').read_bytes()).digest()
            for name in WINDOWS}
    failures = []
    if hashlib.sha256(bundle).hexdigest() != report.get('policy_bundle_sha256'):
        failures.append('the carried root policies are not the bundle of the source storage report')
    if len(bundle) < 32 or bundle[:8] != b'VROOTB01':
        return failures + ['the carried root policies are no VROOTB01 bundle']
    version, count, total = struct.unpack_from('<QQQ', bundle, 8)
    if version != 1 or count != len(WINDOWS) or total != len(bundle) or len(bundle) < 32 + 16 * count:
        return failures + [f'the root policy bundle holds version {version}, {count} headers, {total} bytes']
    try:
        anchor = bytes.fromhex(report.get('trusted_key_sha256', ''))
    except (TypeError, ValueError):
        anchor = b''
    if len(keys) != 1 or anchor not in keys:
        failures.append('the report\'s trusted_key_sha256 is not the committed anchor')
    for index, name in enumerate(WINDOWS):
        at, size = struct.unpack_from('<QQ', bundle, 32 + 16 * index)
        header = bundle[at:at + size]
        if header != committed[index]:
            failures.append(f'{name}: the bundle header is not the committed manifest.header.bin')
        if header[120:152] != anchor:
            failures.append(f'{name}: the header signs anchor {header[120:152].hex()[:16]}, not the report\'s')
    return failures


def adt_facts(blob):
    root = adt_node(blob)[0]
    chosen = adt_child(root, 'chosen')
    return (chosen[0].get('unique-chip-id'), set(adt_child(chosen, 'memory-map')[0]),
            adt_child(root, 'defaults')[0].get('vmm-present'))


def root_record_failures(memory, vmm):
    failures = [f'/chosen/memory-map has no {record} record' for record in ROOT_RECORDS if record not in memory]
    if vmm != struct.pack('<I', 1):
        failures.append('/defaults vmm-present is not 1, so AMFI waits for a PMGR')
    return failures


def vnode_failures(blob):
    value = adt_child(adt_node(blob)[0], 'defaults')[0].get('kern.maxvnodes')
    if value == struct.pack('<I', MAXVNODES):
        return []
    return [f'/defaults kern.maxvnodes is not {MAXVNODES}, so desiredvnodes takes the kernel\'s CONFIG_VNODES of '
            f'{CONFIG_VNODES}']


def cpu_failures(blob, stage):
    smp = stage == '4-smp' or stage in SMP_STAGES
    count, wanted = len(adt_child(adt_node(blob)[0], 'cpus')[1]), CORES if smp else 1
    return [] if count == wanted else [f'the device tree gives the kernel {count} of {CORES} cores, where stage {stage} '
                                       f'takes {wanted}']


def addon_files(blob):
    if len(blob) < 24 or blob[:8] != b'NGPUADD2' or struct.unpack_from('<Q', blob, 16)[0] != len(blob):
        return None
    files, at = {}, 24
    try:
        for _ in range(struct.unpack_from('<I', blob, 8)[0]):
            length, mode, size, packed = struct.unpack_from('<IIQQ', blob, at)
            at += 24
            if not 2 <= length <= 160 or blob[at + length - 1] or not packed:
                return None
            name = blob[at:at + length - 1].decode()
            at += (length + 7) & ~7
            body = zlib.decompress(blob[at:at + packed])
            at += (packed + 7) & ~7
            if len(body) != size or name in files or at > len(blob):
                return None
            files[name] = (mode, body)
    except (struct.error, IndexError, UnicodeDecodeError, zlib.error):
        return None
    return files if at == len(blob) else None


def cdhash(binary):
    try:
        if struct.unpack_from('<I', binary)[0] != 0xfeedfacf:
            return None
        at, signatures = 32, []
        for _ in range(struct.unpack_from('<I', binary, 16)[0]):
            command, size = struct.unpack_from('<II', binary, at)
            if size < 8:
                return None
            if command == LC_CODE_SIGNATURE:
                signatures.append(struct.unpack_from('<II', binary, at + 8))
            at += size
        if len(signatures) != 1:
            return None
        start, size = signatures[0]
        blob = binary[start:start + size]
        magic, length, count = struct.unpack_from('>III', blob)
        if magic != SUPERBLOB or length > len(blob):
            return None
        found, kinds = [], set()
        for index in range(count):
            kind, at = struct.unpack_from('>II', blob, 12 + 8 * index)
            if kind == 0 or 0x1000 <= kind < 0x1005:
                magic, length = struct.unpack_from('>II', blob, at)
                if magic == CODEDIRECTORY:
                    kinds.add(blob[at + 37])
                    if blob[at + 37] == SHA256 and at + length <= len(blob):
                        found.append(hashlib.sha256(blob[at:at + length]).digest()[:20])
    except (struct.error, IndexError):
        return None
    return found[0] if len(found) == 1 and SHA384 not in kinds else None


def trust_entries(bundle):
    try:
        count = struct.unpack_from('<I', bundle)[0]
        if not 1 <= count <= 128:
            return None
        starts = list(struct.unpack_from(f'<{count}I', bundle, 4)) + [len(bundle)]
        entries = {}
        for index in range(count):
            start, end = starts[index], starts[index + 1]
            if start < 4 + 4 * count or start % 4 or not start <= end <= len(bundle):
                return None
            module = bundle[start:end]
            version, size = struct.unpack_from('<I', module)[0], struct.unpack_from('<I', module, 20)[0]
            if version != 2 or len(module) != 24 + 24 * size:
                return None
            rows = [module[24 + 24 * i:48 + 24 * i] for i in range(size)]
            if any(not 1 <= row[20] <= 4 for row in rows) or any(a[:20] >= b[:20] for a, b in zip(rows, rows[1:])):
                return None
            entries.update((row[:20], row[20]) for row in rows)
    except struct.error:
        return None
    return entries


def bundle_failures(files, entries):
    bundled = sorted(name for name in files if name.startswith(BUNDLES))
    stray = [name for name in bundled if name != MARKER and not name.startswith(BUNDLE)]
    if stray:
        return [f'the GPU addon holds {stray}, outside {BUNDLE} and {MARKER}']
    if BUNDLE_PLIST not in files or BUNDLE_EXECUTABLE not in files:
        return [f'the GPU addon holds no {BUNDLE} with {BUNDLE_PLIST[len(BUNDLE):]} and '
                f'{BUNDLE_EXECUTABLE[len(BUNDLE):]}, which stages {METAL_NAMED} require']
    failures = []
    if MARKER not in files:
        failures.append(f'the GPU addon holds no {MARKER}, which stages {METAL_NAMED} require')
    else:
        mode, marker = files[MARKER]
        if mode != MARKER_MODE:
            failures.append(f'{MARKER} has mode {mode:o}, not {MARKER_MODE:o}')
        if marker:
            failures.append(f'{MARKER} holds {len(marker)} bytes, not 0')
    try:
        info = plistlib.loads(files[BUNDLE_PLIST][1])
    except (ValueError, ExpatError):
        info = None
    principal = info.get('NSPrincipalClass') if isinstance(info, dict) else None
    if principal != BUNDLE_CLASS:
        failures.append(f'{BUNDLE_PLIST} names NSPrincipalClass {principal}, not {BUNDLE_CLASS}')
    digest = cdhash(files[BUNDLE_EXECUTABLE][1])
    if digest is None:
        failures.append(f'{BUNDLE_EXECUTABLE} has no one SHA-256 CodeDirectory')
    elif entries is not None and entries.get(digest) != SHA256:
        failures.append(f'the trust cache holds no SHA-256 entry for CDHash {digest.hex()} of {BUNDLE_EXECUTABLE}')
    return failures


def account_failures(files):
    held = {name: files.pop(name) for name in (*ACCOUNT, *ACCOUNT_MADE) if name in files}
    if not held:
        return []
    if len(held) != len(ACCOUNT) + len(ACCOUNT_MADE):
        return ['the GPU addon holds only a part of the account job']
    failures = [f'{name} has mode {mode:o}' for name, (mode, _) in held.items() if mode != 0o644]
    failures += [f'{name} is not the port\'s {path}' for name, path in ACCOUNT.items()
                 if held[name][1] != (DEVICE / path).read_bytes()]
    lines = held['account/names'][1].decode().split('\n')
    if len(lines) != 4 or not re.fullmatch('[a-z0-9]+', lines[0]):
        failures.append('account/names holds no short name, name and zone')
    kept = plistlib.loads(held['account/hash.plist'][1])
    if list(kept) != ['SALTED-SHA512-PBKDF2'] or len(kept['SALTED-SHA512-PBKDF2']['entropy']) != 128:
        failures.append('account/hash.plist holds no salted hash')
    return failures


def wifi_failures(files, entries):
    # Taken out of the addon's list: all of it, or none in an image without the radio.
    held = {name: files.pop(name) for name in (*WIFI_FIRMWARE, WIFI_HELPER, *WIFI_TEXTS) if name in files}
    if not held:
        return []
    missing = [name for name in (*WIFI_FIRMWARE, WIFI_HELPER, *WIFI_TEXTS) if name not in held]
    if missing:
        return [f'the GPU addon holds Wi-Fi files without {missing}']
    failures = [f'{name} has mode {mode:o}' for name, (mode, _) in held.items()
                if mode != (WIFI_HELPER_MODE if name == WIFI_HELPER else 0o644)]
    failures += [f'{name} is not the pinned {digest}' for name, digest in WIFI_FIRMWARE.items()
                 if not hashlib.sha256(held[name][1]).hexdigest().startswith(digest)]
    failures += [f'{name} is not the port\'s {path}' for name, path in WIFI_TEXTS.items()
                 if held[name][1] != (DEVICE / path).read_bytes()]
    digest = cdhash(held[WIFI_HELPER][1])
    if digest is None or entries is None or entries.get(digest) != SHA256:
        failures.append(f'the trust cache holds no SHA-256 entry for {WIFI_HELPER}')
    return failures


def sound_failures(files):
    return firmware_failures(files, SOUND_FIRMWARE, 'sound') + firmware_failures(files, BLUETOOTH_FIRMWARE, 'Bluetooth')


def firmware_failures(files, pins, what):
    # As with the radio: all of the tablet's own files of a kind, or none.
    held = {name: files.pop(name) for name in pins if name in files}
    if not held:
        return []
    failures = [f'the GPU addon holds {what} files without {name}' for name in pins if name not in held]
    failures += [f'{name} has mode {mode:o}' for name, (mode, _) in held.items() if mode != 0o644]
    return failures + [f'{name} is not the pinned {pins[name]}' for name, (_, blob) in held.items()
                       if not hashlib.sha256(blob).hexdigest().startswith(pins[name])]


def speaker_failures(files, entries):
    # macOS's speaker plug-in, copied from the add-on to its place by hand: all of it as built here, or none.
    held = {name: files.pop(name) for name in SPEAKER_FILES if name in files}
    if not held:
        return []
    built = DEVICE.parent / 'out/hal/Tb321fuAudio.driver'
    failures = [f'the GPU addon holds a speaker plug-in without {name}' for name in SPEAKER_FILES if name not in held]
    for name, (mode, blob) in held.items():
        if mode != SPEAKER_FILES[name]:
            failures.append(f'{name} has mode {mode:o}')
        path = built / name.removeprefix(SPEAKER)
        if not path.is_file() or path.read_bytes() != blob:
            failures.append(f'{name} is not the built plug-in')
    digest = cdhash(held[SPEAKER_CODE][1]) if SPEAKER_CODE in held else None
    if digest is None or entries is None or entries.get(digest) != SHA256:
        failures.append(f'the trust cache holds no SHA-256 entry for {SPEAKER_CODE}')
    return failures


def video_failures(files, entries):
    # The video decoder's test program may be there or not, and so may the tablet's own firmware (as with the radio's: never share such an image).
    failures = firmware_failures(files, VIDEO_FIRMWARE, 'video')
    # The front camera's program comes with the sensor's settings, which are the tablet's own.
    settings = files.pop(f'{WEBCAM}.txt', None)
    if (settings is None) != (WEBCAM not in files) or settings and (settings[0] != 0o644 or not settings[1].startswith(b'#')):
        failures.append(f'{WEBCAM} and its settings belong together')
    if (LOGINTURN in files) != (LOGINTURN_JOB in files):
        failures.append(f'{LOGINTURN} and its job belong together')
    if RAY_APPS in files:
        mode, blob = files.pop(RAY_APPS)
        if mode != 0o755 or blob != (DEVICE / RAY_APPS_SOURCE).read_bytes():
            failures.append(f'{RAY_APPS} is not the port\'s {RAY_APPS_SOURCE}')
    for program in (VIDEO_TEST, WEBCAM, LOGINTURN, STAND_IN):
        if program not in files:
            continue
        mode, blob = files.pop(program)
        digest = cdhash(blob)
        if mode != 0o755:
            failures.append(f'{program} has mode {mode:o}')
        if digest is None or entries is None or entries.get(digest) != SHA256:
            failures.append(f'the trust cache holds no SHA-256 entry for {program}')
    return failures


def shim_failures(addon, trust, logs=False, firmware=(), metal=False, awake=False):
    files = addon_files(addon)
    if files is None:
        return ['the GPU addon is no NGPUADD2 file whose header, entries and size agree'], None
    pinned = [pin[0] for pin in firmware]
    foreign = sorted(name for name in files if name in PIN_STAGES and name not in pinned)
    if foreign:
        stages = sorted({stage for name in foreign for stage in PIN_STAGES[name]}, key=STAGES.index)
        named = ', '.join(stages[:-1]) + f' and {stages[-1]}'
        return [f'the GPU addon holds {foreign}, which only stages {named} take'], None
    bundled = sorted(name for name in files if name.startswith(BUNDLES))
    if bundled and not metal:
        return [f'the GPU addon holds {bundled}, which only stages {METAL_NAMED} take'], None
    entries = trust_entries(trust)
    carried = set(files)  # the group checks below pop the programs they take; remember who arrived
    failures = account_failures(files) + wifi_failures(files, entries) + sound_failures(files) + speaker_failures(files, entries) + video_failures(files, entries) + (bundle_failures(files, entries) if metal else [])
    others = sorted(name for name in files if not name.startswith(BUNDLES))
    # The programs (stand-in, webcam, video test, loginturn) are popped by the checks above before this
    # line, so a shape that named them could never match. STAND_IN is required separately below.
    taken = [sorted([SHIM, *pinned, *held, *woken]) for held in ([*LOGS], *([] if logs else [[]]))
             for woken in ([*BOOT_AWAKE], *([] if awake else [[]]))]
    if others not in taken:
        shim = ' and '.join([SHIM, *pinned])
        wanted = f'{shim} with the log stream job' if logs else f'{shim} alone or with the log stream job'
        wanted += ' and the awake job' if awake else ', with or without the awake job'
        return failures + [f'the GPU addon holds {others}, not {wanted}'], None
    # The kernel runs the stand-in in place of the two services it refuses (deny-exec); without it who asks them
    # waits for ever, so a boot shim without it is a fault, not a smaller shim.
    if STAND_IN not in carried:
        failures.append(f'the GPU addon lacks {STAND_IN}')
    mode, body = files[SHIM]
    failures += [] if mode == SHIM_MODE else [f'{SHIM} has mode {mode:o}, not {SHIM_MODE:o}']
    for name, want_mode, size, digest in firmware:
        mode, blob = files[name]
        if mode != want_mode:
            failures.append(f'{name} has mode {mode:o}, not {want_mode:o}')
        if len(blob) != size:
            failures.append(f'{name} holds {len(blob)} bytes, not the pinned {size}')
        elif hashlib.sha256(blob).hexdigest() != digest:
            failures.append(f'{name} has another sha256 than the pin {digest[:16]}')
    for name, path in {**LOGS, **AWAKE}.items():
        if name in files:
            mode, carried = files[name]
            if mode != LOGS_MODE:
                failures.append(f'{name} has mode {mode:o}, not {LOGS_MODE:o}')
            if carried != (DEVICE / path).read_bytes():
                failures.append(f'{name} is not the port\'s {path}')
    digest = cdhash(body)
    if digest is None:
        return failures + [f'{SHIM} has no one SHA-256 CodeDirectory'], None
    if entries is None:
        failures.append('the trust cache is no bundle of version 2 modules')
    elif entries.get(digest) != SHA256:
        failures.append(f'the trust cache holds no SHA-256 entry for CDHash {digest.hex()} of {SHIM}')
    return failures, digest.hex()


def seed_bytes(path):
    with path.open('rb') as stream:
        head = stream.read(32)
    if len(head) == 32 and head[:8] == b'DBRDISK1':
        return struct.unpack_from('<Q', head, 16)[0]
    return path.stat().st_size


def store_stage(stage):
    return STAGES.index(stage) >= STAGES.index('6c-first')


def seed_failures(logical, stage):
    if stage not in RAM_STAGES and not store_stage(stage):
        return []
    if logical is None:
        return [f'the entry carries no Data seed, which stage {stage} mounts']
    if stage in RAM_STAGES and logical > RAM_SEED_MAX:
        return [f'the Data seed holds {logical} bytes, above {RAM_SEED_MAX:#x}, the 1 GiB of data-ram.dbr, a sixth of '
                f'the 6 GiB the kernel runs in: stage {stage} keeps Data in RAM']
    if store_stage(stage) and logical <= RAM_PATH_MAX:
        return [f'the Data seed holds {logical} bytes, not above {RAM_PATH_MAX:#x}, which NativeRamBlock keeps in RAM: '
                f'stage {stage} takes the store\'s seed']
    return []


def decimal(value):
    return int(value) if value is not None and re.fullmatch(r'[1-9][0-9]{0,8}', value) else None


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(prog='check-tb321fu-payload.py')
    parser.add_argument('payload', type=Path)
    parser.add_argument('--stage', required=True, choices=STAGES, help='the bring-up stage, docs/PORT-REFERENCE.md Stages')
    parser.add_argument('--unique-chip-id-file', required=True, type=Path)
    for key in INPUTS:
        parser.add_argument(f'--{key.replace("_", "-")}', type=Path)
    parser.add_argument('--storage-report', type=Path,
                        help='the report.json of build-tb321fu-source-storage.py; stages 6a and later need it')
    parser.add_argument('--prepared', type=Path,
                        help=f'the report of prepare-tb321fu-kernel.py; stages {", ".join(PREPARED_STAGES)} need it')
    args = parser.parse_args()
    if args.stage in PREPARED_STAGES and not args.prepared:
        raise SystemExit(f'stage {args.stage} takes the kernel of prepare-tb321fu-kernel.py: '
                         'pass its report with --prepared')
    prepared = json.loads(args.prepared.read_text()) if args.prepared else None
    root = STAGES.index(args.stage) >= STAGES.index('6a')
    if root and not (args.storage_report and args.root_policies):
        raise SystemExit(f'stage {args.stage} carries the root policies: pass --root-policies and --storage-report')
    if root and not (args.gpu_addon and args.trust_cache):
        raise SystemExit(f'stage {args.stage} carries the apfs_boot_util shim: pass --gpu-addon and --trust-cache')
    try:
        seed = int(args.unique_chip_id_file.read_text().strip(), 16)
    except ValueError:
        raise SystemExit('--unique-chip-id-file holds no hex value') from None
    marks = {f'{seed:x}', f'{seed:016x}', str(seed), seed.to_bytes(8, 'little').hex()}

    with tempfile.TemporaryDirectory(prefix='tb321fu-payload-', dir=args.payload.parent) as scratch:
        unixnu, config = payload_efi(args.payload, scratch)
        entries = []
        for index, entry in enumerate(config.get('entry', [])):
            if entry.get('type') != 'xnu':
                continue
            line = entry.get('args', '')
            if any(mark in line.lower() for mark in marks):
                failures = ['an argument carries the unique-chip-id value']
                line = 'withheld'
            else:
                failures = argument_failures(line.split(), args.stage)
            failures += [f'{key} is not allowed on an xnu entry' for key in sorted(set(entry) - ENTRY_KEYS)]
            if not entry.get('id'):
                failures.append(f'xnu entry {index} ({entry.get("title", "no title")}) has no id')
            initrd, data_seed = 'none', None
            if entry.get('initrd'):
                path = unixnu / entry['initrd']
                if path.is_file():
                    with path.open('rb') as stream:
                        initrd = 'packed' if stream.read(8) == b'DBRDISK1' else 'dense'
                    data_seed = seed_bytes(path)
                else:
                    failures.append(f'initrd {entry["initrd"]} is not in the payload')
                    initrd = 'missing'
            records, chip, read = None, None, False
            if not entry.get('path'):
                failures.append('the xnu entry has no path')
            elif not (unixnu / f'{entry["path"]}.adt').is_file():
                failures.append(f'{entry["path"]}.adt is not in the payload')
            else:
                try:
                    blob = (unixnu / f'{entry["path"]}.adt').read_bytes()
                    chip, memory, vmm = adt_facts(blob)
                    records = sorted({'RAMDisk', 'PackedRAMDisk'} & memory)
                    if root:
                        failures += root_record_failures(memory, vmm) + vnode_failures(blob)
                    read = True
                    failures += cpu_failures(blob, args.stage)
                except (SystemExit, struct.error) as error:
                    failures.append(f'{entry["path"]}.adt does not parse: {error}')
            chip_set = chip is not None and len(chip) == 8 and struct.unpack('<Q', chip)[0] != 0
            chip_equal = chip_set and struct.unpack('<Q', chip)[0] == seed
            if read and not chip_equal:
                failures.append('/chosen unique-chip-id is not the value of --unique-chip-id-file')
            if initrd in RAMDISK_RECORDS and records is not None and records != RAMDISK_RECORDS[initrd]:
                failures.append(f'initrd {initrd} with the memory-map records {records}, '
                                f'where DarwinBoot needs {RAMDISK_RECORDS[initrd]}')
            failures += seed_failures(data_seed, args.stage)
            entries.append({'id': entry.get('id') or f'#{index}', 'args': line, 'initrd': initrd,
                            'data_seed_bytes': data_seed, 'ramdisk_records': records,
                            'unique_chip_id': {'set': chip_set, 'equal_to_file': chip_equal}, 'failures': failures})
        prepared_kernel = False
        if prepared:
            carried = unixnu / 'Payloads' / INPUTS['kernel']
            prepared_kernel = carried.is_file() and sha256(carried) == prepared['lzma_sha256']
            for entry in entries:
                if entry['args'] != prepared['kernel_args']:
                    entry['failures'].append('args differ from the line the kernel was sealed with: '
                                             f'{prepared["kernel_args"]}')
        policies, shim = [], None
        if root:
            carried = unixnu / 'Payloads' / INPUTS['root_policies']
            policies = (policy_failures(carried.read_bytes(), json.loads(args.storage_report.read_text()))
                        if carried.is_file() else ['the payload carries no root policies'])
            addon, trust = (unixnu / 'Payloads' / INPUTS[key] for key in ('gpu_addon', 'trust_cache'))
            if not addon.is_file():
                policies.append('the payload carries no GPU addon, which holds the apfs_boot_util shim')
            elif not trust.is_file():
                policies.append('the payload carries no trust cache for the apfs_boot_util shim')
            else:
                found, shim = shim_failures(addon.read_bytes(), trust.read_bytes(), args.stage in LOG_STAGES,
                                            firmware=FIRMWARE_STAGES.get(args.stage, ()),
                                            metal=args.stage in METAL_STAGES, awake=args.stage in AWAKE_STAGES)
                policies += found
        inputs = {}
        for key, name in INPUTS.items():
            given = getattr(args, key)
            carried = unixnu / 'Payloads' / name
            inputs[key] = {'carried': carried.is_file(),
                           'equal': bool(given) and carried.is_file() and sha256(carried) == sha256(given)}

    failures = [f'entry {entry["id"]}: {failure}' for entry in entries for failure in entry['failures']]
    failures += policies
    if not entries:
        failures.append('no xnu entry in unixnu.toml')
    if len({entry['id'] for entry in entries}) != len(entries):
        failures.append('unixnu.toml repeats an xnu entry id')
    failures += [f'{key} not carried or not equal to its input' for key, state in inputs.items()
                 if getattr(args, key) and not state['equal']]
    if prepared and not prepared_kernel:
        failures.append(f'the carried kernel is not the prepared kernel {prepared["lzma_sha256"]}')
    if args.stage in PREPARED_STAGES and prepared.get('probe') != PREPARED_PROBE:
        failures.append(f'the kernel was prepared with the probe options {prepared.get("probe")}, '
                        f'where stage {args.stage} takes {PREPARED_PROBE}')
    report = {'payload': str(args.payload), 'payload_sha256': sha256(args.payload), 'stage': args.stage,
              'entries': entries, 'inputs': inputs, 'shim_cdhash': shim, 'result': 'FAIL' if failures else 'PASS',
              'failures': failures}
    text = json.dumps(report, indent=2)
    if any(mark in text.lower() for mark in marks):
        raise SystemExit('FAIL: the report carries the unique-chip-id value and is withheld')
    print(text)
    if failures:
        sys.exit(1)


if __name__ == '__main__':
    main()
