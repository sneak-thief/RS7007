// RS7000: definitions for the few globals mamecompat.h declares.  The tracing
// ones belong to S-MU2000's SH7043 CPU core and are unused here.
#include "compat/mamecompat.h"

namespace smu2000 {
bool g_verbose = false;
std::FILE *g_pc_trace = nullptr;
u64 g_pc_trace_left = 0;
u64 g_pc_skip = 0;
std::FILE *g_pc_hash = nullptr;
std::FILE *g_port_trace = nullptr;
u64 g_pc_cycles = 0;
std::FILE *g_upd_trace = nullptr;
u32 *g_pc_prof = nullptr;
u64 g_pc_prof_why[5] = {};
u64 g_slow_mem[2] = {};
}
