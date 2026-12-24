#!/usr/bin/env python3
"""Bind an owned concrete backend to the unchanged original Legacy lifecycle.

UniXNU-tb128fu's build-native-legacy-display.py without its touch controller, GPU, RPM and USB log probes; that is
build-native-legacy-display.py of UniXNU-qemu (itself sheng's, reduced to the display, the key store and the HID input)
without QEMU's VirtIO input, shared memory window and Metal accelerator: NativeLegacyDisplay, this board's
LegacyDisplayProbe.cpp, NativeGOPPresenter, sheng's KeyStoreProbe.cpp and NativeKeyStoreEvents, sheng's HidInputProbe.cpp
and NativeHidInput, and TouchState.cpp (the finger set; nothing writes it until the board has a touch driver). There is no
Metal device: QuartzCore's original CPU renderer draws, and the display copies its frames to the firmware frame buffer.
The original-class checks and bindings are unchanged. Their inputs, the reference candidate and the observation of the
original class, are UniXNU-qemu's (its build-display-abi.py observes the class under QEMU, which this board's kernel
cannot boot in): see the check below that makes them hold for this board's kernel. UniXNU's build-sheng-hid-input.py gets
the kernel step's kernel as its reference candidate, which carries the same original IOHIDFamily as every kernel of this
IPSW.
"""
import hashlib
import json
from pathlib import Path
from xnu_obj_config import xnu_recipe_path
import shutil
import struct
import subprocess
import sys
ROOT=Path(__file__).resolve().parents[1];OUT=ROOT/'build/native-legacy-display';OUT.mkdir(parents=True,exist_ok=True)
sys.path.insert(0,str(ROOT/'kits/XnuPrelink'))
from native_prelink import macho,backed_offset,exports
def run(cmd,**kw):return subprocess.check_output([str(x) for x in cmd],timeout=90,**kw)
def require(v,why):
    if not v:raise SystemExit(why)
def sha(p):return hashlib.sha256(Path(p).read_bytes()).hexdigest()
# The audit's candidate and its runtime observation of the original IOMobileFramebufferLegacy, from UniXNU-qemu's tree
# (PIPA_DISPLAY_REFERENCE overrides it). The addresses the audit and the bindings take from that candidate hold for this
# board's kernel only if the original IOMobileGraphicsFamily lies at the same addresses with the same bytes here, apart from
# the __DATA_CONST words that prelinking bound to kernel exports, which must name the same symbols in both kernels.
import os,shutil
FAMILY='com.apple.iokit.IOMobileGraphicsFamily'
reference_tree=Path(os.environ.get('PIPA_DISPLAY_REFERENCE') or ROOT.parents[1]/'qemu/tree')
# A reference tree built before UniXNU renamed NativePrelink to XnuPrelink keeps its candidates under build/native-prelink.
reference_candidate=next((reference_tree/d/'native-owner-mobile-graphics-candidate.macho' for d in ('build/xnu-prelink','build/native-prelink')
                          if (reference_tree/d/'native-owner-mobile-graphics-candidate.macho').exists()),
                         reference_tree/'build/xnu-prelink/native-owner-mobile-graphics-candidate.macho')
reference_observation=reference_tree/'build/darwinboot-owner-hvf-mobile-graphics-legacy-class/gdb-stop.json'
board_kernel=ROOT.parent/'kernel/kernel.macho'
_gmu_fw=Path(os.environ.get('PIPA_GMU_FIRMWARE') or ROOT/'.cache/firmware/gpu/a650_gmu.bin')
_sqe_fw=Path(os.environ.get('PIPA_SQE_FIRMWARE') or ROOT/'.cache/firmware/linux-firmware/a650_sqe.fw')
_zap_fw=Path(os.environ.get('PIPA_ZAP_FIRMWARE') or ROOT/'.cache/firmware/gpu/a650_zap.elf')
_touch_fw=Path(os.environ.get('PIPA_TOUCH_FIRMWARE') or ROOT/'.cache/firmware/touch/novatek_nt36532_m82_fw_tm.bin')
_have_full_inputs=(reference_candidate.exists() and reference_observation.exists() and board_kernel.exists()
                   and _gmu_fw.is_file() and _sqe_fw.is_file() and _zap_fw.is_file() and _touch_fw.is_file())
