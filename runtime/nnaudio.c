/* nn::audio (AudioOut: raw PCM output) on Windows waveOut, and nn::codec::HardwareOpusDecoder.
 *
 * What the game does (read off its code, addresses are guest addresses):
 *   0x710373ec20  InitializeAudioOutParameter(&p); p.sampleRate (u32 at +0) = 48000; p.channelCount (u16 at +4) = n;
 *                 OpenDefaultAudioOut(&audioOut 0x7106dd48a8, &systemEvent 0x7106dd4860, p) -> Result (0 = ok);
 *                 then GetAudioOutChannelCount / SampleRate / SampleFormat. The format's value is ignored: the
 *                 mixer always writes 16-bit signed samples (0x710398b0fc: float * 32767 -> strh).
 *                 It allocates N buffers (N at 0x7106dd489c, clamped to 2..16) of 512 frames
 *                 (512 * channels * 2 bytes, capacity rounded up to 4 KB) and for each calls
 *                 SetAudioOutBufferInfo(buf, data, capacity, dataSize) and AppendAudioOutBuffer.
 *                 The AudioOutBuffer array has a stride of 0x28 bytes.
 *   0x7103987890  thread "nus3::audio update": StartAudioOut, then forever:
 *                 b = GetReleasedAudioOutBuffer(); if null: TimedWaitSystemEvent(0x7106dd4860, 32 ms) and retry;
 *                 else mix 512 frames into GetAudioOutBufferDataPointer(b) and AppendAudioOutBuffer(b).
 *                 The event is waited on at the SystemEvent's own address, so SystemEventType is its first member.
 *                 On shutdown: StopAudioOut, CloseAudioOut, GetAudioOutBufferDataPointer of every buffer to free it.
 *   0x710373f8b0  AcquireAudioDeviceNotificationForOutput(&event); a thread "AudioDeviceChange" waits on it and
 *                 calls GetActiveAudioDeviceName(char name[0x100]) (used with strcpy/strlen: a C string).
 *   0x71022bca24  SetAudioDeviceOutputVolume(name, volume): "AudioTvOutput" 1.0, "AudioStereoJackOutput" 1.4,
 *                 "AudioBuiltInSpeakerOutput" 2.0, "AudioUsbDeviceOutput" 1.0.
 *
 * AudioOutBuffer is only touched through these functions, so the field order inside its 0x28 bytes is ours
 * (the same as in the public SDK headers): +0 next, +8 data, +0x10 capacity, +0x18 data size, +0x20 data offset.
 *
 * Host side: every appended buffer is copied (6 channels are mixed down to stereo) and handed to waveOut at once.
 * A buffer is "released" when the device has finished playing its copy, in the order it was appended; the
 * guest's event is signalled then. Without an output device the buffers are released by the clock instead.
 *
 * Environment: SSBU_WAV=<file>          write the first 30 s of what is played to a WAV file
 *              SSBU_AUDIO_CHANNELS=6    grant 6 channels when the game asks for them (default: stereo, the game
 *                                       then does its own mix-down, as on a console set to stereo output)
 *              SSBU_AUDIO_LOG=1         print the statistics every second instead of every 10 s
 *              SSBU_AUDIO_MUTE=1        no host device (clock-driven)
 *              SSBU_AUDIO_TONE=1        add a quiet 440 Hz test tone to the first second (checks the host path)
 *              SSBU_OPUS_DLL=<file>     libopus DLL for the Opus decoder (default libopus-0.dll, then MSYS2's)
 *
 * HardwareOpusDecoder: the game only imports the constructor; everything else goes through the object's
 * virtual table (0x71039937b8 and following): +0x00 destructor, +0x10 GetWorkBufferSize(sampleRate, channels),
 * +0x20 Initialize(sampleRate, channels, buffer, size) -> 0 = ok, +0x28 Finalize,
 * +0x48 DecodeInterleaved(size_t *consumed, int *sampleCount, int16_t *out, size_t outBytes, in, inBytes) -> 0 = ok.
 * Each input packet starts with an 8-byte header (big-endian u32 payload length, u32 final range) as in the
 * public descriptions of the console's Opus service. Decoding is done by libopus, loaded at run time; without
 * it the decoder produces silence. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <windows.h>
#include <mmsystem.h>
#include "runtime.h"
#include "hostrt.h"

#define A0 (c->x[0])
#define A1 (c->x[1])
#define A2 (c->x[2])
#define A3 (c->x[3])
#define A4 (c->x[4])
#define A5 (c->x[5])
#define A6 (c->x[6])
#define RET(v) (c->x[0] = (uint64_t)(v))

void os_init_event(uint64_t key, int autoclear);     /* os_threads.c */
void os_signal_event(uint64_t key);

/* ---------------------------------------------------------------- AudioOut */
#define BUF_NEXT 0x00
#define BUF_DATA 0x08
#define BUF_CAPACITY 0x10
#define BUF_SIZE 0x18
#define BUF_OFFSET 0x20
#define SAMPLE_FORMAT_PCM16 2                         /* nn::audio::SampleFormat_PcmInt16 */
#define SLOTS 64                                      /* more than the game's maximum of 16 buffers */
#define WAV_SECONDS 30

typedef struct {
    WAVEHDR hdr;
    int16_t *pcm;                                     /* host copy, stereo */
    size_t capacity;                                  /* bytes allocated for pcm */
    uint64_t guest;                                   /* the guest's AudioOutBuffer */
    LONGLONG due;                                     /* clock-driven mode: when it has been "played" */
    unsigned frames;
    int prepared;
} Slot;

static CRITICAL_SECTION g_lock;
static uint64_t g_audio_out, g_event, g_device_event;
static int g_rate = 48000, g_channels = 2, g_open, g_started;
static HWAVEOUT g_wave;
static HANDLE g_wake;
static Slot g_slots[SLOTS];
static unsigned g_head, g_tail;                       /* playing queue: slots head..tail-1 (mod SLOTS) */
static uint64_t g_released[SLOTS];
static unsigned g_rel_head, g_rel_tail;
static LARGE_INTEGER g_freq;
static LONGLONG g_clock_due;
static float g_volume = 1.0f;                         /* output volume of the active device */
static int g_host_percent = -1;                      /* U1: the host volume set at open (0..100), -1 before; nnaudio_set_volume changes it */
static const char g_device_name[] = "AudioTvOutput";
/* statistics, protected by g_lock */
static unsigned long long g_total_appended, g_total_released, g_total_dropped, g_nonsilent_seconds;
static unsigned g_sec_appended, g_sec_released, g_sec_peak, g_sec_polls, g_sec_empty;
/* Underruns (bounded round 2026-10-09): the device played every buffer it had while the output was started, i.e. the
 * game did not append the next one in time; the listener hears a gap until the next AppendAudioOutBuffer. Counted from
 * the first buffer with sound on (before it the game's mixer may legitimately idle). audio_report prints them. */
static unsigned long long g_underruns, g_underrun_ticks, g_underrun_longest;
static LONGLONG g_empty_since;
static unsigned g_queue_max;
/* A second, stricter measure: at an append, the DEVICE's own play position (waveOutGetPosition, samples) had already
 * reached the end of everything handed to it: the output really ran out of samples (waveOut marks a buffer "done" when
 * its own pipeline has taken it, which can be earlier than the moment it is heard). */
static unsigned long long g_frames_submitted, g_starved;
static FILE *g_wav;
static int g_tone_left, g_heard;
static unsigned long long g_tone_phase;
static unsigned long long g_wav_bytes;

static LONGLONG now_ticks(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }

