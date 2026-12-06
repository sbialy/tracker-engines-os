// Copied from opentracker-synths (https://github.com/opentracker-fw/opentracker-synths, modules/ju6/src/ju6.cpp, commit eb150a5f741b),
// Copyright (c) 2026 Marcin Spoczynski, MIT licence, see licenses/LICENSE-OpenTracker-synths-MIT.txt. Modified by tracker-ff: paraphony only (Chord Mode / Chord / Voicing / Strum, every change is marked PARA).
// JU6 Juno-style poly engine (see ju6.h).
//
// Per sample: the DCO phase advances; the saw, the pulse (both edges) and the
// sub square (it flips at every DCO wrap) get a polyBLEP correction near
// their steps; noise is a per-voice LCG. The mix goes through the HPF (one
// one-pole low-pass: subtracted for positions 2 and 3, added for the bass
// boost of position 0, unused at 1) into the VCF: four one-pole
// (trapezoidal) stages with the feedback loop solved for this sample, a soft
// cubic clip on the loop input, then the VCA.
// Envelope, LFO, pitch, cutoff and the VCA level run at block rate and are
// ramped across the 128-frame block. The LFO is one free-running triangle per
// slot (as on the instrument); the Delay fades it in per voice from its note
// on. PWM in LFO mode follows the LFO without the delay.
// The chorus runs once per slot on the voices' sum (slotPost): the shared BBD
// chorus at the Juno's fixed settings (Mix 100, Width 100, Tone ~8.5 kHz),
// each slot with its own line; Off leaves the bus untouched.
// PARA: Chord Mode Para sounds the Chord (a note and up to 3 more DCOs) as ONE voice: one HPF, VCF, ADSR, VCA and LFO for all of
// them, as a paraphonic polysynth. The extra DCOs render in their own pass into a block buffer (chordOsc) and the filter kernel
// adds it (a second instance of the kernel: copies fused into the filter loop run out of FPU registers). Poly mode is the
// unchanged kernel.
#include "ju6.h"

#include <cstring>

#include "audio/bbd_chorus.h"
#include "audio/dsp.h"
#include "plug/note_host.h"
#include "plug/strum_ramp.h"

#if defined(__GNUC__) && !defined(__clang__)
#define JU6_PER_BLOCK __attribute__((optimize("Os")))
#else
#define JU6_PER_BLOCK
#endif

