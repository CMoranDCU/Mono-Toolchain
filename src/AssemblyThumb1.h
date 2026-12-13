#pragma once
#include "Assembler.h"

//ARMv6-M Thumb-1 (no hardware divide: uses the __aeabi_*div* helpers). Installs the
//backend and sets assemblerABI.
uint8_t Thumb1Initialise(void);