if not _have_full_inputs:
    # First-pass / CI build (analogous to build-platform-power.py when no reference kernel or
    # proprietary GPU/touch firmware blobs are staged yet): compile all owned SM8250 peripheral
    # drivers and 3-tier SW-PAC modules against real XNU Kernel.framework headers with -Werror
    # and archive build/native-legacy-display/libNativeLegacyDisplay.late.a so the kernel links.
    def _macho_any(data):
        if len(data)>=12 and struct.unpack_from('<I',data,8)[0]&0xff==2:
            data=data[:8]+bytes(4)+data[12:]
        return macho(data)
    def _text_bytes(path):
        d=path.read_bytes();info=_macho_any(d)
        sec=next(s for g in info['segments'] for s in g['sections'] if s['name']=='__text')
        return d[sec['fileoff']:sec['fileoff']+sec['size']]
    def _llvm_tool(name):
        found=shutil.which(name)
        if found:return Path(found)
        tc=os.environ.get('UNIXNU_TOOLCHAIN')
        if tc and (Path(tc)/'bin'/name).is_file():return Path(tc)/'bin'/name
        return Path(run(['brew','--prefix','llvm'],text=True).strip())/'bin'/name
    objcopy=_llvm_tool('llvm-objcopy')
    r=json.loads((xnu_recipe_path(ROOT,'iokit','IOPlatformExpert.cpo.json')).read_text().strip().rstrip(','))
    cmd=[];args=r['arguments'];i=0;placeholder='__PIPA_SRC__'
    while i<len(args):
        value=args[i]
        if value==r['file']:cmd.append(placeholder)
        elif value=='-o':cmd+=['-o','__PIPA_OBJ__'];i+=1
        elif value=='-Xclang' and i+1<len(args) and args[i+1].startswith('-W'):i+=1
        elif not value.startswith('-W'):cmd.append(value)
        i+=1
    device_dir=Path(os.environ['UNIXNU_DEVICE']).expanduser() if os.environ.get('UNIXNU_DEVICE') else ROOT
    ath11k_inc=next((p for p in (device_dir/'drivers/PipaAth11kWifi/include',ROOT/'drivers/PipaAth11kWifi/include') if p.is_dir()),
                    ROOT/'drivers/PipaAth11kWifi/include')
    cmd+=['-mtune=cortex-a77','-Wall','-Wextra','-Werror','-Wno-unused-parameter','-Wno-unnecessary-virtual-specifier',
          '-Wno-c99-designator','-Wno-reorder-init-list','-Wno-deprecated-enum-enum-conversion',
          '-Wno-deprecated-anon-enum-enum-conversion','-Wno-deprecated-volatile',
          '-Wno-unknown-warning-option','-Wno-missing-designated-field-initializers','-Wno-unused-but-set-global',
          '-I',str(ROOT/'.cache/xnu-work/osfmk'),'-I',str(ROOT/'kits/pipa'),
          '-I',str(ath11k_inc)]
    def _cxx(src,obj,extra=()):
        c=[str(src) if x==placeholder else str(obj) if x=='__PIPA_OBJ__' else x for x in cmd]+list(extra)
        run(c,cwd=r['directory'])
    fp_dir=OUT/'first-pass';fp_dir.mkdir(exist_ok=True)
    objs=[]
    src_hashes={}
    for name in ('PipaWifiPcie','PipaAirport','PipaBacklight','PipaBluetooth','PipaAudio','PipaAdsp','PipaApr','PipaSound','PipaWcd9380',
                 'PipaSensorsSleep','PipaVenus','PipaSwPacPatcher','PipaSwPac','PipaCamera',
                 'PipaRtcPower','PipaRng'):
        src=ROOT/'kits/pipa'/f'{name}.cpp'
        o=fp_dir/f'{name}.o';_cxx(src,o);objs.append(o)
        src_hashes[str(src.relative_to(ROOT))]=sha(src)
    # Compile PipaPenCharger wireless reverse-TX charger (nuvolta,rx1665) for macOS 27; stylus HID stays in PipaMacHidInput.
    if (ROOT/'kits/pipa/PipaPenCharger.cpp').is_file():
        _pen_src=ROOT/'kits/pipa/PipaPenCharger.cpp'
        _pen_o=fp_dir/'PipaPenCharger.o'
        _cxx(_pen_src,_pen_o,extra=('-DPIPA_PEN_NO_HID_DEVICE=1',))
        objs.append(_pen_o)
        src_hashes[str(_pen_src.relative_to(ROOT))]=sha(_pen_src)
    _disp_is_macos27='XNU_TARGET_OS_OSX' in ' '.join(r['arguments'])
    _gop_candidates=[ROOT/'drivers/GopFramebuffer']
    if os.environ.get('UNIXNU_GOP_FRAMEBUFFER'):
        _gop_candidates.insert(0,Path(os.environ['UNIXNU_GOP_FRAMEBUFFER']))
    if os.environ.get('UNIXNU_CORE'):
        _gop_candidates.append(Path(os.environ['UNIXNU_CORE'])/'drivers/GopFramebuffer')
    _gop_candidates.append(Path('/run/media/eslam/linux/mac/unixnu-deps/UniXNU/drivers/GopFramebuffer'))
    _gop_dir=next((p for p in _gop_candidates
                   if (p/'NativeLegacyDisplay.cpp').is_file()
                   and 'NATIVE_LEGACY_MACOS' in (p/'NativeLegacyDisplay.cpp').read_text(errors='ignore')),None)
    if _gop_dir:
        _gop_patch_dirs=[ROOT/'patches/gopframebuffer']
        if os.environ.get('UNIXNU_DEVICE'):
            _gop_patch_dirs.insert(0,Path(os.environ['UNIXNU_DEVICE']).expanduser()/'patches/gopframebuffer')
        _gop_patch_dir=next((p for p in _gop_patch_dirs if p.is_dir() and list(p.glob('*.patch'))),None)
        if _gop_patch_dir:
            _staged_gop=ROOT/'build/gopframebuffer/src'
            if _staged_gop.exists():
                shutil.rmtree(_staged_gop)
            shutil.copytree(_gop_dir,_staged_gop,ignore=shutil.ignore_patterns('.git'))
            _nld_txt=(_staged_gop/'NativeLegacyDisplay.cpp').read_text(encoding='utf-8',errors='ignore')
            for _pf in sorted(_gop_patch_dir.glob('*.patch')):
                if 'latchtick' in _pf.name and 'polledByBackend' in _nld_txt:
                    continue
                if 'gpuwrote' in _pf.name and 'dpuOps->querySurfaceFences;' in _nld_txt:
                    continue
                _rev=subprocess.run(['patch','-p1','--dry-run','-R','--batch','-i',str(_pf)],
                                    cwd=_staged_gop,capture_output=True,text=True)
                if _rev.returncode==0:
                    continue
                _res=subprocess.run(['patch','-p1','--batch','--forward','-i',str(_pf)],
                                    cwd=_staged_gop,capture_output=True,text=True)
                if _res.returncode:
                    sys.exit(f'Failed to apply {_pf} to staged GopFramebuffer copy:\n{_res.stdout}\n{_res.stderr}')
                print(f'Applied {_pf.name} to staged {_staged_gop}')
            _gop_dir=_staged_gop
    _disp_gop_dir=_gop_dir if (_gop_dir and (_gop_dir/'NativeDpuBackend.h').is_file()) else next((p for p in _gop_candidates if (p/'NativeDpuBackend.h').is_file()),None)
    for name in ('PipaSoundService','NativeBattery','PipaUsbHost','PipaThermal','PipaUsbC','PipaFastCharge',
                 'PipaDisplay','PipaDisplayPort','PipaHakiosMetalBridge'):
        src=ROOT/'kits/pipa'/f'{name}.cpp'
        o=fp_dir/f'{name}.o';lo=fp_dir/f'{name}.late.o'
        _extra=()
        if name=='PipaDisplay':
            _extra_list=['-I',str(ROOT/'kits/ArmSmmu4K')]
            if _disp_is_macos27:
                _extra_list.append('-DNATIVE_LEGACY_MACOS=1')
            if _disp_gop_dir:
                _extra_list+=['-I',str(_disp_gop_dir)]
            _extra=tuple(_extra_list)
        _cxx(src,o,extra=_extra)
        run([objcopy,'--remove-section=__DATA,__mod_init_func',
             f'--globalize-symbol=__GLOBAL__sub_I_{name}.cpp',o,lo])
        require(_text_bytes(o)==_text_bytes(lo),f'{name}: text changed during late init staging')
        objs.append(lo)
        src_hashes[str(src.relative_to(ROOT))]=sha(src)
    # macOS 27.3 (26C5035r / arm64e) live GopFramebuffer display path:
    # When building against XNU_TARGET_OS_OSX with the 26C5035r kernelcache and
    # NATIVE_LEGACY_MACOS-capable GopFramebuffer sources, extract the exact
    # IOMobileFramebufferLegacy / IOAVFamily / IOSurface symbols from
    # kernelcache.decompressed, verify the 483-slot vtable & 9 pure virtual slots,
    # compile NativeLegacyDisplay (-DNATIVE_LEGACY_MACOS=1) + NativeGOPPresenter +
    # LegacyDisplayProbe, and emit arm64e bti-c trampoline bindings.
    _is_macos27='XNU_TARGET_OS_OSX' in ' '.join(r['arguments'])
    _kc_candidates=[]
    if os.environ.get('PIPA_MACOS_KERNELCACHE'):
        _kc_candidates.append(Path(os.environ['PIPA_MACOS_KERNELCACHE']))
    if len(ROOT.parents)>=4:
        _kc_candidates.append(ROOT.parents[3]/'ipsw/26C5035r/kernelcache.decompressed')
    _kc_path=next((p for p in _kc_candidates if p.is_file()),None)
    _use_macos27_display=bool(_is_macos27 and _kc_path and _gop_dir)
    if _use_macos27_display:
        kc_data=_kc_path.read_bytes()
        def _fileset_entries(blob):
            nc=struct.unpack_from('<I',blob,16)[0];at=32;ents={}
            for _ in range(nc):
                c,sz=struct.unpack_from('<II',blob,at)
                if c==0x80000035:
                    vm,fo,so=struct.unpack_from('<QQI',blob,at+8)
                    eid=blob[at+so:blob.index(b'\0',at+so)].decode()
                    ents[eid]=(vm,fo)
                at+=sz
            return ents
        def _segs(blob):
            nc=struct.unpack_from('<I',blob,16)[0];at=32;out=[]
            for _ in range(nc):
                c,sz=struct.unpack_from('<II',blob,at)
                if c==0x19:out.append(struct.unpack_from('<QQQQ',blob,at+24))
                at+=sz
            return out
        kc_segs=_segs(kc_data)
        def _kc_read(va,n):
            for vm,vs,fo,fs in kc_segs:
                if vm<=va and va+n<=vm+min(vs,fs):return kc_data[fo+va-vm:fo+va-vm+n]
            raise SystemExit(f'26C5035r kernelcache: {va:#x} not file-backed')
        kc_ents=_fileset_entries(kc_data)
        def _entry_syms(eid):
            _,foff=kc_ents[eid];nc=struct.unpack_from('<I',kc_data,foff+16)[0];p=foff+32;out={}
            for _ in range(nc):
                c,sz=struct.unpack_from('<II',kc_data,p)
                if c==0x2:
                    sy,cnt,sto,_=struct.unpack_from('<4I',kc_data,p+8)
                    for idx in range(cnt):
                        ix,kind,sec,desc,va=struct.unpack_from('<IBBHQ',kc_data,sy+idx*16)
                        if va:
                            nm=kc_data[sto+ix:kc_data.index(b'\0',sto+ix)].decode('ascii','ignore')
                            out[nm]=va
                p+=sz
            return out
        # Compute fileset collection_slide (0xf000000000 for 0xfffffe00... -> 0xfffffff0...)
        if board_kernel.exists():
            km_ents=_fileset_entries(board_kernel.read_bytes())
            slide=km_ents[FAMILY][0]-kc_ents[FAMILY][0]
            for eid in ('com.apple.iokit.IOAVFamily','com.apple.iokit.IOSurface'):
                require(km_ents[eid][0]-kc_ents[eid][0]==slide,f'26C5035r slide mismatch for {eid}')
        else:
            # 26C5035r kernelcache __TEXT 0xfffffe0007004000 -> link 0xfffffff007004000; matches UniXNU
            # scripts/data/ioaccelerator-base-abi-26C5035r.json collection_slide (was 0xf000000000).
            slide=0x000001f000000000
        mfg_syms=_entry_syms(FAMILY)
        ioav_syms=_entry_syms('com.apple.iokit.IOAVFamily')
        surf_syms=_entry_syms('com.apple.iokit.IOSurface')
        ztv_va=mfg_syms['__ZTV25IOMobileFramebufferLegacy']
        # Decode 483 vtable slots (arm64e chained pointers in __DATA_CONST use low 32b offset from kbase 0xfffffe0007004000)
        kc_kbase=min(vm for vm,vs,fo,fs in kc_segs if vm>=0xfffffe0000000000 and fs>0)
        slot_vas=[]
        for si in range(484):
            raw_w=struct.unpack('<Q',_kc_read(ztv_va+16+si*8,8))[0]
            if si==483:
                require(raw_w==0,'26C5035r IOMobileFramebufferLegacy vtable must terminate at slot 483')
                break
            if raw_w==0:
                slot_vas.append(0)
            elif (raw_w>>63)&1:
                slot_vas.append(kc_kbase+(raw_w&0xffffffff))
            else:
                slot_vas.append(raw_w|0xfffffe0000000000 if raw_w<0xffff000000000000 else raw_w)
        require(len(slot_vas)==483,'26C5035r IOMobileFramebufferLegacy must have 483 vtable slots')
        # Locate ___cxa_pure_virtual from the 9 known pure virtual slots and assert exact set
        pure_26=[318,320,361,362,428,429,462,463,470]
        pure_target=slot_vas[318]
        observed_pure=[i for i,v in enumerate(slot_vas) if v==pure_target]
        require(observed_pure==pure_26,f'26C5035r pure virtual slot mismatch: {observed_pure} != {pure_26}')
        # Generate OriginalLegacyFramebufferABI.h for macOS 27.3 (26C5035r)
        macos_abi='''// SPDX-License-Identifier: BSD-2-Clause-Patent
// Generated statically from macOS 27.3 (26C5035r) IOMobileGraphicsFamily.
#pragma once
#include <IOKit/IOService.h>
#include <libkern/libkern.h>
#define NATIVE_LEGACY_DEFAULT_SURFACE 1
#define NATIVE_LEGACY_CANCEL_SWAPS 1
#define NATIVE_LEGACY_LEAVES(LEAF)
extern "C" OSObject *native_legacy_default_surface_create(OSObject *,uint32_t,uint32_t);
static constexpr unsigned kLegacyCurrentSwap=8192,kLegacyVsyncClients=8312,
    kLegacyDefaultSurface=8472,kLegacySwapInfoTime=264,kLegacySwapInfoHeld=9114;
static constexpr unsigned kRequestRect0=17,kRequestRect1=81,kRequestSwapInfoA=1072,
    kRequestSwapInfoB=1136,kRequestMasks=1144,kRequestOptions=1156,kRequestDropReasons=1164,
    kRequestDims=1168,kRequestSurfaces=3336,kRequestNext=4040;
static constexpr unsigned kNotifyAsyncReference=24,kNotifyMask=120,kNotifyLastTime=128;
struct OriginalLegacySwapRequest;
struct OriginalLegacyStateRequest { uint32_t skipRequested,requested,skipPowered,powered; uint8_t changed; uint8_t pad[11]; };
class IOMobileFramebufferLegacy : public IOService {
 OSDeclareAbstractStructors(IOMobileFramebufferLegacy)
 unsigned char originalPrivate[0x23a0-sizeof(IOService)];
public:
 bool installDefaultSurface(uint32_t width,uint32_t height) {
  auto self=reinterpret_cast<unsigned char *>(this);
  OSObject *root=nullptr,*surface=nullptr;
  memcpy(&surface,self+kLegacyDefaultSurface,sizeof(surface));
  if(surface)return true;
  memcpy(&root,self+8448,sizeof(root));
  if(!root)return false;
  surface=native_legacy_default_surface_create(root,width,height);
  if(!surface)return false;
  memcpy(self+kLegacyDefaultSurface,&surface,sizeof(surface));
  return true;
 }
 void installBootDimensions(uint32_t width,uint32_t height) {
  *reinterpret_cast<uint32_t *>(reinterpret_cast<unsigned char *>(this)+8624)=width;
  *reinterpret_cast<uint32_t *>(reinterpret_cast<unsigned char *>(this)+8628)=height;
 }
 const OriginalLegacySwapRequest *pendingSwapRequest() const {
  const OriginalLegacySwapRequest *request=nullptr;
  memcpy(&request,reinterpret_cast<const unsigned char *>(this)+8200,sizeof(request));return request;
 }
 static const OriginalLegacySwapRequest *queuedAfter(const OriginalLegacySwapRequest *request) {
  if(!request)return nullptr;
  const OriginalLegacySwapRequest *next=nullptr;
  memcpy(&next,reinterpret_cast<const unsigned char *>(request)+4040,sizeof(next));return next;
 }
 bool activateOnlyPendingSwap(const OriginalLegacySwapRequest *request) {
  auto self=reinterpret_cast<unsigned char *>(this);
  auto bytes=reinterpret_cast<const unsigned char *>(request);
  const void *current=nullptr,*head=nullptr,*tail=nullptr,*next=nullptr,*previous=nullptr;
  memcpy(&current,self+8192,8);memcpy(&head,self+8200,8);memcpy(&tail,self+8208,8);
  if(!request || current || head!=request)return false;
  memcpy(&next,bytes+4040,8);memcpy(&previous,bytes+4048,8);
  if(previous!=self+8200)return false;
  if(next) {
   const void *link=self+8200;
   memcpy(const_cast<unsigned char *>(reinterpret_cast<const unsigned char *>(next))+4048,&link,8);
  } else if(tail!=bytes+4040)return false;
  memcpy(self+8192,&request,8);
  if(next) {memcpy(self+8200,&next,8);}
  else {const void *empty=nullptr,*emptyTail=self+8200;memcpy(self+8200,&empty,8);memcpy(self+8208,&emptyTail,8);}
  return true;
 }
 void free() override;
 bool init(OSDictionary *properties=nullptr) override;
 IOReturn setProperties(OSObject *) override;
 void systemWillShutdown(IOOptionBits) override;
 IOService *probe(IOService *,SInt32 *) override;
 bool start(IOService *) override;
 void stop(IOService *) override;
 IOWorkLoop *getWorkLoop() const override;
 IOReturn newUserClient(task_t,void *,UInt32,IOUserClient **) override;
 IOReturn setPowerState(unsigned long,IOService *) override;
'''
        named_slots={
            289:' virtual IOReturn setDisplayDevice(uint32_t);\n',
            290:' virtual bool isMainDisplay();\n',
            291:' virtual IOReturn setDigitalOutMode(uint32_t,uint32_t);\n',
            294:' virtual IOReturn getDotPitch(uint32_t *);\n',
            307:' virtual IOReturn setGammaTable(void *);\n',
            312:' virtual IOReturn setColorRemapMode(uint32_t);\n',
            313:' virtual IOReturn getColorRemapMode(uint32_t *);\n',
            318:' virtual IOReturn setNotifyTagMaskGated(uint32_t,void *,uint32_t)=0;\n',
            320:' virtual IOReturn supportedFrameInfo(uint32_t,uint32_t *,char *,uint32_t *)=0;\n',
            343:' virtual IOReturn swapSetColorMatrix(void *,uint32_t,uint32_t);\n',
            361:' virtual IOReturn factoryPortal(void *,task_t)=0;\n',
            362:' virtual IOReturn executeFactoryConfigurations()=0;\n',
            365:' virtual void getDisplayDimensions(uint32_t *,uint32_t *);\n',
            409:' virtual bool startHardware();\n',
            411:' virtual void kickSwapQueue();\n',
            416:' virtual void completeCurrentSwap();\n',
            417:' virtual bool validateSwap(const OriginalLegacySwapRequest *);\n',
            420:' virtual void create_default_fb_surface();\n',
            423:' virtual bool getRefreshAttributes(uint64_t *,bool);\n',
            428:' virtual IOReturn setFrameInfoNotificationState(void *,bool)=0;\n',
            429:' virtual IOReturn doSwapInfoNotify(void *,const void *)=0;\n',
            461:' virtual bool finfoSupportIOSharedQueue();\n',
            462:' virtual IOReturn collectCompletionReports(uint32_t,void *,uint32_t *,uint32_t)=0;\n',
            463:' virtual IOReturn notifyCrcReady(uint32_t)=0;\n',
            470:' virtual bool cancelSwapsAfterTimeout()=0;\n',
            479:' virtual int applyStateRequest(OriginalLegacyStateRequest *,bool);\n',
        }
        for si in range(272,483):
            if si in named_slots:macos_abi+=named_slots[si]
            else:macos_abi+=f' virtual __attribute__((deprecated("Unclassified ABI: never call from source"))) void opaque{si}();\n'
        macos_abi+='};\nstatic_assert(sizeof(IOMobileFramebufferLegacy)==0x23a0,"Actual 26C5035r original instance extent");\n'
        (OUT/'OriginalLegacyFramebufferABI.h').write_text(macos_abi)
        # Compile NativeLegacyDisplay.cpp (-DNATIVE_LEGACY_MACOS=1)
        nld_src=_gop_dir/'NativeLegacyDisplay.cpp'
        nld_o=fp_dir/'NativeLegacyDisplay.o';nld_lo=fp_dir/'NativeLegacyDisplay.late.o'
        _cxx(nld_src,nld_o,extra=('-DNATIVE_LEGACY_MACOS=1','-I',str(OUT),'-I',str(_gop_dir)))
        run([objcopy,'--remove-section=__DATA,__mod_init_func',
             '--globalize-symbol=__GLOBAL__sub_I_NativeLegacyDisplay.cpp',nld_o,nld_lo])
        require(_text_bytes(nld_o)==_text_bytes(nld_lo),'NativeLegacyDisplay: text changed during late init staging')
        objs.append(nld_lo)
        # Parse NativeLegacyDisplay.o symbols & 483-slot vtable relocations
        nld_raw=nld_o.read_bytes();nld_img=_macho_any(nld_raw)
        st=next(p for c,p,_ in nld_img['commands'] if c==2)
        sy,scnt,strs,_=struct.unpack_from('<4I',nld_raw,st+8)
        nld_syms=[]
        for idx in range(scnt):
            ix,kind,sec,_,va=struct.unpack_from('<IBBHQ',nld_raw,sy+idx*16)
            nld_syms.append((nld_raw[strs+ix:nld_raw.index(b'\0',strs+ix)].decode(),va,kind))
        nld_vtable=next(va for nm,va,_ in nld_syms if nm=='__ZTV19NativeLegacyDisplay')
        nld_relocs={}
        for seg in nld_img['segments']:
            for sec in seg['sections']:
                if sec['va']<=nld_vtable<sec['va']+sec['size']:
                    ro,rc=struct.unpack_from('<2I',nld_raw,sec['command_offset']+56)
                    for idx in range(rc):
                        off,bits=struct.unpack_from('<2I',nld_raw,ro+idx*8)
                        rtype=bits>>28
                        if (bits>>27)&1 and rtype in (0,11) and ((bits>>25)&3)==3:
                            nld_relocs[sec['va']+off]=nld_syms[bits&0xffffff][0]
        compiled_483=[nld_relocs.get(nld_vtable+16+i*8) for i in range(483)]
        require(all(compiled_483) and (nld_vtable+16+483*8) not in nld_relocs,
                f'Expected exact 483-slot NativeLegacyDisplay vtable (missing={[i for i,x in enumerate(compiled_483) if not x][:8]})')
        # Bind every undefined IOMobileFramebufferLegacy symbol + IOAVFamily + IOSurface helpers
        b26={
            '__ZN25IOMobileFramebufferLegacyC2EPK11OSMetaClass':mfg_syms['__ZN25IOMobileFramebufferLegacyC2EPK11OSMetaClass'],
            '__ZN25IOMobileFramebufferLegacyD2Ev':mfg_syms['__ZN25IOMobileFramebufferLegacyD2Ev'],
            '__ZN25IOMobileFramebufferLegacy10gMetaClassE':mfg_syms['__ZN25IOMobileFramebufferLegacy10gMetaClassE'],
            '__ZTV25IOMobileFramebufferLegacy':ztv_va,
            '_native_legacy_swap_info_dispatch':mfg_syms['__ZN25IOMobileFramebufferLegacy31swap_info_notify_dispatch_gatedEPNS_12SwapInfoBlobE'],
            '_native_legacy_hotplug_notify':mfg_syms['__ZN25IOMobileFramebufferLegacy14hotPlug_notifyEy'],
            '_native_legacy_vsync_notify':mfg_syms['__ZN25IOMobileFramebufferLegacy26swap_notify_dispatch_gatedEyyy'],
            '_native_legacy_set_refresh_properties':mfg_syms['__ZN25IOMobileFramebufferLegacy27setDisplayRefreshPropertiesEv'],
            '_native_legacy_ioav_timing':ioav_syms['__ZN22IOAVVideoTimingElement8withDataEPK19IOAVVideoTimingData16IOAVStandardType23IOAVVideoTimingStandard'],
            '_native_legacy_ioav_timing_colors':ioav_syms['__ZN22IOAVVideoTimingElement16setColorElementsEP7OSArray'],
            '_native_legacy_ioav_color':ioav_syms['__ZN21IOAVVideoColorElement16withCapabilitiesE16IOAVStandardTypej22IOAVVideoPixelEncoding26IOAVVideoColorDynamicRange18IOAVVideoColorEOTF20IOAVVideoColorimetrybPK12OSDictionaryS7_S7_PK5OSSet'],
            '_native_legacy_surface_create':surf_syms['__ZN13IOSurfaceRoot13createSurfaceEP4taskP12OSDictionary'],
            '_native_legacy_surface_allocate':surf_syms['__ZN9IOSurface8allocateEv'],
            '_native_legacy_surface_descriptor':surf_syms['__ZNK9IOSurface19getMemoryDescriptorEv'],
            '_native_legacy_surface_width':surf_syms['__ZNK9IOSurface8getWidthEv'],
            '_native_legacy_surface_height':surf_syms['__ZNK9IOSurface9getHeightEv'],
            '_native_legacy_surface_stride':surf_syms['__ZNK9IOSurface14getBytesPerRowEv'],
            '_native_legacy_surface_allocation':surf_syms['__ZNK9IOSurface12getAllocSizeEv'],
            '_native_legacy_surface_format':surf_syms['__ZNK9IOSurface14getPixelFormatEv'],
            '_native_legacy_surface_planes':surf_syms['__ZNK9IOSurface13getPlaneCountEv'],
        }
        for si,nm in enumerate(compiled_483):
            if '25IOMobileFramebufferLegacy' in nm:
                require(si not in pure_26,f'Pure virtual slot {si} left unbound: {nm}')
                b26[nm]=slot_vas[si]
        undef_legacy={nm for nm,_,k in nld_syms if k==1 and '25IOMobileFramebufferLegacy' in nm}
        missing_legacy=undef_legacy-set(b26)
        require(not missing_legacy,f'Unbound IOMobileFramebufferLegacy symbols: {sorted(missing_legacy)}')
        # Emit arm64e bti-c trampoline stubs (original-bindings.S) and fixed addresses (original-addresses.S)
        data_syms={'__ZN25IOMobileFramebufferLegacy10gMetaClassE','__ZTV25IOMobileFramebufferLegacy'}
        asm_text='.text\n.p2align 2\n'
        asm_addr=''
        for nm,va in sorted(b26.items()):
            if nm in data_syms:
                asm_addr+=f'.globl {nm}\n.set {nm}, {va+slide:#x}\n'
            else:
                asm_addr+=f'.globl {nm}.original\n.set {nm}.original, {va+slide:#x}\n'
                asm_text+=f'.globl {nm}\n{nm}:\n bti c\n b {nm}.original\n'
        bind_s=fp_dir/'original-bindings.S';addr_s=fp_dir/'original-addresses.S'
        bind_s.write_text(asm_text);addr_s.write_text(asm_addr)
        clang_bin=r['arguments'][0]
        target_flag=next((a for a in r['arguments'] if a.startswith('--target=')),'--target=arm64e-apple-ios27.0')
        for s_in,o_out in ((bind_s,fp_dir/'original-bindings.o'),(addr_s,fp_dir/'original-addresses.o')):
            run([clang_bin,target_flag,'-c',s_in,'-o',o_out])
            objs.append(o_out)
        # Compile NativeGOPPresenter.cpp (late-init) and LegacyDisplayProbe.cpp
        gop_src=_gop_dir/'NativeGOPPresenter.cpp'
        gop_o=fp_dir/'NativeGOPPresenter.o';gop_lo=fp_dir/'NativeGOPPresenter.late.o'
        _cxx(gop_src,gop_o,extra=('-I',str(_gop_dir)))
        run([objcopy,'--remove-section=__DATA,__mod_init_func',
             '--globalize-symbol=__GLOBAL__sub_I_NativeGOPPresenter.cpp',gop_o,gop_lo])
        require(_text_bytes(gop_o)==_text_bytes(gop_lo),'NativeGOPPresenter: text changed during late init staging')
        objs.append(gop_lo)
        probe_src=ROOT/'kits/pipa/LegacyDisplayProbe.cpp'
        probe_o=fp_dir/'LegacyDisplayProbe.o'
        _cxx(probe_src,probe_o,extra=('-DNATIVE_LEGACY_MACOS=1',))
        objs.append(probe_o)
        src_hashes[str(probe_src.relative_to(ROOT))]=sha(probe_src)
        # Default framebuffer IOSurface factory (NATIVE_LEGACY_DEFAULT_SURFACE=1)
        defsurf_src=fp_dir/'LegacyDefaultSurface27.cpp'
        defsurf_src.write_text('''// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <IOKit/IOMemoryDescriptor.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
extern "C" IOMemoryDescriptor *native_legacy_surface_descriptor(OSObject *);
extern "C" OSObject *native_legacy_surface_create(OSObject *,void *,OSDictionary *);
extern "C" IOReturn native_legacy_surface_allocate(OSObject *);
extern "C" uint64_t native_legacy_surface_width(OSObject *),native_legacy_surface_height(OSObject *);
extern "C" uint64_t native_legacy_surface_stride(OSObject *);
extern "C" uint32_t native_legacy_surface_format(OSObject *),native_legacy_surface_planes(OSObject *);
extern "C" OSObject *native_legacy_default_surface_create(OSObject *root,uint32_t width,uint32_t height) {
    if(!root || !width || !height || width>16384 || height>16384)return nullptr;
    const uint64_t stride=(uint64_t(width)*4+127)&~uint64_t(127);
    const uint64_t bytes=(stride*height+4095)&~uint64_t(4095);
    OSDictionary *properties=OSDictionary::withCapacity(6);
    if(!properties)return nullptr;
    const char *keys[]={"IOSurfaceWidth","IOSurfaceHeight","IOSurfaceBytesPerRow",
                        "IOSurfaceBytesPerElement","IOSurfacePixelFormat","IOSurfaceAllocSize"};
    const uint64_t values[]={width,height,stride,4,0x42475241,bytes};
    bool valid=true;
    for(unsigned i=0;i<6 && valid;++i) {
        OSNumber *number=OSNumber::withNumber(values[i],64);
        valid=number && properties->setObject(keys[i],number);
        if(number)number->release();
    }
    OSObject *surface=valid?native_legacy_surface_create(root,nullptr,properties):nullptr;
    properties->release();
    if(!surface){printf("pipa-fb: default surface factory failed\\n");return nullptr;}
    IOReturn status=native_legacy_surface_allocate(surface);
    IOMemoryDescriptor *memory=native_legacy_surface_descriptor(surface);
    valid=status==kIOReturnSuccess && memory && memory->getLength()>=bytes &&
          native_legacy_surface_width(surface)==width && native_legacy_surface_height(surface)==height &&
          native_legacy_surface_stride(surface)==stride && native_legacy_surface_format(surface)==0x42475241 &&
          native_legacy_surface_planes(surface)==0;
    printf("pipa-fb: default surface %p status 0x%x valid %u %ux%u stride %llu bytes %llu\\n",
           surface,status,valid,width,height,stride,bytes);
    if(!valid){surface->release();return nullptr;}
    return surface;
}
''')
        defsurf_o=fp_dir/'LegacyDefaultSurface27.o'
        _cxx(defsurf_src,defsurf_o)
        objs.append(defsurf_o)
        # Wire real Adreno 650 kernel driver (GpuProbe.cpp + GMU/SQE/zap firmware blobs)
        # when the proprietary firmware blobs are staged outside Git.
        _gmu_p=next((p for p in (
            Path(os.environ['PIPA_GMU_FIRMWARE']) if os.environ.get('PIPA_GMU_FIRMWARE') else None,
            ROOT/'.cache/firmware/gpu/a650_gmu.bin',
        ) if p and p.is_file()),None)
        _sqe_p=next((p for p in (
            Path(os.environ['PIPA_SQE_FIRMWARE']) if os.environ.get('PIPA_SQE_FIRMWARE') else None,
            ROOT/'.cache/firmware/linux-firmware/a650_sqe.fw',
        ) if p and p.is_file()),None)
        _zap_p=next((p for p in (
            Path(os.environ['PIPA_ZAP_FIRMWARE']) if os.environ.get('PIPA_ZAP_FIRMWARE') else None,
            ROOT/'.cache/firmware/gpu/a650_zap.elf',
        ) if p and p.is_file()),None)
        _use_macos27_gpu=bool(_gmu_p and _sqe_p and _zap_p and (ROOT/'kits/pipa/GpuProbe.cpp').is_file())
        _use_macos27_accel=False
        if _use_macos27_gpu:
            gpu_src=ROOT/'kits/pipa/GpuProbe.cpp'
            gpu_o=fp_dir/'GpuProbe.o'
            _adreno_hdrs=('-I',str(ROOT/'build/adreno650/src')) if (ROOT/'build/adreno650/src').is_dir() else ()
            _cxx(gpu_src,gpu_o,extra=_adreno_hdrs+(
                '-I',str(device_dir/'drivers/Adreno650'),
                '-I',str(ROOT/'drivers/Adreno650'),
                '-I',str(ROOT/'kits/ArmSmmu4K'),
                '-I',str(ROOT/'kits/AdrenoFirmware'),
                '-I',str(ROOT/'kits/AdrenoPM4'),
            ))
            objs.append(gpu_o)
            src_hashes[str(gpu_src.relative_to(ROOT))]=sha(gpu_src)
            # Wire real macOS 27.3 (26C5035r) IOGraphicsFamily::IOAccelerator subclass (AGXAccelerator)
            # using UniXNU's audited scripts/data/ioaccelerator-base-abi-26C5035r.json (size=136, 272 slots).
            accel_plan_p=next((p for p in (
                ROOT/'scripts/data/ioaccelerator-base-abi-26C5035r.json',
                Path(os.environ['UNIXNU_CORE'])/'scripts/data/ioaccelerator-base-abi-26C5035r.json' if os.environ.get('UNIXNU_CORE') else None,
            ) if p and p.is_file()),None)
            if accel_plan_p:
                aplan=json.loads(accel_plan_p.read_text())
                require(aplan.get('base_class')=='IOAccelerator' and aplan.get('instance_bytes')==136
                        and aplan.get('virtual_entries')==272 and not aplan.get('operational_overrides'),
                        f'Unexpected 26C5035r IOAccelerator ABI plan: {accel_plan_p}')
                accel_abi_h=fp_dir/'OriginalAcceleratorABI.h'
                accel_abi_h.write_text(
                    '// SPDX-License-Identifier: MIT\n'
                    '#pragma once\n'
                    '#include <IOKit/IOService.h>\n'
                    'class IOAccelerator : public IOService {\n'
                    ' OSDeclareAbstractStructors(IOAccelerator)\n'
                    '};\n'
                    '#define NATIVE_ACCELERATOR_BASE IOAccelerator\n'
                    'static_assert(sizeof(IOService)==136 && sizeof(NATIVE_ACCELERATOR_BASE)==136,"Qualified original accelerator base extent");\n'
                )
                accel_cpp=fp_dir/'NativeAdrenoAccelerator.cpp'
                accel_cpp.write_text(
                    '// SPDX-License-Identifier: MIT\n'
                    '#include "OriginalAcceleratorABI.h"\n'
                    '#include <IOKit/IOUserClient.h>\n'
                    'extern "C" IOReturn native_adreno_new_user_client(IOService *,task_t,void *,UInt32,OSDictionary *,IOUserClient **,unsigned);\n'
                    'extern "C" boolean_t PE_parse_boot_argn(const char *,void *,int);\n'
                    'extern "C" void native_adreno_note_property_read(const char *);\n'
                    'class AGXAccelerator : public NATIVE_ACCELERATOR_BASE {\n'
                    '    OSDeclareDefaultStructors(AGXAccelerator)\n'
                    'public:\n'
                    '    IOReturn newUserClient(task_t owningTask,void *securityID,UInt32 type,OSDictionary *properties,\n'
                    '        IOUserClient **handler) APPLE_KEXT_OVERRIDE;\n'
                    '    OSObject *copyProperty(const OSSymbol *key) const APPLE_KEXT_OVERRIDE;\n'
                    '    OSObject *copyProperty(const OSString *key) const APPLE_KEXT_OVERRIDE;\n'
                    '    OSObject *copyProperty(const char *key) const APPLE_KEXT_OVERRIDE;\n'
                    '};\n'
                    'OSDefineMetaClassAndStructors(AGXAccelerator,NATIVE_ACCELERATOR_BASE)\n'
                    'IOReturn AGXAccelerator::newUserClient(task_t owningTask,void *securityID,UInt32 type,OSDictionary *properties,\n'
                    '    IOUserClient **handler) {\n'
                    '    unsigned limit=0;\n'
                    '    PE_parse_boot_argn("gpu-metal-opens",&limit,sizeof(limit));\n'
                    '    return native_adreno_new_user_client(this,owningTask,securityID,type,properties,handler,limit);\n'
                    '}\n'
                    'OSObject *AGXAccelerator::copyProperty(const OSSymbol *key) const {\n'
                    '    native_adreno_note_property_read(key?key->getCStringNoCopy():nullptr);\n'
                    '    return IORegistryEntry::copyProperty(key);\n'
                    '}\n'
                    'OSObject *AGXAccelerator::copyProperty(const OSString *key) const {\n'
                    '    native_adreno_note_property_read(key?key->getCStringNoCopy():nullptr);\n'
                    '    return IORegistryEntry::copyProperty(key);\n'
                    '}\n'
                    'OSObject *AGXAccelerator::copyProperty(const char *key) const {\n'
                    '    native_adreno_note_property_read(key);\n'
                    '    return IORegistryEntry::copyProperty(key);\n'
                    '}\n'
                    'extern "C" IOService *native_adreno_accelerator_allocate(void) {return new AGXAccelerator;}\n'
                    'extern "C" unsigned native_adreno_accelerator_instance_size(void) {return sizeof(AGXAccelerator);}\n'
                )
                accel_o=fp_dir/'NativeAdrenoAccelerator.o'
                accel_lo=fp_dir/'NativeAdrenoAccelerator.late.o'
                _cxx(accel_cpp,accel_o,extra=('-I',str(fp_dir),'-Wno-overloaded-virtual'))
                run([objcopy,'--remove-section=__DATA,__mod_init_func',
                     '--globalize-symbol=__GLOBAL__sub_I_NativeAdrenoAccelerator.cpp',accel_o,accel_lo])
                require(_text_bytes(accel_o)==_text_bytes(accel_lo),'NativeAdrenoAccelerator: text changed during late init staging')
                araw=accel_o.read_bytes();aimg=_macho_any(araw)
                ast=next(p for c,p,_ in aimg['commands'] if c==2)
                asy,ascnt,astrs,_=struct.unpack_from('<4I',araw,ast+8)
                asyms=[]
                for aidx in range(ascnt):
                    aix,akind,_,_,ava=struct.unpack_from('<IBBHQ',araw,asy+aidx*16)
                    asyms.append((araw[astrs+aix:araw.index(b'\0',astrs+aix)].decode(),ava,akind))
                abind={
                    '__ZN13IOAcceleratorC2EPK11OSMetaClass':int(aplan['protected_compatible_constructor_aliases'][0],16),
                    '__ZN13IOAcceleratorD2Ev':int(aplan['nondeleting_destructor'],16),
                    '__ZN13IOAccelerator10gMetaClassE':int(aplan['metaclass'],16),
                }
                aundef={nm for nm,_,k in asyms if k==1 and '13IOAccelerator' in nm}
                require(aundef and not (aundef-set(abind)),f'Unexpected IOAccelerator imports: {sorted(aundef-set(abind))}')
                aslide=int(aplan['collection_slide'],16)
                atxt,aaddr='.text\n.p2align 2\n',''
                for nm,va in sorted(abind.items()):
                    if nm not in aundef:continue
                    if nm.endswith('gMetaClassE'):
                        aaddr+=f'.globl {nm}\n.set {nm}, {va+aslide:#x}\n'
                    else:
                        aaddr+=f'.globl {nm}.original\n.set {nm}.original, {va+aslide:#x}\n'
                        atxt+=f'.globl {nm}\n{nm}:\n bti c\n b {nm}.original\n'
                abind_s=fp_dir/'accel-bindings.S';aaddr_s=fp_dir/'accel-addresses.S'
                abind_s.write_text(atxt);aaddr_s.write_text(aaddr)
                for s_in,o_out in ((abind_s,fp_dir/'accel-bindings.o'),(aaddr_s,fp_dir/'accel-addresses.o')):
                    run([clang_bin,target_flag,'-c',s_in,'-o',o_out])
                    objs.append(o_out)
                objs.append(accel_lo)
                _use_macos27_accel=True
                print('PASS: 26C5035r AGXAccelerator (IOGraphicsFamily::IOAccelerator, size 136, 272 slots) staged')
        _use_macos27_mdss=bool((ROOT/'kits/pipa/MdssProbe.cpp').is_file())
        if _use_macos27_mdss:
            mdss_src=ROOT/'kits/pipa/MdssProbe.cpp'
            mdss_o=fp_dir/'MdssProbe.o'
            _cxx(mdss_src,mdss_o)
            objs.append(mdss_o)
            src_hashes[str(mdss_src.relative_to(ROOT))]=sha(mdss_src)
        # Wire real macOS 27.3 (26C5035r) IONetworkingFamily::IOEthernetController (en0)
        # so IOTimeSyncClockManager derives its TimeSync clock ID and unblocks WindowServer.
        _use_macos27_eth=bool((ROOT/'kits/pipa/PipaEthernet.cpp').is_file() and 'com.apple.iokit.IONetworkingFamily' in kc_ents)
        if _use_macos27_eth:
            net_syms=_entry_syms('com.apple.iokit.IONetworkingFamily')
            # The controller and its interface are compiled with Apple's published IONetworkingFamily-188 headers (as IOKit/network;
            # __PRIVATE_SPI__ declares the reserved slots the shipped family uses) and the SDK's Kernel.framework after the
            # kernel's own. Both vtables must be the collection's slot for slot; every family import is bound to the collection.
            # After UniXNU-sheng scripts/build-gop-legacy-display-27.py (632d260e, BSD-2-Clause-Patent).
            ionet=Path(os.environ.get('PIPA_IONETWORKING_FAMILY') or ROOT/'.cache/IONetworkingFamily-188')
            require((ionet/'IONetworkController.h').is_file(),f'IONetworkingFamily-188 sources (PIPA_IONETWORKING_FAMILY): {ionet}')
            macsdk=run(['xcrun','--sdk','macosx','--show-sdk-path'],text=True).strip()
            ionet_inc=fp_dir/'ionet-include/IOKit';ionet_inc.mkdir(parents=True,exist_ok=True)
            if (ionet_inc/'network').is_symlink(): (ionet_inc/'network').unlink()
            (ionet_inc/'network').symlink_to(ionet.resolve())
            def _family_slots(cls,count):
                base=net_syms[f'__ZTV{len(cls)}{cls}'];out=[]
                for si in range(count+1):
                    rw=struct.unpack('<Q',_kc_read(base+16+si*8,8))[0]
                    if si==count:
                        require(rw==0,f'26C5035r {cls} vtable must terminate at slot {count}')
                        break
                    require(rw>>63 and rw>>48&1 and not rw>>49&3,f'26C5035r {cls} slot {si}: signed vtable entry')
                    out.append((kc_kbase+(rw&0x3fffffff),(rw>>32)&0xffff))
                return out
            eslots=_family_slots('IOEthernetController',400);islots=_family_slots('IOEthernetInterface',346)
            epure=eslots[362][0]   # getHardwareAddress is pure
            eth_src=ROOT/'kits/pipa/PipaEthernet.cpp'
            eth_o=fp_dir/'PipaEthernet.o';eth_lo=fp_dir/'PipaEthernet.late.o'
            _cxx(eth_src,eth_o,extra=('-I',str(fp_dir/'ionet-include'),
                 '-idirafter',f'{macsdk}/System/Library/Frameworks/Kernel.framework/Headers',
                 '-Wno-overloaded-virtual','-Wno-inconsistent-missing-override','-Wno-error=deprecated-declarations',
                 '-DPIPA_ETHERNET_CONTROLLER_SIZE=0x118','-DPIPA_ETHERNET_INTERFACE_SIZE=0x148'))
            run([objcopy,'--remove-section=__DATA,__mod_init_func',
                 '--globalize-symbol=__GLOBAL__sub_I_PipaEthernet.cpp',eth_o,eth_lo])
            require(_text_bytes(eth_o)==_text_bytes(eth_lo),'PipaEthernet: text changed during late init staging')
            eraw=eth_o.read_bytes();eimg=_macho_any(eraw)
            est=next(p for c,p,_ in eimg['commands'] if c==2)
            esy,escnt,estrs,_=struct.unpack_from('<4I',eraw,est+8)
            esyms=[]
            for eidx in range(escnt):
                eix,ekind,_,_,eva=struct.unpack_from('<IBBHQ',eraw,esy+eidx*16)
                esyms.append((eraw[estrs+eix:eraw.index(b'\0',estrs+eix)].decode(),eva,ekind))
            efamily=tuple(f'{len(c)}{c}' for c in ('IONetworkController','IOEthernetController','IONetworkMedium','IONetworkInterface',
                                                   'IOEthernetInterface'))
            def _is_family(nm): return any(c in nm for c in efamily)
            ebind={nm:va for nm,va in net_syms.items() if _is_family(nm)}
            eundef={nm for nm,_,k in esyms if k==1 and _is_family(nm)}
            def _check_vtable(cls,base,slots):
                vt=next(va for nm,va,_ in esyms if nm==f'__ZTV{len(cls)}{cls}')
                relocs={};vsec=None
                for seg in eimg['segments']:
                    for sec in seg['sections']:
                        if sec['va']<=vt<sec['va']+sec['size']:
                            vsec=sec
                            ro,rc=struct.unpack_from('<2I',eraw,sec['command_offset']+56)
                            for idx in range(rc):
                                off,bits=struct.unpack_from('<2I',eraw,ro+idx*8)
                                if (bits>>27)&1 and bits>>28 in (0,11) and ((bits>>25)&3)==3:
                                    relocs[sec['va']+off]=esyms[bits&0xffffff][0]
                names=[relocs.get(vt+16+i*8) for i in range(len(slots))]
                require(all(names) and (vt+16+len(slots)*8) not in relocs,
                        f'{cls}: exactly {len(slots)} vtable slots (missing={[i for i,x in enumerate(names) if not x][:8]})')
                own=(f'__ZN{len(cls)}{cls}',f'__ZNK{len(cls)}{cls}');mine={}
                for si,nm in enumerate(names):
                    w=struct.unpack_from('<Q',eraw,vsec['fileoff']+(vt+16+si*8-vsec['va']))[0]
                    require(w>>63 and (w>>32)&0xffff==slots[si][1],
                            f'{cls} vtable slot {si} ({nm}) PAC diversity {(w>>32)&0xffff:#06x} != {slots[si][1]:#06x}')
                    if nm.startswith(own):
                        mine[nm[len(own[0] if nm.startswith(own[0]) else own[1]):]]=si
                    elif _is_family(nm):
                        require(slots[si][0]!=epure,f'{cls} vtable slot {si} ({nm}) is pure in the collection')
                        require(ebind.setdefault(nm,slots[si][0])==slots[si][0],f'{cls} vtable slot {si} ({nm}) is the original entry')
                    else: require(si<272,f'{cls} vtable slot {si} ({nm}) is a kernel method within the IOService slots')
                # A qualified call of a base method the family class inherits: the slot this class overrides with it.
                for nm in sorted(eundef-set(ebind)):
                    tail=next((nm[len(q):] for q in (f'__ZN{len(base)}{base}',f'__ZNK{len(base)}{base}') if nm.startswith(q)),None)
                    if tail in mine: ebind[nm]=slots[mine[tail]][0]
            _check_vtable('PipaEthernetController','IOEthernetController',eslots)
            _check_vtable('PipaWifiInterface','IOEthernetInterface',islots)
            eundef={nm for nm in eundef if not (nm.endswith('.ptrauth') and nm[:-len('.ptrauth')] in ebind)}
            require(not (eundef-set(ebind)),f'Unbound IONetworkingFamily symbols: {sorted(eundef-set(ebind))}')
            etxt,eaddr='.text\n.p2align 2\n',''
            for nm in sorted(eundef):
                va=ebind[nm]
                if nm.endswith('10gMetaClassE') or nm.startswith('__ZTV'):
                    eaddr+=f'.globl {nm}\n.set {nm}, {va+slide:#x}\n'
                else:
                    eaddr+=f'.globl {nm}.original\n.set {nm}.original, {va+slide:#x}\n'
                    etxt+=f'.globl {nm}\n{nm}:\n bti c\n b {nm}.original\n'
            ebind_s=fp_dir/'eth-bindings.S';eaddr_s=fp_dir/'eth-addresses.S'
            ebind_s.write_text(etxt);eaddr_s.write_text(eaddr)
            for s_in,o_out in ((ebind_s,fp_dir/'eth-bindings.o'),(eaddr_s,fp_dir/'eth-addresses.o')):
                run([clang_bin,target_flag,'-c',s_in,'-o',o_out])
                objs.append(o_out)
            objs.append(eth_lo)
            src_hashes[str(eth_src.relative_to(ROOT))]=sha(eth_src)
            print(f'PASS: 26C5035r PipaEthernetController (400 slots) and PipaWifiInterface (346 slots) staged, {len(eundef)} family bindings, every PAC diversity verified')
        # Wire macOS 27.3 (26C5035r) SoftwareAES (IOCryptoAcceleratorFamily::IOAESAccelerator, size 0x120, 285 slots)
        # so AppleImage4's /defaults match completes and IOKit goes quiet for WindowServer/TimeSync.
        _aes_candidates=[ROOT/'drivers/SoftwareAES']
        if os.environ.get('UNIXNU_CORE'):
            _aes_candidates.append(Path(os.environ['UNIXNU_CORE'])/'drivers/SoftwareAES')
        _aes_candidates.append(Path('/run/media/eslam/linux/mac/unixnu-deps/UniXNU/drivers/SoftwareAES'))
        _aes_dir=next((p for p in _aes_candidates if (p/'NativeAES.cpp').is_file() and (p/'OriginalAESABI.h').is_file()),None)
        if _aes_dir and 'com.apple.iokit.IOCryptoAcceleratorFamily' in kc_ents and (ROOT/'kits/pipa/SoftwareAesProbe.cpp').is_file():
            aes_syms=_entry_syms('com.apple.iokit.IOCryptoAcceleratorFamily')
            aztv_va=aes_syms['__ZTV16IOAESAccelerator']
            aslot_vas=[]; aslot_divs=[]
            for si in range(286):
                rw=struct.unpack_from('<Q',_kc_read(aztv_va+16+si*8,8),0)[0]
                if si==285:
                    require(rw==0,'26C5035r IOAESAccelerator vtable must terminate at slot 285')
                    break
                aslot_divs.append((rw>>32)&0xffff)
                if rw==0: aslot_vas.append(0)
                elif (rw>>63)&1: aslot_vas.append(kc_kbase+(rw&0x3fffffff))
                else: aslot_vas.append(rw|0xfffffe0000000000 if rw<0xffff000000000000 else rw)
            require(len(aslot_vas)==285,'26C5035r IOAESAccelerator must have 285 vtable slots')
            aes_src=_aes_dir/'NativeAES.cpp'
            aes_o=fp_dir/'NativeAES.o'; aes_lo=fp_dir/'NativeAES.late.o'
            _cxx(aes_src,aes_o,extra=('-DNATIVE_AES_DARWIN26=1','-I',str(_aes_dir)))
            run([objcopy,'--remove-section=__DATA,__mod_init_func',
                 '--globalize-symbol=__GLOBAL__sub_I_NativeAES.cpp',aes_o,aes_lo])
            require(_text_bytes(aes_o)==_text_bytes(aes_lo),'NativeAES: text changed during late init staging')
            araw=aes_o.read_bytes(); aimg=_macho_any(araw)
            ast=next(p for c,p,_ in aimg['commands'] if c==2)
            asy,ascnt,astrs,_=struct.unpack_from('<4I',araw,ast+8)
            asyms=[]
            for aidx in range(ascnt):
                aix,akind,_,_,ava=struct.unpack_from('<IBBHQ',araw,asy+aidx*16)
                asyms.append((araw[astrs+aix:araw.index(b'\0',astrs+aix)].decode(),ava,akind))
            avtable=next(va for nm,va,_ in asyms if nm=='__ZTV9NativeAES')
            arelocs={}; avsec=None
            for seg in aimg['segments']:
                for sec in seg['sections']:
                    if sec['va']<=avtable<sec['va']+sec['size']:
                        avsec=sec
                        ro,rc=struct.unpack_from('<2I',araw,sec['command_offset']+56)
                        for idx in range(rc):
                            off,bits=struct.unpack_from('<2I',araw,ro+idx*8)
                            rtype=bits>>28
                            if (bits>>27)&1 and rtype in (0,11) and ((bits>>25)&3)==3:
                                arelocs[sec['va']+off]=asyms[bits&0xffffff][0]
            acomp=[arelocs.get(avtable+16+i*8) for i in range(285)]
            require(all(acomp) and (avtable+16+285*8) not in arelocs,
                    f'Expected exact 285-slot NativeAES vtable (missing={[i for i,x in enumerate(acomp) if not x][:8]})')
            for si in range(285):
                w_off=avsec['fileoff']+(avtable+16+si*8-avsec['va'])
                w_val=struct.unpack_from('<Q',araw,w_off)[0]
                got_div=(w_val>>32)&0xffff
                require(got_div==aslot_divs[si],
                        f'NativeAES vtable slot {si} ({acomp[si]}) PAC diversity mismatch: got {got_div:#06x} != expected {aslot_divs[si]:#06x}')
            abind={
                '__ZN16IOAESAcceleratorC2EPK11OSMetaClass':aes_syms['__ZN16IOAESAcceleratorC2EPK11OSMetaClass'],
                '__ZN16IOAESAcceleratorD2Ev':aes_syms['__ZN16IOAESAcceleratorD2Ev'],
                '__ZN16IOAESAccelerator10gMetaClassE':aes_syms['__ZN16IOAESAccelerator10gMetaClassE'],
                '__ZTV16IOAESAccelerator':aztv_va,
            }
            for si,nm in enumerate(acomp):
                if '16IOAESAccelerator' in nm or '19IOCryptoAccelerator' in nm:
                    abind[nm]=aslot_vas[si]
            aundef={nm for nm,_,k in asyms if k==1 and ('16IOAESAccelerator' in nm or '19IOCryptoAccelerator' in nm)}
            for nm in list(aundef):
                if nm not in abind and nm in aes_syms:
                    abind[nm]=aes_syms[nm]
            require(not (aundef-set(abind)),f'Unbound IOAESAccelerator symbols: {sorted(aundef-set(abind))}')
            adata={'__ZN16IOAESAccelerator10gMetaClassE','__ZTV16IOAESAccelerator'}
            atxt,aaddr='.text\n.p2align 2\n',''
            for nm,va in sorted(abind.items()):
                if nm not in aundef: continue
                if nm in adata:
                    aaddr+=f'.globl {nm}\n.set {nm}, {va+slide:#x}\n'
                else:
                    aaddr+=f'.globl {nm}.original\n.set {nm}.original, {va+slide:#x}\n'
                    atxt+=f'.globl {nm}\n{nm}:\n bti c\n b {nm}.original\n'
            abind_s=fp_dir/'aes-bindings.S'; aaddr_s=fp_dir/'aes-addresses.S'
            abind_s.write_text(atxt); aaddr_s.write_text(aaddr)
            for s_in,o_out in ((abind_s,fp_dir/'aes-bindings.o'),(aaddr_s,fp_dir/'aes-addresses.o')):
                run([clang_bin,target_flag,'-c',s_in,'-o',o_out])
                objs.append(o_out)
            objs.append(aes_lo)
            aes_probe_src=ROOT/'kits/pipa/SoftwareAesProbe.cpp'
            aes_probe_o=fp_dir/'SoftwareAesProbe.o'
            _cxx(aes_probe_src,aes_probe_o)
            objs.append(aes_probe_o)
            src_hashes[str(aes_probe_src.relative_to(ROOT))]=sha(aes_probe_src)
            print('PASS: 26C5035r NativeAES (IOCryptoAcceleratorFamily::IOAESAccelerator, size 0x120, 285 slots, PAC diversities verified) staged')
        # Wire Xiaomi Pad 6 (pipa) Novatek NT36532 SPI touchscreen + PM8150 SPMI buttons on macOS 27.3.
        _touch_fw_p=next((p for p in (
            Path(os.environ['PIPA_TOUCH_FIRMWARE']) if os.environ.get('PIPA_TOUCH_FIRMWARE') else None,
            ROOT/'.cache/firmware/touch/novatek_nt36532_m82_fw_tm.bin',
            Path('/run/media/eslam/linux/mac/unixnu-pipa-macos27/.cache/firmware/touch/novatek_nt36532_m82_fw_tm.bin'),
        ) if p and p.is_file()),None)
        _geni_dir=next((p for p in (
            ROOT/'drivers/QcomGeniSpi',
            Path(os.environ['UNIXNU_CORE'])/'drivers/QcomGeniSpi' if os.environ.get('UNIXNU_CORE') else None,
            Path('/run/media/eslam/linux/mac/unixnu-deps/UniXNU/drivers/QcomGeniSpi'),
        ) if p and (p/'GeniSpi.c').is_file() and (p/'GeniSpi.h').is_file()),None)
        _nvt_dir=next((p for p in (
            ROOT/'drivers/PipaNovatekTouch',
            device_dir/'drivers/PipaNovatekTouch',
        ) if p and (p/'NvtProtocol.c').is_file() and (p/'NvtProtocol.h').is_file()),None)
        _use_macos27_touch=bool(
            _touch_fw_p and _geni_dir and _nvt_dir
            and (ROOT/'kits/pipa/TouchState.cpp').is_file()
            and (ROOT/'kits/pipa/TouchProbe.cpp').is_file()
            and (ROOT/'kits/pipa/Buttons.c').is_file()
        )
        _touch_includes=('-I',str(ROOT/'kits/pipa'),'-I',str(_geni_dir),'-I',str(_nvt_dir)) if _use_macos27_touch else ()
        if _use_macos27_touch:
            for nm in ('TouchState','TouchProbe'):
                t_src=ROOT/'kits/pipa'/f'{nm}.cpp';t_o=fp_dir/f'{nm}.o'
                _cxx(t_src,t_o,extra=_touch_includes if nm=='TouchProbe' else ())
                objs.append(t_o);src_hashes[str(t_src.relative_to(ROOT))]=sha(t_src)
        # Wire real macOS 27.3 (26C5035r) IOHIDFamily::IOHIDDevice subclass (PipaMacHidInput) + HidInputProbe
        # presenting Novatek touch as an Absolute Pointer/Mouse plus Keyboard and Consumer buttons.
        _use_macos27_hid=bool(
            'com.apple.iokit.IOHIDFamily' in kc_ents
            and (ROOT/'kits/pipa/PipaMacHidInput.cpp').is_file()
            and (ROOT/'kits/pipa/HidInputProbe.cpp').is_file()
        )
        if _use_macos27_hid:
            hid_syms=_entry_syms('com.apple.iokit.IOHIDFamily')
            hztv_va=hid_syms['__ZTV11IOHIDDevice']
            hslot_vas=[];hslot_divs=[]
            for si in range(335):
                rw=struct.unpack_from('<Q',_kc_read(hztv_va+16+si*8,8),0)[0]
                if si==334:
                    require(rw==0,'26C5035r IOHIDDevice vtable must terminate at slot 334')
                    break
                hslot_divs.append((rw>>32)&0xffff)
                if rw==0:hslot_vas.append(0)
                elif (rw>>63)&1:hslot_vas.append(kc_kbase+(rw&0x3fffffff))
                else:hslot_vas.append(rw|0xfffffe0000000000 if rw<0xffff000000000000 else rw)
            require(len(hslot_vas)==334,'26C5035r IOHIDDevice must have 334 vtable slots')
            hid_abi='''// SPDX-License-Identifier: BSD-2-Clause-Patent
// Generated statically from macOS 27.3 (26C5035r) IOHIDFamily IOHIDDevice.
#pragma once
#include <IOKit/IOService.h>
#include <IOKit/IOMemoryDescriptor.h>
class IOHIDElementPrivate;
class IOHIDEventQueue;
class IOHIDCompletion;
class IOBufferMemoryDescriptor;
enum IOHIDReportType {
    kIOHIDReportTypeInput = 0,
    kIOHIDReportTypeOutput = 1,
    kIOHIDReportTypeFeature = 2
};
class IOHIDDevice : public IOService {
    OSDeclareAbstractStructors(IOHIDDevice)
    unsigned char originalHidPrivate[0xd0 - sizeof(IOService)];
public:
    using IOService::setProperty;
    using IOService::matchPropertyTable;
    using IOService::newUserClient;
    kern_return_t Dispatch(const IORPC rpc) override;
    void free() override;
    bool init(OSDictionary *properties = nullptr) override;
    bool setProperty(const OSSymbol *aKey, OSObject *anObject) override;
    bool willTerminate(IOService *provider, IOOptionBits options) override;
    bool didTerminate(IOService *provider, IOOptionBits options, bool *defer) override;
    IOReturn configureReport(IOReportChannelList *channels, IOReportConfigureAction action, void *result, void *destination) override;
    IOReturn updateReport(IOReportChannelList *channels, IOReportUpdateAction action, void *result, void *destination) override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    bool handleOpen(IOService *forClient, IOOptionBits options, void *arg) override;
    void handleClose(IOService *forClient, IOOptionBits options) override;
    bool handleIsOpen(const IOService *forClient) const override;
    bool matchPropertyTable(OSDictionary *table, SInt32 *score) override;
    IOReturn message(UInt32 type, IOService *provider, void *argument = nullptr) override;
    IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type, OSDictionary *properties, IOUserClient **handler) override;
'''
            hid_named={
                275:'    virtual OSString *newTransportString() const;\n',
                276:'    virtual OSString *newManufacturerString() const;\n',
                277:'    virtual OSString *newProductString() const;\n',
                278:'    virtual OSNumber *newVendorIDNumber() const;\n',
                279:'    virtual OSNumber *newProductIDNumber() const;\n',
                284:'    virtual IOReturn newReportDescriptor(IOMemoryDescriptor **descriptor) const = 0;\n',
                285:'    virtual IOReturn handleReport(IOMemoryDescriptor *report, IOHIDReportType reportType = kIOHIDReportTypeInput, IOOptionBits options = 0);\n',
                287:'    virtual IOReturn setReport(IOMemoryDescriptor *report, IOHIDReportType reportType, IOOptionBits options = 0);\n',
            }
            for si in range(272,334):
                hid_abi+=hid_named.get(si,f'    virtual void opaqueHid{si}();\n')
            hid_abi+='};\nstatic_assert(sizeof(IOHIDDevice) == 0xd0, "26C5035r IOHIDDevice size");\n'
            (fp_dir/'OriginalHidDeviceMacABI.h').write_text(hid_abi)
            hid_src=ROOT/'kits/pipa/PipaMacHidInput.cpp'
            hid_o=fp_dir/'PipaMacHidInput.o';hid_lo=fp_dir/'PipaMacHidInput.late.o'
            _cxx(hid_src,hid_o,extra=('-I',str(fp_dir),'-Wno-overloaded-virtual'))
            run([objcopy,'--remove-section=__DATA,__mod_init_func',
                 '--globalize-symbol=__GLOBAL__sub_I_PipaMacHidInput.cpp',hid_o,hid_lo])
            require(_text_bytes(hid_o)==_text_bytes(hid_lo),'PipaMacHidInput: text changed during late init staging')
            hraw=hid_o.read_bytes();himg=_macho_any(hraw)
            hst=next(p for c,p,_ in himg['commands'] if c==2)
            hsy,hscnt,hstrs,_=struct.unpack_from('<4I',hraw,hst+8)
            hsyms=[]
            for hidx in range(hscnt):
                hix,hkind,_,_,hva=struct.unpack_from('<IBBHQ',hraw,hsy+hidx*16)
                hsyms.append((hraw[hstrs+hix:hraw.index(b'\0',hstrs+hix)].decode(),hva,hkind))
            hvtable=next(va for nm,va,_ in hsyms if nm=='__ZTV15PipaMacHidInput')
            hrelocs={};hvsec=None
            for seg in himg['segments']:
                for sec in seg['sections']:
                    if sec['va']<=hvtable<sec['va']+sec['size']:
                        hvsec=sec
                        ro,rc=struct.unpack_from('<2I',hraw,sec['command_offset']+56)
                        for idx in range(rc):
                            off,bits=struct.unpack_from('<2I',hraw,ro+idx*8)
                            rtype=bits>>28
                            if (bits>>27)&1 and rtype in (0,11) and ((bits>>25)&3)==3:
                                hrelocs[sec['va']+off]=hsyms[bits&0xffffff][0]
            hcomp=[hrelocs.get(hvtable+16+i*8) for i in range(334)]
            require(all(hcomp) and (hvtable+16+334*8) not in hrelocs,
                    f'Expected exact 334-slot PipaMacHidInput vtable (missing={[i for i,x in enumerate(hcomp) if not x][:8]})')
            for si in (12,22,77,79,132,133,137,138,190,191,195,196,197,205,236,244,275,277,284,285):
                w_off=hvsec['fileoff']+(hvtable+16+si*8-hvsec['va'])
                w_val=struct.unpack_from('<Q',hraw,w_off)[0]
                got_div=(w_val>>32)&0xffff
                require(got_div==hslot_divs[si],
                        f'PipaMacHidInput vtable slot {si} ({hcomp[si]}) PAC diversity mismatch: got {got_div:#06x} != expected {hslot_divs[si]:#06x}')
            hbind={
                '__ZN11IOHIDDeviceC2EPK11OSMetaClass':hid_syms['__ZN11IOHIDDeviceC2EPK11OSMetaClass'],
                '__ZN11IOHIDDeviceD2Ev':hid_syms['__ZN11IOHIDDeviceD2Ev'],
                '__ZN11IOHIDDevice10gMetaClassE':hid_syms['__ZN11IOHIDDevice10gMetaClassE'],
                '__ZTV11IOHIDDevice':hztv_va,
                '__ZN11IOHIDDevice5startEP9IOService':hid_syms['__ZN11IOHIDDevice5startEP9IOService'],
                '__ZN11IOHIDDevice4stopEP9IOService':hid_syms['__ZN11IOHIDDevice4stopEP9IOService'],
                '__ZN11IOHIDDevice4freeEv':hid_syms['__ZN11IOHIDDevice4freeEv'],
            }
            for si,nm in enumerate(hcomp):
                if '11IOHIDDevice' in nm:
                    require(si!=284,f'Pure virtual slot 284 left unbound: {nm}')
                    hbind[nm]=hslot_vas[si]
            hundef={nm for nm,_,k in hsyms if k==1 and '11IOHIDDevice' in nm}
            _use_macos27_kbd=bool((ROOT/'kits/pipa/PipaKeyboard.cpp').is_file())
            if _use_macos27_kbd:
                kbd_src=ROOT/'kits/pipa/PipaKeyboard.cpp'
                kbd_o=fp_dir/'PipaKeyboard.o';kbd_lo=fp_dir/'PipaKeyboard.late.o'
                _cxx(kbd_src,kbd_o,extra=('-DPIPA_KBD_HAVE_MACOS27_HID_ABI=1','-I',str(fp_dir),'-Wno-overloaded-virtual'))
                run([objcopy,'--remove-section=__DATA,__mod_init_func',
                     '--globalize-symbol=__GLOBAL__sub_I_PipaKeyboard.cpp',kbd_o,kbd_lo])
                require(_text_bytes(kbd_o)==_text_bytes(kbd_lo),'PipaKeyboard: text changed during late init staging')
                kraw=kbd_o.read_bytes();kimg=_macho_any(kraw)
                kst=next(p for c,p,_ in kimg['commands'] if c==2)
                ksy,kscnt,kstrs,_=struct.unpack_from('<4I',kraw,kst+8)
                ksyms=[]
                for kidx in range(kscnt):
                    kix,kkind,_,_,kva=struct.unpack_from('<IBBHQ',kraw,ksy+kidx*16)
                    ksyms.append((kraw[kstrs+kix:kraw.index(b'\0',kstrs+kix)].decode(),kva,kkind))
                kvtable=next(va for nm,va,_ in ksyms if nm=='__ZTV15PipaKeyboardHid')
                krelocs={};kvsec=None
                for seg in kimg['segments']:
                    for sec in seg['sections']:
                        if sec['va']<=kvtable<sec['va']+sec['size']:
                            kvsec=sec
                            ro,rc=struct.unpack_from('<2I',kraw,sec['command_offset']+56)
                            for idx in range(rc):
                                off,bits=struct.unpack_from('<2I',kraw,ro+idx*8)
                                rtype=bits>>28
                                if (bits>>27)&1 and rtype in (0,11) and ((bits>>25)&3)==3:
                                    krelocs[sec['va']+off]=ksyms[bits&0xffffff][0]
                kcomp=[krelocs.get(kvtable+16+i*8) for i in range(334)]
                require(all(kcomp) and (kvtable+16+334*8) not in krelocs,
                        f'Expected exact 334-slot PipaKeyboardHid vtable (missing={[i for i,x in enumerate(kcomp) if not x][:8]})')
                for si in (22,190,275,276,277,278,279,284,285,287):
                    w_off=kvsec['fileoff']+(kvtable+16+si*8-kvsec['va'])
                    w_val=struct.unpack_from('<Q',kraw,w_off)[0]
                    got_div=(w_val>>32)&0xffff
                    require(got_div==hslot_divs[si],
                            f'PipaKeyboardHid vtable slot {si} ({kcomp[si]}) PAC diversity mismatch: got {got_div:#06x} != expected {hslot_divs[si]:#06x}')
                for si,nm in enumerate(kcomp):
                    if '11IOHIDDevice' in nm and si!=284:
                        hbind[nm]=hslot_vas[si]
                hundef|={nm for nm,_,k in ksyms if k==1 and '11IOHIDDevice' in nm}
                objs.append(kbd_lo)
                src_hashes[str(kbd_src.relative_to(ROOT))]=sha(kbd_src)
                print('PASS: 26C5035r PipaKeyboardHid (IOHIDFamily::IOHIDDevice, size 0xd0, 334 slots, PAC diversities verified) staged')
            require(not (hundef-set(hbind)),f'Unbound IOHIDDevice symbols: {sorted(hundef-set(hbind))}')
            hdata={'__ZN11IOHIDDevice10gMetaClassE','__ZTV11IOHIDDevice'}
            htxt,haddr='.text\n.p2align 2\n.globl __GLOBAL__sub_I_NativeHidInput.cpp\n__GLOBAL__sub_I_NativeHidInput.cpp:\n b __GLOBAL__sub_I_PipaMacHidInput.cpp\n',''
            for nm,va in sorted(hbind.items()):
                if nm not in hundef:continue
                if nm in hdata:
                    haddr+=f'.globl {nm}\n.set {nm}, {va+slide:#x}\n'
                else:
                    haddr+=f'.globl {nm}.original\n.set {nm}.original, {va+slide:#x}\n'
                    htxt+=f'.globl {nm}\n{nm}:\n bti c\n b {nm}.original\n'
            hbind_s=fp_dir/'hid-bindings.S';haddr_s=fp_dir/'hid-addresses.S'
            hbind_s.write_text(htxt);haddr_s.write_text(haddr)
            for s_in,o_out in ((hbind_s,fp_dir/'hid-bindings.o'),(haddr_s,fp_dir/'hid-addresses.o')):
                run([clang_bin,target_flag,'-c',s_in,'-o',o_out])
                objs.append(o_out)
            objs.append(hid_lo)
            hid_probe_src=ROOT/'kits/pipa/HidInputProbe.cpp'
            hid_probe_o=fp_dir/'HidInputProbe.o'
            _cxx(hid_probe_src,hid_probe_o)
            objs.append(hid_probe_o)
            src_hashes[str(hid_src.relative_to(ROOT))]=sha(hid_src)
            src_hashes[str(hid_probe_src.relative_to(ROOT))]=sha(hid_probe_src)
            print('PASS: 26C5035r PipaMacHidInput (IOHIDFamily::IOHIDDevice, size 0xd0, 334 slots, PAC diversities verified) staged')
        else:
            _use_macos27_kbd=False
        # Wire real macOS 27.3 (26C5035r) AppleUSBXHCI subclass (PipaUsbXhci) so PipaUsbHost can
        # enumerate USB keyboards/mice/hubs over DWC3 xHCI on SM8250.
        _use_macos27_usb=bool(
            'com.apple.driver.usb.AppleUSBXHCI' in kc_ents
            and 'com.apple.iokit.IOUSBHostFamily' in kc_ents
            and (ROOT/'kits/pipa/PipaUsbHost.cpp').is_file()
        )
        if _use_macos27_usb:
            xhci_syms=_entry_syms('com.apple.driver.usb.AppleUSBXHCI')
            usbfam_syms=_entry_syms('com.apple.iokit.IOUSBHostFamily')
            xztv_va=xhci_syms['__ZTV12AppleUSBXHCI']
            xslot_vas=[];xslot_divs=[]
            for si in range(428):
                rw=struct.unpack_from('<Q',_kc_read(xztv_va+16+si*8,8),0)[0]
                if si==427:
                    require(rw==0,'26C5035r AppleUSBXHCI vtable must terminate at slot 427')
                    break
                xslot_divs.append((rw>>32)&0xffff)
                if rw==0:xslot_vas.append(0)
                elif (rw>>63)&1:xslot_vas.append(kc_kbase+(rw&0x3fffffff))
                else:xslot_vas.append(rw|0xfffffe0000000000 if rw<0xffff000000000000 else rw)
            require(len(xslot_vas)==427,'26C5035r AppleUSBXHCI must have 427 vtable slots')
            xhci_abi='''// SPDX-License-Identifier: BSD-2-Clause-Patent
// Generated statically from macOS 27.3 (26C5035r) IOUSBHostFamily::AppleUSBHostController + AppleUSBXHCI.
#pragma once
#include <IOKit/IOService.h>
#include <IOKit/IODMACommand.h>
class AppleUSBHostController : public IOService {
    OSDeclareAbstractStructors(AppleUSBHostController)
    unsigned char originalUsbHostPrivate[0x8b8 - sizeof(IOService)];
public:
    using IOService::setProperty;
    using IOService::matchPropertyTable;
    using IOService::newUserClient;
    using IOService::open;
    using IOService::close;
    using IOService::attach;
    void free() override;
    bool init(OSDictionary *properties = nullptr) override;
    IOReturn setProperties(OSObject *properties) override;
    bool didTerminate(IOService *provider, IOOptionBits options, bool *defer) override;
    void systemWillShutdown(IOOptionBits specifier) override;
    void registerService(IOOptionBits options = 0) override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    bool open(IOService *forClient, IOOptionBits options = 0, void *arg = nullptr) override;
    void close(IOService *forClient, IOOptionBits options = 0) override;
    bool handleOpen(IOService *forClient, IOOptionBits options, void *arg) override;
    void handleClose(IOService *forClient, IOOptionBits options) override;
    bool handleIsOpen(const IOService *forClient) const override;
    bool terminate(IOOptionBits options = 0) override;
    bool matchPropertyTable(OSDictionary *table, SInt32 *score) override;
    bool attach(IOService *provider) override;
    IOWorkLoop *getWorkLoop() const override;
    IOReturn message(UInt32 type, IOService *provider, void *argument = nullptr) override;
    void PMstop() override;
    IOReturn setPowerState(unsigned long powerStateOrdinal, IOService *whatDevice) override;
    unsigned long maxCapabilityForDomainState(IOPMPowerFlags domainState) override;
    unsigned long initialPowerStateForDomainState(IOPMPowerFlags domainState) override;
    IOReturn powerStateWillChangeTo(IOPMPowerFlags capabilities, unsigned long stateNumber, IOService *whatDevice) override;
    IOReturn powerStateDidChangeTo(IOPMPowerFlags capabilities, unsigned long stateNumber, IOService *whatDevice) override;
'''
            host_named={
                292:'    virtual UInt32 defaultPowerState() const;\n',
                336:'    virtual IODMACommand *getDMACommand(UInt32 options = 0, UInt32 alignment = 0);\n',
            }
            for si in range(272,385):
                xhci_abi+=host_named.get(si,f'    virtual void opaqueHost{si}();\n')
            xhci_abi+='''};
static_assert(sizeof(AppleUSBHostController) == 0x8b8, "26C5035r AppleUSBHostController size");
class AppleUSBXHCI : public AppleUSBHostController {
    OSDeclareAbstractStructors(AppleUSBXHCI)
    unsigned char originalXhciPrivate[0xf88 - sizeof(AppleUSBHostController)];
public:
    void free() override;
    bool init(OSDictionary *properties = nullptr) override;
    bool start(IOService *provider) override;
'''
            xhci_named={
                419:'    virtual uint64_t regRead64(uint64_t base, uint32_t offset);\n',
                420:'    virtual void regWrite32(uint64_t base, uint32_t offset, uint32_t value);\n',
                421:'    virtual void regWrite64(uint64_t base, uint32_t offset, uint64_t value);\n',
            }
            for si in range(385,427):
                xhci_abi+=xhci_named.get(si,f'    virtual void opaqueXhci{si}();\n')
            xhci_abi+='};\nstatic_assert(sizeof(AppleUSBXHCI) == 0xf88, "26C5035r AppleUSBXHCI size");\n'
            (fp_dir/'OriginalUsbXhciABI.h').write_text(xhci_abi)
            objs=[o for o in objs if o!=fp_dir/'PipaUsbHost.late.o']
            usb_src=ROOT/'kits/pipa/PipaUsbHost.cpp'
            usb_o=fp_dir/'PipaUsbHost.o';usb_lo=fp_dir/'PipaUsbHost.late.o'
            _cxx(usb_src,usb_o,extra=('-DPIPA_USB_HAVE_APPLE_XHCI_ABI=1','-I',str(fp_dir),'-Wno-overloaded-virtual'))
            run([objcopy,'--remove-section=__DATA,__mod_init_func',
                 '--globalize-symbol=__GLOBAL__sub_I_PipaUsbHost.cpp',usb_o,usb_lo])
            require(_text_bytes(usb_o)==_text_bytes(usb_lo),'PipaUsbHost: text changed during late init staging')
            uraw=usb_o.read_bytes();uimg=_macho_any(uraw)
            ust=next(p for c,p,_ in uimg['commands'] if c==2)
            usy,uscnt,ustrs,_=struct.unpack_from('<4I',uraw,ust+8)
            usyms=[]
            for uidx in range(uscnt):
                uix,ukind,_,_,uva=struct.unpack_from('<IBBHQ',uraw,usy+uidx*16)
                usyms.append((uraw[ustrs+uix:uraw.index(b'\0',ustrs+uix)].decode(),uva,ukind))
            uvtable=next(va for nm,va,_ in usyms if nm=='__ZTV11PipaUsbXhci')
            urelocs={};uvsec=None
            for seg in uimg['segments']:
                for sec in seg['sections']:
                    if sec['va']<=uvtable<sec['va']+sec['size']:
                        uvsec=sec
                        ro,rc=struct.unpack_from('<2I',uraw,sec['command_offset']+56)
                        for idx in range(rc):
                            off,bits=struct.unpack_from('<2I',uraw,ro+idx*8)
                            rtype=bits>>28
                            if (bits>>27)&1 and rtype in (0,11) and ((bits>>25)&3)==3:
                                urelocs[sec['va']+off]=usyms[bits&0xffffff][0]
            ucomp=[urelocs.get(uvtable+16+i*8) for i in range(427)]
            require(all(ucomp) and (uvtable+16+427*8) not in urelocs,
                    f'Expected exact 427-slot PipaUsbXhci vtable (missing={[i for i,x in enumerate(ucomp) if not x][:8]})')
            for si in (22,77,190,292,336,419,420,421):
                w_off=uvsec['fileoff']+(uvtable+16+si*8-uvsec['va'])
                w_val=struct.unpack_from('<Q',uraw,w_off)[0]
                got_div=(w_val>>32)&0xffff
                require(got_div==xslot_divs[si],
                        f'PipaUsbXhci vtable slot {si} ({ucomp[si]}) PAC diversity mismatch: got {got_div:#06x} != expected {xslot_divs[si]:#06x}')
            ubind={
                '__ZN12AppleUSBXHCIC2EPK11OSMetaClass':xhci_syms['__ZN12AppleUSBXHCIC2EPK11OSMetaClass'],
                '__ZN12AppleUSBXHCID2Ev':xhci_syms['__ZN12AppleUSBXHCID2Ev'],
                '__ZN12AppleUSBXHCI10gMetaClassE':xhci_syms['__ZN12AppleUSBXHCI10gMetaClassE'],
                '__ZTV12AppleUSBXHCI':xztv_va,
                '__ZN12AppleUSBXHCI5startEP9IOService':xhci_syms['__ZN12AppleUSBXHCI5startEP9IOService'],
                '__ZN12AppleUSBXHCI4freeEv':xhci_syms['__ZN12AppleUSBXHCI4freeEv'],
            }
            for si,nm in enumerate(ucomp):
                if '12AppleUSBXHCI' in nm or '22AppleUSBHostController' in nm:
                    ubind[nm]=xslot_vas[si]
            uundef={nm for nm,_,k in usyms if k==1 and ('12AppleUSBXHCI' in nm or '22AppleUSBHostController' in nm)}
            for nm in list(uundef):
                if nm not in ubind:
                    if nm in xhci_syms: ubind[nm]=xhci_syms[nm]
                    elif nm in usbfam_syms: ubind[nm]=usbfam_syms[nm]
            require(not (uundef-set(ubind)),f'Unbound AppleUSBXHCI symbols: {sorted(uundef-set(ubind))}')
            udata={'__ZN12AppleUSBXHCI10gMetaClassE','__ZTV12AppleUSBXHCI'}
            utxt,uaddr='.text\n.p2align 2\n',''
            for nm,va in sorted(ubind.items()):
                if nm not in uundef:continue
                if nm in udata:
                    uaddr+=f'.globl {nm}\n.set {nm}, {va+slide:#x}\n'
                else:
                    uaddr+=f'.globl {nm}.original\n.set {nm}.original, {va+slide:#x}\n'
                    utxt+=f'.globl {nm}\n{nm}:\n bti c\n b {nm}.original\n'
            ubind_s=fp_dir/'usb-xhci-bindings.S';uaddr_s=fp_dir/'usb-xhci-addresses.S'
            ubind_s.write_text(utxt);uaddr_s.write_text(uaddr)
            for s_in,o_out in ((ubind_s,fp_dir/'usb-xhci-bindings.o'),(uaddr_s,fp_dir/'usb-xhci-addresses.o')):
                run([clang_bin,target_flag,'-c',s_in,'-o',o_out])
                objs.append(o_out)
            objs.append(usb_lo)
            src_hashes[str(usb_src.relative_to(ROOT))]=sha(usb_src)
            print('PASS: 26C5035r PipaUsbXhci (AppleUSBXHCI, size 0xf88, 427 slots, PAC diversities verified) staged')
        # Wire real macOS 27.3 (26C5035r) IOSerialFamily::IORS232SerialStreamSync subclass (PipaBluetoothSerial)
        # so IOSerialBSDClient publishes /dev/cu.BLTH & /dev/tty.BLTH bridged to QCA6390 H4 UART6.
        _use_macos27_bt=bool(
            'com.apple.iokit.IOSerialFamily' in kc_ents
            and (ROOT/'kits/pipa/PipaBluetooth.cpp').is_file()
        )
        if _use_macos27_bt:
            ser_syms=_entry_syms('com.apple.iokit.IOSerialFamily')
            sztv_va=ser_syms['__ZTV23IORS232SerialStreamSync']
            sslot_vas=[];sslot_divs=[]
            for si in range(302):
                rw=struct.unpack_from('<Q',_kc_read(sztv_va+16+si*8,8),0)[0]
                if si==301:
                    require(rw==0,'26C5035r IORS232SerialStreamSync vtable must terminate at slot 301')
                    break
                sslot_divs.append((rw>>32)&0xffff)
                if rw==0:sslot_vas.append(0)
                elif (rw>>63)&1:sslot_vas.append(kc_kbase+(rw&0x3fffffff))
                else:sslot_vas.append(rw|0xfffffe0000000000 if rw<0xffff000000000000 else rw)
            require(len(sslot_vas)==301,'26C5035r IORS232SerialStreamSync must have 301 vtable slots')
            ser_abi='''// SPDX-License-Identifier: BSD-2-Clause-Patent
// Generated statically from macOS 27.3 (26C5035r) IOSerialFamily IORS232SerialStreamSync.
#pragma once
#include <IOKit/IOService.h>
class IOSerialStreamSync : public IOService {
    OSDeclareDefaultStructors(IOSerialStreamSync)
    unsigned char originalSerialPrivate[0x98 - sizeof(IOService)];
public:
    using IOService::init;
    bool attach(IOService *provider) override;
    virtual IOReturn acquirePort(bool sleep);
    virtual IOReturn releasePort();
    virtual IOReturn setState(UInt32 state, UInt32 mask);
    virtual UInt32 getState();
    virtual IOReturn watchState(UInt32 *state, UInt32 mask);
    virtual UInt32 nextEvent();
    virtual IOReturn executeEvent(UInt32 event, UInt32 data);
    virtual IOReturn requestEvent(UInt32 event, UInt32 *data);
    virtual IOReturn enqueueEvent(UInt32 event, UInt32 data, bool sleep);
    virtual IOReturn dequeueEvent(UInt32 *event, UInt32 *data, bool sleep);
    virtual IOReturn enqueueData(UInt8 *buffer, UInt32 size, UInt32 *count, bool sleep);
    virtual IOReturn dequeueData(UInt8 *buffer, UInt32 size, UInt32 *count, UInt32 min);
    virtual bool init(OSDictionary *dictionary, void *refCon);
'''
            for si in range(16):
                ser_abi+=f'    virtual void _RESERVEDIOSerialStreamSync{si}();\n'
            ser_abi+='''};
static_assert(sizeof(IOSerialStreamSync) == 0x98, "26C5035r IOSerialStreamSync size");
class IORS232SerialStreamSync : public IOSerialStreamSync {
    OSDeclareDefaultStructors(IORS232SerialStreamSync)
};
static_assert(sizeof(IORS232SerialStreamSync) == 0x98, "26C5035r IORS232SerialStreamSync size");
'''
            (fp_dir/'OriginalSerialStreamABI.h').write_text(ser_abi)
            objs=[o for o in objs if o!=fp_dir/'PipaBluetooth.o']
            bt_src=ROOT/'kits/pipa/PipaBluetooth.cpp'
            bt_o=fp_dir/'PipaBluetooth.o';bt_lo=fp_dir/'PipaBluetooth.late.o'
            _cxx(bt_src,bt_o,extra=('-DPIPA_BT_HAVE_MACOS27_SERIAL_ABI=1','-I',str(fp_dir),'-Wno-overloaded-virtual'))
            run([objcopy,'--remove-section=__DATA,__mod_init_func',
                 '--globalize-symbol=__GLOBAL__sub_I_PipaBluetooth.cpp',bt_o,bt_lo])
            require(_text_bytes(bt_o)==_text_bytes(bt_lo),'PipaBluetooth: text changed during late init staging')
            braw=bt_o.read_bytes();bimg=_macho_any(braw)
            bst=next(p for c,p,_ in bimg['commands'] if c==2)
            bsy,bscnt,bstrs,_=struct.unpack_from('<4I',braw,bst+8)
            bsyms=[]
            for bidx in range(bscnt):
                bix,bkind,_,_,bva=struct.unpack_from('<IBBHQ',braw,bsy+bidx*16)
                bsyms.append((braw[bstrs+bix:braw.index(b'\0',bstrs+bix)].decode(),bva,bkind))
            bvtable=next(va for nm,va,_ in bsyms if nm=='__ZTV19PipaBluetoothSerial')
            brelocs={};bvsec=None
            for seg in bimg['segments']:
                for sec in seg['sections']:
                    if sec['va']<=bvtable<sec['va']+sec['size']:
                        bvsec=sec
                        ro,rc=struct.unpack_from('<2I',braw,sec['command_offset']+56)
                        for idx in range(rc):
                            off,bits=struct.unpack_from('<2I',braw,ro+idx*8)
                            rtype=bits>>28
                            if (bits>>27)&1 and rtype in (0,11) and ((bits>>25)&3)==3:
                                brelocs[sec['va']+off]=bsyms[bits&0xffffff][0]
            bcomp=[brelocs.get(bvtable+16+i*8) for i in range(301)]
            require(all(bcomp) and (bvtable+16+301*8) not in brelocs,
                    f'Expected exact 301-slot PipaBluetoothSerial vtable (missing={[i for i,x in enumerate(bcomp) if not x][:8]})')
            for si in range(301):
                w_off=bvsec['fileoff']+(bvtable+16+si*8-bvsec['va'])
                w_val=struct.unpack_from('<Q',braw,w_off)[0]
                got_div=(w_val>>32)&0xffff
                require(got_div==sslot_divs[si],
                        f'PipaBluetoothSerial vtable slot {si} ({bcomp[si]}) PAC diversity mismatch: got {got_div:#06x} != expected {sslot_divs[si]:#06x}')
            bbind={
                '__ZN23IORS232SerialStreamSyncC2EPK11OSMetaClass':ser_syms['__ZN23IORS232SerialStreamSyncC2EPK11OSMetaClass'],
                '__ZN23IORS232SerialStreamSyncD2Ev':ser_syms['__ZN23IORS232SerialStreamSyncD2Ev'],
                '__ZN23IORS232SerialStreamSync10gMetaClassE':ser_syms['__ZN23IORS232SerialStreamSync10gMetaClassE'],
                '__ZTV23IORS232SerialStreamSync':sztv_va,
            }
            for si,nm in enumerate(bcomp):
                if '18IOSerialStreamSync' in nm or '23IORS232SerialStreamSync' in nm:
                    bbind[nm]=sslot_vas[si]
            bundef={nm for nm,_,k in bsyms if k==1 and ('18IOSerialStreamSync' in nm or '23IORS232SerialStreamSync' in nm)}
            for nm in list(bundef):
                if nm not in bbind and nm in ser_syms:
                    bbind[nm]=ser_syms[nm]
            require(not (bundef-set(bbind)),f'Unbound IOSerialStreamSync symbols: {sorted(bundef-set(bbind))}')
            bdata={'__ZN23IORS232SerialStreamSync10gMetaClassE','__ZTV23IORS232SerialStreamSync'}
            btxt,baddr='.text\n.p2align 2\n',''
            for nm,va in sorted(bbind.items()):
                if nm not in bundef:continue
                if nm in bdata:
                    baddr+=f'.globl {nm}\n.set {nm}, {va+slide:#x}\n'
                else:
                    baddr+=f'.globl {nm}.original\n.set {nm}.original, {va+slide:#x}\n'
                    btxt+=f'.globl {nm}\n{nm}:\n bti c\n b {nm}.original\n'
            bbind_s=fp_dir/'bt-serial-bindings.S';baddr_s=fp_dir/'bt-serial-addresses.S'
            bbind_s.write_text(btxt);baddr_s.write_text(baddr)
            for s_in,o_out in ((bbind_s,fp_dir/'bt-serial-bindings.o'),(baddr_s,fp_dir/'bt-serial-addresses.o')):
                run([clang_bin,target_flag,'-c',s_in,'-o',o_out])
                objs.append(o_out)
            objs.append(bt_lo)
            src_hashes[str(bt_src.relative_to(ROOT))]=sha(bt_src)
            print('PASS: 26C5035r PipaBluetoothSerial (IOSerialFamily::IORS232SerialStreamSync, size 0x98, 301/301 PAC diversities verified) staged')
        # Compile AppleKeyStoreState (NativeKeyStoreEvents.cpp + KeyStoreProbe.cpp) for macOS 27.3
        # pure-integer software keybag (aks=1, aks-sls=3, aks-data-identity=2, aks-keybag=1).
        _aks_candidates=[ROOT/'drivers/AppleKeyStoreState']
        if os.environ.get('UNIXNU_AKS_DIR'):
            _aks_candidates.insert(0,Path(os.environ['UNIXNU_AKS_DIR']))
        if os.environ.get('UNIXNU_CORE'):
            _aks_candidates.append(Path(os.environ['UNIXNU_CORE'])/'drivers/AppleKeyStoreState')
        _aks_candidates.append(Path('/run/media/eslam/linux/mac/unixnu-deps/UniXNU/drivers/AppleKeyStoreState'))
        _aks_dir=next((p for p in _aks_candidates if (p/'NativeKeyStoreEvents.cpp').is_file()),None)
        _use_macos27_aks=bool(_aks_dir and (ROOT/'kits/pipa/KeyStoreProbe.cpp').is_file())
        if _use_macos27_aks:
            ks_src=ROOT/'kits/pipa/KeyStoreProbe.cpp'
            ks_o=fp_dir/'KeyStoreProbe.o'
            _cxx(ks_src,ks_o,extra=('-I',str(_aks_dir)))
            objs.append(ks_o)
            src_hashes[str(ks_src.relative_to(ROOT))]=sha(ks_src)
            ke_src=_aks_dir/'NativeKeyStoreEvents.cpp'
            ke_o=fp_dir/'NativeKeyStoreEvents.o';ke_lo=fp_dir/'NativeKeyStoreEvents.late.o'
            _cxx(ke_src,ke_o,extra=('-I',str(_aks_dir),'-Wno-overloaded-virtual'))
            run([objcopy,'--remove-section=__DATA,__mod_init_func',
                 '--globalize-symbol=__GLOBAL__sub_I_NativeKeyStoreEvents.cpp',ke_o,ke_lo])
            require(_text_bytes(ke_o)==_text_bytes(ke_lo),'NativeKeyStoreEvents: text changed during late init staging')
            objs.append(ke_lo)
            src_hashes['drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp']=sha(ke_src)
            print(f'PASS: 26C5035r AppleKeyStoreState (KeyStoreProbe + NativeKeyStoreEvents from {_aks_dir}) staged')
        # Stage native macOS IOHIDEventService ALS (PipaAlsHidService) when IOHIDFamily headers + 26C5035r ABI exist.
        _als_abi_path=ROOT/'scripts/hid-event-service-26C5035r.json'
        _als_src=ROOT/'kits/pipa/PipaAlsHidService.cpp'
        _hid_hdr_candidates=[
            ROOT/'refer/IOHIDFamily',
            Path(os.environ['UNIXNU_CORE'])/'refer/IOHIDFamily' if os.environ.get('UNIXNU_CORE') else ROOT/'_none',
            Path('/run/media/eslam/linux/mac/unixnu-deps/UniXNU/refer/IOHIDFamily'),
        ]
        _hid_hdr_dir=next((p for p in _hid_hdr_candidates if (p/'IOHIDFamily/IOHIDEventService.h').is_file()),None)
        _use_macos27_als=False # Pending IOKit/graphics/IOGraphicsTypes.h staging in als-hid-inc
        if _use_macos27_als:
            _als_inc=fp_dir/'als-hid-inc'/'IOKit'/'hid'
            _als_inc.mkdir(parents=True,exist_ok=True)
            _hs_src=_hid_hdr_dir/'IOHIDSystem'/'IOKit'/'hidsystem'
            _hs_dst=fp_dir/'als-hid-inc'/'IOKit'/'hidsystem'
            if _hs_src.is_dir():
                if _hs_dst.exists(): shutil.rmtree(_hs_dst)
                shutil.copytree(_hs_src,_hs_dst)
            _tc_src=Path('/run/media/eslam/Data/unixnu-macos27-rootfs/MacOSX27.0.sdk/usr/include/TargetConditionals.h')
            _tc_dst=fp_dir/'als-hid-inc'/'TargetConditionals.h'
            if _tc_src.is_file():
                shutil.copy2(_tc_src,_tc_dst)
            else:
                _tc_dst.write_text('#pragma once\n#define TARGET_OS_OSX 1\n#define TARGET_OS_IPHONE 0\n#define TARGET_OS_IOS 0\n#define TARGET_OS_MAC 1\n#define TARGET_CPU_ARM64 1\n#define TARGET_OS_DRIVERKIT 0\n#define TARGET_OS_MACCATALYST 0\n#define TARGET_OS_WATCH 0\n#define TARGET_OS_TV 0\n#define TARGET_OS_SIMULATOR 0\n')
            for _hf in ('IOHIDEventService.h','IOHIDEvent.h','IOHIDEventData.h','IOHIDKeys.h','IOHIDUsageTables.h','IOHIDEventTypes.h','IOHIDDevice.h','IOHIDElement.h','IOHIDInterface.h','IOHIDLibUserClient.h','IOHIDPrivateKeys.h'):
                _src_h=_hid_hdr_dir/'IOHIDFamily'/_hf
                if not _src_h.is_file():
                    _src_h=_hid_hdr_dir/'IOHIDSystem'/'IOKit'/'hidsystem'/_hf
                if _src_h.is_file():
                    shutil.copy2(_src_h,_als_inc/_hf)
            als_o=fp_dir/'PipaAlsHidService.o';als_lo=fp_dir/'PipaAlsHidService.late.o'
            _cxx(_als_src,als_o,extra=('-Oz','-I',str(fp_dir/'als-hid-inc'),'-I',str(_hid_hdr_dir/'IOHIDFamily'),'-Wno-overloaded-virtual'))
            run([objcopy,'--remove-section=__DATA,__mod_init_func',
                 '--globalize-symbol=__GLOBAL__sub_I_PipaAlsHidService.cpp',als_o,als_lo])
            require(_text_bytes(als_o)==_text_bytes(als_lo),'PipaAlsHidService: text changed during late init staging')
            als_abi=json.loads(_als_abi_path.read_text())
            als_syms=_entry_syms('com.apple.iokit.IOHIDFamily')
            araw=als_o.read_bytes();aimg=_macho_any(araw)
            ast=next(p for c,p,_ in aimg['commands'] if c==2)
            asy,ascnt,astrs,_=struct.unpack_from('<4I',araw,ast+8)
            asyms=[]
            for aidx in range(ascnt):
                aix,akind,_,_,ava=struct.unpack_from('<IBBHQ',araw,asy+aidx*16)
                asyms.append((araw[astrs+aix:araw.index(b'\0',astrs+aix)].decode(),ava,akind))
            aundef={nm for nm,_,k in asyms if k==1 and ('17IOHIDEventService' in nm or '10IOHIDEvent' in nm)}
            abind={}
            for nm in aundef:
                if nm in als_syms:
                    abind[nm]=als_syms[nm]
            if not (aundef-set(abind)):
                adata={nm for nm in abind if nm.startswith('__ZTV') or nm.endswith('10gMetaClassE')}
                atxt,aaddr='.text\n.p2align 2\n',''
                for nm,va in sorted(abind.items()):
                    if nm in adata:
                        aaddr+=f'.globl {nm}\n.set {nm}, {va+slide:#x}\n'
                    else:
                        aaddr+=f'.globl {nm}.original\n.set {nm}.original, {va+slide:#x}\n'
                        atxt+=f'.globl {nm}\n{nm}:\n bti c\n b {nm}.original\n'
                abind_s=fp_dir/'als-hid-bindings.S';aaddr_s=fp_dir/'als-hid-addresses.S'
                abind_s.write_text(atxt);aaddr_s.write_text(aaddr)
                for s_in,o_out in ((abind_s,fp_dir/'als-hid-bindings.o'),(aaddr_s,fp_dir/'als-hid-addresses.o')):
                    run([clang_bin,target_flag,'-c',s_in,'-o',o_out])
                    objs.append(o_out)
                objs.append(als_lo)
                src_hashes[str(_als_src.relative_to(ROOT))]=sha(_als_src)
                print('PASS: 26C5035r PipaAlsHidService (IOHIDEventService ALS 0xFF00/0x04) staged')
            else:
                _use_macos27_als=False
                print(f'WARN: PipaAlsHidService skipped (unbound IOHIDEventService symbols: {sorted(aundef-set(abind))[:4]})')
        # Stage pure-kernel Virtual UVC 1.1 camera driver (PipaVirtualUvc.cpp) against 26C5035r IOUSBHostFamily ABI.
        _uvc_abi_path=ROOT/'scripts/usb-uvc-26C5035r.json'
        _uvc_src=ROOT/'kits/pipa/PipaVirtualUvc.cpp'
        _uvc_builder=ROOT/'scripts/build-pipa-uvc.py'
        if _uvc_abi_path.is_file() and _uvc_src.is_file() and _uvc_builder.is_file():
            import importlib.util as _iu
            _uvc_spec=_iu.spec_from_file_location('build_pipa_uvc',_uvc_builder)
            _uvc_mod=_iu.module_from_spec(_uvc_spec);_uvc_spec.loader.exec_module(_uvc_mod)
            _uvc_fx=json.loads(_uvc_abi_path.read_text())
            _uvc_dir=fp_dir/'pipa-uvc';_uvc_dir.mkdir(exist_ok=True)
            _uvc_mod.emit_uvc_abi_header(_uvc_fx,_uvc_dir/'OriginalUsbUvcABI.h')
            _uvc_o=_uvc_dir/'PipaVirtualUvc.o';_uvc_lo=_uvc_dir/'PipaVirtualUvc.late.o'
            _cxx(_uvc_src,_uvc_o,extra=('-Oz','-I',str(_uvc_dir),'-I',str(ROOT/'kits/pipa')))
            def _uvc_obj_syms(raw):
                img=_macho_any(raw)
                st=next(p for c,p,_ in img['commands'] if c==2)
                sy,cnt,strs,_=struct.unpack_from('<4I',raw,st+8)
                res=[]
                for idx in range(cnt):
                    ix,kind,_,_,va=struct.unpack_from('<IBBHQ',raw,sy+idx*16)
                    res.append((raw[strs+ix:raw.index(b'\0',strs+ix)].decode(),va,kind))
                return res
            def _uvc_obj_vtable(raw,found,vt_name,min_entries):
                img=_macho_any(raw)
                vt_va=next((va for nm,va,k in found if nm==vt_name and k!=1),None)
                require(vt_va is not None,f'Missing vtable {vt_name}')
                relocs={};vsec=None
                for seg in img['segments']:
                    for sec in seg['sections']:
                        if sec['va']<=vt_va<sec['va']+sec['size']:
                            vsec=sec
                            ro,rc=struct.unpack_from('<2I',raw,sec['command_offset']+56)
                            for ri in range(rc):
                                off,bits=struct.unpack_from('<2I',raw,ro+ri*8)
                                if (bits>>27)&1 and bits>>28 in (0,11) and ((bits>>25)&3)==3:
                                    relocs[sec['va']+off]=found[bits&0xffffff][0]
                require(vsec is not None,f'Missing section for {vt_name}')
                out_vt=[]
                for si in range(min_entries):
                    ea=vt_va+16+si*8
                    word=struct.unpack_from('<Q',raw,vsec['fileoff']+(ea-vsec['va']))[0]
                    out_vt.append((relocs.get(ea,''),word))
                return out_vt
            def _uvc_disc(sym_str):
                # LLVM ptrauth string discriminator = 16-bit masked SHA-1 fold (matches ptrauth_string_discriminator).
                # Note: clang puts exact diversity in the vtable reloc; this is only for non-vtable direct refs.
                import hashlib as _hl
                d=_hl.sha1(sym_str.encode()).digest()
                return int.from_bytes(d[:2],'little')&0xffff
            _uvc_raw=_uvc_o.read_bytes();_uvc_found=_uvc_obj_syms(_uvc_raw)
            _uvc_bindings={sym:int(va_s,16)+slide for sym,va_s in _uvc_fx['helpers'].items()}
            _uvc_data=set()
            for _key,_sub_vt,_sub_pfx in (
                ('controller','__ZTV24PipaVirtualUvcController',('__ZN24PipaVirtualUvcController','__ZNK24PipaVirtualUvcController')),
                ('port','__ZTV18PipaVirtualUvcPort',('__ZN18PipaVirtualUvcPort','__ZNK18PipaVirtualUvcPort')),
            ):
                _c=_uvc_fx[_key];_bcls=_c['class'];_btag=f'{len(_bcls)}{_bcls}';_bslots=_c['base_slots']
                _slots=[(int(t,16),int(d,16)) for t,d in _c['slots']];_pure=set(_c['pure_slots'])
                for sym,va_s in _c['bindings'].items():
                    _uvc_bindings[sym]=int(va_s,16)+slide
                    if sym.endswith('10gMetaClassE') or sym.startswith('__ZTV'): _uvc_data.add(sym)
                _entries=_uvc_obj_vtable(_uvc_raw,_uvc_found,_sub_vt,len(_slots))
                require(all(_n for _n,_ in _entries),f'{_sub_vt}: at least {len(_slots)} {_bcls} entries')
                for _i,(_nm,_wd) in enumerate(_entries):
                    require(_wd>>63 and ((_wd>>32)&0xffff)==_slots[_i][1],
                            f'{_sub_vt} slot {_i} ({_nm}) PAC diversity {(_wd>>32)&0xffff:#x} != {_slots[_i][1]:#x}')
                    if _btag in _nm:
                        require(_i not in _pure,f'{_sub_vt} slot {_i} ({_nm}) must implement abstract {_bcls} slot')
                        _uvc_bindings.setdefault(_nm,_slots[_i][0]+slide)
                    elif not _nm.startswith(_sub_pfx):
                        require(_i<_bslots,f'{_sub_vt} slot {_i} ({_nm}) inherited from IOService')
            _uvc_undef={_nm for _nm,_,_k in _uvc_found if _k==1}
            _uvc_missing=sorted(_nm for _nm in _uvc_undef if _nm not in _uvc_bindings and any(t in _nm for t in ('22AppleUSBHostController','16AppleUSBHostPort','17AppleUSBIORequest','15IOUSBHostDevice','13IOUSBHostPipe')))
            if _uvc_missing:
                print(f'WARN: PipaVirtualUvc skipped (unbound USB symbols: {_uvc_missing[:6]})')
            else:
                _existing_usb=set()
                for _prev_o in (fp_dir/'usb-xhci-bindings.o',fp_dir/'usb-xhci-addresses.o'):
                    if _prev_o.is_file():
                        for _sn,_,_sk in _uvc_obj_syms(_prev_o.read_bytes()):
                            if _sk!=1:
                                _existing_usb.add(_sn)
                _atxt,_aaddr='.text\n.p2align 2\n',''
                for _nm,_va in sorted(_uvc_bindings.items()):
                    if _nm in _uvc_data:
                        if _nm in _existing_usb: continue
                        _aaddr+=f'.globl {_nm}\n.set {_nm}, {_va:#x}\n'
                    else:
                        if f'{_nm}.original' not in _existing_usb:
                            _aaddr+=f'.globl {_nm}.original\n.set {_nm}.original, {_va:#x}\n'
                        if _nm not in _existing_usb:
                            _atxt+=f'.globl {_nm}\n{_nm}:\n bti c\n b {_nm}.original\n'
                _ub_s=_uvc_dir/'uvc-bindings.S';_ua_s=_uvc_dir/'uvc-addresses.S'
                _ub_s.write_text(_atxt);_ua_s.write_text(_aaddr)
                for _sin,_oout in ((_ub_s,_uvc_dir/'uvc-bindings.o'),(_ua_s,_uvc_dir/'uvc-addresses.o')):
                    run([clang_bin,target_flag,'-c',_sin,'-o',_oout])
                    objs.append(_oout)
                run([objcopy,'--remove-section=__DATA,__mod_init_func',
                     '--globalize-symbol=__GLOBAL__sub_I_PipaVirtualUvc.cpp',_uvc_o,_uvc_lo])
                require(_text_bytes(_uvc_o)==_text_bytes(_uvc_lo),'PipaVirtualUvc: text changed during late init staging')
                objs.append(_uvc_lo)
                src_hashes[str(_uvc_src.relative_to(ROOT))]=sha(_uvc_src)
                print(f'PASS: 26C5035r PipaVirtualUvc ({len(_uvc_fx["controller"]["slots"])} HC + {len(_uvc_fx["port"]["slots"])} Port PAC slots) staged')
    else:
        _use_macos27_gpu=False
        _use_macos27_accel=False
        _use_macos27_mdss=False
        _use_macos27_eth=False
        _use_macos27_touch=False
        _use_macos27_hid=False
        _use_macos27_kbd=False
        _use_macos27_usb=False
        _use_macos27_bt=False
        _use_macos27_aks=False
        _use_macos27_als=False
    # Weak defaults for weak_import telemetry/driver hooks referenced by BootRamoops.c,
    # PipaVenus.cpp, PipaWifiPcie.cpp, PipaSwPac.cpp, and LegacyDisplayProbe.cpp when
    # optional archives are not linked (Mach-O static kernel links require every weak_import to resolve).
    weak_c=fp_dir/'FirstPassWeakDefaults.c'
    weak_lines=[
        '// SPDX-License-Identifier: BSD-2-Clause-Patent\n',
        '#include <stddef.h>\n',
        '#include <stdint.h>\n',
        '#define W __attribute__((weak))\n',
        '#define F\n',
    ]
    _bt_rampatch_p=next((p for p in (ROOT/'.cache/firmware/bt/htbtfw20.tlv',Path('/run/media/eslam/linux/mac/unixnu-pipa-macos27/.cache/firmware/bt/htbtfw20.tlv')) if p.is_file()),None)
    _bt_nvm_p=next((p for p in (ROOT/'.cache/firmware/bt/htnv20.bin',Path('/run/media/eslam/linux/mac/unixnu-pipa-macos27/.cache/firmware/bt/htnv20.bin')) if p.is_file()),None)
    if not _use_macos27_display:
        weak_lines.append(
            'W volatile uint32_t native_legacy_stage = 0;\n'
            'W volatile uint32_t native_legacy_gop_width = 0;\n'
            'W volatile uint32_t native_legacy_gop_height = 0;\n'
            'W volatile uint32_t native_legacy_swap_validation_calls = 0;\n'
            'W volatile uint32_t native_legacy_transfer_calls = 0;\n'
            'W volatile uint32_t native_legacy_retirement_calls = 0;\n'
            'W volatile uint32_t native_legacy_client_calls = 0;\n'
            'W volatile int native_legacy_unit_scale_status = 0;\n'
            'W volatile uint32_t native_legacy_unit_scale_calls = 0;\n'
            'W volatile uint32_t native_legacy_chosen_scale = 0;\n'
            'W volatile uint32_t native_legacy_chosen_rotation = 0;\n'
            'W volatile uint64_t native_legacy_gop_physical = 0;\n'
            'W volatile uint64_t native_legacy_gop_bytes = 0;\n'
            'W volatile uint64_t native_legacy_gop_virtual = 0;\n'
            'W volatile uint32_t native_legacy_gpu_fallbacks = 0;\n'
            'W volatile uint32_t native_legacy_gpu_last_status = 0;\n'
            'W volatile uint64_t native_legacy_early_retires = 0;\n'
            'W volatile uint64_t native_legacy_early_failures = 0;\n'
            'W volatile uint32_t native_legacy_formats[10];\n'
            'F unsigned native_legacy_swap_pacing(char *out, unsigned cap) { (void)out; (void)cap; return 0; }\n'
            'F unsigned native_legacy_prepare_brief(char *out, unsigned cap) { (void)out; (void)cap; return 0; }\n'
            'F unsigned native_legacy_vsync_brief(char *out, unsigned cap) { (void)out; (void)cap; return 0; }\n'
            'F int native_legacy_vsync_kick(void) { return 0; }\n'
            'F int native_gop_handoff_call(uint32_t op, void *t, const void *in, size_t inSz, void *out, size_t outSz) {\n'
            '    (void)op; (void)t; (void)in; (void)inSz; (void)out; (void)outSz; return -536870201;\n'
            '}\n'
            'F void *native_gop_handoff_memory(void) { return 0; }\n'
        )
    else:
        weak_lines.append(
            ('' if _use_macos27_aks else 'F void native_keystore_probe(void) {}\n')
            + ('W char boot_progress_ext[8][48];\n' if _use_macos27_aks else '')
            + ('' if _use_macos27_als else 'F void pipa_als_hid_probe(void) {}\n')
            + 'F void native_gestures_probe(void) {}\n'
            'F void pipa_pen_handle_touch_frame_stub(const uint8_t *f, size_t l, uint32_t x, uint32_t y) __asm__("__Z27pipa_pen_handle_touch_framePKhmjj");\n'
            'F void pipa_pen_handle_touch_frame_stub(const uint8_t *f, size_t l, uint32_t x, uint32_t y) { (void)f; (void)l; (void)x; (void)y; }\n'
            'F void native_flip_probe(void) {}\n'
            'F void native_flip_frame_offered(void) {}\n'
            'F _Bool native_adreno_surface_fence(uint64_t a, uint64_t b, uint64_t c, void *d) { (void)a; (void)b; (void)c; (void)d; return 0; }\n'
            'F _Bool native_gpu_trace_enabled(void) { return 0; }\n'
            'F void native_gpu_trace_record(uint32_t a, uint32_t b, uint64_t c, uint64_t d) { (void)a; (void)b; (void)c; (void)d; }\n'
            'F int native_legacy_vsync_kick(void) { return 0; }\n'
            'F unsigned native_legacy_vsync_state(uint64_t *a, uint64_t *b, unsigned *c) { (void)a; (void)b; (void)c; return 0; }\n'
        )
        if not _use_macos27_hid:
            weak_lines.append('F void native_hid_input_probe(void) {}\n')
        if not _use_macos27_kbd:
            weak_lines.append('F void pipa_keyboard_probe(void) {}\n')
        if not _use_macos27_touch:
            weak_lines.append(
                'F void native_touch_probe(void) {}\n'
                'F void native_buttons_probe(void) {}\n'
            )
        if not _use_macos27_gpu:
            weak_lines.append(
                'F void native_gpu_probe(void) {}\n'
                'F void native_adreno_arm_display_watch(uint32_t a, uint32_t b, uint32_t c, _Bool d) { (void)a; (void)b; (void)c; (void)d; }\n'
                'F void native_adreno_disarm_display_watch(void) {}\n'
                'F _Bool native_adreno_fences(uint32_t *a, uint32_t *b) { (void)a; (void)b; return 0; }\n'
                'F _Bool native_adreno_fences_detail(uint32_t *a, uint32_t *b, uint32_t *c) { (void)a; (void)b; (void)c; return 0; }\n'
                'F void native_adreno_register_display_wake(void (*cb)(void *), void *ctx) { (void)cb; (void)ctx; }\n'
            )
        elif not _use_macos27_accel:
            weak_lines.append(
                'F void native_adreno_accelerator_static_init_stub(void) __asm__("__GLOBAL__sub_I_NativeAdrenoAccelerator.cpp");\n'
                'F void native_adreno_accelerator_static_init_stub(void) {}\n'
                'F void *native_adreno_accelerator_allocate(void) { return 0; }\n'
                'F unsigned native_adreno_accelerator_instance_size(void) { return 0; }\n'
            )
        if not _use_macos27_mdss:
            weak_lines.append(
                'F void native_mdss_probe(void) {}\n'
                'F void native_mdss_surface_offered(void *m) { (void)m; }\n'
            )
        if not _use_macos27_eth:
            weak_lines.append(
                'F void pipa_ethernet_probe(void) {}\n'
                'F void pipa_eth_rx_frame(const uint8_t *eth, size_t len) { (void)eth; (void)len; }\n'
                'F void pipa_eth_rx_packet(void *ctx, size_t len, int (*rd)(void *, void *, size_t)) { (void)ctx; (void)len; (void)rd; }\n'
                'F void pipa_eth_rx_flush(void) {}\n'
                'F void pipa_eth_set_link(int up, uint64_t speed) { (void)up; (void)speed; }\n'
                'F void pipa_eth_set_mac(const uint8_t mac[6]) { (void)mac; }\n'
            )
    if not _use_macos27_touch:
        weak_lines.append(
            'W volatile unsigned native_touch_stage_req = 0;\n'
            'W char native_touch_rows[4][120];\n'
            'W char native_touch_trace[8][120];\n'
            'W volatile int native_touch_strokes[16][7];\n'
            'W volatile unsigned native_touch_stroke_count = 0;\n'
            'W volatile int native_touch_extent[4];\n'
            'W char native_buttons_row[120];\n'
            'W volatile unsigned native_buttons_changes = 0;\n'
            'W volatile int native_buttons_error = 0;\n'
            'W volatile uint32_t native_buttons_mask = 0;\n'
        )
    # The stock AW88261 tuning (vendor/firmware/aw882xx_acf.bin of the owner's ROM, never in git); without it PipaAudio.cpp uses a few defaults.
    _acf=Path(os.environ.get('PIPA_AUDIO_ACF') or ROOT/'.cache/firmware/audio/aw882xx_acf.bin')
    _acf_blob=_acf.read_bytes() if _acf.is_file() else b''
    if _acf_blob and hashlib.sha256(_acf_blob).hexdigest()!='febde0109888bd6fc66823e731001761956f03832162dc0c407ba28131e7fac3':
        raise SystemExit(f'{_acf} is not the stock pipa amplifier tuning')
    print(f'amplifier tuning: {len(_acf_blob)} B')
    _acf_lines=(f'W const uint8_t pipa_audio_acf_fw[{max(1,len(_acf_blob))}] = {{{",".join(map(str,_acf_blob)) or "0"}}};\n'
                f'W const uint32_t pipa_audio_acf_size = {len(_acf_blob)};\n')
    weak_lines.append(
        'W char native_kbd_rows[4][120];\n'
        'W char native_pen_rows[4][120];\n'
        'W char native_gesture_rows[8][120];\n'
        'W volatile unsigned native_gesture_written = 0;\n'
        'W volatile int native_gesture_error = 0;\n'
        'W char native_gesture_timeline[4096];\n'
        'W volatile unsigned native_gesture_timeline_seq = 0;\n'
        'W char native_flip_rows[16][120];\n'
        'W volatile unsigned native_flip_changes = 0;\n'
        'W volatile uint64_t native_gop_wait_stats[7];\n'
        'W volatile uint32_t native_adreno_fence_wait[8];\n'
        'W volatile int native_gpu_addon_files = 0, native_gpu_addon_written = 0, native_gpu_addon_same = 0,\n'
        '    native_gpu_addon_failed = 0, native_gpu_addon_error = 0;\n'
        'W volatile int native_gpu_addon_stage = 0, native_gpu_addon_status = 0,\n'
        '    native_gpu_addon2_stage = 0, native_gpu_addon2_status = 0,\n'
        '    native_gpu_addon3_stage = 0, native_gpu_addon3_status = 0;\n'
        'W const uint8_t native_venus_firmware[1] = {0};\n'
        'W const uint32_t native_venus_firmware_size = 0;\n'
        + _acf_lines
        + ('' if (_use_macos27_display and _bt_rampatch_p and _bt_nvm_p) else
           'W const uint8_t pipa_bt_nvm_fw[1] = {0};\n'
           'W const uint32_t pipa_bt_nvm_size = 0;\n'
           'W const uint8_t pipa_bt_rampatch_fw[1] = {0};\n'
           'W const uint32_t pipa_bt_rampatch_size = 0;\n') +
        'W uint64_t native_pac_keys[11];\n'
        'W volatile uint32_t armcpu_spi_ipi_base = 0;\n'
        'W void (*arm64_platform_sleep_hook)(int) = 0;\n'
        '#ifndef XNU_TARGET_OS_OSX\n'
        'F _Bool ml_static_mfree_prepare(uintptr_t a, uintptr_t b) { (void)a; (void)b; return 0; }\n'
        '#endif\n'
        'W int native_ufs_store_write_cached(uint64_t b, uint32_t n, const void *s) { (void)b; (void)n; (void)s; return 0; }\n'
        'F void sheng_gpu_note_display_wait(void) {}\n'
        'W int sheng_dpu_vblank_register(void (*cb)(void *), void *ctx) { (void)cb; (void)ctx; return -19; }\n'
        'W void sheng_dpu_vblank_arm(_Bool enable) { (void)enable; }\n'
        'W uint64_t sheng_dpu_vblank_last_abs(void) { return 0; }\n'
        'W void pipa_dpu_vblank_telemetry(uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d, uint32_t *e, uint32_t *f, uint64_t *g) { if (a) *a = 0; if (b) *b = 0; if (c) *c = 0; if (d) *d = 0; if (e) *e = 0; if (f) *f = 0; if (g) *g = 0; }\n'
        'W _Bool native_adreno_both_rings_fences(uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) { (void)a; (void)b; (void)c; (void)d; return 0; }\n'
        'F _Bool native_adreno_ring_done_lockfree(uint32_t *a, uint32_t *b) { (void)a; (void)b; return 0; }\n'
        'F void native_adreno_scanout_released(void) {}\n'
        'W _Bool native_dpu_ubwc_ready(void) { return 0; }\n'
        'W void native_dpu_set_scanout_slot(unsigned slot, uint64_t pa) { (void)slot; (void)pa; }\n'
        'W _Bool native_dpu_retain_ubwc_companion(uint64_t pa, void **out, uint32_t *total_bytes, uint32_t *pixel_offset, uint32_t *pixel_pitch, uint32_t *flag_pitch) { (void)pa; (void)out; (void)total_bytes; (void)pixel_offset; (void)pixel_pitch; (void)flag_pitch; return 0; }\n'
        'W _Bool native_dpu_ubwc_companion_matches(uint64_t pa, const void *desc, _Bool active) { (void)pa; (void)desc; (void)active; return !active && !desc; }\n'
        'W void sheng_display_standby_notify(_Bool off) { (void)off; }\n'
        'W void sheng_display_standby_wait_awake(void) {}\n'
        'F int native_legacy_relbufinfo_notify_dispatch(void *d, uint32_t s, uint64_t t1, uint64_t t2) { (void)d; (void)s; (void)t1; (void)t2; return 0; }\n'
    )
    _ath11k_a=ROOT/'build/pipa-ath11k-wifi/libPipaAth11kWifi.a'
    _use_pipa_ath11k=bool(_ath11k_a.is_file() and _ath11k_a.stat().st_size>65536)
    if not _use_pipa_ath11k:
        weak_lines.append(
            'struct lx_platform; struct nw_board; struct nw_wifi_events; struct nw_wifi_status; struct nw_control_transport;\n'
            'F int nw_wifi_start(const struct lx_platform *p, const struct nw_board *b) { (void)p; (void)b; return -19; }\n'
            'F void nw_wifi_set_platform(const struct lx_platform *p) { (void)p; }\n'
            'F int nw_wifi_step(void) { return 0; }\n'
            'F void nw_wifi_irq_mode(int d) { (void)d; }\n'
            'F void nw_wifi_irq_pending(uint32_t v) { (void)v; }\n'
            'F void nw_wifi_poll(void) {}\n'
            'F unsigned nw_wifi_wait_ms(unsigned m) { return m; }\n'
            'F void nw_wifi_stop(void) {}\n'
            'F void nw_wifi_set_events(const struct nw_wifi_events *ev) { (void)ev; }\n'
            'F void nw_wifi_status_get(struct nw_wifi_status *st) { (void)st; }\n'
            'F int nw_wifi_bss_count(void) { return 0; }\n'
            'F int nw_wifi_tx_packet(void *c, size_t l, int (*r)(void *, void *, size_t), void (*f)(void *)) { (void)c; (void)l; (void)r; (void)f; return -19; }\n'
            'F int nw_wifi_control_transport_set(const struct nw_control_transport *t) { (void)t; return -19; }\n'
            'F int nw_wifi_control_attach(uint64_t *s) { (void)s; return -19; }\n'
            'F void nw_wifi_control_detach(uint64_t s) { (void)s; }\n'
            'F int nw_wifi_control_receive(uint64_t s, size_t l, int (*r)(void *, void *, size_t), void *c) { (void)s; (void)l; (void)r; (void)c; return -19; }\n'
            'F void nw_wifi_control_writable(uint64_t s) { (void)s; }\n'
            'W uint8_t pipa_wifi_fw_amss[1] = {0}; W uint32_t pipa_wifi_fw_amss_size = 0;\n'
            'W uint8_t pipa_wifi_fw_m3[1] = {0}; W uint32_t pipa_wifi_fw_m3_size = 0;\n'
            'W uint8_t pipa_wifi_fw_board2[1] = {0}; W uint32_t pipa_wifi_fw_board2_size = 0;\n'
            'W uint8_t pipa_wifi_fw_board[1] = {0}; W uint32_t pipa_wifi_fw_board_size = 0;\n'
            'W uint8_t pipa_wifi_fw_mac[1] = {0}; W uint32_t pipa_wifi_fw_mac_size = 0;\n'
        )
    if not _use_macos27_gpu:
        weak_lines.append(
            'W char native_gpu_rows[31][120];\n'
            'W volatile unsigned native_gpu_changes = 0;\n'
            'W volatile unsigned native_gpu_step = 0;\n'
        )
    if not _use_macos27_mdss:
        weak_lines.append(
            'W char native_mdss_rows[31][120];\n'
            'W volatile unsigned native_mdss_changes = 0;\n'
            'W volatile unsigned native_mdss_step = 0;\n'
        )
    weak_c.write_text(''.join(weak_lines))
    c_rec=json.loads((xnu_recipe_path(ROOT,'bsd','bsd_init.o.json')).read_text().strip().rstrip(','))
    c_tmpl=[];ca=c_rec['arguments'];cj=0
    while cj<len(ca):
        v=ca[cj]
        if v==c_rec['file']:c_tmpl.append('__PIPA_C_SRC__')
        elif v in ('-o','-MF','-MT','-MJ'):
            if v=='-o':c_tmpl+=['-o','__PIPA_C_OBJ__']
            cj+=1
        elif v=='-Xclang' and cj+1<len(ca) and ca[cj+1].startswith('-W'):cj+=1
        elif not v.startswith('-W') and v not in ('-MD','-MP'):c_tmpl.append(v)
        cj+=1
    c_tmpl+=['-Wall','-Wextra','-Werror','-Wno-unused-parameter']
    def _cc(src,obj,extra=()):
        run([str(src) if x=='__PIPA_C_SRC__' else str(obj) if x=='__PIPA_C_OBJ__' else x for x in c_tmpl]+list(extra),cwd=c_rec['directory'])
    weak_o=fp_dir/'FirstPassWeakDefaults.o'
    _cc(weak_c,weak_o)
    objs.append(weak_o)
    if _use_macos27_gpu:
        for stem,sym,fw_path,check_elf in (
            ('GmuFirmware','native_gpu_gmu_firmware',_gmu_p,False),
            ('SqeFirmware','native_gpu_sqe_firmware',_sqe_p,False),
            ('ZapFirmware','native_gpu_zap_firmware',_zap_p,True),
        ):
            blob=fw_path.read_bytes()
            if check_elf:
                require(len(blob)>=52 and blob[:5]==b'\x7fELF\x01',f'{fw_path} is not a 32-bit ELF')
            elif stem=='SqeFirmware':
                require(len(blob)>=8 and len(blob)%4==0,f'{fw_path} is not an SQE image')
                _sqe_ver=int.from_bytes(blob[4:8],'little')&0xfff
                require(_sqe_ver>=0x095,f'{fw_path} SQE version 0x{_sqe_ver:03x} < 0x095 (use linux-firmware qcom/a650_sqe.fw)')
            else:
                require(len(blob)>=16 and len(blob)%4==0,f'{fw_path} is not a GMU block image')
            fw_c=fp_dir/f'{stem}.c';fw_o=fp_dir/f'{stem}.o'
            fw_c.write_text(
                f'// {fw_path.name}, sha256 {hashlib.sha256(blob).hexdigest()}\n#include <stdint.h>\n'
                f'const uint8_t {sym}[] __attribute__((section("__DATA_CONST,__const"), aligned(16))) = {{{",".join(map(str,blob))}}};\n'
                f'const uint32_t {sym}_size = {len(blob)};\n'
            )
            _cc(fw_c,fw_o)
            objs.append(fw_o)
    if _use_macos27_touch:
        tblob=_touch_fw_p.read_bytes()
        require(len(tblob)>4096 and (tblob[-4096]+tblob[-4095])&0xff==0xff,
                f'{_touch_fw_p} fails the version check of the vendor driver')
        tfw_c=fp_dir/'NovatekFirmware.c'
        tfw_c.write_text(
            f'// {_touch_fw_p.name}, sha256 {hashlib.sha256(tblob).hexdigest()}\n#include <stdint.h>\n'
            f'uint8_t native_touch_firmware[] __attribute__((aligned(16))) = {{{",".join(map(str,tblob))}}};\n'
            f'const uint32_t native_touch_firmware_size = {len(tblob)};\n'
        )
        for c_src in (_geni_dir/'GeniSpi.c',_nvt_dir/'NvtProtocol.c',tfw_c,ROOT/'kits/pipa/Buttons.c'):
            c_o=fp_dir/(c_src.stem+'.o')
            _cc(c_src,c_o,extra=_touch_includes)
            objs.append(c_o)
        print(f'PASS: 26C5035r Novatek NT36532 touch ({_touch_fw_p.name}, {len(tblob)} B) + SPMI Buttons staged')
    if _use_macos27_display and _bt_rampatch_p and _bt_nvm_p:
        for stem,sym,fw_p in (('BtRampatchFw','pipa_bt_rampatch',_bt_rampatch_p),('BtNvmFw','pipa_bt_nvm',_bt_nvm_p)):
            bblob=fw_p.read_bytes()
            require(len(bblob)>4,f'{fw_p} is empty')
            bfw_c=fp_dir/f'{stem}.c';bfw_o=fp_dir/f'{stem}.o'
            bfw_c.write_text(
                f'// {fw_p.name}, sha256 {hashlib.sha256(bblob).hexdigest()}\n#include <stdint.h>\n'
                f'uint8_t {sym}_fw[] __attribute__((aligned(16))) = {{{",".join(map(str,bblob))}}};\n'
                f'const uint32_t {sym}_size = {len(bblob)};\n'
            )
            _cc(bfw_c,bfw_o);objs.append(bfw_o)
        print(f'PASS: 26C5035r QCA6390 BT firmware ({_bt_rampatch_p.name} {_bt_rampatch_p.stat().st_size} B + {_bt_nvm_p.name} {_bt_nvm_p.stat().st_size} B) staged')
    if _use_macos27_display:
        # /dev/cu.BLTH for bluetoothd (QcaBluetooth's serial front end) and the audio DSP's protocol code
        # (PipaAdsp.cpp, from UniXNU-sheng) with the APR sysctls, compiled as BSD kernel sources.
        tty_rec=json.loads((xnu_recipe_path(ROOT,'bsd','kern_exec.o.json')).read_text().strip().rstrip(','))
        for bsd_name in ('PipaBluetoothTty','PipaAdspFirmware','PipaAprSysctl','QcomGlink','QcomMdt','QcomQmp','QcomRpmh','QcomSmem','QcomSmp2p','FatVolume'):
            tty_src=ROOT/'kits/pipa'/f'{bsd_name}.c';tty_o=fp_dir/f'{bsd_name}.o';tty_cmd=[];ta=tty_rec['arguments'];ti=0
            while ti<len(ta):
                v=ta[ti]
                if v==tty_rec['file']:tty_cmd.append(str(tty_src))
                elif v in ('-o','-MF','-MT','-MJ'):
                    if v=='-o':tty_cmd+=['-o',str(tty_o)]
                    ti+=1
                elif v=='-Xclang' and ti+1<len(ta) and ta[ti+1].startswith('-W'):ti+=1
                elif not v.startswith('-W') and v not in ('-MD','-MP'):tty_cmd.append(v)
                ti+=1
            run(tty_cmd+['-Wall','-Werror','-Wno-unused-parameter','-I',str(ROOT/'kits/pipa')],cwd=tty_rec['directory'])
            objs.append(tty_o);src_hashes[str(tty_src.relative_to(ROOT))]=sha(tty_src)
        print('PASS: PipaBluetoothTty (/dev/cu.BLTH) staged')
        print('PASS: audio DSP protocol code staged')
    if not _use_macos27_display:
        stub_cpp=fp_dir/'FirstPassLegacyDisplayStub.cpp'
        stub_cpp.write_text(
            '// SPDX-License-Identifier: BSD-2-Clause-Patent\n'
            'extern "C" {\n'
            'void native_battery_probe(void);\n'
            'void pipa_thermal_probe(void);\n'
            'void pipa_usb_host_probe(void);\n'
            'void pipa_usbc_probe(void);\n'
            'void pipa_fastcharge_probe(void);\n'
            'void pipa_venus_probe(void);\n'
            'void pipa_display_probe(void);\n'
            'void pipa_dp_probe(void);\n'
            'void pipa_swpac_patcher_init(void);\n'
            'void pipa_swpac_probe(void);\n'
            'void pipa_source_storage_probe(void);\n'
            'void pipa_hakios_metal_probe(void);\n'
            'void pipa_camera_probe(void);\n'
            'void native_wifi_probe(void);\n'
            'void pipa_backlight_probe(void);\n'
            'void pipa_bt_probe(void);\n'
            'void pipa_audio_probe(void);\n'
            'void pipa_wcd9380_probe(void);\n'
            'void pipa_sensors_probe(void);\n'
            'void pipa_sleep_probe(void);\n'
            'void native_legacy_display_probe(void) {}\n'
            'void native_legacy_display_late_probe(void) {\n'
            '    pipa_swpac_patcher_init(); pipa_swpac_probe();\n'
            '    pipa_source_storage_probe();\n'
            '    pipa_hakios_metal_probe();\n'
            '    native_battery_probe(); pipa_thermal_probe(); pipa_usb_host_probe();\n'
            '    pipa_usbc_probe(); pipa_fastcharge_probe();\n'
            '    pipa_venus_probe(); pipa_display_probe();\n'
            '    pipa_dp_probe(); pipa_camera_probe(); native_wifi_probe();\n'
            '    pipa_backlight_probe(); pipa_bt_probe(); pipa_audio_probe();\n'
            '    pipa_wcd9380_probe(); pipa_sensors_probe(); pipa_sleep_probe();\n'
            '}\n'
            '}\n'
        )
        stub_o=fp_dir/'FirstPassLegacyDisplayStub.o';_cxx(stub_cpp,stub_o);objs.append(stub_o)
    archive=OUT/'libNativeLegacyDisplay.late.a';archive.unlink(missing_ok=True)
    run(['xcrun','ar','rcs',archive,*objs])
    (OUT/'build-report.json').write_text(json.dumps({
        'mode':'macos-27.3-gop-display' if _use_macos27_display else 'first-pass-ci',
        'archive_sha256':sha(archive),
        'source_sha256':src_hashes,
        'original_code_modified':False,
        'runtime_qualified':False,
    },indent=2)+'\n')
    if _use_macos27_display:
        gpu_tag='+ GpuProbe (A650 GMU/SQE/zap)' if _use_macos27_gpu else ''
        mdss_tag='+ MdssProbe' if _use_macos27_mdss else ''
        print(f'macOS 27.3 (26C5035r) GopFramebuffer display + board archive built ({len(objs)} objects, 483-slot NativeLegacyDisplay + NativeGOPPresenter + LegacyDisplayProbe {gpu_tag} {mdss_tag} -> {archive})')
    else:
        print(f'First-pass display/board archive built ({len(objs)} objects, 17 pipa drivers + SW-PAC compiled -Werror -> {archive})')
    raise SystemExit(0)