namespace ot {
namespace audio {
namespace ju6 {

namespace {

constexpr float kBlockT = float(kBlock) / kSampleRate;
constexpr uint32_t kBlockUs = 2901;   // PARA strum: one block in us (128 / 44,117.647 Hz = 2,901.3 us)
constexpr float kInvFs = 1.0f / kSampleRate;
constexpr float kPi = 3.14159265f;
constexpr float kLog2e = 1.44269504f;
constexpr float kDrive = 0.7f;          // DCO mix -> VCF input
constexpr float kOutTrim = 0.63f;       // VCF output -> slot bus (the ACD Init level)
constexpr float kSeedNoise = 2.0e-4f;   // always-on noise floor: seeds self-oscillation
constexpr float kResK = 4.4f;           // loop gain at Resonance 100 % (oscillates above 4)
constexpr float kResComp = 0.25f;       // pass-band make-up per unit of loop gain
constexpr float kEnvOct = 7.0f;         // VCF Env 100 % = +7 octaves
constexpr float kLfoOct = 3.0f;         // VCF LFO 100 % = +-3 octaves
constexpr float kVibSemi = 2.0f;        // Vibrato 100 % = +-2 semitones
constexpr float kAttOver = 1.3f;        // the attack aims past 1 (an RC charging curve)

inline float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
inline int enumOf(float x, int max) {
    const int i = int(x + 0.5f);
    return i < 0 ? 0 : (i > max ? max : i);
}
inline float fastExp2(float x) {
    x = clampf(x, -60.0f, 60.0f);
    const int i = int(x + (x >= 0.0f ? 0.5f : -0.5f));
    const float f = x - float(i);
    const float p = 1.0f + f * (0.693147181f + f * (0.240226507f + f * (0.0555041087f + f * (0.00961812911f + f * 0.00133335581f))));
    const uint32_t b = uint32_t(i + 127) << 23;
    float s;
    std::memcpy(&s, &b, 4);
    return p * s;
}
// Per-block factor reaching ~1 % after t seconds (0 = instant).
inline float blockCoef(float t) { return t <= 0.0005f ? 0.0f : fastExp2(-4.6f * kLog2e * kBlockT / t); }
// One-pole low-pass coefficient for hz.
inline float onePole(float hz) { return 1.0f - fastExp2(-2.0f * kPi * hz * kInvFs * kLog2e); }
// tan(x) for 0 <= x < pi / 2 (Pade 7/6; < 0.1 % up to 1.4).
inline float tanPade(float x) {
    const float x2 = x * x;
    return x * (135135.0f - x2 * (17325.0f - x2 * (378.0f - x2))) /
           (135135.0f - x2 * (62370.0f - x2 * (3150.0f - 28.0f * x2)));
}
// Triangle -1..1 of phase 0..1.
inline float lfoTri(float ph) { return ph < 0.25f ? 4.0f * ph : (ph < 0.75f ? 2.0f - 4.0f * ph : 4.0f * ph - 4.0f); }

enum Stage : uint8_t { kIdle = 0, kAtt, kDec, kRel };

// PARA: the chord table of the stock MIDI Chord FX (core/source/mtChordDefs.h chordDef, 77 masks): bit n = n semitones above the
// played note, bit 0 (the note itself) always set. 1 single note, 22 triads, 45 four-note chords, so at most 3 extra DCOs.
constexpr uint16_t kChordMask[kChordCount] = {
    0x0001, 0x0085, 0x0105, 0x0049, 0x0089, 0x0091, 0x0111, 0x00A1, 0x0421, 0x1021, 0x00C1, 0x1081,
    0x4081, 0x0285, 0x0485, 0x0885, 0x0249, 0x0449, 0x0189, 0x0289, 0x0489, 0x0889, 0x0291, 0x0491,
    0x0891, 0x0311, 0x0511, 0x0911, 0x04A1, 0x08A1, 0x0109, 0x0221, 0x0211, 0x0121, 0x0231, 0x0123,
    0x0129, 0x0225, 0x0149, 0x0229, 0x0245, 0x0209, 0x0241, 0x0441, 0x0051, 0x0043, 0x0821, 0x0251,
    0x0125, 0x0131, 0x0113, 0x0151, 0x0115, 0x0445, 0x0191, 0x0119, 0x0223, 0x00A5, 0x0429, 0x0521,
    0x00A9, 0x0215, 0x0621, 0x00B1, 0x010B, 0x00C5, 0x0431, 0x0143,
    // 68..76 (2.0.0): madd9, add9, 9, m9, maj9, 6/9, 7#9, 7b9, 7b5, four notes each (the fifth dropped), 7#9 spans 15 semitones
    0x4089, 0x4091, 0x4411, 0x4409, 0x4811, 0x4211, 0x8411, 0x2411, 0x0451,
};

struct SlotState {
    uint32_t serial;
    uint32_t seed;                      // note-on phases and noise seeds
    uint8_t valid, pwLfo, gateVca, attInstant;
    float sawG, pulseG, subG, noiseG;   // x kDrive (noise with the seed floor)
    float pw;                           // manual width (0..1) or PWM depth
    float vib;                          // semitones at LFO 1
    float hpA, hpK;                     // HPF one-pole and its mix (-1 high-pass, 0 flat, > 0 boost)
    float cutoff, k, comp;
    float envOct, lfoOct, key, velAmt;
    float attC, decC, relC, sustain;
    float delay;
    float lfoPh0, lfoPh1, lfoInc;       // free-running LFO (slot), phase at block start / end
    bbd::State chorus;                  // the slot's chorus (its line: gChorusLine[slot])
    uint32_t quiet;                     // chorus input frames without a voice (saturates)
    uint8_t chorusMode;                 // 0 Off, 1 I, 2 II
    uint8_t lineReady;                  // the slot's line was cleared since the scratch was
    uint8_t voiced;                     // a voice rendered since prepare() (this block)
};
static_assert(sizeof(SlotState) <= kSynthSlotScratchBytes, "JU6 slot scratch");

// The chorus lines, one per synth slot (.bss, ModuleInfo sramAudioBytes).
int16_t gChorusLine[kSynthSlots][bbd::kLine];
constexpr uint8_t kChorusTone = 50;   // the BBD filters at ~8.5 kHz

struct VoiceState {
    float ph, sub;                      // DCO phase 0..1, sub square +-1
    float hp;                           // HPF one-pole state
    float s[4];                         // VCF stage states
    float env, amp, out;                // ADSR, VCA level, VCA x trim at the end of the last block
    float k;                            // VCF loop gain at the end of the last block
    float tOn;                          // seconds since the note on (LFO delay)
    float pitch, vel;
    uint32_t noise;
    uint8_t stage, gate, started, kSet;
    // PARA: the extra DCOs of the chord (nChord 0 = a plain voice, 1..3), their phase, sub square and pitch ratio to the played note
    uint8_t nChord;
    float cgain;                        // 1 / sqrt(notes): the DCO sum into the filter keeps the level of one note
    float pph[3], psub[3], pratio[3];
    // PARA strum: the block each note starts in (0 the played note, 1..3 the extra DCOs), counted from the note on in strumBlk.
    // All 0 without a strum, so an unstrummed voice renders as before.
    uint8_t onset[4];
    uint8_t strumBlk;
    // PARA strum velocity ramp (plug/strum_ramp.h): the time order of each note, 2 bits per note (note k at bits 2k+1..2k, k 0 the
    // played note), and the strum size in units. rampUnits 0 (no strum, or STRUM_RAMP=0) is a factor of exactly 1.0 for every note.
    uint8_t rampOrd;
    uint8_t rampUnits;
    // The played note's own velocity byte 1..127 (PLUG_EXT_NOTE, firmware 2.1.0), 0 = the host does not give it: Velocity then follows vel
    uint8_t velN;
};
static_assert(sizeof(VoiceState) <= kSynthVoiceStateBytes, "JU6 voice state");

// PARA strum velocity ramp: the level factor of note k (0 the played note, 1..3 the extra DCOs), exactly 1.0f without a strum
inline float rampGain(const VoiceState& V, uint32_t k) {
    return V.rampUnits ? strumramp::gain(int(V.rampOrd >> (2u * k) & 3u), int(V.rampUnits)) : 1.0f;
}

// PARA: the block buffer of the extra DCOs (the audio runs on one thread, voices render one after the other)
float gChordBuf[kBlock];

// Block-start values and per-frame increments.
struct Ramp {
    float dt, ddt, idt, didt;           // DCO increment and its inverse
    float pw, dpw;                      // pulse duty
    float G, dG, r, dr;                 // VCF stage gain, 1 / (1 + k G^4)
    float k, dk;                        // VCF loop gain
    float a, da;                        // VCA x output trim
};

// polyBLEP residual of a step at phase 0 (t in 0..1, dt = phase increment).
inline float blep(float t, float dt, float idt) {
    if (t < dt) {
        const float x = t * idt;
        return x + x - x * x - 1.0f;
    }
    if (t > 1.0f - dt) {
        const float x = (t - 1.0f) * idt;
        return x * x + x + x + 1.0f;
    }
    return 0.0f;
}

// PARA: kChord adds the extra DCOs' sum xb (chordOsc) to the DCO mix, scaled to the level of one note. kChord = false is the kernel
// of the plain engine, instruction for instruction.
template <bool kChord>
__attribute__((noinline)) void kernel(float* L, float* R, VoiceState& V, const SlotState& S, Ramp r, const float* xb, bool rootOn, float rootG) {
    float ph = V.ph, sub = V.sub, hp = V.hp;
    float s0 = V.s[0], s1 = V.s[1], s2 = V.s[2], s3 = V.s[3];
    uint32_t nz = V.noise;
    // PARA strum velocity ramp: the played note's DCO gains scaled once per block (rootG 1.0f is exact), the noise stays
    const float sawG = kChord ? S.sawG * rootG : S.sawG, pulseG = kChord ? S.pulseG * rootG : S.pulseG,
                subG = kChord ? S.subG * rootG : S.subG, noiseG = S.noiseG;
    const float hpA = S.hpA, hpK = S.hpK;
    const float cg = kChord ? V.cgain : 1.0f;
    for (uint32_t i = 0; i < kBlock; ++i) {
        const float dt = r.dt, idt = r.idt, pw = r.pw;
        ph += dt;
        if (ph >= 1.0f) {
            ph -= 1.0f;
            sub = -sub;
        }
        // DCO: saw (step -2 at the wrap), pulse (+2 at the wrap, -2 at pw, DC removed), sub.
        const float b0 = blep(ph, dt, idt);
        float q = ph - pw;
        if (q < 0.0f) q += 1.0f;
        const float b1 = blep(q, dt, idt);
        const float saw = ph + ph - 1.0f - b0;
        const float pulse = (ph < pw ? 1.0f : -1.0f) - (pw + pw - 1.0f) + b0 - b1;
        const float sq = sub + (ph < 0.5f ? sub : -sub) * b0;
        nz = nz * 1664525u + 1013904223u;
        const float n = float(int32_t(nz)) * (1.0f / 2147483648.0f);
        float x = sawG * saw + pulseG * pulse + subG * sq + noiseG * n;
        if (kChord) x = ((rootOn ? x : noiseG * n) + xb[i]) * cg;   // PARA strum: the played note waits for its onset block
        // HPF.
        hp += hpA * (x - hp);
        x += hpK * hp;
        // VCF: y4 = G^4 u + (1 - G) (((s0 G + s1) G + s2) G + s3), u = x - k y4.
        const float G = r.G, k = r.k;
        const float sig = (1.0f - G) * (((s0 * G + s1) * G + s2) * G + s3);
        float u = clampf((x - k * sig) * r.r, -1.5f, 1.5f);
        u -= 0.148148148f * u * u * u;   // soft clip, 1 at 1.5
        float v = G * (u - s0);
        const float y0 = v + s0;
        s0 = y0 + v;
        v = G * (y0 - s1);
        const float y1 = v + s1;
        s1 = y1 + v;
        v = G * (y1 - s2);
        const float y2 = v + s2;
        s2 = y2 + v;
        v = G * (y2 - s3);
        const float y3 = v + s3;
        s3 = y3 + v;
        const float o = y3 * r.a;
        L[i] += o;
        R[i] += o;
        r.dt += r.ddt;
        r.idt += r.didt;
        r.pw += r.dpw;
        r.G += r.dG;
        r.r += r.dr;
        r.k += r.dk;
        r.a += r.da;
    }
    V.ph = ph;
    V.sub = sub;
    V.hp = hp;
    V.s[0] = s0;
    V.s[1] = s1;
    V.s[2] = s2;
    V.s[3] = s3;
    V.noise = nz;
}

// PARA: the extra DCOs of a chord voice, summed into xb with the gains of the main DCO (saw, pulse, sub; no noise). Each copy is the
// played note's DCO at its pitch ratio: the same PWM and the same polyBLEP, its own phase.
__attribute__((noinline)) void chordOsc(float* xb, VoiceState& V, const SlotState& S, const Ramp& r, uint32_t blk) {
    constexpr float n = 1.0f / float(kBlock);
    for (uint32_t i = 0; i < kBlock; ++i) xb[i] = 0.0f;
    const float dtEnd = r.dt + r.ddt * float(kBlock);
    for (int c = 0; c < V.nChord; ++c) {
        if (V.onset[c + 1] > blk) continue;   // PARA strum: this note has not started yet
        const float gR = rampGain(V, uint32_t(c + 1));   // PARA strum velocity ramp
        const float sawG = S.sawG * gR, pulseG = S.pulseG * gR, subG = S.subG * gR;
        float ph = V.pph[c], sub = V.psub[c];
        // The copy's increment can pass the polyBLEP range (a note of the chord up to 2 octaves above a high root): same clamp as the root.
        const float d0 = clampf(r.dt * V.pratio[c], 1.0e-5f, 0.45f), d1 = clampf(dtEnd * V.pratio[c], 1.0e-5f, 0.45f);
        float dt = d0, idt = 1.0f / d0, pw = r.pw;
        const float ddt = (d1 - d0) * n, didt = (1.0f / d1 - idt) * n;
        for (uint32_t i = 0; i < kBlock; ++i) {
            ph += dt;
            if (ph >= 1.0f) {
                ph -= 1.0f;
                sub = -sub;
            }
            const float b0 = blep(ph, dt, idt);
            float q = ph - pw;
            if (q < 0.0f) q += 1.0f;
            const float b1 = blep(q, dt, idt);
            xb[i] += sawG * (ph + ph - 1.0f - b0) + pulseG * ((ph < pw ? 1.0f : -1.0f) - (pw + pw - 1.0f) + b0 - b1) +
                     subG * (sub + (ph < 0.5f ? sub : -sub) * b0);
            dt += ddt;
            idt += didt;
            pw += r.dpw;
        }
        V.pph[c] = ph;
        V.psub[c] = sub;
    }
}

// PARA: the chord of a note-on into the voice: the Chord's notes as semitone offsets (ascending), the Voicing applied, then the pitch
// ratio of each extra DCO. A reused voice (legato) keeps the phases it has.
JU6_PER_BLOCK void latchChord(VoiceState& V, SlotState& S, const SynthParams& p, bool fresh) {
    const int prev = fresh ? 0 : V.nChord;
    V.nChord = 0;
    for (uint8_t& o : V.onset) o = 0;
    V.strumBlk = 0;
    V.rampOrd = 0;
    V.rampUnits = 0;
    if (p.count < kParamCount || enumOf(p.end[kChordMode], 1) != kChordPara) return;
    const unsigned mask = kChordMask[enumOf(p.end[kChord], kChordCount - 1)];
    int off[4], cnt = 0;
    for (int b = 1; b < 16 && cnt < 3; ++b)
        if (mask & (1u << b)) off[++cnt] = b;
    if (!cnt) return;
    off[0] = 0;
    // Voicing: Drop 2 lowers the second note from the top an octave, Open raises the first note above the root, Spread the first two.
    switch (enumOf(p.end[kVoicing], 3)) {
        case kVoicDrop2:
            if (cnt > 1) off[cnt - 1] -= 12;
            break;
        case kVoicOpen: off[1] += 12; break;
        case kVoicSpread:
            off[1] += 12;
            if (cnt > 1) off[2] += 12;
            break;
        default: break;
    }
    for (int c = 0; c < cnt; ++c) {
        // off[c + 1] is the chord's note c + 1 (off[0] is the root); a Drop 2 of a triad moved note 1
        V.pratio[c] = fastExp2(float(off[c + 1]) * (1.0f / 12.0f));
        if (c >= prev) {   // a new DCO starts at an arbitrary phase, like the root
            S.seed = S.seed * 1664525u + 1013904223u;
            V.pph[c] = float(S.seed >> 8) * (1.0f / 16777216.0f);
            V.psub[c] = (S.seed & 0x80u) ? 1.0f : -1.0f;
        }
    }
    static const float kGain[4] = {1.0f, 0.70710678f, 0.57735027f, 0.5f};   // 1 / sqrt(notes)
    V.cgain = kGain[cnt];
    V.nChord = uint8_t(cnt);
    // PARA strum: note k of cnt + 1 starts after k (up) or cnt - k (down) strum gaps, rounded to whole blocks from the note on (the
    // sequencer's strum starts its notes on block boundaries too). A late note starts its saw at phase 0.5 (output 0, no step).
    const float sv = clampf(p.end[kStrum], -63.0f, 63.0f);
    const int st = int(sv + (sv < 0.0f ? -0.5f : 0.5f));
    if (st) {
        const uint32_t gapUs = uint32_t(st < 0 ? -st : st) * 2000u;
        for (int k = 0; k <= cnt; ++k) {
            const uint32_t order = uint32_t(st > 0 ? k : cnt - k);
            V.onset[k] = uint8_t((order * gapUs + kBlockUs / 2) / kBlockUs);
            if (k && V.onset[k]) V.pph[k - 1] = 0.5f;
            V.rampOrd = uint8_t(V.rampOrd | order << (2u * k));
        }
        if (STRUM_RAMP) V.rampUnits = uint8_t(st < 0 ? -st : st);
    }
}

class Ju6Engine final : public ISynthEngine {
public:
    int32_t id() const override { return kEngineId; }
    const char* name() const override { return "JU6"; }

