#include "Includes.h"

extern uint8_t _wendigoMainGlobalInputArch;
extern FILE* _wendigoMainGlobalOutputFile;
extern uint32_t _wendigoGlobalJump;

extern uint8_t _wendigoMainGlobalEndianFlag;
extern uint8_t _wendigoMainGlobalJITFlag;
extern uint8_t _wendigoGlobalExperimentalFlag;
extern uint8_t _wendigoKeepStackAligned;

uint8_t generateAssembly(FILE* InputFile, FILE* OutputFile);