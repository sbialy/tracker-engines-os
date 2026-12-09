// psyn2plg: the host's sample slot service PLUG_EXT_SAMPLE (plug_abi.h, firmware 2.1.0 tail of ABI 1.6, in the SDK copy since
// sdk 1.3.0). The guarded copy below only serves a build against an older SDK copy: a host that does not offer the service answers NULL
// to the query and the engine plays its fallback (OXIDE: the internal tape oscillator).
#pragma once

#include <stdint.h>

#include "plug_abi.h"

#ifndef PLUG_SAMPLE_FRAMES
#define PLUG_SAMPLE_FRAMES 32768u
typedef struct
{
    const int16_t* data;
    uint32_t frames;
    uint32_t rate;
    uint32_t base_note;
    uint32_t serial;
} plug_sample;
typedef struct
{
    uint32_t struct_size;
    int32_t (*load)(uint32_t part, uint32_t param);
    const plug_sample* (*get)(uint32_t part);
} plug_ext_sample;
#endif

namespace psyn2plg
{
constexpr uint32_t kExtSample = 9;   // PLUG_EXT_SAMPLE
// The service table of the host, or nullptr (none yet, or a host without it). Set by the plugin wrapper's service (main thread), read
// by the engine in note_on and render.
inline const plug_ext_sample* g_sampleExt = nullptr;
} // namespace psyn2plg