    void slotReset(SynthSlotScratch& sc) override { std::memset(sc.bytes, 0, sizeof(sc.bytes)); }

    JU6_PER_BLOCK void prepare(SynthSlotScratch& sc, const SynthParams& p) override {
        if (p.count < kParamCount) return;
        SlotState& S = sc.as<SlotState>();
        const float* E = p.end;
        if (!S.valid || S.serial != p.serial || p.moving) {
            S.sawG = E[kSaw] >= 0.5f ? kDrive : 0.0f;
            S.pulseG = E[kPulse] >= 0.5f ? kDrive : 0.0f;
            S.subG = kDrive * clampf(E[kSub], 0.0f, 1.0f);
            S.noiseG = kDrive * (clampf(E[kNoise], 0.0f, 1.0f) + kSeedNoise);
            S.pw = clampf(E[kPw], 0.0f, 1.0f);
            S.pwLfo = enumOf(E[kPwMode], 1) == kPwLfo;
            S.vib = kVibSemi * clampf(E[kVibrato], 0.0f, 1.0f);
            // HPF positions: 0 = bass boost (+2.7 dB at 65 Hz), 1 = flat, 2 / 3 = high-pass.
            static const float kHpHz[4] = {100.0f, 100.0f, 240.0f, 720.0f};
            static const float kHpMix[4] = {0.5f, 0.0f, -1.0f, -1.0f};
            const int h = enumOf(E[kHpf], 3);
            S.hpA = onePole(kHpHz[h]);
            S.hpK = kHpMix[h];
            S.cutoff = clampf(E[kCutoff], 20.0f, 20000.0f);
            S.k = kResK * clampf(E[kResonance], 0.0f, 1.0f);
            S.comp = 1.0f + kResComp * S.k;
            S.envOct = kEnvOct * clampf(E[kEnvAmt], -1.0f, 1.0f);
            S.lfoOct = kLfoOct * clampf(E[kVcfLfo], 0.0f, 1.0f);
            S.key = clampf(E[kKeyFollow], 0.0f, 1.0f) * (1.0f / 12.0f);
            S.velAmt = clampf(E[kVelVcf], 0.0f, 1.0f);
            S.gateVca = enumOf(E[kVcaMode], 1) == kVcaGate;
            // Attack: an RC curve towards 1.3 that reaches 1 after Attack seconds.
            const float a = E[kAttack];
            S.attInstant = a <= kBlockT;
            S.attC = S.attInstant ? 0.0f : fastExp2(-1.466f * kLog2e * kBlockT / a);
            S.decC = blockCoef(E[kDecay]);
            S.relC = blockCoef(E[kRelease]);
            S.sustain = clampf(E[kSustain], 0.0f, 1.0f);
            S.delay = clampf(E[kLfoDelay], 0.0f, 5.0f);
            S.chorusMode = uint8_t(enumOf(E[kChorus], kChorusII));
            S.serial = p.serial;
            S.valid = 1;
        }
        S.voiced = 0;
        S.lfoInc = clampf(E[kLfoRate], 0.0f, 20.0f) * kBlockT;
        S.lfoPh0 = S.lfoPh1;
        float ph = S.lfoPh1 + S.lfoInc;
        if (ph >= 1.0f) ph -= float(int(ph));
        S.lfoPh1 = ph;
    }

