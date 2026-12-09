// OXIDE (tracker-ce's tape oscillator, Sallen-Key diode filter synth, MIT) as a synth plugin through psyn2plg: the CE source
// psyn/oxide/oxide.cpp compiles unchanged but for three marked lines, engine_oxide.cpp holds the generated tables. Stored 25, .patch
// engine and type 0x91: new numbers, not CE's (a CE .psyn gets a dynamic id there). The voices live in the host's work memory.
// cpu_rules (ABI 1.5): see the list below, a Randomize or Vary never moves those options above the cap.
// Tape File (CE sample slot 0): service asks the host's PLUG_EXT_SAMPLE to load the picked /Waves file, the voice reads it (psyn2plg_engine.h).
#define PLUG_SYNTH_AUTHOR "tracker-ce OXIDE (MIT, psyn2plg)"
#include "plug_abi.h"
static const plug_cpu_rule kOxideCpuRules[] = {
    PLUG_CPU_CAP_RULE(10, 0.0f),   // Bit / SR Crush
};
#define PLUG_SYNTH_CPU_RULES kOxideCpuRules
#include "synth_plug.h"
#include "psyn2plg_sample.h"
namespace polysynth::open
{
extern const EngineDef kOxideDef;
}
namespace psyn2plg
{
uint32_t workBytes();
void setWork(void* work, uint32_t bytes);
}
namespace
{
// The Tape File parameter (psyn/oxide/oxide_meta.h kOxideSAMPLE_PARAM, CE sample slot 0)
constexpr uint32_t kTapeFileParam = 29;
uint32_t g_serial[3];
// PLUG_EXT_SYNTH service (main thread, every part that plays OXIDE, about every 50 ms): the host loads the file Tape File names into its
// sample memory of the part (PLUG_EXT_SAMPLE). A host without the service: no sample, OXIDE plays its tape oscillator.
uint32_t oxideService(uint32_t part, const float*, uint32_t)
{
    const plug_ext_sample* x = psyn2plg::g_sampleExt;
    if (!x)
    {
        x = static_cast<const plug_ext_sample*>(plug_rt_host->query(psyn2plg::kExtSample));
        if (!x || x->struct_size < sizeof(plug_ext_sample))
        {
            return 0;
        }
        psyn2plg::g_sampleExt = x;
    }
    if (part >= 3)
    {
        return 0;
    }
    x->load(part, kTapeFileParam);
    const plug_sample* s = x->get(part);
    const uint32_t serial = s ? s->serial : 0u;
    const uint32_t changed = serial != g_serial[part];
    g_serial[part] = serial;
    return changed;
}
} // namespace
PLUG_SYNTH_PLUGIN_EXT("OXIDE", polysynth::open::kOxideDef, 25, 0x91, psyn2plg::workBytes(), psyn2plg::setWork, oxideService, nullptr)
