// psyn2plg stand-in for tracker-ce synth-plugin-sdk/include/psyn/psyn_cpp_bridge.h: the same include and the same
// PSYN_REGISTER_CPP_VOICE(VoiceClass) line at the end of an engine source, so a CE engine compiles unchanged. In the plugin it
// defines the plug_synth engine (psyn2plg_engine.h), in the metadata generator (PSYN2PLG_GEN, host) the generator's main().
#pragma once

#include "PolySynth/sdk/SynthVoiceSDK.h"
#include "psyn/psyn_random.h"

#ifdef PSYN2PLG_GEN
#include "psyn2plg_gen.h"
#define PSYN_REGISTER_CPP_VOICE(T)                 \
    int main(int argc, char** argv)                \
    {                                              \
        return psyn2plg::genMain<T>(argc, argv);   \
    }
#else
#include "psyn2plg_engine.h"
#define PSYN_REGISTER_CPP_VOICE(T) PSYN2PLG_DEFINE_ENGINE(T)
#endif
