// psyn2plg: the tracker-ce .psyn C++ voice SDK surface (synth/include/PolySynth/sdk/SynthVoiceSDK.h and the parts of Core.h,
// MidiEvent.h, Patch.h and InstrumentVoice.h a CustomSynthVoice engine uses), rewritten so that an MIT CE engine source compiles
// unchanged into a tracker-ff plug_synth .plg. Two modes:
//
//   target (default)   arm-none-eabi, inside the plugin. No heap, no std::string / std::vector / std::function at run time. The
//                      metadata types are inert: createMetadata() runs once (main thread, slotReset) and only registers the
//                      parameter handlers, every display field, formatter, layout and macro it builds is dropped by the compiler.
//   PSYN2PLG_GEN       the host (Mac, Linux) metadata generator: the same types record everything, psyn2plg_gen.h turns it into
//                      the static plug_synth tables (gen_meta.py writes <engine>_meta.h).
//
// CustomSynthVoice (note stack, legato, bend, parameter dispatch), fastSine and fastPow2 are copied from tracker-ce origin/main
// 95333a08 (MIT, Copyright (c) 2020-2026 Polyend Sp. z o.o. and Polyend Tracker Community Edition Contributors, see NOTICE.md).
// One change: fastSine and fastPow2 round with psyn2plg::roundExact / floorExact instead of __builtin_roundf / __builtin_floorf,
// which are libm calls on the Cortex-M4 FPv4 (the M7 has vrinta / vrintm). Both give the same bits for every float input.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>

#ifdef PSYN2PLG_GEN
#include <cstdio>
#include <functional>
#include <vector>
#endif

#ifndef PSYN2PLG_PARAM_COUNT
#error "define PSYN2PLG_PARAM_COUNT (the engine's parameter count, its param id enum's highest value + 1)"
#endif

// The CE enum helpers: *SomeEnum::kValue is the underlying number
template<class E, std::enable_if_t<std::is_enum_v<E>, int> = 0>
constexpr auto operator*(E e)
{
    return static_cast<std::underlying_type_t<E>>(e);
}

namespace enumutil
{
// The CE EnumMax finds the highest enumerator by name parsing. The shim takes it from the build (PSYN2PLG_PARAM_COUNT): the generator
// checks that the engine registers exactly that many parameters.
template<class T>
struct EnumMax
{
    static constexpr int value = PSYN2PLG_PARAM_COUNT - 1;
};
}

namespace psyn2plg
{
// roundf: the nearest integer, halves away from zero, the sign of a zero result kept. Exact for every float (|x| >= 2^23, inf and
// NaN are returned as they are). Inline, so the M4 never calls libm for it.
inline float roundExact(float x)
{
    uint32_t xe;   // psyn2plg: |x| >= 2^23, inf and NaN read off the exponent field (>= 150), one int compare instead of two float ones
    __builtin_memcpy(&xe, &x, 4);
    if (((xe >> 23) & 0xffu) >= 150u)
    {
        return x;
    }
    const float t = static_cast<float>(static_cast<int32_t>(x));   // truncated, exact below 2^23
    const float d = x - t;                                          // exact
    float r = t;
    if (d >= 0.5f)
    {
        r = t + 1.0f;
    }
    else if (d <= -0.5f)
    {
        r = t - 1.0f;
    }
    uint32_t bx, br;
    __builtin_memcpy(&bx, &x, 4);
    __builtin_memcpy(&br, &r, 4);
    br |= bx & 0x80000000u;   // r is t (same sign as x or +0) or one step away from zero: or-ing the sign only fixes a +0
    __builtin_memcpy(&r, &br, 4);
    return r;
}

// floorf, exact for every float (|x| >= 2^23, inf and NaN as they are, -0 stays -0)
inline float floorExact(float x)
{
    uint32_t xe;   // psyn2plg: |x| >= 2^23, inf and NaN read off the exponent field (>= 150), one int compare instead of two float ones
    __builtin_memcpy(&xe, &x, 4);
    if (((xe >> 23) & 0xffu) >= 150u)
    {
        return x;
    }
    float t = static_cast<float>(static_cast<int32_t>(x));
    if (t > x)
    {
        t -= 1.0f;
    }
    uint32_t bx, bt;
    __builtin_memcpy(&bx, &x, 4);
    __builtin_memcpy(&bt, &t, 4);
    if (bt == 0u)   // -0.x truncates to +0 and is not below x, so t is +0: floor(-0) is -0, floor(+0.x) is +0
    {
        bt = bx & 0x80000000u;
        __builtin_memcpy(&t, &bt, 4);
    }
    return t;
}

// boost::container::static_vector, the members CustomSynthVoice uses, same element order after erase
template<class T, size_t N>
class StaticVec
{
  public:
    T* begin() { return d; }
    T* end() { return d + n; }
    const T* begin() const { return d; }
    const T* end() const { return d + n; }
    size_t size() const { return n; }
    static constexpr size_t capacity() { return N; }
    bool empty() const { return n == 0; }
    T& back() { return d[n - 1]; }
    T& operator[](size_t i) { return d[i]; }
    void clear() { n = 0; }
    void push_back(const T& v)
    {
        if (n < N)
        {
            d[n++] = v;
        }
    }
    T* erase(T* it)
    {
        for (T* p = it; p + 1 < d + n; ++p)
        {
            *p = *(p + 1);
        }
        --n;
        return it;
    }
    void resize(size_t c) { n = c < N ? c : N; }

