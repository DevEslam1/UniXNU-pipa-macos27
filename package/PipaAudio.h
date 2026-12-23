// SPDX-License-Identifier: BSD-2-Clause-Patent
// Public interface for pipa's internal audio driver (quad AW88261 smart amps + LPASS/ADSP + CoreAudio bridge).
#ifndef PIPA_AUDIO_H
#define PIPA_AUDIO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Boot-log status row and counters (consumed by BootRamoops.c or diagnostics).
extern char pipa_audio_row[128];
extern char pipa_audio_tune_row[192];
extern volatile uint32_t pipa_audio_stage_req;
extern volatile uint32_t pipa_audio_stage_done;
extern volatile uint32_t pipa_audio_amps_probed;
extern volatile uint32_t pipa_audio_amps_active;
extern volatile uint32_t pipa_audio_volume_pct;
extern volatile int32_t  pipa_audio_volume_db_tenths;
extern volatile uint32_t pipa_audio_muted;
extern volatile uint32_t pipa_audio_silence_automute;
extern volatile uint32_t pipa_audio_peak_sample;
extern volatile uint32_t pipa_audio_iv2ch_active;
extern volatile int pipa_audio_error;

// Weak-linked optional AW88261 ACF tuning blob (staged from .cache/firmware/audio/aw882xx_acf.bin).
extern const uint8_t pipa_audio_acf_fw[] __attribute__((weak_import));
extern const uint32_t pipa_audio_acf_size __attribute__((weak_import));

// Staged entry point invoked from LegacyDisplayProbe.cpp's late probe (boot arg: pipa-audio=<0..5>).
void pipa_audio_probe(void);

// Amplifiers by command, for test images: "setup", "status", "clock", "on" (steps: eighths of a dB of attenuation), "off".
int pipa_audio_amps(const char *verb, uint32_t steps);
void pipa_audio_line(int running);
void pipa_audio_line_poll(uint64_t now_ms);   // from the sound thread while the line runs

// Notify whether TERTIARY_TDM_TX_0 IV2CH feedback capture is active (unlocks volume cap above -12 dB safely).
int pipa_audio_set_iv2ch_active(int active);

// Runtime master volume (0..100% or -480..0 tenths of dB) and mute controls across all active AW88261 amps.
int pipa_audio_set_volume_percent(unsigned percent);
int pipa_audio_set_volume_db_tenths(int32_t db_tenths);
int pipa_audio_set_mute(int muted);

// Observe outgoing 16-bit PCM frames for silence auto-mute protection & peak telemetry.
int pipa_audio_observe_pcm16(const int16_t *samples, size_t frames, unsigned channels);

#ifdef __cplusplus
}

#ifdef KERNEL
#include <IOKit/IOService.h>

#if defined(__has_include)
#if __has_include(<IOKit/audio/IOAudioDevice.h>) && __has_include(<IOKit/audio/IOAudioEngine.h>)
#define PIPA_HAVE_IOAUDIO_FAMILY 1
#include <IOKit/audio/IOAudioDevice.h>
#include <IOKit/audio/IOAudioEngine.h>
#include <IOKit/audio/IOAudioStream.h>
#include <IOKit/audio/IOAudioLevelControl.h>
#include <IOKit/audio/IOAudioToggleControl.h>
#endif
#endif

#if defined(PIPA_HAVE_IOAUDIO_FAMILY)
class PipaAudioEngine : public IOAudioEngine {
    OSDeclareDefaultStructors(PipaAudioEngine)

    void *sampleBuf = nullptr;
    size_t sampleBufBytes = 0;

public:
    bool initHardware(IOService *provider) override;
    void free(void) override;
    IOReturn performAudioEngineStart(void) override;
    IOReturn performAudioEngineStop(void) override;
    UInt32 getCurrentSampleFrame(void) override;
    IOReturn performFormatChange(IOAudioStream *audioStream, const IOAudioStreamFormat *newFormat,
                                 const IOAudioSampleRate *newSampleRate) override;
};

class PipaAudioDevice : public IOAudioDevice {
    OSDeclareDefaultStructors(PipaAudioDevice)

public:
    bool initHardware(IOService *provider) override;
    static IOReturn volumeChangeHandler(OSObject *target, IOAudioControl *volumeControl,
                                        SInt32 oldValue, SInt32 newValue);
    static IOReturn muteChangeHandler(OSObject *target, IOAudioControl *muteControl,
                                      SInt32 oldValue, SInt32 newValue);
};
#else
// Lightweight CoreAudio / IOAudio2-compatible IOKit bridge when macOS IOAudioFamily headers are not in the XNU SDK.
class PipaAudioEngine : public IOService {
    OSDeclareDefaultStructors(PipaAudioEngine)

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    IOReturn setStreaming(bool active);
};

class PipaAudioDevice : public IOService {
    OSDeclareDefaultStructors(PipaAudioDevice)

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    IOReturn setProperties(OSObject *properties) override;
    void publishTelemetry(void);
};
#endif
#endif
#endif

#endif
