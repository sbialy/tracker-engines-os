// OXIDE (tracker-ce's tape oscillator, Sallen-Key diode filter synth, MIT) as a synth plugin through psyn2plg: the CE source
// psyn/oxide/oxide.cpp compiles unchanged but for three marked lines, engine_oxide.cpp holds the generated tables. Stored 25, .patch
// engine and type 0x91: new numbers, not CE's (a CE .psyn gets a dynamic id there). The voices live in the host's work memory.
// cpu_rules (ABI 1.5): see the list below, a Randomize or Vary never moves those options above the cap.
#define PLUG_SYNTH_AUTHOR "tracker-ce OXIDE (MIT, psyn2plg)"
#include "plug_abi.h"
static const plug_cpu_rule kOxideCpuRules[] = {
    PLUG_CPU_CAP_RULE(10, 0.0f),   // Bit / SR Crush
};
#define PLUG_SYNTH_CPU_RULES kOxideCpuRules
#include "synth_plug.h"
namespace polysynth::open
{
extern const EngineDef kOxideDef;
}
namespace psyn2plg
{
uint32_t workBytes();
void setWork(void* work, uint32_t bytes);
}
PLUG_SYNTH_PLUGIN_WORK("OXIDE", polysynth::open::kOxideDef, 25, 0x91, psyn2plg::workBytes(), psyn2plg::setWork)