require(reference_candidate.exists() and reference_observation.exists() and board_kernel.exists(),
        f'Missing the display reference ({reference_tree}) or this board\'s kernel ({board_kernel})')
def segment_reader(path):
    data=Path(path).read_bytes();segs=[];at=32
    for _ in range(struct.unpack_from('<I',data,16)[0]):
        cmd,size=struct.unpack_from('<II',data,at)
        if cmd==0x19:segs.append(struct.unpack_from('<QQQQ',data,at+24))
        at+=size
    def read(va,n):
        for vm,vs,fo,fs in segs:
            if vm<=va and va+n<=vm+min(vs,fs):return data[fo+va-vm:fo+va-vm+n]
        raise SystemExit(f'{va:#x} is not file-backed in {path}')
    return read
def symbol_names(path):
    names={}
    for line in run([Path(run(['brew','--prefix','llvm'],text=True).strip())/'bin/llvm-nm',path],text=True).splitlines():
        parts=line.split()
        if len(parts)==3:names.setdefault(int(parts[0],16),parts[2])
    return names
def family_extents(path):
    return sorted((e['segment'],e['va'],e['size']) for e in json.loads(path.with_suffix('.json').read_text())['extents'] if e['module']==FAMILY)
extents=family_extents(reference_candidate)
require(extents and extents==family_extents(board_kernel),'The original display family lies at other addresses in this kernel')
read_reference,read_board=segment_reader(reference_candidate),segment_reader(board_kernel)
reference_names=board_names=None
for segment,va,size in extents:
    a,b=read_reference(va,size),read_board(va,size)
    if segment!='__DATA_CONST':
        require(a==b,f'The original display family {segment} differs in this kernel')
        continue
    for at in range(0,size,8):
        if a[at:at+8]==b[at:at+8]:continue
        if reference_names is None:reference_names,board_names=symbol_names(reference_candidate),symbol_names(board_kernel)
        x,y=struct.unpack_from('<Q',a,at)[0],struct.unpack_from('<Q',b,at)[0]
        require(reference_names.get(x) and reference_names.get(x)==board_names.get(y),
                f'{va+at:#x}: the original display family binds another kernel symbol in this kernel')