  private:
    T d[N] = {};   // initialised: a static one is constant initialised (no static constructor in a plugin)
    size_t n = 0;
};

#ifdef PSYN2PLG_GEN
template<class T>
using Vec = std::vector<T>;
using Str = std::string;
#else
// Target mode: a value that takes anything and keeps nothing (display strings, formatters, layouts, macros)
struct Inert
{
    constexpr Inert() = default;
    template<class T>
    constexpr Inert(T&&)
    {
    }
    template<class T>
    constexpr Inert(std::initializer_list<T>)
    {
    }
    template<class T>
    constexpr Inert& operator=(T&&)
    {
        return *this;
    }
    template<class T>
    void push_back(T&&)
    {
    }
    void resize(size_t) {}
    void shrink_to_fit() {}
};
// A list that takes its elements (braced lists of designated initializers need the element type) and keeps none
template<class T>
struct InertVec
{
    constexpr InertVec() = default;
    constexpr InertVec(std::initializer_list<T>) {}
    void push_back(const T&) {}
    void resize(size_t) {}
    void shrink_to_fit() {}
};
template<class T>
using Vec = InertVec<T>;
using Str = Inert;
#endif
} // namespace psyn2plg

// fmt::format: the generator formats for real (the {:.Nf} {:d} {} subset the CE formatters use), the target only declares it
namespace fmt
{
#ifdef PSYN2PLG_GEN
namespace detail
{
inline void one(std::string& out, const char*& f, double v, bool isInt)
{
    const char* open = std::strchr(f, '{');
    if (!open)
    {
        return;
    }
    out.append(f, open);
    const char* close = std::strchr(open, '}');
    std::string spec(open + 1, close);
    char buf[64];
    if (spec.size() > 2 && spec[0] == ':' && spec[1] == '.')
    {
        std::snprintf(buf, sizeof buf, ("%." + spec.substr(2, spec.size() - 3) + "f").c_str(), v);
    }
    else if (isInt || spec == ":d")
    {
        std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(v));
    }
    else
    {
        std::snprintf(buf, sizeof buf, "%g", v);
    }
    out += buf;
    f = close + 1;
}
} // namespace detail
template<class... A>
std::string format(const char* f, A... a)
{
    std::string out;
    (detail::one(out, f, static_cast<double>(a), std::is_integral_v<A>), ...);
    out += f;
    return out;
}
#else
template<class... A>
std::string format(const char* f, A... a);   // never defined: only the unused formatter bodies name it
#endif
} // namespace fmt

