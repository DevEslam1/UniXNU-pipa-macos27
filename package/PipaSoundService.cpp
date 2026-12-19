// SPDX-License-Identifier: BSD-2-Clause-Patent
// Aligned with UniXNU-sheng package/ShengAudioService.cpp for pipa (SM8250).
// Removed: setHostClock (pipa already exposes a 24 MHz timebase to userspace via timebase-hz=24000000 + timebase-user=1).
// The audio service opened by hal/PipaAudioPlugIn.c (interface in ShengAudioAbi.h). Maps the control page and
// output/input sample rings owned by PipaSound.cpp and serializes per-client start/stop refcounts via ShengAudioClient.h.
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <kern/clock.h>
#include "ShengAudioAbi.h"
#include "ShengAudioClient.h"

extern "C" IOBufferMemoryDescriptor *sheng_audio_memory(uint32_t type);   // retained; null when absent
extern "C" int sheng_audio_request(uint32_t selector);                     // 0 accepted
// [0] service state (1 published; negative: the step that failed), [1] opens, [2] closes, [3] requests, [4] refused requests,
// [5] memory maps
extern "C" {volatile int32_t native_audio_service[8];}

class ShengAudio : public IOService {
    OSDeclareDefaultStructors(ShengAudio)
    IOLock *requestLock = nullptr;
    ShengAudioUsers users = {};
public:
    void free() override {
        if (requestLock) IOLockFree(requestLock);
        IOService::free();
    }
    IOReturn request(ShengAudioClient &client, uint32_t selector) {
        IOLockLock(requestLock);
        const int result = sheng_audio_client_request(&users, &client, selector, sheng_audio_request);
        IOLockUnlock(requestLock);
        return result ? kIOReturnNotReady : kIOReturnSuccess;
    }
    void close(ShengAudioClient &client) {
        IOLockLock(requestLock);
        sheng_audio_client_close(&users, &client, sheng_audio_request);
        IOLockUnlock(requestLock);
    }
    bool startAudio() {
        requestLock = IOLockAlloc();
        if (!requestLock) return false;
        // macOS: CoreAudio runs HAL plug-ins from /Library/Audio/Plug-Ins/HAL in its driver service helper
        // (com.apple.audio.Core-Audio-Driver-Service.helper, matched by its first 16 characters).
#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
        setProperty("NativeSandboxGrantProcess", "coreaudiod,com.apple.audio.Core-Audio-Driver-Service.helper");
#else
        setProperty("NativeSandboxGrantProcess", "audiomxd,mediaserverd");
#endif
        setProperty("IOUserClientClass", "ShengAudioUserClient");
        registerService();
        return true;
    }
};
OSDefineMetaClassAndStructors(ShengAudio, IOService)

class ShengAudioUserClient : public IOUserClient {
    OSDeclareDefaultStructors(ShengAudioUserClient)
    task_t owner = nullptr;
    ShengAudio *service = nullptr;
    ShengAudioClient client = {};
public:
    bool initWithTask(task_t task, void *security, UInt32 type, OSDictionary *properties) override {
        if (!IOUserClient::initWithTask(task, security, type, properties)) return false;
        owner = task;
        return true;
    }
    bool start(IOService *provider) override {
        ShengAudio *audio = OSDynamicCast(ShengAudio, provider);
        if (!audio || !IOUserClient::start(provider)) return false;
        service = audio;
        native_audio_service[1] = native_audio_service[1] + 1;
        return true;
    }
    IOReturn clientClose() override {
        if (service) service->close(client);
        native_audio_service[2] = native_audio_service[2] + 1;
        terminate();
        return kIOReturnSuccess;
    }
    IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory) override {
        IOBufferMemoryDescriptor *m = sheng_audio_memory(type);
        if (!m) return kIOReturnBadArgument;
        *options = 0;
        *memory = m;   // the caller consumes the reference
        native_audio_service[5] = native_audio_service[5] + 1;
        return kIOReturnSuccess;
    }
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args, IOExternalMethodDispatch *dispatch, OSObject *target,
                            void *reference) override {
        if (!service || selector > ShengAudioStopInput || args->scalarInputCount || args->structureInputSize) return kIOReturnBadArgument;
        native_audio_service[3] = native_audio_service[3] + 1;
        IOReturn r = service->request(client, selector);
        if (r != kIOReturnSuccess) native_audio_service[4] = native_audio_service[4] + 1;
        return r;
    }
};
OSDefineMetaClassAndStructors(ShengAudioUserClient, IOUserClient)

// Called by PipaSound.cpp once the audio DSP path is ready and this file's classes are registered.
extern "C" void sheng_audio_service_start(void) {
    ShengAudio *audio = OSTypeAlloc(ShengAudio);
    if (!audio || !audio->init() || !audio->attach(IOService::getPlatform())) {
        if (audio) audio->release();
        native_audio_service[0] = -1;
        return;
    }
    if (!audio->start(IOService::getPlatform()) || !audio->startAudio()) {
        native_audio_service[0] = -2;
        audio->detach(IOService::getPlatform());
        audio->release();
        return;
    }
    native_audio_service[0] = 1;
    audio->release();   // the platform's attachment keeps it
}
