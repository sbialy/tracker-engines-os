// psyn2plg: a tracker-ce CustomSynthVoice engine as a tracker-ff plug_synth engine (ot::audio::ISynthEngine, synth_plug.h). Target only.
//
// What maps to what:
//   note_on        the voice record gets a voice object, its parameters are pushed, then MidiEvent kNoteOn (note, velocity byte from
//                  SynthNote.velocity: the engine has no volume_param, so the host passes the note velocity there, open_synth.cpp)
//   note_off       clearPreviousNotes (the host owns polyphony, so a released voice never falls back to an older held note), kNoteOff
//   render         changed parameters as onParamChange (below), the bend (SynthVoice.bend, semitones) into pitchBendSemitones, then
//                  renderVoiceAudio into two block buffers, added into L and R with the host's gain ramp (g0, g += gInc)
//   parameters     per voice: the bits of every params.end[i] the voice last saw; a change calls onParamChange(i, value) once.
//                  That is the CE contract (an event per change, per voice). The per-block ramp of plug_synth is not used: a CE engine
//                  steps to the new value at the block start, as on Tracker+ / Mini CE.
//   metadata       the static tables of <engine>_meta.h (gen_meta.py, at build time). createMetadata runs here only to fill the
//                  parameter handler table (main thread, first slot_reset or set_work), nothing of its display data is kept.
//   voices         PSYN2PLG_VOICES objects (8) in the host's work memory (SDRAM, work_bytes), built in place at set_work. A voice runs
//                  from one SRAM copy in the bss (the hot slot): before any call the shim copies the voice into it (and the previous
//                  one back), so the audio code touches SRAM only. One swap is about 2 x sizeof(voice) / 4 uncached SDRAM accesses.
//   idle           render returns 0 when !isActive(): tickIdle drift between notes is not run (a CE host runs it).
//   not mapped     CC, aftertouch, program change, clock (ABI 1.6 has no event for them), aux outputs, renderGraph, randomizePatch
//                  (the host's Randomize with the engine's cpu_rules), sample slots beyond slot 0.
//   sample slot 0  with PSYN2PLG_SAMPLE_PARAM: the host's PLUG_EXT_SAMPLE (psyn2plg_sample.h). One shim Patch per part: before note_on and
//                  render the voice points at the Patch of its part (SynthVoice.slot), whose getSample(0) is the host's sample of that
//                  part (host memory, read only), or none. The host loads it in the wrapper's service (main thread).
// No heap, no static constructor: every object is built at run time in plugin memory.
#pragma once

#include "audio/synth_engine.h"
#include "psyn2plg_sample.h"

#include <new>

#ifndef PSYN2PLG_VOICES
#define PSYN2PLG_VOICES 8
#endif

namespace psyn2plg
{
using ot::audio::SynthNote;
using ot::audio::SynthParams;
using ot::audio::SynthSlotScratch;
using ot::audio::SynthVoice;
using polysynth::AudioBufferRef;
using polysynth::AudioBufferStereoRef;
using polysynth::InstrumentVoice;
using polysynth::MidiEvent;
using polysynth::Patch;

template<class V, int kParams>
class Engine final : public ot::audio::ISynthEngine
{
  public:
    static constexpr int kVoices = PSYN2PLG_VOICES;
    // a voice object and the parameter bits it last saw, in the work memory
    struct Slot
    {
        alignas(8) unsigned char obj[sizeof(V)];
        uint32_t last[kParams];
    };
    static constexpr uint32_t kWorkBytes = uint32_t(kVoices * sizeof(Slot));

    int32_t id() const override { return 0; }
    const char* name() const override { return "psyn"; }

    void slotReset(SynthSlotScratch&) override { handlers(); }
    void setTempo(float bpm) override { st.ctx.tempo = bpm; }

    void noteOn(SynthVoice& v, const SynthParams& p, const SynthNote& n) override
    {
        handlers();
        const int k = entryFor(&v, true);
        if (k < 0)
        {
            return;
        }
        V& voice = hot(k);
        bindSample(voice, v.slot);
        if (!n.reused)
        {
            voice.reset();
            voice.psyn2plgClearNotes();
        }
        push(k, voice, p);
        voice.psyn2plgSetBend(v.bend);
        MidiEvent e{};
        e.type = MidiEvent::Type::kNoteOn;
        e.data.note.note = n.note;
        const int vel = int(n.velocity * 127.0f + 0.5f);
        e.data.note.velocity = uint8_t(vel < 0 ? 0 : (vel > 127 ? 127 : vel));
        voice.onMidiEvent(st.ctx, e);
    }

