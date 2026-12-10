#include "Assembler.h"

void x64JITMove(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

//Arithmetic.
void x64JITAdd(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void x64JITSub(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

void x64JITMul(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

void x64OR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void x64XOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

//Operations.
void x64JITCall(uint32_t FunctionSignature);
void x64JITReturn(void);

void x64JITPush(uint8_t Register, uint8_t RegisterSize);
void x64JITPop(uint8_t Register, uint8_t RegisterSize);

//Conditionals.
void x64JITCMP(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

void x64JITJEQ(uint32_t Location);
void x64JITJNE(uint32_t Location);

void x64JITJLT(uint32_t Location);
void x64JITJGT(uint32_t Location);