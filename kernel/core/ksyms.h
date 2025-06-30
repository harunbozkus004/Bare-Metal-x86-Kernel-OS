#pragma once
#include "lib/types.h"

// Symbol table embedded by tools/ld.py --ksyms (sorted function addresses).
// Returns the name of the function containing addr, or nullptr.
const char* ksym_lookup(uint32_t addr, uint32_t* offset);
