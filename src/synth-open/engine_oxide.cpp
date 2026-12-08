// OXIDE (tracker-ce synth-plugin-sdk/engines/oxide.cpp, a CustomSynthVoice) as a tracker-ff engine definition: the static tables
// psyn2plg generated from the engine's own createMetadata (psyn/oxide/oxide_meta.h, regenerate with
// `python3 psyn2plg/gen_meta.py psyn/oxide/oxide.cpp --count 29 --prefix kOxide --out psyn/oxide/oxide_meta.h`) and the psyn2plg engine
// of psyn/oxide/oxide.cpp. No volume parameter for the host (-1): OXIDE applies its own Volume and the note velocity (Vel -> Drive and
// its velocity amp), so the host passes the velocity in SynthNote.velocity, as a CE host passes it in the MIDI note-on.
#include "open_engine.h"

namespace psyn2plg
{
ot::audio::ISynthEngine* engine();
}

namespace polysynth::open
{
namespace
{
#include "psyn/oxide/oxide_meta.h"
}

extern const EngineDef kOxideDef;
const EngineDef kOxideDef = {
    "OXIDE",
    0x91,
    kOxideParams,
    kOxidePARAM_COUNT,
    kOxideSections,
    kOxideSECTION_COUNT,
    kOxideMacros,
    kOxideMACRO_COUNT,
    -1,   // the voice applies Volume itself
    4,    // plug_synth max_voices (CE plays 8)
    &psyn2plg::engine,
    false,
};
} // namespace polysynth::open