    JU6_PER_BLOCK void noteOn(SynthVoice& v, const SynthParams& p, const SynthNote& n) override {
        SlotState& S = v.slotScratch->as<SlotState>();
        VoiceState& V = v.as<VoiceState>();
        const bool fresh = !n.reused || !V.started;
        if (fresh) {
            // A fresh voice: the DCO is free-running, so its phase is arbitrary.
            S.seed = S.seed * 1664525u + 1013904223u;
            V.ph = float(S.seed >> 8) * (1.0f / 16777216.0f);
            V.sub = (S.seed & 0x80u) ? 1.0f : -1.0f;
            V.noise = S.seed ^ 0x9E3779B9u;
        }
        if (!n.overlap) {
            V.stage = kAtt;   // from the current level (no click on a reused voice)
            V.tOn = 0.0f;
        }
        latchChord(V, S, p, fresh);   // PARA
        V.pitch = n.pitch;
        V.vel = clampf(n.velocity, 0.0f, 1.0f);   // 1.0 with the Volume parameter (the host applies the velocity as Volume gain)
        V.velN = notehost::velocityByte();         // the real velocity for Velocity: without the query (a firmware before 2.1.0) vel keeps the old path
        V.gate = 1;
        V.started = 1;
        // A fresh voice reports full level (the framework must not take it as
        // a steal victim before its first block, as FM4).
        v.level = n.reused ? V.amp : 1.0f;
    }