static void wav_header(void) {
    unsigned char h[44];
    uint32_t data = (uint32_t)g_wav_bytes, riff = data + 36, rate = (uint32_t)g_rate, bytes_per_sec = rate * 4;
    uint16_t fmt = 1, ch = 2, align = 4, bits = 16;
    uint32_t fmt_size = 16;
    memcpy(h, "RIFF", 4); memcpy(h + 4, &riff, 4); memcpy(h + 8, "WAVEfmt ", 8); memcpy(h + 16, &fmt_size, 4);
    memcpy(h + 20, &fmt, 2); memcpy(h + 22, &ch, 2); memcpy(h + 24, &rate, 4); memcpy(h + 28, &bytes_per_sec, 4);
    memcpy(h + 32, &align, 2); memcpy(h + 34, &bits, 2); memcpy(h + 36, "data", 4); memcpy(h + 40, &data, 4);
    fseek(g_wav, 0, SEEK_SET);
    fwrite(h, 1, sizeof h, g_wav);
    fseek(g_wav, 0, SEEK_END);
    fflush(g_wav);
}

static int16_t sat16(int v) { return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

/* Copies a guest buffer to host stereo samples; returns the number of frames and the peak amplitude. */
static unsigned convert(Slot *s, const int16_t *in, size_t bytes, unsigned *peak_out) {
    unsigned frames = (unsigned)(bytes / (2u * (unsigned)g_channels)), peak = 0;
    size_t need = (size_t)frames * 4;
    if (need > s->capacity || !s->pcm) {
        free(s->pcm);
        s->capacity = need < 4096 ? 4096 : need;
        s->pcm = malloc(s->capacity);
    }
    int16_t *out = s->pcm;
    for (unsigned i = 0; i < frames; i++) {
        float l, r;
        if (g_channels == 6) {                        /* FL FR FC LFE RL RR */
            const int16_t *p = in + (size_t)i * 6;
            l = p[0] + 0.707f * p[2] + 0.251f * p[3] + 0.707f * p[4];
            r = p[1] + 0.707f * p[2] + 0.251f * p[3] + 0.707f * p[5];
        } else if (g_channels == 1) {
            l = r = in[i];
        } else {
            const int16_t *p = in + (size_t)i * (unsigned)g_channels;
            l = p[0];
            r = p[1];
        }
        int li = (int)(l * g_volume), ri = (int)(r * g_volume);
        out[i * 2] = sat16(li);
        out[i * 2 + 1] = sat16(ri);
        unsigned a = (unsigned)abs(out[i * 2]), b = (unsigned)abs(out[i * 2 + 1]);
        if (a > peak) peak = a;
        if (b > peak) peak = b;
    }
    *peak_out = peak;
    return frames;
}

/* SSBU_AUDIO_TONE: a quiet 440 Hz tone over the first second, to check the host output path by ear. */
static unsigned add_tone(int16_t *pcm, unsigned frames, unsigned peak) {
    for (unsigned i = 0; i < frames; i++, g_tone_phase++) {
        int v = (int)(3000.0 * sin(6.283185307179586 * 440.0 * (double)g_tone_phase / g_rate));
        for (int k = 0; k < 2; k++) {
            pcm[i * 2 + k] = sat16(pcm[i * 2 + k] + v);
            unsigned a = (unsigned)abs(pcm[i * 2 + k]);
            if (a > peak) peak = a;
        }
    }
    return peak;
}

/* Moves the buffers that have finished playing to the released list. Returns how many. Caller holds g_lock. */
static int collect_finished(int everything) {
    int n = 0;
    LONGLONG now = now_ticks();
    while (g_head != g_tail) {
        Slot *s = &g_slots[g_head % SLOTS];
        if (!everything) {
            if (s->prepared) { if (!(s->hdr.dwFlags & WHDR_DONE)) break; }
            else if (!g_started || now < s->due) break;
        }
        if (s->prepared) { waveOutUnprepareHeader(g_wave, &s->hdr, sizeof s->hdr); s->prepared = 0; }
        g_released[g_rel_tail++ % SLOTS] = s->guest;
        g_head++;
        g_total_released++;
        g_sec_released++;
        n++;
    }
    if (n && !everything && g_head == g_tail && g_started && g_heard && !g_empty_since) { g_underruns++; g_empty_since = now; }
    return n;
}

static volatile LONG g_device_changes;
static volatile LONGLONG g_device_change_at;
static void reopen_after_device_change(void);

static DWORD WINAPI audio_thread(LPVOID arg) {
    (void)arg;
    LONG device_seen = 0;
    LONGLONG next_report = now_ticks() + g_freq.QuadPart;
    unsigned seconds = 0;
    int every_second = getenv("SSBU_AUDIO_LOG") != NULL;
    unsigned acc_appended = 0, acc_released = 0, acc_peak = 0, acc_polls = 0, acc_empty = 0;
    for (;;) {
        WaitForSingleObject(g_wake, 2);
        /* (2026-12-08, GLOW_ON: "the sound goes away") the Windows default output changed mid-session (Bluetooth headphones
         * switching to their headset profile when a call app opens the mic, headphones plugged or unplugged): the waveOut
         * stream opened at the start stays on the old output and nothing is heard. Reopened on the new default once the
         * changes settle (0.5 s after the last one). */
        LONG dc = g_device_changes;
        if (dc != device_seen && now_ticks() - g_device_change_at > g_freq.QuadPart / 2) { device_seen = dc; reopen_after_device_change(); }
        EnterCriticalSection(&g_lock);
        int n = g_open ? collect_finished(0) : 0;
        uint64_t ev = g_event;
        LONGLONG now = now_ticks();
        int report = 0;
        unsigned queued = g_tail - g_head;
        if (now >= next_report) {
            next_report += g_freq.QuadPart;
            seconds++;
            if (g_sec_peak) g_nonsilent_seconds++;
            acc_appended += g_sec_appended; acc_released += g_sec_released; acc_polls += g_sec_polls; acc_empty += g_sec_empty;
            if (g_sec_peak > acc_peak) acc_peak = g_sec_peak;
            g_sec_appended = g_sec_released = g_sec_peak = g_sec_polls = g_sec_empty = 0;
            if (g_wav) wav_header();
            report = g_open && (every_second || seconds % 10 == 0);
        }
        LeaveCriticalSection(&g_lock);
        if (n && ev) os_signal_event(ev);
        if (report) {
            printf("nn::audio: t=%us appended %u released %u polls %u (empty %u) queued %u peak %u, total %llu buffers, %llu s with sound\n",
                   seconds, acc_appended, acc_released, acc_polls, acc_empty, queued, acc_peak, g_total_appended, g_nonsilent_seconds);
            fflush(stdout);
            acc_appended = acc_released = acc_peak = acc_polls = acc_empty = 0;
        }
    }
}

static void audio_InitializeAudioOutParameter(Ctx *c) {   /* (AudioOutParameter *): u32 sampleRate, u16 channelCount, u16 reserved */
    wr32(A0, 0);
    wr16(A0 + 4, 0);
    wr16(A0 + 6, 0);
}

static void audio_OpenDefaultAudioOut(Ctx *c) {       /* (AudioOut *, nn::os::SystemEvent *, const AudioOutParameter &) -> Result */
    unsigned want_rate = rd32(A2), want_channels = rd16(A2 + 4);
    EnterCriticalSection(&g_lock);
    g_audio_out = A0;
    g_event = A1;
    g_rate = want_rate ? (int)want_rate : 48000;
    const char *env = getenv("SSBU_AUDIO_CHANNELS");
    g_channels = want_channels == 6 && env && atoi(env) == 6 ? 6 : 2;
    g_head = g_tail = g_rel_head = g_rel_tail = 0;
    g_frames_submitted = 0;
    g_started = 0;
    g_clock_due = 0;
    os_init_event(g_event, 1);
    g_wave = NULL;
    if (!getenv("SSBU_AUDIO_MUTE")) {
        WAVEFORMATEX f;
        memset(&f, 0, sizeof f);
        f.wFormatTag = WAVE_FORMAT_PCM;
        f.nChannels = 2;
        f.nSamplesPerSec = (DWORD)g_rate;
        f.wBitsPerSample = 16;
        f.nBlockAlign = 4;
        f.nAvgBytesPerSec = (DWORD)g_rate * 4;
        MMRESULT r = waveOutOpen(&g_wave, WAVE_MAPPER, &f, (DWORD_PTR)g_wake, 0, CALLBACK_EVENT);
        if (r != MMSYSERR_NOERROR) { g_wave = NULL; printf("nn::audio: waveOutOpen failed (%u): no sound, buffers are released by the clock\n", (unsigned)r); }
        else {
            waveOutPause(g_wave);                     /* nothing plays before StartAudioOut */
            /* Test copies are silent: only the copies a person plays (ssbu_native.exe, ssbu_user.exe) are audible,
             * like the window rule in display.c. The device stays open, so timing is the same as with sound.
             * SSBU_VOLUME=<0..100> overrides either way. */
            char exe[MAX_PATH] = "";
            GetModuleFileNameA(NULL, exe, sizeof exe);
            const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe, *vol = getenv("SSBU_VOLUME");
            int gfx_volume(void);                     /* U1: graphics.ini volume = auto | 0..100, for the copies a person plays only (gfx_options.c) */
#ifdef _WIN32
            int person = !_stricmp(base, "ssbu_native.exe") || !_stricmp(base, "ssbu_user.exe") || !_stricmp(base, "ssbu_native_rb.exe");   /* (_rb: the rollback pair) */
#else
            if (strrchr(base, '/')) base = strrchr(base, '/') + 1;
            int person = !strcmp(base, "ssbu_native") || !strcmp(base, "ssbu_user");      /* Linux build: no ".exe" */
#endif
            int percent = vol ? atoi(vol) : person ? (gfx_volume() >= 0 ? gfx_volume() : 100) : 0;
            if (percent < 0) percent = 0;
            if (percent > 100) percent = 100;
            DWORD level = (DWORD)(0xffff * percent / 100);
            waveOutSetVolume(g_wave, level | level << 16);
            g_host_percent = percent;
            printf("nn::audio: host volume %d%%%s\n", percent, percent ? "" : " (test copy: silent; SSBU_VOLUME=<0..100> to change)");
        }
    }
    const char *wav = getenv("SSBU_WAV");
    if (wav && !g_wav) {
        g_wav = fopen(wav, "wb");
        g_wav_bytes = 0;
        if (g_wav) wav_header();
    }
    g_tone_left = getenv("SSBU_AUDIO_TONE") ? g_rate / 512 : 0;
    g_open = 1;
    LeaveCriticalSection(&g_lock);
    printf("nn::audio: OpenDefaultAudioOut: game asks %u Hz, %u channels -> %d Hz, %d channels, 16-bit, %s\n",
           want_rate, want_channels, g_rate, g_channels, g_wave ? "waveOut device open" : "no host device");
    RET(0);
}

static void audio_GetAudioOutChannelCount(Ctx *c) { RET(g_channels); }
static void audio_GetAudioOutSampleRate(Ctx *c) { RET(g_rate); }
static void audio_GetAudioOutSampleFormat(Ctx *c) { RET(SAMPLE_FORMAT_PCM16); }

static void audio_SetAudioOutBufferInfo(Ctx *c) {     /* (AudioOutBuffer *, void *data, size_t capacity, size_t dataSize) */
    wr64(A0 + BUF_NEXT, 0);
    wr64(A0 + BUF_DATA, A1);
    wr64(A0 + BUF_CAPACITY, A2);
    wr64(A0 + BUF_SIZE, A3);
    wr64(A0 + BUF_OFFSET, 0);
}

static void audio_GetAudioOutBufferDataPointer(Ctx *c) { RET(rd64(A0 + BUF_DATA)); }

static void audio_AppendAudioOutBuffer(Ctx *c) {      /* (AudioOut *, AudioOutBuffer *) -> bool */
    uint64_t buf = A1, data = rd64(buf + BUF_DATA), size = rd64(buf + BUF_SIZE);
    int ok = 0;
    EnterCriticalSection(&g_lock);
    if (g_open && g_tail - g_head < SLOTS && data && size) {
        Slot *s = &g_slots[g_tail % SLOTS];
        unsigned peak = 0;
        unsigned frames = convert(s, (const int16_t *)(uintptr_t)data, (size_t)size, &peak);
        s->guest = buf;
        s->frames = frames;
        s->prepared = 0;
        if (g_tone_left > 0) { g_tone_left--; peak = add_tone(s->pcm, frames, peak); }
        if (peak && !g_heard) { g_heard = 1; printf("nn::audio: first buffer with sound (buffer %llu, peak %u)\n", g_total_appended, peak); }
        {   /* TEST ONLY, SSBU_AUDIO_HASH=<file> (round "four players"): one line per buffer the game hands to the device:
             * index, frames, peak, FNV-1a 64 of the game's own samples (before our stereo copy). Compares the mixer's output
             * of two builds (tests\p15_pcm_compare.py). One getenv at the first buffer; nothing without the variable. */
            static FILE *hf; static int tried;
            if (!tried) { const char *hp = getenv("SSBU_AUDIO_HASH"); tried = 1; if (hp && *hp) hf = fopen(hp, "w"); }
            if (hf) {
                uint64_t h = 0xcbf29ce484222325ULL;
                const uint8_t *pb = (const uint8_t *)(uintptr_t)data;
                for (uint64_t i = 0; i < size; i++) { h ^= pb[i]; h *= 0x100000001b3ULL; }
                fprintf(hf, "%llu %u %u %016llx\n", g_total_appended, frames, peak, (unsigned long long)h);
                if ((g_total_appended & 63) == 0) fflush(hf);
            }
        }
        if (g_wav && g_wav_bytes < (unsigned long long)WAV_SECONDS * (unsigned)g_rate * 4) {
            fwrite(s->pcm, 4, frames, g_wav);
            g_wav_bytes += (unsigned long long)frames * 4;
        }
        if (g_wave) {
            if (g_started && g_heard && g_frames_submitted) {
                MMTIME mt;
                memset(&mt, 0, sizeof mt);
                mt.wType = TIME_SAMPLES;
                if (waveOutGetPosition(g_wave, &mt, sizeof mt) == MMSYSERR_NOERROR && mt.wType == TIME_SAMPLES && (unsigned long long)mt.u.sample >= g_frames_submitted) g_starved++;
            }
            g_frames_submitted += frames;
            memset(&s->hdr, 0, sizeof s->hdr);
            s->hdr.lpData = (LPSTR)s->pcm;
            s->hdr.dwBufferLength = frames * 4;
            if (waveOutPrepareHeader(g_wave, &s->hdr, sizeof s->hdr) == MMSYSERR_NOERROR) {
                if (waveOutWrite(g_wave, &s->hdr, sizeof s->hdr) == MMSYSERR_NOERROR) s->prepared = 1;
                else waveOutUnprepareHeader(g_wave, &s->hdr, sizeof s->hdr);
            }
        }
        if (!s->prepared) {                           /* clock-driven: one buffer after the other in real time */
            LONGLONG now = now_ticks();
            if (g_clock_due < now) g_clock_due = now;
            g_clock_due += (LONGLONG)frames * g_freq.QuadPart / g_rate;
            s->due = g_clock_due;
        }
        g_tail++;
        if (g_empty_since) {
            unsigned long long gap = (unsigned long long)(now_ticks() - g_empty_since);
            g_underrun_ticks += gap; if (gap > g_underrun_longest) g_underrun_longest = gap;
            g_empty_since = 0;
        }
        if (g_tail - g_head > g_queue_max) g_queue_max = g_tail - g_head;
        g_total_appended++;
        g_sec_appended++;
        if (peak > g_sec_peak) g_sec_peak = peak;
        ok = 1;
    } else {
        g_total_dropped++;
    }
    LeaveCriticalSection(&g_lock);
    RET(ok);
}

/* End-of-run line (hostrt.c report_and_exit): what the output path did in this run. */
void audio_report(FILE *out) {
    if (!g_total_appended) return;
    double f = g_freq.QuadPart ? (double)g_freq.QuadPart : 1.0;
    fprintf(out, "nn::audio: %d Hz, %d channels granted, 16-bit; %llu buffers appended, %llu released, %llu refused; deepest queue %u buffers; "
                 "underruns (device ran dry while started, after the first sound): %llu, %.1f ms in all, longest %.1f ms; %llu s with sound\n",
            g_rate, g_channels, g_total_appended, g_total_released, g_total_dropped, g_queue_max,
            g_underruns, (double)g_underrun_ticks * 1000.0 / f, (double)g_underrun_longest * 1000.0 / f, g_nonsilent_seconds);
    fprintf(out, "nn::audio: appends that found the device's own play position at the end of everything submitted (the output had no samples left): %llu of %llu\n", g_starved, g_total_appended);
}

static void audio_StartAudioOut(Ctx *c) {             /* (AudioOut *) -> Result */
    EnterCriticalSection(&g_lock);
    if (g_open && !g_started) {
        g_started = 1;
        g_clock_due = now_ticks();                    /* clock-driven buffers queued before the start begin now */
        for (unsigned i = g_head; i != g_tail; i++) {
            Slot *s = &g_slots[i % SLOTS];
            g_clock_due += (LONGLONG)s->frames * g_freq.QuadPart / g_rate;
            s->due = g_clock_due;
        }
        if (g_wave) waveOutRestart(g_wave);
    }
    LeaveCriticalSection(&g_lock);
    printf("nn::audio: StartAudioOut (%llu buffers queued)\n", g_total_appended - g_total_released);
    RET(0);
}

/* (2026-11-01) Rollback fights with sound (F1 > Gameplay > Sound in online fights): the snapshot ring takes the state of the
 * frame only with every guest thread at a wait, and "nus3::audio update" mixes 3-6 ms of every 16.7 ms frame: a capture found
 * it mixing at a third of the frames and waited for it (a friend's log: 1434 captures waited, 7.8 s in a fight; 48 fps instead
 * of 57). While the gate is on, the thread gets a buffer only against a credit, which the ring gives right after each capture
 * of a real pass (rollback_audio_grant): it mixes right after the capture and is back at its wait (TimedWaitSystemEvent, the
 * only wait of its loop) long before the next one. Between buffers it holds none, so a load that puts it back at that wait
 * leaves it consistent with this side (the buffers it handed over are played; the ones released wait here). Off (-1) = as before. */
static volatile LONG g_credit = -1;
#define CREDIT_MAX 3
#define CREDIT_STALE_MS 100                               /* no capture gave credit for this long (the ring went off, a long stall): the mixer runs freely */
static long long g_gate_refused, g_gate_given, g_gate_stale;
static LONGLONG g_grant_at;
void nnaudio_gate(int on) {
    EnterCriticalSection(&g_lock);
    LONG was = g_credit;
    if ((was >= 0) == (on != 0)) { LeaveCriticalSection(&g_lock); return; }
    g_credit = on ? 0 : -1;
    g_grant_at = now_ticks();
    uint64_t ev = g_event;
    LeaveCriticalSection(&g_lock);
    printf("nn::audio: rollback sound gate %s\n", on ? "ON (the mixer runs right after each capture)" : "off");
    if (!on) printf("nn::audio: rollback sound gate: %lld buffers given, %lld asks refused (no credit), %lld given with no capture for %d ms, in the fight\n", g_gate_given, g_gate_refused, g_gate_stale, CREDIT_STALE_MS);
    g_gate_given = g_gate_refused = g_gate_stale = 0;
    fflush(stdout);
    if (!on && ev) os_signal_event(ev);                   /* the mixer goes on at once */
}
void nnaudio_grant(int n) {                               /* snapshot_ring.c, after a capture of a real pass */
    EnterCriticalSection(&g_lock);
    int wake = g_credit >= 0;
    if (wake) { g_credit += n; if (g_credit > CREDIT_MAX) g_credit = CREDIT_MAX; g_grant_at = now_ticks(); }
    uint64_t ev = g_event;
    LeaveCriticalSection(&g_lock);
    if (wake && ev) os_signal_event(ev);                  /* wakes the mixer from its TimedWaitSystemEvent */
}

static void audio_GetReleasedAudioOutBuffer(Ctx *c) { /* (AudioOut *) -> AudioOutBuffer * or null */
    uint64_t r = 0;
    EnterCriticalSection(&g_lock);
    if (g_open) collect_finished(0);
    int stale = g_credit == 0 && (now_ticks() - g_grant_at) * 1000 > (LONGLONG)CREDIT_STALE_MS * g_freq.QuadPart;
    if (g_credit == 0 && !stale) { if (g_rel_head != g_rel_tail) g_gate_refused++; }      /* gate on, no credit: "none released" (it waits) */
    else if (g_rel_head != g_rel_tail) { r = g_released[g_rel_head++ % SLOTS]; if (g_credit > 0) { g_credit--; g_gate_given++; } else if (stale) g_gate_stale++; }
    g_sec_polls++;
    if (!r) g_sec_empty++;
    LeaveCriticalSection(&g_lock);
    RET(r);
}

static void audio_StopAudioOut(Ctx *c) {              /* (AudioOut *): everything queued becomes released */
    EnterCriticalSection(&g_lock);
    HWAVEOUT w = g_wave;
    LeaveCriticalSection(&g_lock);
    if (w) waveOutReset(w);                           /* marks every queued header as done */
    g_frames_submitted = 0;                           /* waveOutReset also sets the device position back to 0 */
    EnterCriticalSection(&g_lock);
    if (g_open) collect_finished(1);
    g_started = 0;
    if (g_wave) waveOutPause(g_wave);
    uint64_t ev = g_event;
    LeaveCriticalSection(&g_lock);
    if (ev) os_signal_event(ev);
    printf("nn::audio: StopAudioOut\n");
}

static void audio_CloseAudioOut(Ctx *c) {             /* (AudioOut *) */
    EnterCriticalSection(&g_lock);
    HWAVEOUT w = g_wave;
    LeaveCriticalSection(&g_lock);
    if (w) waveOutReset(w);
    EnterCriticalSection(&g_lock);
    if (g_open) collect_finished(1);
    g_open = g_started = 0;
    g_wave = NULL;
    g_event = 0;
    if (g_wav) wav_header();
    LeaveCriticalSection(&g_lock);
    if (w) waveOutClose(w);
    printf("nn::audio: CloseAudioOut (%llu buffers appended, %llu released)\n", g_total_appended, g_total_released);
}

/* (2026-12-08) audio thread: the output device changed: what was queued is released to the game (a moment of sound is
 * lost), the waveOut stream is closed and opened again on WAVE_MAPPER (the new default), same format, volume and state. */
static void reopen_after_device_change(void) {
    EnterCriticalSection(&g_lock);
    HWAVEOUT w = g_wave;
    if (!g_open || !w) { LeaveCriticalSection(&g_lock); return; }
    waveOutReset(w);                                  /* every queued header done (no callback: CALLBACK_EVENT) */
    collect_finished(1);
    g_frames_submitted = 0;
    waveOutClose(w);
    WAVEFORMATEX f;
    memset(&f, 0, sizeof f);
    f.wFormatTag = WAVE_FORMAT_PCM;
    f.nChannels = 2;
    f.nSamplesPerSec = (DWORD)g_rate;
    f.wBitsPerSample = 16;
    f.nBlockAlign = 4;
    f.nAvgBytesPerSec = (DWORD)g_rate * 4;
    HWAVEOUT nw = NULL;
    MMRESULT r = waveOutOpen(&nw, WAVE_MAPPER, &f, (DWORD_PTR)g_wake, 0, CALLBACK_EVENT);
    if (r == MMSYSERR_NOERROR) {
        if (!g_started) waveOutPause(nw);
        int percent = g_host_percent < 0 ? 100 : g_host_percent;
        DWORD level = (DWORD)(0xffff * percent / 100);
        waveOutSetVolume(nw, level | level << 16);
        g_wave = nw;
    } else {
        g_wave = NULL;                                /* no output now: buffers go by the clock, as with no device */
        g_clock_due = now_ticks();
    }
    uint64_t ev = g_event;
    LeaveCriticalSection(&g_lock);
    if (ev) os_signal_event(ev);
    if (r == MMSYSERR_NOERROR) printf("nn::audio: output reopened on the new Windows default device (volume %d%%)\n", g_host_percent);
    else printf("nn::audio: the output could not be reopened after the device change (%u): no sound\n", (unsigned)r);
    fflush(stdout);
}

/* ---------------------------------------------------------------- audio device */
/* [sdk] 0x990f0 AcquireAudioDeviceNotificationForOutput(SystemEvent *): a second call returns 0x499 (module 153,
 * description 2; flag byte 0xc5efa2); otherwise it asks the audio device service for its output event
 * (slot +0x78 = QueryAudioDeviceOutputEvent, any failure aborts) and attaches the handle with
 * nn::os::AttachReadableHandleToSystemEvent(event, handle, managed, clear mode 1 = auto clear); Result 0.
 * The service side (not in the dump), after [doc] suyu audio/audio_device.cpp: the event is signalled when the
 * service object is created, i.e. it arrives signalled, and again whenever the output device changes.
 * Here: the output device is the Windows default render endpoint; IMMNotificationClient::OnDefaultDeviceChanged
 * (render, console role) signals the event. */
#ifdef _WIN32
typedef struct NotifyClient { const void *const *vtbl; } NotifyClient;
typedef struct { const void *const *vtbl; } ComObj;
static const GUID k_clsid_enumerator = {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
static const GUID k_iid_enumerator = {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
static const GUID k_iid_notify = {0x7991eec9, 0x7e89, 0x4d85, {0x83, 0x90, 0x6c, 0x70, 0x3c, 0xec, 0x60, 0xc0}};
static const GUID k_iid_unknown = {0, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
#endif
static volatile LONG g_device_acquired;
#ifdef _WIN32
static HRESULT STDMETHODCALLTYPE nc_query(NotifyClient *self, const GUID *iid, void **out) {
    if (!memcmp(iid, &k_iid_notify, sizeof *iid) || !memcmp(iid, &k_iid_unknown, sizeof *iid)) { *out = self; return S_OK; }
    *out = NULL; return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE nc_ref(NotifyClient *self) { (void)self; return 1; }      /* static object */
static HRESULT STDMETHODCALLTYPE nc_state(NotifyClient *self, const WCHAR *id, DWORD state) { (void)self; (void)id; (void)state; return S_OK; }
static HRESULT STDMETHODCALLTYPE nc_id(NotifyClient *self, const WCHAR *id) { (void)self; (void)id; return S_OK; }
static HRESULT STDMETHODCALLTYPE nc_default(NotifyClient *self, int flow, int role, const WCHAR *id) {
    (void)self; (void)id;
    if (flow == 0 && role == 0) {                             /* eRender, eConsole */
        g_device_change_at = now_ticks();
        InterlockedIncrement(&g_device_changes);
        printf("nn::audio: the Windows default output device changed: device notification signalled\n");
        if (g_device_event) os_signal_event(g_device_event);
    }
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE nc_prop(NotifyClient *self, const WCHAR *id, PROPERTYKEY key) { (void)self; (void)id; (void)key; return S_OK; }
static const void *const g_nc_vtbl[] = {nc_query, nc_ref, nc_ref, nc_state, nc_id, nc_id, nc_default, nc_prop};   /* IUnknown, OnDeviceStateChanged, OnDeviceAdded, OnDeviceRemoved, OnDefaultDeviceChanged, OnPropertyValueChanged */
static NotifyClient g_nc = {g_nc_vtbl};
static DWORD WINAPI device_watch_thread(void *arg) {
    ComObj *en = NULL;
    (void)arg;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    HRESULT hr = CoCreateInstance(&k_clsid_enumerator, NULL, CLSCTX_ALL, &k_iid_enumerator, (void **)&en);
    if (SUCCEEDED(hr) && en) {
        /* IMMDeviceEnumerator: slot 6 = RegisterEndpointNotificationCallback(IMMNotificationClient *) */
        hr = ((HRESULT (STDMETHODCALLTYPE *)(ComObj *, NotifyClient *))en->vtbl[6])(en, &g_nc);
    }
    if (FAILED(hr)) printf("nn::audio: the Windows device notification is not available (0x%08lx): output device changes are not reported\n", (unsigned long)hr);
    Sleep(INFINITE);                                          /* keeps the apartment and the registration alive */
    return 0;
}
#else
static DWORD WINAPI device_watch_thread(void *arg) { (void)arg; (void)g_device_changes; return 0; }     /* Linux build: device changes are not reported */
#endif
#define AUDIO_DEVICE_NOTIFICATION_ALREADY_ACQUIRED 0x499u
static void audio_AcquireAudioDeviceNotificationForOutput(Ctx *c) {   /* (nn::os::SystemEvent *) -> Result */
    if (InterlockedCompareExchange(&g_device_acquired, 1, 0) != 0) { RET(AUDIO_DEVICE_NOTIFICATION_ALREADY_ACQUIRED); return; }
    os_init_event(A0, 1);
    g_device_event = A0;
    os_signal_event(A0);                                      /* the service's event arrives signalled */
    CloseHandle(CreateThread(NULL, 0, device_watch_thread, NULL, 0, NULL));
    RET(0);
}

static void audio_GetActiveAudioDeviceName(Ctx *c) {  /* (AudioDeviceName *): char[0x100] */
    memset((void *)(uintptr_t)A0, 0, 0x100);
    memcpy((void *)(uintptr_t)A0, g_device_name, sizeof g_device_name);
}

static void audio_SetAudioDeviceOutputVolume(Ctx *c) {   /* (const AudioDeviceName *, float) */
    const char *name = (const char *)(uintptr_t)A0;
    float v = c->v[0].f[0];
    trace_printf("nn::audio: SetAudioDeviceOutputVolume(%s, %g)\n", name, v);
    if (strcmp(name, g_device_name) == 0 && v >= 0.0f && v <= 4.0f) g_volume = v;
}

/* ---------------------------------------------------------------- nn::codec::HardwareOpusDecoder */
#define OPUS_SLOTS 10                                 /* [sdk] _ZTVN2nn5codec19HardwareOpusDecoderE has exactly 10 entries (0x00..0x48) */
#define OPUS_HEADER 8
#define EGG_RATE_DEC 48000
#define OPUS_MAX_FRAMES 5760                          /* 120 ms at 48 kHz, the longest Opus packet */
#define OBJ_VTABLE 0x00
#define OBJ_STATE 0x08                                /* our decoder state (inside the game's work buffer) */
#define OBJ_RATE 0x10
#define OBJ_CHANNELS 0x14

static uint64_t g_opus_vtable[OPUS_SLOTS];
static char g_opus_names[OPUS_SLOTS][48];
static unsigned char g_opus_seen[OPUS_SLOTS];
static HMODULE g_opus_dll;
static int g_opus_tried;
static int (*p_opus_decoder_get_size)(int channels);
static int (*p_opus_decoder_init)(void *st, int rate, int channels);
static int (*p_opus_decode)(void *st, const unsigned char *data, int len, int16_t *pcm, int frame_size, int fec);
static volatile LONG64 g_opus_packets, g_opus_errors, g_opus_frames;
static void egg_apply(uint64_t self, int16_t *out, int frames);     /* the Ranked Room easter egg (end of this file) */

static void opus_load(void) {
    if (g_opus_tried) return;
    g_opus_tried = 1;
    const char *env = getenv("SSBU_OPUS_DLL");
#ifdef _WIN32
    const char *const tries[] = { env, "libopus-0.dll", "opus.dll", "C:\\msys64\\ucrt64\\bin\\libopus-0.dll", "C:\\msys64\\mingw64\\bin\\libopus-0.dll", "C:\\msys64\\clang64\\bin\\libopus-0.dll" };
#else
    const char *const tries[] = { env, "libopus-0.dll" };      /* plat_posix.c maps it to libopus.so.0 */
#endif
    const char *used = NULL;
    for (unsigned i = 0; i < sizeof tries / sizeof tries[0] && !g_opus_dll; i++) {
        if (!tries[i]) continue;
        g_opus_dll = LoadLibraryExA(tries[i], NULL, strchr(tries[i], '\\') ? LOAD_WITH_ALTERED_SEARCH_PATH : 0);
        used = tries[i];
    }
    if (g_opus_dll) {
        p_opus_decoder_get_size = (int (*)(int))GetProcAddress(g_opus_dll, "opus_decoder_get_size");
        p_opus_decoder_init = (int (*)(void *, int, int))GetProcAddress(g_opus_dll, "opus_decoder_init");
        p_opus_decode = (int (*)(void *, const unsigned char *, int, int16_t *, int, int))GetProcAddress(g_opus_dll, "opus_decode");
        if (!p_opus_decoder_get_size || !p_opus_decoder_init || !p_opus_decode) g_opus_dll = NULL;
    }
    printf("nn::codec: libopus %s%s\n", g_opus_dll ? "loaded from " : "NOT FOUND: Opus streams will be silent (set SSBU_OPUS_DLL)", g_opus_dll ? used : "");
}

static uint32_t be32(uint64_t a) { uint32_t v = rd32(a); return (v >> 24) | ((v >> 8) & 0xff00) | ((v << 8) & 0xff0000) | (v << 24); }

static void opus_destructor(Ctx *c) { wr64(A0 + OBJ_STATE, 0); }

static void opus_GetWorkBufferSize(Ctx *c) {          /* (this, int sampleRate, int channelCount) -> size_t */
    opus_load();
    int channels = (int)A2 == 1 ? 1 : 2;
    size_t size = g_opus_dll ? (size_t)p_opus_decoder_get_size(channels) : 0;
    RET((size + 0x1fff) & ~(size_t)0xfff);
}

static void opus_Initialize(Ctx *c) {                 /* (this, int sampleRate, int channelCount, void *buffer, size_t size) -> 0 ok */
    uint64_t self = A0, buffer = A3;
    int rate = (int)A1, channels = (int)A2, ok = 0;
    opus_load();
    wr32(self + OBJ_RATE, (uint32_t)rate);
    wr32(self + OBJ_CHANNELS, (uint32_t)channels);
    wr64(self + OBJ_STATE, 0);
    if (g_opus_dll && buffer && (channels == 1 || channels == 2) && (size_t)p_opus_decoder_get_size(channels) <= A4) {
        ok = p_opus_decoder_init((void *)(uintptr_t)buffer, rate, channels) == 0;
        if (ok) wr64(self + OBJ_STATE, buffer);
    }
    printf("nn::codec: HardwareOpusDecoder::Initialize(%d Hz, %d channels, work buffer %llu bytes): %s\n", rate, channels,
           (unsigned long long)A4, ok ? "libopus decoder ready" : "no decoder, output will be silence");
    RET(0);
}

static void opus_Finalize(Ctx *c) { wr64(A0 + OBJ_STATE, 0); wr32(A0 + OBJ_RATE, 0); wr32(A0 + OBJ_CHANNELS, 0); }

static void opus_DecodeInterleaved(Ctx *c) {          /* (this, size_t *consumed, int *sampleCount, int16_t *out, size_t outBytes, const void *in, size_t inBytes) */
    uint64_t self = A0, in = A5, in_size = A6;
    int16_t *out = (int16_t *)(uintptr_t)A3;
    int channels = (int)rd32(self + OBJ_CHANNELS), rate = (int)rd32(self + OBJ_RATE);
    if (channels != 1) channels = 2;
    int room = (int)(A4 / (2u * (unsigned)channels));  /* frames that fit in the output */
    if (in_size < OPUS_HEADER) { InterlockedIncrement64(&g_opus_errors); RET(6); return; }      /* any non-zero value: the game only tests for 0 */
    uint32_t len = be32(in);
    if ((uint64_t)len + OPUS_HEADER > in_size) { InterlockedIncrement64(&g_opus_errors); RET(6); return; }
    void *st = (void *)(uintptr_t)rd64(self + OBJ_STATE);
    int frames;
    if (st) {
        { void r1_nosim(uint64_t, uint64_t); r1_nosim((uint64_t)(uintptr_t)out, A4); r1_nosim((uint64_t)(uintptr_t)st, (uint64_t)p_opus_decoder_get_size(channels)); }   /* R1 (r1_state.c): decoded sound and the decoder's state (libopus writes it in the game's work buffer, round 5) are not simulation state (nothing without SSBU_R1_MARK) */
        frames = p_opus_decode(st, (const unsigned char *)(uintptr_t)(in + OPUS_HEADER), (int)len, out, room > OPUS_MAX_FRAMES ? OPUS_MAX_FRAMES : room, 0);
        if (frames < 0) {
            if (InterlockedIncrement64(&g_opus_errors) <= 5) printf("nn::codec: opus_decode error %d (packet of %u bytes, input %llu bytes)\n", frames, len, (unsigned long long)in_size);
            RET(6);
            return;
        }
        if (channels == 2 && rate == EGG_RATE_DEC) egg_apply(self, out, frames);
    } else {
        frames = rate / 50;                           /* a 20 ms packet of silence */
        if (frames > room) frames = room;
        memset(out, 0, (size_t)frames * 2 * (unsigned)channels);
    }
    wr64(A1, (uint64_t)len + OPUS_HEADER);
    wr32(A2, (uint32_t)frames);
    InterlockedAdd64(&g_opus_frames, frames);
    LONG64 n = InterlockedIncrement64(&g_opus_packets);
    if (n == 1 || n % 5000 == 0)
        printf("nn::codec: %lld Opus packets decoded (%lld frames, %lld errors); last: %u bytes -> %d frames\n",
               (long long)n, (long long)g_opus_frames, (long long)g_opus_errors, len, frames);
    RET(0);
}

/* The four remaining virtual functions of the real class ([sdk] vtable: +0x18 IsInitialized, +0x30 GetSampleRate,
 * +0x38 GetChannelCount, +0x40 Reset) and the deleting destructor (+0x08). */
static void opus_IsInitialized(Ctx *c) { RET(rd32(A0 + OBJ_RATE) != 0); }       /* Initialize stores the rate, Finalize clears it */
static void opus_GetSampleRate(Ctx *c) { RET(rd32(A0 + OBJ_RATE)); }
static void opus_GetChannelCount(Ctx *c) { RET(rd32(A0 + OBJ_CHANNELS)); }
static void opus_Reset(Ctx *c) {                      /* back to the state right after Initialize: the decoder's history is dropped */
    void *st = (void *)(uintptr_t)rd64(A0 + OBJ_STATE);
    int channels = (int)rd32(A0 + OBJ_CHANNELS) == 1 ? 1 : 2;
    if (st && p_opus_decoder_init) p_opus_decoder_init(st, (int)rd32(A0 + OBJ_RATE), channels);
}
static void opus_deleting_destructor(Ctx *c) {        /* ~HardwareOpusDecoder() then operator delete(this): the game's own operator delete */
    uint64_t self = A0, del = 0;
    wr64(self + OBJ_STATE, 0);
    for (int i = 0; i < dyn_sym_count && !del; i++)
        if (dyn_syms[i].defined && strcmp(dyn_syms[i].name, "_ZdlPv") == 0) del = GUEST_BASE + dyn_syms[i].value;
    if (!del) guest_trap("HardwareOpusDecoder deleting destructor: the game's operator delete was not found", c->x[30] - 4);
    c->x[0] = self;
    call_guest(c, del);
}
static void opus_unknown(Ctx *c) {                    /* a virtual function the game was not seen to call */
    const char *name = hostfn_current_name();
    for (int i = 0; i < OPUS_SLOTS; i++)
        if (name == g_opus_names[i] && !g_opus_seen[i]) {
            g_opus_seen[i] = 1;
            printf("nn::codec: %s called (x1=%llx x2=%llx x3=%llx) -> 0\n", name, (unsigned long long)A1, (unsigned long long)A2, (unsigned long long)A3);
        }
    RET(0);
}

static void opus_constructor(Ctx *c) {                /* HardwareOpusDecoder(int option) */
    EnterCriticalSection(&g_lock);
    if (!g_opus_vtable[0]) {
        for (int i = 0; i < OPUS_SLOTS; i++) {
            ImportFn fn = opus_unknown;
            const char *what = NULL;
            switch (i * 8) {
            case 0x00: fn = opus_destructor; what = "destructor"; break;
            case 0x08: fn = opus_deleting_destructor; what = "deleting destructor"; break;
            case 0x18: fn = opus_IsInitialized; what = "IsInitialized"; break;
            case 0x30: fn = opus_GetSampleRate; what = "GetSampleRate"; break;
            case 0x38: fn = opus_GetChannelCount; what = "GetChannelCount"; break;
            case 0x40: fn = opus_Reset; what = "Reset"; break;
            case 0x10: fn = opus_GetWorkBufferSize; what = "GetWorkBufferSize"; break;
            case 0x20: fn = opus_Initialize; what = "Initialize"; break;
            case 0x28: fn = opus_Finalize; what = "Finalize"; break;
            case 0x48: fn = opus_DecodeInterleaved; what = "DecodeInterleaved"; break;
            }
            if (what) snprintf(g_opus_names[i], sizeof g_opus_names[i], "HardwareOpusDecoder::%s", what);
            else snprintf(g_opus_names[i], sizeof g_opus_names[i], "HardwareOpusDecoder vtable+0x%x", i * 8);
            g_opus_vtable[i] = hostfn_address(g_opus_names[i], fn);
        }
    }
    LeaveCriticalSection(&g_lock);
    wr64(A0 + OBJ_VTABLE, (uint64_t)(uintptr_t)g_opus_vtable);
    wr64(A0 + OBJ_STATE, 0);
    wr64(A0 + OBJ_RATE, 0);
}

/* ---------------------------------------------------------------- registration */
#define AU(n) "_ZN2nn5audio" n
static const ImportDef audio_imports[] = {
    {AU("27InitializeAudioOutParameterEPNS0_17AudioOutParameterE"), audio_InitializeAudioOutParameter},
    {AU("19OpenDefaultAudioOutEPNS0_8AudioOutEPNS_2os11SystemEventERKNS0_17AudioOutParameterE"), audio_OpenDefaultAudioOut},
    {AU("23GetAudioOutChannelCountEPKNS0_8AudioOutE"), audio_GetAudioOutChannelCount},
    {AU("21GetAudioOutSampleRateEPKNS0_8AudioOutE"), audio_GetAudioOutSampleRate},
    {AU("23GetAudioOutSampleFormatEPKNS0_8AudioOutE"), audio_GetAudioOutSampleFormat},
    {AU("21SetAudioOutBufferInfoEPNS0_14AudioOutBufferEPvmm"), audio_SetAudioOutBufferInfo},
    {AU("28GetAudioOutBufferDataPointerEPKNS0_14AudioOutBufferE"), audio_GetAudioOutBufferDataPointer},
    {AU("20AppendAudioOutBufferEPNS0_8AudioOutEPNS0_14AudioOutBufferE"), audio_AppendAudioOutBuffer},
    {AU("13StartAudioOutEPNS0_8AudioOutE"), audio_StartAudioOut},
    {AU("25GetReleasedAudioOutBufferEPNS0_8AudioOutE"), audio_GetReleasedAudioOutBuffer},
    {AU("12StopAudioOutEPNS0_8AudioOutE"), audio_StopAudioOut},
    {AU("13CloseAudioOutEPNS0_8AudioOutE"), audio_CloseAudioOut},
    {AU("39AcquireAudioDeviceNotificationForOutputEPNS_2os11SystemEventE"), audio_AcquireAudioDeviceNotificationForOutput},
    {AU("24GetActiveAudioDeviceNameEPNS0_15AudioDeviceNameE"), audio_GetActiveAudioDeviceName},
    {AU("26SetAudioDeviceOutputVolumeEPKNS0_15AudioDeviceNameEf"), audio_SetAudioDeviceOutputVolume},
    {"_ZN2nn5codec19HardwareOpusDecoderC1Ei", opus_constructor},
};

void register_audio_imports(void) {
    InitializeCriticalSection(&g_lock);
    QueryPerformanceFrequency(&g_freq);
    g_wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    CreateThread(NULL, 0, audio_thread, NULL, 0, NULL);
    register_imports(audio_imports, (int)(sizeof audio_imports / sizeof audio_imports[0]));
}

/* U1, the settings menu (menu.cpp): the host output volume (the game's whole mix; music and effects apart are the game's
 * own Options > Sound). -1 = no output device yet. */
int nnaudio_volume(void) { return g_wave ? g_host_percent : -1; }
void nnaudio_set_volume(int percent) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    if (!g_wave) return;
    DWORD level = (DWORD)(0xffff * percent / 100);
    waveOutSetVolume(g_wave, level | level << 16);
    g_host_percent = percent;
    printf("nn::audio: host volume %d%% (settings menu)\n", percent);
}

/* (2026-12-08, owner: "this OST in ranked matches, as an easter egg, once every 50 fights or so; any stage") The Ranked
 * Room easter egg: in a chosen match (net_session.c rbn_start: 1 match id in 50, the same for both fighters and its
 * spectators) the stage music is replaced by ranked_egg.mp3 (beside the exe; run.py fetches it from the server's /media).
 * The replacement is done here, on the samples the game's stereo Opus decoders give back, so the game's own music volume,
 * pauses and fades apply; nothing of the game's state changes (decoded sound is not simulation state, see r1_nosim above).
 * Each decoder plays the song from its start (a 0.75 s crossfade from the stage music), looping; the window closes at the
 * end of the match (rbn_match_reset). The MP3 is decoded once, on a thread of its own, by minimp3 (CC0, runtime/minimp3.h).
 * SSBU_EGG=1 forces it on in every match (0: never), SSBU_EGG_FILE=<mp3> another file, SSBU_EGG_GAIN=<x> its loudness. */
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_NO_SIMD
#include "minimp3.h"

#define EGG_RATE 48000
#define EGG_FADE 36000                                /* 0.75 s */
#define EGG_DECS 8
#define EGG_RMS 0.63                                  /* the song's loudness (RMS of full scale) before the limiter. 0.11, then 0.21 (x1.57, "it can hardly be heard"), then x3 (2026-12-08, owner: "it can still be heard quietly, make it x3"): the song (0.134, peak 17.7k) gets x4.7, its peaks go past full scale and a soft limiter (egg_limit) rounds them off instead of clipping */
#define EGG_KNEE 0.55                                 /* the limiter: straight up to 55% of full scale, then a tanh curve that never reaches it */
static volatile LONG g_egg_on, g_egg_state;           /* state: 0 not loaded, 1 loading, 2 ready, -1 no file / unreadable */
static int16_t *g_egg_pcm;                            /* stereo, 48 kHz */
static long g_egg_frames;
static volatile LONG g_egg_gen;                       /* +1 per chosen match: every decoder starts the song over */
static struct { uint64_t self; LONG gen; long pos; long long n; double rms_old; } g_egg_dec[EGG_DECS];
static CRITICAL_SECTION g_egg_lock;
static volatile LONG g_egg_lock_init;

static void egg_lock_init(void) {
    if (InterlockedCompareExchange(&g_egg_lock_init, 1, 0) == 0) { InitializeCriticalSection(&g_egg_lock); InterlockedExchange(&g_egg_lock_init, 2); }
    while (g_egg_lock_init != 2) Sleep(0);
}

static DWORD WINAPI egg_load_thread(LPVOID arg) {
    (void)arg;
    char path[1024];
    const char *env = getenv("SSBU_EGG_FILE");
    if (env && env[0]) snprintf(path, sizeof path, "%s", env);
    else {
        DWORD n = GetModuleFileNameA(NULL, path, (DWORD)sizeof path - 32);
        char *s = n ? strrchr(path, '\\') : NULL;
        if (!s && n) s = strrchr(path, '/');
        if (s) strcpy(s + 1, "ranked_egg.mp3"); else strcpy(path, "ranked_egg.mp3");
    }
    FILE *f = fopen(path, "rb");
    unsigned char *mp3 = NULL; long size = 0;
    if (f) { fseek(f, 0, SEEK_END); size = ftell(f); fseek(f, 0, SEEK_SET); mp3 = size > 0 && size < (64l << 20) ? (unsigned char *)malloc((size_t)size) : NULL; if (mp3 && fread(mp3, 1, (size_t)size, f) != (size_t)size) { free(mp3); mp3 = NULL; } fclose(f); }
    if (!mp3) { printf("nn::audio: easter egg: %s not found: the stage music stays\n", path); fflush(stdout); InterlockedExchange(&g_egg_state, -1); return 0; }
    static mp3dec_t dec;
    mp3dec_init(&dec);
    long cap = 48000 * 60, got = 0; int hz = 0;
    int16_t *pcm = (int16_t *)malloc((size_t)cap * 4);
    int16_t fr[MINIMP3_MAX_SAMPLES_PER_FRAME];
    long off = 0;
    while (pcm && off < size) {
        mp3dec_frame_info_t info;
        int n = mp3dec_decode_frame(&dec, mp3 + off, (int)(size - off), fr, &info);
        if (!info.frame_bytes) break;
        off += info.frame_bytes;
        if (n <= 0 || info.channels < 1 || info.channels > 2) continue;
        if (!hz) hz = info.hz;
        if (got + n > cap) { cap = (got + n) * 2; int16_t *p = (int16_t *)realloc(pcm, (size_t)cap * 4); if (!p) { free(pcm); pcm = NULL; break; } pcm = p; }
        for (int i = 0; i < n; i++) { pcm[(got + i) * 2] = fr[i * info.channels]; pcm[(got + i) * 2 + 1] = fr[i * info.channels + info.channels - 1]; }
        got += n;
    }
    free(mp3);
    if (!pcm || got < 4800 || hz < 8000) { free(pcm); printf("nn::audio: easter egg: %s could not be decoded: the stage music stays\n", path); fflush(stdout); InterlockedExchange(&g_egg_state, -1); return 0; }
    long frames = got;
    if (hz != EGG_RATE) {                             /* linear resampling to the game's 48 kHz */
        frames = (long)((double)got * EGG_RATE / hz);
        int16_t *r = (int16_t *)malloc((size_t)frames * 4);
        if (!r) { free(pcm); InterlockedExchange(&g_egg_state, -1); return 0; }
        for (long i = 0; i < frames; i++) {
            double t = (double)i * hz / EGG_RATE; long a = (long)t; double w = t - a; long b = a + 1 < got ? a + 1 : a;
            for (int ch = 0; ch < 2; ch++) r[i * 2 + ch] = (int16_t)(pcm[a * 2 + ch] * (1 - w) + pcm[b * 2 + ch] * w);
        }
        free(pcm); pcm = r;
    }
    double sum = 0; int peak = 0;                     /* loudness: brought to EGG_RMS (the game's stage music is mastered quieter than a usual MP3) */
    for (long i = 0; i < frames * 2; i++) { int v = pcm[i]; sum += (double)v * v; if (v < 0) v = -v; if (v > peak) peak = v; }
    double rms = sqrt(sum / (frames * 2.0)) / 32768.0;
    const char *ge = getenv("SSBU_EGG_GAIN");
    double gain = ge && ge[0] ? atof(ge) : rms > 0 ? EGG_RMS / rms : 1.0;
    if (gain > 8.0) gain = 8.0;
    for (long i = 0; i < frames * 2; i++) {           /* gain, then the soft limiter (louder than the peaks allow without clipping) */
        double x = pcm[i] * gain / 32767.0, ax = fabs(x);
        if (ax > EGG_KNEE) ax = EGG_KNEE + (1.0 - EGG_KNEE) * tanh((ax - EGG_KNEE) / (1.0 - EGG_KNEE));
        pcm[i] = (int16_t)((x < 0 ? -ax : ax) * 32767.0);
    }
    g_egg_pcm = pcm; g_egg_frames = frames;
    InterlockedExchange(&g_egg_state, 2);
    printf("nn::audio: easter egg: %s ready: %.1f s at %d Hz, loudness %.3f -> gain %.2f\n", path, frames / (double)EGG_RATE, hz, rms, gain);
    fflush(stdout);
    return 0;
}

int nnaudio_egg_ready(void) { return g_egg_state == 2; }

void nnaudio_egg(int on, uint32_t match_id) {        /* net_session.c: on at a chosen match's start, off at every match's end */
    egg_lock_init();
    if (!on) {
        if (InterlockedExchange(&g_egg_on, 0)) {
            EnterCriticalSection(&g_egg_lock);
            for (int i = 0; i < EGG_DECS; i++)
                if (g_egg_dec[i].self && g_egg_dec[i].gen == g_egg_gen)
                    printf("nn::audio: easter egg: decoder %llx played the song for %.1f s (the stage music's loudness was %.3f)\n", (unsigned long long)g_egg_dec[i].self,
                           g_egg_dec[i].n / (double)EGG_RATE, g_egg_dec[i].rms_old);
            LeaveCriticalSection(&g_egg_lock);
            printf("nn::audio: easter egg over (the match ended)\n"); fflush(stdout);
        }
        return;
    }
    if (InterlockedCompareExchange(&g_egg_state, 1, 0) == 0) CloseHandle(CreateThread(NULL, 0, egg_load_thread, NULL, 0, NULL));
    InterlockedIncrement(&g_egg_gen);
    InterlockedExchange(&g_egg_on, 1);
    printf("nn::audio: easter egg ON for match %08x: the stage music becomes ranked_egg.mp3\n", match_id); fflush(stdout);
}

static void egg_apply(uint64_t self, int16_t *out, int frames) {     /* a stereo 48 kHz decoder's packet, while the egg is on */
    if (!g_egg_on || g_egg_state != 2 || frames <= 0) return;
    EnterCriticalSection(&g_egg_lock);
    LONG gen = g_egg_gen; int k = -1;
    for (int i = 0; i < EGG_DECS && k < 0; i++) if (g_egg_dec[i].self == self && g_egg_dec[i].gen == gen) k = i;
    for (int i = 0; i < EGG_DECS && k < 0; i++) if (g_egg_dec[i].gen != gen || !g_egg_dec[i].self) k = i;
    if (k < 0) k = (int)(self % EGG_DECS);
    if (g_egg_dec[k].self != self || g_egg_dec[k].gen != gen) {
        g_egg_dec[k].self = self; g_egg_dec[k].gen = gen; g_egg_dec[k].pos = 0; g_egg_dec[k].n = 0; g_egg_dec[k].rms_old = 0;
        printf("nn::audio: easter egg: decoder %llx now plays the song\n", (unsigned long long)self); fflush(stdout);
        static LONG toast_gen;
        if (toast_gen != gen) { toast_gen = gen; void menu_toast(const char *text, int ms); menu_toast("Easter egg: a secret song!", 3000); }     /* (owner: "the notice, not for long") */
    }
    long pos = g_egg_dec[k].pos; long long n = g_egg_dec[k].n;
    double so = 0;
    for (int i = 0; i < frames; i++, pos++, n++) {
        if (pos >= g_egg_frames) pos = 0;
        for (int ch = 0; ch < 2; ch++) {
            int old = out[i * 2 + ch], neu = g_egg_pcm[pos * 2 + ch];
            so += (double)old * old;
            out[i * 2 + ch] = n >= EGG_FADE ? (int16_t)neu : (int16_t)(old + (neu - old) * (double)n / EGG_FADE);
        }
    }
    if (g_egg_dec[k].n < EGG_RATE * 5) g_egg_dec[k].rms_old = sqrt(so / (frames * 2.0)) / 32768.0 * 0.05 + g_egg_dec[k].rms_old * 0.95;
    if (g_egg_dec[k].n < EGG_RATE * 5 && n >= EGG_RATE * 5)
        printf("nn::audio: easter egg: decoder %llx: the stage music's loudness was %.3f (the song's after its gain %.3f)\n", (unsigned long long)self, g_egg_dec[k].rms_old, EGG_RMS);
    g_egg_dec[k].pos = pos; g_egg_dec[k].n = n;
    LeaveCriticalSection(&g_egg_lock);
}
