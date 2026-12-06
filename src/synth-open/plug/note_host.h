// Copyright (c) 2026 sbialy. All rights reserved. See LICENSE.md.
// The real velocity of the note a plugin engine is starting (PLUG_EXT_NOTE, plug_abi.h, ABI 1.6, firmware 2.1.0 and later). SynthNote.velocity
// is 1.0 for an engine that has a Volume parameter (the host applies the velocity as voice gain through Volume), so an engine control on the
// note velocity needs this: the engine asks the host once, at its first note-on (plug_rt_host is set by plug_entry before), and reads the
// live velocity inside note_on only (the host writes it right before every note_on call). A host without the query (NULL, or a host table
// too short to hold it: firmware before 2.1.0) gives 0, and the engine keeps SynthNote.velocity, which is what it did before.
#pragma once

#include "plug_abi.h"

extern "C" const plug_host* plug_rt_host;   // plug_rt.c, plug_rt_wasm.c, the render harness runtime

namespace notehost
{
inline const plug_ext_note* g_ext = nullptr;   // constant initialised, no static constructor (SDRAM and plugin rule)
inline bool g_asked = false;

// The velocity byte 1..127 of the note being started (the host's MIDI velocity, a step's Volume column 0..100 as 0..127), 0 = the host does
// not offer it. The host's float is byte * (1 / 127): the byte comes back exactly, and byte * (1.0f / 127.0f) is the host's own float again.
inline uint8_t velocityByte()
{
    if (!g_asked)
    {
        g_asked = true;
        const plug_host* h = plug_rt_host;
        if (h && PLUG_HAS(h, plug_host, query) && h->query)
        {
            const plug_ext_note* e = static_cast<const plug_ext_note*>(h->query(PLUG_EXT_NOTE));
            if (e && PLUG_HAS(e, plug_ext_note, velocity)) g_ext = e;
        }
    }
    if (!g_ext) return 0;
    const int b = int(g_ext->velocity * 127.0f + 0.5f);
    return uint8_t(b < 1 ? 1 : (b > 127 ? 127 : b));
}
}   // namespace notehost