    void noteOff(SynthVoice& v, const SynthParams&) override {
        VoiceState& V = v.as<VoiceState>();
        V.gate = 0;
        if (V.stage != kIdle) V.stage = kRel;
    }

    JU6_PER_BLOCK bool render(SynthVoice& v, const SynthParams& p, float g0, float gInc, float* L, float* R) override {
        VoiceState& V = v.as<VoiceState>();
        if (!V.started || p.count < kParamCount) {
            v.level = 0.0f;
            return false;
        }
        SlotState& S = v.slotScratch->as<SlotState>();
        S.voiced = 1;   // the chorus input is not silent this block
        // ADSR (one block step).
        const float env0 = V.env;
        float e = V.env;
        switch (V.stage) {
            case kAtt:
                e = S.attInstant ? 1.0f : kAttOver - (kAttOver - e) * S.attC;
                if (e >= 1.0f) {
                    e = 1.0f;
                    V.stage = kDec;
                }
                break;
            case kDec:   // and holds at Sustain (snapped: no endless approach, no subnormals)
                e = S.sustain + (e - S.sustain) * S.decC;
                if (__builtin_fabsf(e - S.sustain) < 1.0e-5f) e = S.sustain;
                break;
            case kRel:
                e *= S.relC;
                if (e < 1.0e-4f) {
                    e = 0.0f;
                    V.stage = kIdle;
                }
                break;
            default: e = 0.0f; break;
        }
        V.env = e;
        // LFO with the per-voice delay: held back for the first half of Delay, then fades in.
        const float tOn0 = V.tOn;
        V.tOn = tOn0 + kBlockT > 60.0f ? 60.0f : tOn0 + kBlockT;
        auto fade = [&S](float t) {
            if (S.delay <= 0.0f) return 1.0f;
            return clampf((t - 0.5f * S.delay) * (2.0f / S.delay), 0.0f, 1.0f);
        };
        const float raw0 = lfoTri(S.lfoPh0), raw1 = lfoTri(S.lfoPh1);
        const float lfo0 = raw0 * fade(tOn0), lfo1 = raw1 * fade(V.tOn);
        // DCO increments.
        Ramp r;
        constexpr float n = 1.0f / float(kBlock);
        const float dt0 = clampf(440.0f * kInvFs * fastExp2((V.pitch + v.bendStart + S.vib * lfo0 - 69.0f) * (1.0f / 12.0f)),
                                 1.0e-5f, 0.45f);
        const float dt1 = clampf(440.0f * kInvFs * fastExp2((V.pitch + v.bend + S.vib * lfo1 - 69.0f) * (1.0f / 12.0f)),
                                 1.0e-5f, 0.45f);
        r.dt = dt0;
        r.ddt = (dt1 - dt0) * n;
        r.idt = 1.0f / dt0;
        r.didt = (1.0f / dt1 - r.idt) * n;
        // Pulse duty: 50 % at PW 0 down to 5 % at PW 100 % (LFO mode: swept by the LFO).
        const float pw0 = 0.5f - 0.45f * S.pw * (S.pwLfo ? 0.5f + 0.5f * raw0 : 1.0f);
        const float pw1 = 0.5f - 0.45f * S.pw * (S.pwLfo ? 0.5f + 0.5f * raw1 : 1.0f);
        r.pw = pw0;
        r.dpw = (pw1 - pw0) * n;
        // VCF cutoff: Env (velocity-scaled), LFO, key follow around C4.
        const float velE = V.velN ? float(V.velN) * (1.0f / 127.0f) : V.vel;   // the host's own float of the velocity byte
        const float envOct = S.envOct * (1.0f - S.velAmt * (1.0f - velE));
        const float keyOct = S.key * (V.pitch - 60.0f);
        auto stageGain = [&S](float oct) {
            const float hz = clampf(S.cutoff * fastExp2(oct), 8.0f, 0.45f * kSampleRate);
            const float t = tanPade(kPi * hz * kInvFs);
            return t / (1.0f + t);
        };
        const float G0 = stageGain(envOct * env0 + S.lfoOct * lfo0 + keyOct);
        const float G1 = stageGain(envOct * e + S.lfoOct * lfo1 + keyOct);
        const float k0 = V.kSet ? V.k : S.k, k1 = S.k;   // Resonance glides across the block
        V.k = k1;
        V.kSet = 1;
        const float r0 = 1.0f / (1.0f + k0 * G0 * G0 * G0 * G0), r1 = 1.0f / (1.0f + k1 * G1 * G1 * G1 * G1);
        r.G = G0;
        r.dG = (G1 - G0) * n;
        r.r = r0;
        r.dr = (r1 - r0) * n;
        r.k = k0;
        r.dk = (k1 - k0) * n;
        // VCA: the ADSR, or the gate (full level at once, closed at the gate off).
        const float a1 = S.gateVca ? (V.gate ? 1.0f : 0.0f) : e;
        V.amp = a1;
        // The output ramp runs from the last block's VCA x trim (the Resonance make-up
        // changes with a macro: no step at the block boundary).
        const float out1 = a1 * kOutTrim * S.comp;
        const float gEnd = g0 + gInc * float(kBlock);
        r.a = V.out * g0;
        r.da = (out1 * gEnd - V.out * g0) * n;
        V.out = out1;
        if (V.nChord) {   // PARA
            const uint32_t sb = V.strumBlk;
            const bool rootOn = V.onset[0] <= sb;
            chordOsc(gChordBuf, V, S, r, sb);
            kernel<true>(L, R, V, S, r, gChordBuf, rootOn, rampGain(V, 0));
            if (!rootOn) V.ph = 0.5f;   // a down strum holds the played note back, its phase waits
            if (sb < 255u) V.strumBlk = uint8_t(sb + 1u);
        } else {
            kernel<false>(L, R, V, S, r, nullptr, true, 1.0f);
        }
        v.level = a1;
        // Env VCA: the release ended, or a held note decayed to Sustain 0.
        const bool done = S.gateVca ? (!V.gate && a1 == 0.0f)
                                    : (V.stage == kIdle || (V.stage == kDec && e == 0.0f && S.sustain == 0.0f));
        if (done) {
            V.started = 0;
            V.stage = kIdle;
            V.env = 0.0f;
            return false;
        }
        return true;
    }