    void noteOff(SynthVoice& v, const SynthParams&) override
    {
        const int k = entryFor(&v, false);
        if (k < 0)
        {
            return;
        }
        V& voice = hot(k);
        voice.clearPreviousNotes();
        MidiEvent e{};
        e.type = MidiEvent::Type::kNoteOff;
        e.data.note.note = v.note;
        voice.onMidiEvent(st.ctx, e);
    }

    bool render(SynthVoice& v, const SynthParams& p, float g0, float gInc, float* L, float* R) override
    {
        const int k = entryFor(&v, false);
        if (k < 0)
        {
            return false;
        }
        V& voice = hot(k);
        bindSample(voice, v.slot);
        push(k, voice, p);
        voice.psyn2plgSetBend(v.bend);
        if (!voice.isActive())
        {
            v.level = 0.0f;
            return false;
        }
        voice.renderVoiceAudio(st.ctx, AudioBufferStereoRef{ AudioBufferRef(st.bufL, polysynth::kAudioBufferSize),
                                                             AudioBufferRef(st.bufR, polysynth::kAudioBufferSize) });
        float g = g0, peak = 0.0f;
        for (int i = 0; i < polysynth::kAudioBufferSize; i++)
        {
            const float l = st.bufL[i], r = st.bufR[i];
            L[i] += l * g;
            R[i] += r * g;
            const float a = l < 0.0f ? -l : l, b = r < 0.0f ? -r : r;
            peak = a > peak ? a : peak;
            peak = b > peak ? b : peak;
            g += gInc;
        }
        v.level = peak < 1.0f ? peak : 1.0f;
        return voice.isActive();
    }

    // PLUG_EXT_SYNTH set_work (main thread, after init, before audio): the voice objects
    void setWork(void* w, uint32_t bytes)
    {
        handlers();
        st.work = (w && bytes >= kWorkBytes) ? static_cast<Slot*>(w) : nullptr;
        st.resident = 0;
        for (auto& e : st.keys)
        {
            e = Key{};
        }
        if (!st.work)
        {
            return;
        }
        for (int i = 0; i < kVoices; i++)
        {
            V* voice = new (st.work[i].obj) V(i);
            voice->setPatch(&st.patches[0]);
        }
    }

    Patch& patch() { return st.patches[0]; }

  private:
    struct Key
    {
        const SynthVoice* key = nullptr;
        uint32_t stamp = 0;
    };
    struct State
    {
        // every member initialised, so the object is constant initialised (bss, no static constructor)
        Slot* work = nullptr;
        int resident = 0;   // 1 + the voice in hot (its work slot is stale meanwhile), 0 none
        uint32_t stampCounter = 0;
        Key keys[kVoices] = {};
        Patch patches[ot::audio::kSynthSlots] = {};   // one per part: its sample slot
        polysynth::InstrumentVoice::InstrumentVoiceContext ctx = { 0.0f, 0.0f };   // all zero: bss (handlers() sets it)
        alignas(8) unsigned char hot[sizeof(V)] = {};
        float bufL[polysynth::kAudioBufferSize] = {};
        float bufR[polysynth::kAudioBufferSize] = {};
    };

    // The parameter handler table of the voice class (static, bss): createMetadata fills it, once
    static void handlers()
    {
        if (!V::psyn2plgHandlersReady())
        {
            Patch::Metadata m;
            V::createMetadata(st.patches[0], m);
        }
        if (st.ctx.tempo == 0.0f)
        {
            st.ctx.tempo = 120.0f;
            st.ctx.pitchbendRangeSemitones = 2.0f;
        }
    }