namespace polysynth
{
using note_t = int;
using sample_t = float;
using sample_store_t = int16_t;
static constexpr int kAudioBufferSize = 128;
using AudioBufferRef = std::span<sample_t, kAudioBufferSize>;
using AudioBufferStereoRef = std::array<AudioBufferRef, 2>;
template<class T>
using tiny_optional = std::optional<T>;
static constexpr note_t kOneOctaveNotes = 12;
static constexpr note_t kNoteC4 = 60;
static constexpr note_t kNoteA4 = 69;

struct Sample
{
    std::span<sample_store_t> data;
    struct Format
    {
        int channels;
        int sampleRate;
    } format;
    bool ready = true;
    note_t basePitch = kNoteC4;
};

struct MidiEvent
{
    enum class Type : uint8_t
    {
        kNone,
        kClock,
        kStart,
        kStop,
        kContinue,
        kNoteOn,
        kNoteOff,
        kControlChange,
        kProgramChange,
        kPitchBendChange,
        kPolyAftertouch,
        kChannelAftertouch,
    } type;
    uint8_t channel;
    union Data
    {
        struct Note
        {
            uint8_t note;
            uint8_t velocity;
            static constexpr uint8_t kMaxVelocity = 127;
        } note;
        struct PitchBendChange
        {
            int16_t value;
            static constexpr int16_t kMinValue = -8192;
            static constexpr int16_t kMaxValue = 8191;
        } pitchBendChange;
    } data;
};

class Patch
{
  public:
    using paramvalue_t = float;
    using optional_paramvalue_t = tiny_optional<paramvalue_t>;
    enum class ParamChangeSource
    {
        kUser,
        kPatchAssign,
        kMacro,
        kMidi,
    };

    struct Metadata
    {
        struct Param
        {
            enum class Curve : uint8_t
            {
                kLinear,
                kExponential,
                kExponentialSteep,
                kPower,
            };
            enum class MacroOperation : uint8_t
            {
                kAdd,
                kMult,
            };
            psyn2plg::Str displayName;
            optional_paramvalue_t defaultValue = std::nullopt;
            float minValue = -32768.0f;
            float maxValue = 32767.0f;
            Curve editCurve = Curve::kLinear;
            MacroOperation macroOperation = MacroOperation::kAdd;
            bool isEnum = false;
            std::optional<int> midiCC = std::nullopt;
            bool invalidatesOtherMetadata = false;
#ifdef PSYN2PLG_GEN
            std::function<std::string(const Patch& patch, paramvalue_t value)> valueFormatter = {};
#else
            psyn2plg::Inert valueFormatter = {};
#endif
        };
        struct Macro
        {
            struct ParamModifier
            {
                tiny_optional<int> paramId;
                float amount;
            };
            psyn2plg::Str displayName;
            psyn2plg::Vec<ParamModifier> modifiers = {};
            bool bipolar = false;
            bool perVoice = false;
            bool system = false;
        };
        struct SampleSlot
        {
            psyn2plg::Str displayName;
            enum Type
            {
                kSample,
                kWaveTable,
            } type;
            int section = 0;
            int subsection = 0;
            psyn2plg::Str defaultSamplePath = {};
        };
        enum class OutputChannels
        {
            kNone,
            kMono,
            kStereo,
        };
        struct EditorLayout
        {
            struct EditorElement
            {
                enum class Type
                {
                    kEmpty,
                    kParam,
                    kSampleSlot
                } type = Type::kEmpty;
                int id = -1;
            };
            struct EditorSubsection
            {
                psyn2plg::Str name{};
                psyn2plg::Vec<EditorElement> elements;
            };
            struct EditorSection
            {
                psyn2plg::Str name{};
                psyn2plg::Str shortName{};
                psyn2plg::Vec<EditorSubsection> subsections{};
                psyn2plg::Vec<EditorElement> elements{};
            };
            psyn2plg::Vec<EditorSection> sections;
        };
#ifdef PSYN2PLG_GEN
        std::vector<Param> params = {};
        std::vector<SampleSlot> sampleSlots = {};
        EditorLayout layoutFlat, layout33, layout23;
        std::function<void(std::vector<Macro>& macros)> initDefaultMacros{ [](auto&) {} };
#else
        psyn2plg::InertVec<Param> params;
        psyn2plg::InertVec<SampleSlot> sampleSlots;
        EditorLayout layoutFlat, layout33, layout23;
        psyn2plg::Inert initDefaultMacros;
#endif
        OutputChannels outputChannels = OutputChannels::kNone;
        int maxVoices = 8;
    };

