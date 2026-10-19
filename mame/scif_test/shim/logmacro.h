// Stand-in for MAME's logmacro.h: logging is compiled but silent unless VERBOSE selects it.
#pragma once
#include <cstdio>
#ifndef VERBOSE
#define VERBOSE 0
#endif
#ifndef LOG_GENERAL
#define LOG_GENERAL (1U << 0)
#endif
#define LOGMASKED(mask, ...) do { if ((VERBOSE) & (mask)) std::printf(__VA_ARGS__); } while (0)
#define LOG(...) LOGMASKED(LOG_GENERAL, __VA_ARGS__)