staged=ROOT/'build/xnu-prelink/native-owner-mobile-graphics-candidate.macho';staged.parent.mkdir(parents=True,exist_ok=True)
shutil.copyfile(reference_candidate,staged);shutil.copyfile(reference_candidate.with_suffix('.json'),staged.with_suffix('.json'))
observed=ROOT/'build/darwinboot-owner-hvf-mobile-graphics-legacy-class/gdb-stop.json';observed.parent.mkdir(parents=True,exist_ok=True)
shutil.copyfile(reference_observation,observed)
(ROOT/'build/display-analysis').mkdir(parents=True,exist_ok=True)   # the audit writes its result there without creating it
print(run(['python3',ROOT/'scripts/audit-mobile-graphics-legacy.py'],text=True),end='')
audit=json.loads((ROOT/'build/display-analysis/mobile-graphics-legacy-abi.json').read_text())
pure=audit['abstract_slots'];methods=audit['methods']
header='''// SPDX-License-Identifier: BSD-2-Clause-Patent
// Opaque ABI storage for the exact original class, not source-level access
// to its private fields. The actual original metadata supplies its full
// Framebuffer/Service/IOService ancestry. Only qualified base prototypes may
// be called from source; opaque entries are original dispatch targets only.
#pragma once
#include <IOKit/IOService.h>
#include <libkern/libkern.h>
struct OriginalLegacySwapRequest;
struct OriginalLegacyStateRequest { uint32_t a,b,c,d; uint8_t e,pad[15]; };
class IOMobileFramebufferLegacy : public IOService {
 OSDeclareAbstractStructors(IOMobileFramebufferLegacy)
 unsigned char originalPrivate[0x18a0-sizeof(IOService)];
public:
 // Both fields are qualified by the complete original slot-249 getter.
 // This modifies this object's own mode state, never a vtable or executable.
 void installBootDimensions(uint32_t width,uint32_t height) {
  *reinterpret_cast<uint32_t *>(reinterpret_cast<unsigned char *>(this)+5808)=width;
  *reinterpret_cast<uint32_t *>(reinterpret_cast<unsigned char *>(this)+5812)=height;
 }
 const OriginalLegacySwapRequest *pendingSwapRequest() const {
  const OriginalLegacySwapRequest *request=nullptr;
  memcpy(&request,reinterpret_cast<const unsigned char *>(this)+5480,sizeof(request));return request;
 }
 // The real normal scanout backend removes its pending head before calling
 // slot 295. Slot 312 is a discard path (terminal state 8), not presentation.
 // The queue is a tail queue (head at +5480, tail pointer at +5488, each request's next at +2960 and previous-link at +2968): taking the head
 // moves the next request, if a client already queued one behind it (int-132: swap 3 arrived during swap 2's GPU copy and the old
 // single-entry form refused to retire swap 2, so every wait on it stayed busy), up to the head. The original queue's reference
 // moves to the current-swap slot for the original completion body.
 bool activateOnlyPendingSwap(const OriginalLegacySwapRequest *request) {
  auto self=reinterpret_cast<unsigned char *>(this);
  auto bytes=reinterpret_cast<const unsigned char *>(request);
  const void *current=nullptr,*head=nullptr,*tail=nullptr,*next=nullptr,*previous=nullptr;
  memcpy(&current,self+5472,8);memcpy(&head,self+5480,8);memcpy(&tail,self+5488,8);
  if(!request || current || head!=request)return false;
  memcpy(&next,bytes+2960,8);memcpy(&previous,bytes+2968,8);
  if(previous!=self+5480)return false;
  if(next) {
   const void *link=self+5480;
   memcpy(const_cast<unsigned char *>(reinterpret_cast<const unsigned char *>(next))+2968,&link,8);
  } else if(tail!=bytes+2960)return false;
  memcpy(self+5472,&request,8);
  if(next) {memcpy(self+5480,&next,8);}
  else {const void *empty=nullptr,*emptyTail=self+5480;memcpy(self+5480,&empty,8);memcpy(self+5488,&emptyTail,8);}
  return true;
 }
 void free() override;
 bool init(OSDictionary *properties=nullptr) override;
 IOReturn setProperties(OSObject *) override;
 void systemWillShutdown(IOOptionBits) override;
 IOService *probe(IOService *,SInt32 *) override;
 bool start(IOService *) override;
 void stop(IOService *) override;
 IOWorkLoop *getWorkLoop() const override;
 IOReturn newUserClient(task_t,void *,UInt32,IOUserClient **) override;
 IOReturn setPowerState(unsigned long,IOService *) override;
'''
for i in range(168,358):
    if i==184:header+=' virtual bool isMainDisplay();\n'
    elif i==188:header+=' virtual IOReturn getDotPitch(uint32_t *);\n'
    elif i==213:header+=' virtual IOReturn supportedFrameInfo(uint32_t,uint32_t *,char *,uint32_t *)=0;\n'
    elif i==249:header+=' virtual void getDisplayDimensions(uint32_t *,uint32_t *);\n'
    elif i==290:header+=' virtual void kickSwapQueue();\n'
    elif i==296:header+=' virtual bool validateSwap(const OriginalLegacySwapRequest *);\n'
    elif i==301:header+=' virtual bool getRefreshAttributes(uint64_t *,bool);\n'
    elif i==295:header+=' virtual void completeCurrentSwap();\n'
    elif i==337:header+=' virtual IOReturn collectCompletionReports(uint32_t,void *,uint32_t *,uint32_t)=0;\n'
    elif i==288:header+=' virtual bool startHardware();\n'
    elif i in pure:header+=f' virtual __attribute__((noreturn)) void opaque{i}()=0;\n'
    else:header+=f' virtual __attribute__((deprecated("Unclassified ABI: never call from source"))) void opaque{i}();\n'