    // The shim's patch: what a voice may ask (getSample). Parameter writes (randomizePatch) are the generator's only.
    const Sample* getSample(int slot) const { return slot == 0 ? sample : nullptr; }
    void setParamValue(int id, optional_paramvalue_t v, ParamChangeSource)
    {
#ifdef PSYN2PLG_GEN
        if (v && id >= 0 && id < PSYN2PLG_PARAM_COUNT)
        {
            values[id] = *v;
        }
#else
        (void)id;
        (void)v;
#endif
    }
    const Sample* sample = nullptr;
#ifdef PSYN2PLG_GEN
    float values[PSYN2PLG_PARAM_COUNT] = {};
#endif
};

class InstrumentVoice
{
  public:
    struct InstrumentVoiceContext
    {
        float tempo;
        float pitchbendRangeSemitones = 2.0f;
    };
    // No virtual destructor: voices are built in place in plugin memory and never deleted (no operator delete in a plugin)
    virtual void onMidiEvent(const InstrumentVoiceContext& ctx, const MidiEvent& event) = 0;
    virtual void onParamChange(int paramId, Patch::optional_paramvalue_t newValue) = 0;
    virtual void renderVoiceAudio(const InstrumentVoiceContext&, std::optional<AudioBufferStereoRef>, AudioBufferStereoRef) {}
    virtual void renderVoiceAudio(const InstrumentVoiceContext&, std::optional<AudioBufferStereoRef>, AudioBufferStereoRef,
                                  std::span<AudioBufferRef>)
    {
    }
    virtual void tickIdle(const InstrumentVoiceContext&) {}
    virtual void renderGraph(std::span<float> points) { std::fill(points.begin(), points.end(), 0.0f); }
    virtual bool isActive() = 0;
    virtual bool handlesNote(note_t note) = 0;
    virtual bool handlesAnyNote() = 0;
    virtual tiny_optional<note_t> getLastNote() = 0;
    virtual tiny_optional<float> getCurrentNoteVelocity() = 0;
    virtual void clearPreviousNotes() {}
    virtual void reset() {}
    [[nodiscard]] Patch* getPatch() const { return patch; }
    void setPatch(Patch* p) { patch = p; }

  protected:
    ~InstrumentVoice() = default;

