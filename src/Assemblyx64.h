#pragma once
#include "Assembler.h"

//x86-64 (System V / Windows) and x86 (32-bit, cdecl). Both install the backend's
//functions into the assembler* pointers and set assemblerABI.
uint8_t x64Initialise(void);
uint8_t x86Initialise(void);