header+='};\nstatic_assert(sizeof(IOMobileFramebufferLegacy)==0x18a0,"Actual original instance extent");\n'
(OUT/'OriginalLegacyFramebufferABI.h').write_text(header)
print(run(['python3',ROOT/'scripts/build-arm-driver.py','NativeLegacyDisplay'],text=True),end='')
obj=OUT/'NativeLegacyDisplay.o';raw=obj.read_bytes();image=macho(raw)
st=next(p for c,p,_ in image['commands'] if c==2);sy,count,strings,_=struct.unpack_from('<4I',raw,st+8);symbols=[]
for i in range(count):
    ix,kind,section,_,va=struct.unpack_from('<IBBHQ',raw,sy+i*16)
    symbols.append((raw[strings+ix:raw.index(b'\0',strings+ix)].decode(),va,kind))
vtable=next(va for name,va,_ in symbols if name=='__ZTV19NativeLegacyDisplay');relocations={}
for segment in image['segments']:
    for sec in segment['sections']:
        if sec['va']<=vtable<sec['va']+sec['size']:
            ro,rc=struct.unpack_from('<2I',raw,sec['command_offset']+56)
            for i in range(rc):
                offset,bits=struct.unpack_from('<2I',raw,ro+i*8)
                if bits>>27&1 and bits>>28==0 and bits>>25&3==3:relocations[sec['va']+offset]=symbols[bits&0xffffff][0]