    // The voice plays the sample of its part (slot 0 of a CE engine): the host's, read once per call, or none
    static void bindSample(V& voice, unsigned part)
    {
        part = part < unsigned(ot::audio::kSynthSlots) ? part : 0u;
        Patch& pt = st.patches[part];
        pt.sample = nullptr;
        const plug_ext_sample* x = g_sampleExt;
        if (x)
        {
            const plug_sample* s = x->get(part);
            const uint32_t frames = s ? s->frames : 0u;
            if (frames && s->data)
            {
                polysynth::Sample* d = new (samples[part]) polysynth::Sample{};
                d->data = std::span<polysynth::sample_store_t>(const_cast<int16_t*>(s->data), frames);
                d->format.channels = 1;
                d->format.sampleRate = int(s->rate);
                d->ready = true;
                d->basePitch = polysynth::note_t(s->base_note);
                pt.sample = d;
            }
        }
        voice.setPatch(&pt);
    }

    // voice k in the hot slot (copied in, the previous resident copied back): plain bytes, the objects hold no pointer into themselves
    static V& hot(int k)
    {
        if (st.resident != k + 1)
        {
            if (st.resident)
            {
                __builtin_memcpy(st.work[st.resident - 1].obj, st.hot, sizeof(V));
            }
            __builtin_memcpy(st.hot, st.work[k].obj, sizeof(V));
            st.resident = k + 1;
        }
        return *std::launder(reinterpret_cast<V*>(st.hot));
    }

    static void push(int k, V& voice, const SynthParams& p)
    {
        uint32_t* last = st.work[k].last;
        const int n = p.count < kParams ? p.count : kParams;
        for (int i = 0; i < n; i++)
        {
            uint32_t b;
            __builtin_memcpy(&b, &p.end[i], 4);
            if (b != last[i])
            {
                last[i] = b;
                voice.onParamChange(i, p.end[i]);
            }
        }
    }

    // The voice object of a host voice record: its own, else a free one, an idle one, the oldest (the host has at most
    // kSynthMaxVoices records, more only on the Synth play page, where the oldest object is taken over)
    static int entryFor(const SynthVoice* key, bool allocate)
    {
        if (!st.work)
        {
            return -1;
        }
        int freeK = -1, idleK = -1, oldK = -1;
        for (int i = 0; i < kVoices; i++)
        {
            const Key& e = st.keys[i];
            if (e.key == key)
            {
                return i;
            }
            if (!e.key)
            {
                freeK = freeK < 0 ? i : freeK;
            }
            else if (idleK < 0 && !voiceAt(i).isActive())
            {
                idleK = i;
            }
            if (oldK < 0 || e.stamp < st.keys[oldK].stamp)
            {
                oldK = i;
            }
        }
        if (!allocate)
        {
            return -1;
        }
        const int k = freeK >= 0 ? freeK : (idleK >= 0 ? idleK : oldK);
        st.keys[k].key = key;
        st.keys[k].stamp = ++st.stampCounter;
        for (int i = 0; i < kParams; i++)
        {
            st.work[k].last[i] = 0xFFFFFFFFu;   // a NaN no host writes: every parameter is pushed at the note-on
        }
        return k;
    }
    // the object as it is now (the hot copy when resident), for isActive only
    static V& voiceAt(int k)
    {
        return *std::launder(reinterpret_cast<V*>(k + 1 == st.resident ? st.hot : st.work[k].obj));
    }

    static inline State st;
    // what st.patches[i].sample points at while the host has a sample: raw bytes (bss), built at every bind (Sample has member
    // initialisers: as an object it would be a static constructor, inside State it would move all of State into the image)
    alignas(polysynth::Sample) static inline unsigned char samples[ot::audio::kSynthSlots][sizeof(polysynth::Sample)];
};
} // namespace psyn2plg

// The engine object and the three functions the engine definition (engine_<id>.cpp) and the plugin wrapper link against
#define PSYN2PLG_DEFINE_ENGINE(T)                                                                                       \
    namespace psyn2plg                                                                                                  \
    {                                                                                                                   \
    namespace                                                                                                           \
    {                                                                                                                   \
    Engine<T, PSYN2PLG_PARAM_COUNT> gEngine;                                                                            \
    }                                                                                                                   \
    ot::audio::ISynthEngine* engine() { return &gEngine; }                                                              \
    uint32_t workBytes() { return Engine<T, PSYN2PLG_PARAM_COUNT>::kWorkBytes; }                                        \
    void setWork(void* w, uint32_t bytes) { gEngine.setWork(w, bytes); }                                                \
    }