  private:
    Patch* patch = nullptr;
};

namespace sdk
{
static constexpr float kSampleRate = 44100.0f;
static constexpr float kNoteA4Freq = 440.0f;
using EditorSection = Patch::Metadata::EditorLayout::EditorSection;
using EditorSubsection = Patch::Metadata::EditorLayout::EditorSubsection;
using EditorElement = Patch::Metadata::EditorLayout::EditorElement;
using Param = Patch::Metadata::Param;

// tracker-ce SynthVoiceSDK.h fastSine, rounding through roundExact (bit identical to __builtin_roundf)
inline float fastSine(float phase)
{
    // psyn2plg: phase - roundExact(phase) without the round: d = phase - trunc(phase) is exact, and so are d - 1 / d + 1 (the
    // same values as phase - (trunc +- 1)). d + 0.0f turns the -0 of a -0 phase into the +0 the sign-fixed round gives. The
    // |phase| >= 2^23 / inf / NaN check reads the exponent field (>= 150) instead of two float compares. Same bits for every input.
    float t;
    uint32_t pb;
    __builtin_memcpy(&pb, &phase, 4);
    if (((pb >> 23) & 0xffu) >= 150u)
    {
        t = phase - phase;
    }
    else
    {
        const float d = phase - static_cast<float>(static_cast<int32_t>(phase));
        if (d >= 0.5f)
        {
            t = d - 1.0f;
        }
        else if (d <= -0.5f)
        {
            t = d + 1.0f;
        }
        else
        {
            t = d + 0.0f;
        }
    }
    if (t > 0.25f)
    {
        t = 0.5f - t;
    }
    else if (t < -0.25f)
    {
        t = -0.5f - t;
    }
    const float t2 = t * t;
    return t * (6.283164f + t2 * (-41.337143f + t2 * (81.340782f + t2 * -70.993568f)));
}

// tracker-ce SynthVoiceSDK.h fastPow2, flooring through floorExact (bit identical to __builtin_floorf)
inline float fastPow2(float x)
{
    x = std::clamp(x, -126.0f, 127.0f);
    // psyn2plg: x is in [-126, 127] here (or NaN), so floorExact's |x| >= 2^23 check is dead: floor through the int directly. Same
    // whole and same f for every input (a -0 whole only differs in the sign of a zero f, which 1 + f * (...) drops), cheaper on FPv4.
    int32_t wi = static_cast<int32_t>(x);
    float whole = static_cast<float>(wi);
    if (whole > x)
    {
        whole -= 1.0f;
        wi -= 1;
    }
    const float f = x - whole;
    const float mantissa =
      1.0f + f * (0.69315249f +
                  f * (0.24015281f + f * (0.05583591f + f * (0.0089734f + f * 0.00188529f))));
    const union
    {
        uint32_t bits;
        float value;
    } scale = { static_cast<uint32_t>(wi + 127) << 23 };   // psyn2plg: wi == (int32_t)whole
    return mantissa * scale.value;
}

inline float noteToFreq(note_t note, float detuneSemitones = 0.0f)
{
    return kNoteA4Freq * fastPow2((static_cast<float>(note - kNoteA4) + detuneSemitones) * (1.0f / static_cast<float>(kOneOctaveNotes)));
}

inline float detuneMult(float detuneSemitones)
{
    return fastPow2(detuneSemitones * (1.0f / static_cast<float>(kOneOctaveNotes)));
}

// The CC numbers are not used by a plugin (no CC input on ABI 1.6), only their names have to exist
enum class MidiCCs : uint8_t
{
    kOscParam0 = 20,
    kAmpEnvAttack = 73,
    kAmpEnvDecay = 75,
    kAmpEnvSustain = 76,
    kAmpEnvRelease = 72,
    kFilterCutoff = 74,
    kFilterResonance = 71,
    kFilterEnvAmount = 77,
    kFilterType = 70,
    kLfo1Frequency = 3,
    kFilterLfoAmount = 78,
    kFilterEnvVelocity = 79,
    kFilterEnvAttack = 80,
    kFilterEnvDecay = 81,
    kFilterEnvSustain = 82,
    kFilterEnvRelease = 83,
    kVelocityVolume = 84,
    kDelaySend = 90,
    kReverbSend = 91,
    kMacroStart = 102,
};

// The CE formatter factories. Generator: the real text (the tables keep only a PLUG_FMT kind, psyn2plg_gen.h picks it). Target: inert.
inline auto createPercentFormatter(bool showPercentSign = true)
{
    return [showPercentSign](const Patch&, Patch::paramvalue_t value)
    { return fmt::format(showPercentSign ? "{:.0f} %" : "{:.0f}", value * 100.0f); };
}
inline auto createTimeFormatter()
{
    return [](const Patch&, Patch::paramvalue_t value)
    { return (value < 1.0f) ? fmt::format("{:.2f} s", value) : fmt::format("{:.1f} s", value); };
}
inline auto createFrequencyFormatter(Patch::paramvalue_t max = std::numeric_limits<Patch::paramvalue_t>::max())
{
    return [max](const Patch&, Patch::paramvalue_t value)
    {
        if (value >= max)
        {
            return std::string("Off");
        }
        return (value < 10.0f)     ? fmt::format("{:.2f} Hz", value)
               : (value < 100.0f)  ? fmt::format("{:.1f} Hz", value)
               : (value < 1000.0f) ? fmt::format("{:.0f} Hz", value)
               : (value < 10000.0f) ? fmt::format("{:.2f} kHz", value / 1000.0f)
                                    : fmt::format("{:.1f} kHz", value / 1000.0f);
    };
}
inline auto createSemitoneFormatter()
{
    return [](const Patch&, Patch::paramvalue_t value)
    {
        int semi = static_cast<int>(std::lround(value));
        return semi > 0 ? fmt::format("+{:d} st", semi) : fmt::format("{:d} st", semi);
    };
}
inline auto createCentsFormatter()
{
    return [](const Patch&, Patch::paramvalue_t value)
    {
        int cents = static_cast<int>(std::lround(value));
        return cents > 0 ? fmt::format("+{:d} ct", cents) : fmt::format("{:d} ct", cents);
    };
}

template<class VoiceType>
class ParamHelper
{
  public:
    using ParamHandlerFn = void (*)(VoiceType& voice, Patch::optional_paramvalue_t newValue);
    template<class Handlers>
    ParamHelper(Patch::Metadata& metadata, Handlers& paramHandlers)
      : metadata(metadata)
      , handlers(&paramHandlers[0])
    {
    }
    template<typename Fn>
    void addParam(int paramId, Patch::Metadata::Param paramDef, [[maybe_unused]] Fn paramHandler)
    {
        static_assert(std::is_empty_v<Fn>, "Param handler lambda must be stateless (no captures)");
        if (paramId < 0 || paramId >= PSYN2PLG_PARAM_COUNT)
        {
            return;
        }
#ifdef PSYN2PLG_GEN
        if (metadata.params.size() <= size_t(paramId))
        {
            metadata.params.resize(paramId + 1);
        }
        metadata.params[paramId] = std::move(paramDef);
#else
        (void)paramDef;
        (void)metadata;
#endif
        if (!handlers[paramId])
        {
            handlers[paramId] = +[](VoiceType& voice, Patch::optional_paramvalue_t newValue) { Fn{}(voice, newValue); };
        }
    }