compiled=[relocations.get(vtable+16+i*8) for i in range(358)]
require(all(compiled) and vtable+16+358*8 not in relocations,'Exact owned 358-entry vtable')
candidate=ROOT/'build/xnu-prelink/native-owner-mobile-graphics-candidate.macho'
if not candidate.exists():  # pruned: same fallback as scripts/audit-mobile-graphics-legacy.py (identical original family executable)
    later=sorted((ROOT/'build/xnu-prelink').glob('native-owner-ufs-cpu-desktop-*-candidate.macho'),key=lambda f:f.stat().st_mtime)
    require(later,'No reference candidate available');candidate=later[-1]
old=candidate.read_bytes();old_image=macho(old)
names={n:v for v,group in exports(old,old_image).items() for n in group}
def read(va,n):
    at=backed_offset(old_image['segments'],va,n,len(old));return old[at:at+n]
bindings={'__ZN25IOMobileFramebufferLegacyC2EPK11OSMetaClass':0xfffffff0057865cc,
          '__ZN25IOMobileFramebufferLegacyD2Ev':0xfffffff005786618,
          '__ZN25IOMobileFramebufferLegacy10gMetaClassE':0xfffffff006b35940,
          '__ZTV25IOMobileFramebufferLegacy':int(audit['legacy_vptr'],16)-16}