    // The chorus on the slot's voice sum (mono in, stereo out); true while
    // its line may still hold sound (the tail after the last voice: until
    // bbd::kTailFrames frames went in without a voice).
    bool slotPost(int slot, SynthSlotScratch& sc, const SynthParams& p, float* L, float* R) override {
        SlotState& S = sc.as<SlotState>();
        if (!S.valid || p.count < kParamCount || unsigned(slot) >= unsigned(kSynthSlots)) return false;
        if (!S.chorusMode && S.chorus.wet <= 0.0f) return false;   // Off: the bus untouched
        int16_t* const line = gChorusLine[slot];
        if (!S.lineReady) {
            bbd::clear(S.chorus, line);
            S.lineReady = 1;
        }
        S.quiet = S.voiced ? 0u : (S.quiet < bbd::kTailFrames ? S.quiet + kBlock : S.quiet);
        return bbd::process(S.chorus, line, S.chorusMode, 1.0f, 1.0f, kChorusTone, L, R, kBlock) &&
               S.quiet < bbd::kTailFrames;
    }
};

Ju6Engine gJu6;

}  // namespace

ISynthEngine* engine() { return &gJu6; }

float chorusDelay(const SynthSlotScratch& sc, int c) {
    const SlotState& S = sc.as<SlotState>();
    return c ? S.chorus.dr : S.chorus.dl;
}

}  // namespace ju6
}  // namespace audio
}  // namespace ot