  private:
    Patch::Metadata& metadata;
    ParamHandlerFn* handlers;
};

// tracker-ce CustomSynthVoice (MIT), unchanged except: the held notes are a psyn2plg::StaticVec, the handler table a fixed array,
// and the shim may set the bend directly (psyn2plgSetBend: the plugin host gives semitones, not a MIDI bend value).
template<class VoiceClass, class ParamIdEnum, size_t kMaxHeldNotes = 8>
class CustomSynthVoice : public InstrumentVoice
{
  public:
    enum class PlayMode : int
    {
        kAlways = 0,
        kOverlap = 1,
        kLegato = 2,
    };

    void onMidiEvent(const InstrumentVoiceContext& ctx, const MidiEvent& event) override
    {
        switch (event.type)
        {
            case MidiEvent::Type::kStart:
                onStart();
                break;
            case MidiEvent::Type::kClock:
                onClock();
                break;
            case MidiEvent::Type::kNoteOn:
            {
                const float vel = std::clamp(static_cast<float>(event.data.note.velocity) /
                                               static_cast<float>(MidiEvent::Data::Note::kMaxVelocity),
                                             0.0f,
                                             1.0f);
                handleNoteOnInternal(ctx, event.data.note.note, vel);
                break;
            }
            case MidiEvent::Type::kNoteOff:
                handleNoteOffInternal(ctx, event.data.note.note);
                break;
            case MidiEvent::Type::kPitchBendChange:
                pitchBendSemitones = (static_cast<float>(event.data.pitchBendChange.value) * kPitchBendRangeSemitones) /
                                     static_cast<float>(MidiEvent::Data::PitchBendChange::kMaxValue);
                break;
            default:
                break;
        }
    }

    void onParamChange(int paramId, Patch::optional_paramvalue_t newValue) final
    {
        if (paramId >= 0 && paramId < static_cast<int>(paramHandlers.size()) && paramHandlers[paramId] && newValue.has_value())
        {
            paramHandlers[paramId](*static_cast<VoiceClass*>(this), newValue);
        }
    }

    bool handlesNote(note_t note) final
    {
        for (const auto& held : heldNotes)
        {
            if (held.note == note)
            {
                return true;
            }
        }
        return false;
    }