owned=[];native=[]
for i,name in enumerate(compiled):
    expected=int(methods[i]['address'],16)
    if name.startswith(('__ZN19NativeLegacyDisplay','__ZNK19NativeLegacyDisplay')):
        owned.append(i);require(i in (0,1,7,14,84,86,87,141,155,184,188,288,290,296,301) or i in pure,'Only qualified own methods and guarded leaves override')
    elif '25IOMobileFramebufferLegacy' in name:
        require(i not in pure,'No unresolved original abstract backend target');bindings[name]=expected
    else:
        require(i<168 and names.get(name)==expected,'Actual inherited native base symbol '+str(i));native.append(i)
require(owned==sorted([0,1,7,14,84,86,87,141,155,184,188,288,290,296,301]+pure),'Exact owned method set')
undefined={n for n,_,k in symbols if k==1 and 'IOMobileFramebufferLegacy' in n}
require(undefined==set(bindings),'All and only actual original-class imports qualified')
# Exact original IOSurface getters, independently observed through the real
# original swap request. These aliases call original code; no object layout
# is substituted and no original method/vtable is patched.
for name,address,field,wide in [
    ('descriptor',0xfffffff004b9ead0,48,True),('width',0xfffffff004b9ebbc,88,True),
    ('height',0xfffffff004b9ebc4,96,True),('stride',0xfffffff004b9ebd4,104,True),
    ('allocation',0xfffffff004b9ebfc,144,True),('format',0xfffffff004b9ebac,128,False),
    ('planes',0xfffffff004b9ebf4,152,False)]:
    expected=(0xf9400000 if wide else 0xb9400000)|((field//(8 if wide else 4))<<10)
    require(read(address,8)==struct.pack('<2I',expected,0xd65f03c0),'Exact original surface getter '+name)
    bindings['_native_legacy_surface_'+name]=address
# The panel refresh rate of NativeMobileDisplay c031d88 (sheng-vsync=<Hz>), as UniXNU-sheng's copy of this script qualifies it; the
# target kernel cache is the same. The original display-refresh notification sender (self, timestamp, continuous host time, frame
# interval): it sends the six-word vsync message (type 5) to every client entry queued at +5592, the tail queue that selector 72's
# registration (slot 208) fills at +5512 + type*16. The platform subclass that normally calls it on each panel vblank is not part of
# this port.
require(read(0xfffffff005796720,16)==bytes.fromhex('ff0302d1fd7b07a9fdc30191a0831ff8') and
        read(0xfffffff005796830,4)==bytes.fromhex('08ed4af9') and
        read(0xfffffff00579685c,16)==bytes.fromhex('e2230091c3008052240080521684ff97') and
        read(0xfffffff005795fbc,4)==bytes.fromhex('0ab182d2'),
        'Original vsync sender, its +5592 queue and six-word drop-allowed async send')
bindings['_native_legacy_vsync_notify']=0xfffffff005796720
# Slot 301 fills the six refresh words that setDisplayRefreshProperties publishes as IOMFBDisplayRefresh (minimum interval, its mach
# time, maximum interval, its mach time, step, its mach time; intervals in 32.32 seconds): the generic body fixes the minimum at
# 0x04444444 (1/60 s), and the render server paces its display timer by it.
require(int(methods[301]['address'],16)==0xfffffff00579ea5c and read(0xfffffff00579ea68,8)==bytes.fromhex('888888d28888a0f2') and
        read(0xfffffff00579ec54,4)==bytes.fromhex('08b544f9'),
        'Original slot-301 refresh words with the 1/60 s minimum, called by setDisplayRefreshProperties')
# setDisplayRefreshProperties itself (self): fills the six words through slot 301 and publishes them as IOMFBDisplayRefresh. Nothing in
# the family calls it (the platform subclass does), so without it the render server falls back to its own 1/60 s heartbeat.
require(read(0xfffffff00579ebb8,16)==bytes.fromhex('ff0302d1fd7b07a9fdc30191a0031ff8') and
        read(0xfffffff00579ed54,16)==bytes.fromhex('086540f90173ff90218c0c9100013fd6'),
        'Original setDisplayRefreshProperties publishing IOMFBDisplayRefresh through setProperty')
bindings['_native_legacy_set_refresh_properties']=0xfffffff00579ebb8
# Both protected destructors/constructors must follow the exact original chain.
def branch(pc):
    word=struct.unpack('<I',read(pc,4))[0];require(word&0xfc000000==0x94000000,'Actual protected base call')
    value=word&0x3ffffff;return pc+4*(value-(1<<26) if value&(1<<25) else value)
require(branch(0xfffffff0057865fc)==0xfffffff00577b510 and branch(0xfffffff005786630)==0xfffffff00577b55c,
        'Original protected Legacy C2/D2 really call their original Service bases')
# Actual caller passes only self at slot 288 and tests bit zero of w0.
require(read(0xfffffff005787ef8,16)==bytes.fromhex('080040f9088144f900013fd6e0000037'),
        'Original bool start_hardware() call and result check')
getter=int(methods[249]['address'],16)
for offset,field in [(0x30,5808),(0x58,5812)]:
    require(struct.unpack('<I',read(getter+offset,4))[0]==0xb9400000|((field//4)<<10)|(8<<5)|8,
            'Actual original width/height getter fields')
require(int(methods[295]['address'],16)==0xfffffff005795b88 and
        read(0xfffffff005795b98,16)==bytes.fromhex('e00740f9280080520101001272d3ff97'),
        'Actual original slot-295 passes true to the normal current completion body')
require(read(0xfffffff00578aa7c,24)==bytes.fromhex('080040f9084545f9030080d2e20303aa0400805200013fd6'),
        'Original completion calls optional report slot 337 with null outputs and zero limit')
require(read(0xfffffff005777e9c,16)==bytes.fromhex('080040f908e142f900013fd6c0000036'),
        'Original isMainDisplay dispatch uses only self and tests boolean bit zero')
asm=OUT/'original-bindings.S';asm.write_text(''.join(f'.globl {name}\n.set {name}, {va:#x}\n' for name,va in sorted(bindings.items())))
sdk=run(['xcrun','--sdk','iphoneos','--show-sdk-path'],text=True).strip()
run(['xcrun','clang','-target','arm64-apple-ios17.0','-isysroot',sdk,'-c',asm,'-o',OUT/'original-bindings.o'])
llvm=Path(run(['brew','--prefix','llvm'],text=True).strip())/'bin';late=OUT/'NativeLegacyDisplay.late.o'
run([llvm/'llvm-objcopy','--remove-section=__DATA,__mod_init_func','--globalize-symbol=__GLOBAL__sub_I_NativeLegacyDisplay.cpp',obj,late])
def code(data,info):
    sec=next(s for g in info['segments'] for s in g['sections'] if s['name']=='__text');return data[sec['fileoff']:sec['fileoff']+sec['size']]
require(code(raw,image)==code(late.read_bytes(),macho(late.read_bytes())),'Only owned initializer section registration changes')
r=json.loads((xnu_recipe_path(ROOT,'iokit','IOPlatformExpert.cpo.json')).read_text().strip().rstrip(','))
cmd=[];args=r['arguments'];i=0;source=ROOT/'kits/pipa/LegacyDisplayProbe.cpp'
while i<len(args):
    value=args[i]
    if value==r['file']:cmd.append(str(source))
    elif value=='-o':cmd+=['-o',str(OUT/'LegacyDisplayProbe.o')];i+=1
    elif value=='-Xclang' and args[i+1].startswith('-W'):i+=1
    elif not value.startswith('-W'):cmd.append(value)
    i+=1
cmd+=['-Wall','-Wextra','-Werror','-Wno-unused-parameter','-Wno-unnecessary-virtual-specifier','-Wno-c99-designator','-Wno-reorder-init-list',
      '-Wno-deprecated-enum-enum-conversion','-I',str(ROOT/'.cache/xnu-work/osfmk')]
run(cmd,cwd=r['directory'])
keystore_source=ROOT/'kits/pipa/KeyStoreProbe.cpp'
keystore_obj=OUT/'KeyStoreProbe.o'
keystore_cmd=[str(keystore_source) if str(arg)==str(source) else str(keystore_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]
run(keystore_cmd,cwd=r['directory'])
hid_source=ROOT/'kits/pipa/HidInputProbe.cpp'
hid_obj=OUT/'HidInputProbe.o'
run([str(hid_source) if str(arg)==str(source) else str(hid_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd],cwd=r['directory'])
touch_source=ROOT/'kits/pipa/TouchState.cpp'
touch_obj=OUT/'TouchState.o'
run([str(touch_source) if str(arg)==str(source) else str(touch_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd],cwd=r['directory'])
# The touch controller (TouchProbe.cpp, pipa-touch=<stage>): the board probe with the kernel's C++ flags; the generic GENI SPI
# library, the Novatek protocol (drivers/PipaNovatekTouch, pipa branch) and the firmware object with the kernel's C flags. The
# firmware is novatek_nt36532_m82_fw_tm.bin of the tablet's stock kernel (its built-in firmware table; the panel is the "36" one,
# whose maker 0x36 the DT pairs with the _tm image), kept outside Git in the board's .cache/firmware/touch (PIPA_TOUCH_FIRMWARE
# overrides it).
touch_dir=OUT/'touch';touch_dir.mkdir(exist_ok=True)
touch_includes=['-I',str(ROOT/'kits/pipa'),'-I',str(ROOT/'drivers/QcomGeniSpi'),'-I',str(ROOT/'drivers/PipaNovatekTouch')]
probe_source=ROOT/'kits/pipa/TouchProbe.cpp';probe_obj=touch_dir/'TouchProbe.o'
run([str(probe_source) if str(arg)==str(source) else str(probe_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+touch_includes,
    cwd=r['directory'])
# The GPU bring-up (GpuProbe.cpp, pipa-gpu=<mode>) the same way, with NativeAdreno's and its kits' headers (the objects are
# in libAdreno650.a, scripts/build-adreno650.py), and the GMU firmware: a650_gmu.bin of the tablet's vendor
# partition (/firmware), kept outside Git in .cache/firmware/gpu (PIPA_GMU_FIRMWARE overrides it).
gpu_source=ROOT/'kits/pipa/GpuProbe.cpp';gpu_obj=touch_dir/'GpuProbe.o'
_adreno_hdrs=(['-I',str(ROOT/'build/adreno650/src')] if (ROOT/'build/adreno650/src').is_dir() else [])
gpu_includes=_adreno_hdrs+['-I',str(ROOT/'drivers/Adreno650'),'-I',str(ROOT/'kits/ArmSmmu4K'),'-I',str(ROOT/'kits/AdrenoFirmware'),
              '-I',str(ROOT/'kits/AdrenoPM4')]
run([str(gpu_source) if str(arg)==str(source) else str(gpu_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    touch_includes+gpu_includes,cwd=r['directory'])
# The zero-copy plan's P0 map (MdssProbe.cpp): the apps SMMU's display streams, PE_Video, the published frame buffer addresses
# and the compositor's surfaces. It reads no display controller register (an SError from that block panicked the kernel; the
# source records it), writes nothing and takes no boot argument.
mdss_source=ROOT/'kits/pipa/MdssProbe.cpp';mdss_obj=touch_dir/'MdssProbe.o'
run([str(mdss_source) if str(arg)==str(source) else str(mdss_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd],
    cwd=r['directory'])
# The flip and SMMU gate (FlipProbe.cpp): P1a's write-back, P1b's own-buffer flip, and P1c's translation gate, which programs
# the display's context bank through kits/ArmSmmu4K (`pipa-flip=0` off, the default runs P1b and P1c).
flip_source=ROOT/'kits/pipa/FlipProbe.cpp';flip_obj=touch_dir/'FlipProbe.o'
run([str(flip_source) if str(arg)==str(source) else str(flip_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/ArmSmmu4K')],cwd=r['directory'])
# The Wi-Fi PCIe0 + QCA6390 staged probe (PipaWifiPcie.cpp, pipa-wifi=<1..5>).
wifi_source=ROOT/'kits/pipa/PipaWifiPcie.cpp';wifi_obj=touch_dir/'PipaWifiPcie.o'
run([str(wifi_source) if str(arg)==str(source) else str(wifi_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa'),'-I',str(ROOT/'drivers/PipaAth11kWifi/include')],cwd=r['directory'])
# Display backlight (KTZ8866), Bluetooth (QCA6390 HS-UART), and Internal Audio (quad AW88261 + LPASS/ADSP).
backlight_source=ROOT/'kits/pipa/PipaBacklight.cpp';backlight_obj=touch_dir/'PipaBacklight.o'
run([str(backlight_source) if str(arg)==str(source) else str(backlight_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
bt_source=ROOT/'kits/pipa/PipaBluetooth.cpp';bt_obj=touch_dir/'PipaBluetooth.o'
run([str(bt_source) if str(arg)==str(source) else str(bt_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
audio_source=ROOT/'kits/pipa/PipaAudio.cpp';audio_obj=touch_dir/'PipaAudio.o'
run([str(audio_source) if str(arg)==str(source) else str(audio_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
# WCD9380 SoundWire codec (pipa-wcd9380=<0..4>) and Sensors/PSCI Sleep (pipa-sensors=<0..3>, pipa-sleep=<0..3>).
wcd_source=ROOT/'kits/pipa/PipaWcd9380.cpp';wcd_obj=touch_dir/'PipaWcd9380.o'
run([str(wcd_source) if str(arg)==str(source) else str(wcd_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
sensors_source=ROOT/'kits/pipa/PipaSensorsSleep.cpp';sensors_obj=touch_dir/'PipaSensorsSleep.o'
run([str(sensors_source) if str(arg)==str(source) else str(sensors_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
# Official Magnetic Keyboard (nanosic,803) and Smart Pen Wireless Charger (nuvolta,rx1665) + WGP Stylus.
kbd_source=ROOT/'kits/pipa/PipaKeyboard.cpp';kbd_obj=touch_dir/'PipaKeyboard.o'
run([str(kbd_source) if str(arg)==str(source) else str(kbd_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
pen_source=ROOT/'kits/pipa/PipaPenCharger.cpp';pen_obj=touch_dir/'PipaPenCharger.o'
run([str(pen_source) if str(arg)==str(source) else str(pen_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
# Hardware Video Codec (SM8250 Venus Iris2 / HFI v6xx/v4, pipa-venus=<1..4>).
venus_source=ROOT/'kits/pipa/PipaVenus.cpp';venus_obj=touch_dir/'PipaVenus.o'
run([str(venus_source) if str(arg)==str(source) else str(venus_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
# SW-PAC Tier 2 Trap-Once Dynamic In-Place Code Patcher (sw-pac-rewrite=1) and Tier 3 EL0+EL1 Trap Emulator (sw-pac=canonical|qarma|off).
swpac_patcher_source=ROOT/'kits/pipa/PipaSwPacPatcher.cpp';swpac_patcher_obj=touch_dir/'PipaSwPacPatcher.o'
run([str(swpac_patcher_source) if str(arg)==str(source) else str(swpac_patcher_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
swpac_source=ROOT/'kits/pipa/PipaSwPac.cpp';swpac_obj=touch_dir/'PipaSwPac.o'
run([str(swpac_source) if str(arg)==str(source) else str(swpac_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
# Rear/Front Cameras (SM8250 CAMSS / OV13B10 + Hi-846 DTBO, pipa-camera=<1..4>).
camera_source=ROOT/'kits/pipa/PipaCamera.cpp';camera_obj=touch_dir/'PipaCamera.o'
run([str(camera_source) if str(arg)==str(source) else str(camera_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
# Opt-in Direct Adreno 650 Metal bridge (pipa-metal=hakios; inert under default pipa-metal=turnip).
hakios_metal_source=ROOT/'kits/pipa/PipaHakiosMetalBridge.cpp';hakios_metal_obj=touch_dir/'PipaHakiosMetalBridge.o'
run([str(hakios_metal_source) if str(arg)==str(source) else str(hakios_metal_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
# Opt-in PM8150 SPMI RTC + PSCI 1.0 power driver (pipa-rtcpower=1) and SM8250 PRNG-EE (pipa-rng=1).
rtcpower_source=ROOT/'kits/pipa/PipaRtcPower.cpp';rtcpower_obj=touch_dir/'PipaRtcPower.o'
run([str(rtcpower_source) if str(arg)==str(source) else str(rtcpower_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
rng_source=ROOT/'kits/pipa/PipaRng.cpp';rng_obj=touch_dir/'PipaRng.o'
run([str(rng_source) if str(arg)==str(source) else str(rng_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
# The battery (kits/pipa/NativeBattery.cpp, an IOPMPowerSource over the PM8150B gauge and SMB5 charger, pipa-battery=<0|1|2>): its
# class registration is staged late like the other owned services, with the instructions compared before and after.
battery_source=ROOT/'kits/pipa/NativeBattery.cpp';battery_obj=OUT/'NativeBattery.o';battery_late=OUT/'NativeBattery.late.o'
run([str(battery_source) if str(arg)==str(source) else str(battery_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
run([llvm/'llvm-objcopy','--remove-section=__DATA,__mod_init_func','--globalize-symbol=__GLOBAL__sub_I_NativeBattery.cpp',
     battery_obj,battery_late])
require(code(battery_obj.read_bytes(),macho(battery_obj.read_bytes()))==code(battery_late.read_bytes(),macho(battery_late.read_bytes())),
        'Owned battery instructions unchanged by late init staging')
# USB Host (PipaUsbHost.cpp, pipa-usb=<0..5>) and Thermal/EPSS governor (PipaThermal.cpp, pipa-thermal=<0..2>):
# both register IOKit classes lazily through __GLOBAL__sub_I_* like NativeBattery.cpp.
usb_source=ROOT/'kits/pipa/PipaUsbHost.cpp';usb_obj=OUT/'PipaUsbHost.o';usb_late=OUT/'PipaUsbHost.late.o'
run([str(usb_source) if str(arg)==str(source) else str(usb_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
run([llvm/'llvm-objcopy','--remove-section=__DATA,__mod_init_func','--globalize-symbol=__GLOBAL__sub_I_PipaUsbHost.cpp',
     usb_obj,usb_late])
require(code(usb_obj.read_bytes(),macho(usb_obj.read_bytes()))==code(usb_late.read_bytes(),macho(usb_late.read_bytes())),
        'Owned USB host instructions unchanged by late init staging')
thermal_source=ROOT/'kits/pipa/PipaThermal.cpp';thermal_obj=OUT/'PipaThermal.o';thermal_late=OUT/'PipaThermal.late.o'
run([str(thermal_source) if str(arg)==str(source) else str(thermal_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
run([llvm/'llvm-objcopy','--remove-section=__DATA,__mod_init_func','--globalize-symbol=__GLOBAL__sub_I_PipaThermal.cpp',
     thermal_obj,thermal_late])
require(code(thermal_obj.read_bytes(),macho(thermal_obj.read_bytes()))==code(thermal_late.read_bytes(),macho(thermal_late.read_bytes())),
        'Owned thermal instructions unchanged by late init staging')
# USB-C Role/FSA4480 (PipaUsbC.cpp) and 33W FastCharge (PipaFastCharge.cpp): late __GLOBAL__sub_I_* staging.
usbc_source=ROOT/'kits/pipa/PipaUsbC.cpp';usbc_obj=OUT/'PipaUsbC.o';usbc_late=OUT/'PipaUsbC.late.o'
run([str(usbc_source) if str(arg)==str(source) else str(usbc_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
run([llvm/'llvm-objcopy','--remove-section=__DATA,__mod_init_func','--globalize-symbol=__GLOBAL__sub_I_PipaUsbC.cpp',
     usbc_obj,usbc_late])
require(code(usbc_obj.read_bytes(),macho(usbc_obj.read_bytes()))==code(usbc_late.read_bytes(),macho(usbc_late.read_bytes())),
        'Owned USB-C instructions unchanged by late init staging')
fc_source=ROOT/'kits/pipa/PipaFastCharge.cpp';fc_obj=OUT/'PipaFastCharge.o';fc_late=OUT/'PipaFastCharge.late.o'
run([str(fc_source) if str(arg)==str(source) else str(fc_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
run([llvm/'llvm-objcopy','--remove-section=__DATA,__mod_init_func','--globalize-symbol=__GLOBAL__sub_I_PipaFastCharge.cpp',
     fc_obj,fc_late])
require(code(fc_obj.read_bytes(),macho(fc_obj.read_bytes()))==code(fc_late.read_bytes(),macho(fc_late.read_bytes())),
        'Owned fast-charge instructions unchanged by late init staging')
# Native MDSS/DPU + Dual-DSI Display (PipaDisplay.cpp) and USB-C DP Alt Mode (PipaDisplayPort.cpp): late __GLOBAL__sub_I_* staging.
disp_source=ROOT/'kits/pipa/PipaDisplay.cpp';disp_obj=OUT/'PipaDisplay.o';disp_late=OUT/'PipaDisplay.late.o'
run([str(disp_source) if str(arg)==str(source) else str(disp_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa'),'-I',str(ROOT/'kits/ArmSmmu4K'),'-I',str(ROOT/'drivers/GopFramebuffer')],cwd=r['directory'])
run([llvm/'llvm-objcopy','--remove-section=__DATA,__mod_init_func','--globalize-symbol=__GLOBAL__sub_I_PipaDisplay.cpp',
     disp_obj,disp_late])
require(code(disp_obj.read_bytes(),macho(disp_obj.read_bytes()))==code(disp_late.read_bytes(),macho(disp_late.read_bytes())),
        'Owned native display instructions unchanged by late init staging')
dp_source=ROOT/'kits/pipa/PipaDisplayPort.cpp';dp_obj=OUT/'PipaDisplayPort.o';dp_late=OUT/'PipaDisplayPort.late.o'
run([str(dp_source) if str(arg)==str(source) else str(dp_obj) if str(arg)==str(OUT/'LegacyDisplayProbe.o') else arg for arg in cmd]+
    ['-I',str(ROOT/'kits/pipa')],cwd=r['directory'])
run([llvm/'llvm-objcopy','--remove-section=__DATA,__mod_init_func','--globalize-symbol=__GLOBAL__sub_I_PipaDisplayPort.cpp',
     dp_obj,dp_late])
require(code(dp_obj.read_bytes(),macho(dp_obj.read_bytes()))==code(dp_late.read_bytes(),macho(dp_late.read_bytes())),
        'Owned DisplayPort instructions unchanged by late init staging')
gmu_firmware=Path(os.environ.get('PIPA_GMU_FIRMWARE') or ROOT/'.cache/firmware/gpu/a650_gmu.bin')
require(gmu_firmware.is_file(),f'Missing the GMU firmware {gmu_firmware} (the vendor partition\'s /firmware/a650_gmu.bin)')
gmu_blob=gmu_firmware.read_bytes()
require(len(gmu_blob)>=16 and len(gmu_blob)%4==0,f'{gmu_firmware} is not a GMU block image')
gmu_c=touch_dir/'GmuFirmware.c'
gmu_c.write_text(f'// {gmu_firmware.name}, sha256 {hashlib.sha256(gmu_blob).hexdigest()}\n#include <stdint.h>\n'
                 'const uint8_t native_gpu_gmu_firmware[] __attribute__((aligned(16))) = {'+','.join(map(str,gmu_blob))+'};\n'
                 f'const uint32_t native_gpu_gmu_firmware_size = {len(gmu_blob)};\n')
# The CP's SQE microcode: linux-firmware's qcom/a650_sqe.fw (version 0x112), kept outside Git in .cache/firmware/linux-firmware
# (PIPA_SQE_FIRMWARE overrides it). The vendor partition's a650_sqe.fw is version 0x093, which Linux refuses (a650 SQE older
# than 0x095 lacks security fixes, a6xx_ucode_check_version).
sqe_firmware=Path(os.environ.get('PIPA_SQE_FIRMWARE') or ROOT/'.cache/firmware/linux-firmware/a650_sqe.fw')
require(sqe_firmware.is_file(),f'Missing the SQE firmware {sqe_firmware} (linux-firmware\'s qcom/a650_sqe.fw from git.kernel.org)')
sqe_blob=sqe_firmware.read_bytes()
require(len(sqe_blob)>=8 and len(sqe_blob)%4==0,f'{sqe_firmware} is not an SQE image')
_sqe_ver=int.from_bytes(sqe_blob[4:8],'little')&0xfff
require(_sqe_ver>=0x095,f'{sqe_firmware} SQE version 0x{_sqe_ver:03x} < 0x095 (use linux-firmware qcom/a650_sqe.fw)')
sqe_c=touch_dir/'SqeFirmware.c'
sqe_c.write_text(f'// {sqe_firmware.name}, sha256 {hashlib.sha256(sqe_blob).hexdigest()}\n#include <stdint.h>\n'
                 'const uint8_t native_gpu_sqe_firmware[] __attribute__((aligned(16))) = {'+','.join(map(str,sqe_blob))+'};\n'
                 f'const uint32_t native_gpu_sqe_firmware_size = {len(sqe_blob)};\n')
# The zap shader, a650_zap.elf of the same vendor directory (one ELF with its hash segment; PIPA_ZAP_FIRMWARE overrides it).
zap_firmware=Path(os.environ.get('PIPA_ZAP_FIRMWARE') or ROOT/'.cache/firmware/gpu/a650_zap.elf')
require(zap_firmware.is_file(),f'Missing the zap shader {zap_firmware} (the vendor partition\'s /firmware/a650_zap.elf)')
zap_blob=zap_firmware.read_bytes()
require(len(zap_blob)>=52 and zap_blob[:5]==b'\x7fELF\x01',f'{zap_firmware} is not a 32-bit ELF')
zap_c=touch_dir/'ZapFirmware.c'
zap_c.write_text(f'// {zap_firmware.name}, sha256 {hashlib.sha256(zap_blob).hexdigest()}\n#include <stdint.h>\n'
                 'const uint8_t native_gpu_zap_firmware[] __attribute__((aligned(16))) = {'+','.join(map(str,zap_blob))+'};\n'
                 f'const uint32_t native_gpu_zap_firmware_size = {len(zap_blob)};\n')
firmware=Path(os.environ.get('PIPA_TOUCH_FIRMWARE') or ROOT/'.cache/firmware/touch/novatek_nt36532_m82_fw_tm.bin')
require(firmware.is_file(),f'Missing the touch firmware {firmware} (from the stock kernel\'s built-in firmware table)')
blob=firmware.read_bytes()
require(len(blob)>4096 and (blob[-4096]+blob[-4095])&0xff==0xff,f'{firmware} fails the version check of the vendor driver')
firmware_c=touch_dir/'NovatekFirmware.c'
firmware_c.write_text(f'// {firmware.name}, sha256 {hashlib.sha256(blob).hexdigest()}\n#include <stdint.h>\n'
                      'const uint8_t native_touch_firmware[] __attribute__((aligned(16))) = {'+','.join(map(str,blob))+'};\n'
                      f'const uint32_t native_touch_firmware_size = {len(blob)};\n')
c_record=json.loads((xnu_recipe_path(ROOT,'osfmk','startup.o.json')).read_text().strip().rstrip(','))
def c_compile(c_source,c_obj):
    out=[];a=c_record['arguments'];j=0
    while j<len(a):
        value=a[j]
        if value==c_record['file']:out.append(str(c_source))
        elif value in ('-o','-MF','-MT','-MJ'):
            if value=='-o':out+=['-o',str(c_obj)]
            j+=1
        elif value=='-Xclang' and a[j+1].startswith('-W'):j+=1
        elif not value.startswith('-W'):out.append(value)
        j+=1
    run(out+['-Wall','-Wextra','-Werror']+touch_includes,cwd=c_record['directory'])
touch_objs=[probe_obj,gpu_obj,mdss_obj,flip_obj,wifi_obj,backlight_obj,bt_obj,audio_obj,wcd_obj,sensors_obj,kbd_obj,pen_obj,venus_obj,swpac_patcher_obj,swpac_obj,camera_obj,hakios_metal_obj]
# Buttons.c (pipa-buttons=1, the power and volume keys over SPMI for the HID input) and Gestures.c (pipa-gesture=<seconds>, the
# scripted touches into the finger set the HID input reports) go the same way.
for c_source in (ROOT/'drivers/QcomGeniSpi/GeniSpi.c',ROOT/'drivers/PipaNovatekTouch/NvtProtocol.c',firmware_c,ROOT/'kits/pipa/Buttons.c',
                 ROOT/'kits/pipa/Gestures.c',gmu_c,sqe_c,zap_c):
    c_obj=touch_dir/(c_source.stem+'.o');c_compile(c_source,c_obj);touch_objs.append(c_obj)
# The display backend, its probe, the key store, the HID input and the touch controller: UniXNU-tb128fu's Himax touch, GPU, RPM and
# USB log probes, sheng's touch panel (THP), CPU frequency and GPU power objects and QEMU's VirtIO input, shared window and Metal
# accelerator stay out (they drive other hardware).
archive=OUT/'libNativeLegacyDisplay.late.a';archive.unlink(missing_ok=True)
kernel=ROOT.parent/'kernel/kernel.macho'
reference=ROOT/'build/xnu-prelink/native-owner-ufs-cpu-desktop-pipa-candidate.macho'
reference.parent.mkdir(parents=True,exist_ok=True)
reference.write_bytes(kernel.read_bytes());reference.with_suffix('.json').write_bytes(kernel.with_suffix('.json').read_bytes())
print(run(['python3',ROOT/'scripts/build-sheng-hid-input.py'],text=True),end='')
hid_dir=ROOT/'build/sheng-hid-input'
print(run(['python3',ROOT/'scripts/build-arm-driver.py','AppleKeyStoreState'],text=True),end='')
keyevents=ROOT/'build/apple-key-store-state'
keyevents_late=keyevents/'NativeKeyStoreEvents.late.o'
run([llvm/'llvm-objcopy','--remove-section=__DATA,__mod_init_func',
     '--globalize-symbol=__GLOBAL__sub_I_NativeKeyStoreEvents.cpp',
     keyevents/'NativeKeyStoreEvents.o',keyevents_late])
require(code((keyevents/'NativeKeyStoreEvents.o').read_bytes(),macho((keyevents/'NativeKeyStoreEvents.o').read_bytes()))==
        code(keyevents_late.read_bytes(),macho(keyevents_late.read_bytes())),'Owned event-service instructions unchanged by late init staging')
run(['xcrun','ar','rcs',archive,late,OUT/'original-bindings.o',OUT/'LegacyDisplayProbe.o',keystore_obj,keyevents_late,
     hid_obj,touch_obj,hid_dir/'NativeHidInput.late.o',hid_dir/'hid-original-bindings.o',battery_late,usb_late,thermal_late,usbc_late,fc_late,disp_late,dp_late,*touch_objs])
sources=[ROOT/'drivers/GopFramebuffer/NativeLegacyDisplay.cpp',ROOT/'drivers/GopFramebuffer/NativeLegacyRequest.h',source,
         keystore_source,ROOT/'drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp',hid_source,touch_source,
         ROOT/'drivers/ShengHidInput/NativeHidInput.cpp',ROOT/'scripts/build-sheng-hid-input.py',probe_source,
         ROOT/'kits/pipa/TouchBoard.h',ROOT/'kits/pipa/SmmuBypass.h',ROOT/'drivers/QcomGeniSpi/GeniSpi.c',
         ROOT/'drivers/QcomGeniSpi/GeniSpi.h',ROOT/'drivers/PipaNovatekTouch/NvtProtocol.c',
         ROOT/'drivers/PipaNovatekTouch/NvtProtocol.h',firmware,ROOT/'kits/pipa/Buttons.c',ROOT/'kits/pipa/ButtonsCore.h',
         ROOT/'kits/pipa/Gestures.c',ROOT/'kits/pipa/GesturesCore.h',
         battery_source,ROOT/'kits/pipa/NativeBatteryBoard.h',
         usb_source,ROOT/'kits/pipa/PipaUsbHost.h',ROOT/'kits/pipa/UsbHostBoard.h',
         thermal_source,ROOT/'kits/pipa/PipaThermal.h',ROOT/'kits/pipa/ThermalBoard.h',
         wifi_source,ROOT/'kits/pipa/PipaWifiPcie.h',ROOT/'kits/pipa/WifiPcieBoard.h',
         backlight_source,ROOT/'kits/pipa/PipaBacklight.h',ROOT/'kits/pipa/BacklightBoard.h',
         bt_source,ROOT/'kits/pipa/PipaBluetooth.h',ROOT/'kits/pipa/BluetoothBoard.h',
         audio_source,ROOT/'kits/pipa/PipaAudio.h',ROOT/'kits/pipa/AudioBoard.h',
         wcd_source,ROOT/'kits/pipa/PipaWcd9380.h',ROOT/'kits/pipa/Wcd9380Board.h',
         sensors_source,ROOT/'kits/pipa/PipaSensorsSleep.h',ROOT/'kits/pipa/SensorsSleepBoard.h',
         usbc_source,ROOT/'kits/pipa/PipaUsbC.h',ROOT/'kits/pipa/UsbCBoard.h',
         fc_source,ROOT/'kits/pipa/PipaFastCharge.h',ROOT/'kits/pipa/FastChargeBoard.h',
         kbd_source,ROOT/'kits/pipa/PipaKeyboard.h',ROOT/'kits/pipa/KeyboardBoard.h',
         pen_source,ROOT/'kits/pipa/PipaPenCharger.h',ROOT/'kits/pipa/PenChargerBoard.h',
         venus_source,ROOT/'kits/pipa/PipaVenus.h',ROOT/'kits/pipa/VenusBoard.h',
         disp_source,ROOT/'kits/pipa/PipaDisplay.h',ROOT/'kits/pipa/DisplayBoard.h',
         dp_source,ROOT/'kits/pipa/PipaDisplayPort.h',ROOT/'kits/pipa/DisplayPortBoard.h',
         swpac_patcher_source,ROOT/'kits/pipa/PipaSwPacPatcher.h',ROOT/'kits/pipa/SwPacPatcherBoard.h',
         swpac_source,ROOT/'kits/pipa/PipaSwPac.h',ROOT/'kits/pipa/SwPacBoard.h',
         camera_source,ROOT/'kits/pipa/PipaCamera.h',ROOT/'kits/pipa/CameraBoard.h',
         hakios_metal_source,ROOT/'kits/pipa/PipaHakiosMetalBridge.h',ROOT/'kits/pipa/HakiosMetalBridgeBoard.h',
         rtcpower_source,ROOT/'kits/pipa/PipaRtcPower.h',ROOT/'kits/pipa/RtcPowerBoard.h',
         rng_source,ROOT/'kits/pipa/PipaRng.h',ROOT/'kits/pipa/RngBoard.h',
         gpu_source,ROOT/'kits/pipa/GpuPowerBoard.h',ROOT/'kits/pipa/A650Gmu.h',gmu_firmware,sqe_firmware,zap_firmware,
         mdss_source,flip_source]
print(run(['python3',ROOT/'scripts/build-arm-driver.py','NativeGOPPresenter'],text=True),end='')
gop=ROOT/'build/native-gop-presenter';gop_late=gop/'NativeGOPPresenter.late.o'
run([llvm/'llvm-objcopy','--remove-section=__DATA,__mod_init_func','--globalize-symbol=__GLOBAL__sub_I_NativeGOPPresenter.cpp',
     gop/'NativeGOPPresenter.o',gop_late])
require(code((gop/'NativeGOPPresenter.o').read_bytes(),macho((gop/'NativeGOPPresenter.o').read_bytes()))==
        code(gop_late.read_bytes(),macho(gop_late.read_bytes())),'Owned presenter instructions unchanged by late init staging')
run(['xcrun','ar','rcs',archive,gop_late])
sources.extend([ROOT/'drivers/GopFramebuffer/NativeGOPPresenter.cpp',ROOT/'drivers/GopFramebuffer/NativeGOPWire.h'])
(OUT/'build-report.json').write_text(json.dumps(dict(
    source_sha256={str(p.relative_to(ROOT)):sha(p) for p in sources},generated_abi_sha256=sha(OUT/'OriginalLegacyFramebufferABI.h'),
    original_candidate_sha256=sha(candidate),original_audit_sha256=sha(ROOT/'build/display-analysis/mobile-graphics-legacy-abi.json'),
    compiled_object_sha256=sha(obj),late_object_sha256=sha(late),archive_sha256=sha(archive),
    bindings={n:hex(v) for n,v in bindings.items()},virtual_entries=358,owned_entries=owned,inherited_native_entries=native,
    guarded_backend_leaves=[i for i in pure if i not in (213,337)],original_instructions_modified=False,driver_initialized=False,display_presented=False,desktop=False),indent=2)+'\n')
print('Built genuine original Legacy inheritance/dispatch; seven backend leaves still guarded, runtime lifecycle unqualified')
