// psyn2plg: the C library functions a CE engine may call outside its render loop (parameter handlers: std::round, std::lround), with
// no newlib in a plugin (plug_rt.c has memcpy and memset only). Exact functions: any correct version gives newlib's bits.
// Compiled with -fno-builtin (wrapper_opt), so no function becomes a call to itself.
#include <stdint.h>

#ifndef PSYN2PLG_PARAM_COUNT
#define PSYN2PLG_PARAM_COUNT 1   // the header needs one, nothing here uses it
#endif
#include "include/PolySynth/sdk/SynthVoiceSDK.h"

extern "C"
{
float roundf(float x)
{
    return psyn2plg::roundExact(x);
}

float floorf(float x)
{
    return psyn2plg::floorExact(x);
}

long lroundf(float x)
{
    if (!(x < 2147483648.0f && x > -2147483648.0f))
    {
        return x > 0 ? 2147483647L : (-2147483647L - 1);
    }
    return static_cast<long>(psyn2plg::roundExact(x));
}
}