    bool handlesAnyNote() final { return !heldNotes.empty(); }
    tiny_optional<note_t> getLastNote() final { return lastNote; }
    tiny_optional<float> getCurrentNoteVelocity() final
    {
        if (heldNotes.empty())
        {
            return std::nullopt;
        }
        return heldNotes.back().velocity;
    }

    void clearPreviousNotes() final
    {
        if (heldNotes.size() > 1)
        {
            auto current = heldNotes.back();
            heldNotes.clear();
            heldNotes.push_back(current);
        }
    }

    void renderVoiceAudio(const InstrumentVoiceContext& ctx, std::optional<AudioBufferStereoRef>, AudioBufferStereoRef outputBuffer) override
    {
        renderVoiceAudio(ctx, outputBuffer);
    }
    virtual void renderVoiceAudio(const InstrumentVoiceContext& ctx, AudioBufferStereoRef outputBuffer) = 0;

    // shim only
    void psyn2plgSetBend(float semitones) { pitchBendSemitones = semitones; }
    // a fresh host voice: no held note of an earlier one (the CE host keeps one object per voice, the plugin host shares a pool)
    void psyn2plgClearNotes()
    {
        heldNotes.clear();
        lastNote = std::nullopt;
    }
    // the handler table, filled by createMetadata (generator and target alike)
    static bool psyn2plgHandlersReady() { return !paramHandlers.empty(); }

  protected:
    static constexpr float kPitchBendRangeSemitones = 2.0f;

    struct HeldNote
    {
        note_t note;
        float velocity;
    };

    psyn2plg::StaticVec<HeldNote, kMaxHeldNotes> heldNotes;
    tiny_optional<note_t> lastNote = std::nullopt;
    float currentVelocity = 1.0f;
    float pitchBendSemitones = 0.0f;
    PlayMode playMode = PlayMode::kAlways;

    using ParamHandlerFn = void (*)(VoiceClass& voice, Patch::optional_paramvalue_t newValue);
    // zero initialised (bss), no static constructor
    static inline psyn2plg::StaticVec<ParamHandlerFn, PSYN2PLG_PARAM_COUNT> paramHandlers;

    virtual void onNoteOn(const InstrumentVoiceContext& ctx, note_t note, float velocity, bool isLegatoStep) = 0;
    virtual void onNoteOff(const InstrumentVoiceContext& ctx, note_t note) = 0;
    virtual void onStart() {}
    virtual void onClock() {}

  private:
    void handleNoteOnInternal(const InstrumentVoiceContext& ctx, note_t note, float velocity)
    {
        const bool hadHeldNote = !heldNotes.empty();
        for (auto it = heldNotes.begin(); it != heldNotes.end(); ++it)
        {
            if (it->note == note)
            {
                heldNotes.erase(it);
                break;
            }
        }
        if (heldNotes.size() == heldNotes.capacity())
        {
            heldNotes.erase(heldNotes.begin());
        }
        heldNotes.push_back({ note, velocity });
        lastNote = note;
        currentVelocity = velocity;
        const bool isLegato = hadHeldNote && (playMode == PlayMode::kLegato);
        onNoteOn(ctx, note, velocity, isLegato);
    }

    void handleNoteOffInternal(const InstrumentVoiceContext& ctx, note_t note)
    {
        bool wasTopNote = (!heldNotes.empty() && heldNotes.back().note == note);
        for (auto it = heldNotes.begin(); it != heldNotes.end(); ++it)
        {
            if (it->note == note)
            {
                heldNotes.erase(it);
                break;
            }
        }
        if (!heldNotes.empty())
        {
            if (wasTopNote)
            {
                const auto& prev = heldNotes.back();
                lastNote = prev.note;
                currentVelocity = prev.velocity;
                onNoteOn(ctx, prev.note, prev.velocity, playMode == PlayMode::kLegato);
            }
        }
        else
        {
            onNoteOff(ctx, note);
        }
    }
};
} // namespace sdk
} // namespace polysynth
