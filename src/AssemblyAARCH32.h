#include "Assembler.h"

void AARCH32JITMove(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

//Arithmetic.
void AARCH32JITAdd(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void AARCH32JITSub(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void AARCH32JITMul(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void AARCH32JITDiv(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void AARCH32JITMod(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

//Bitwise.
void AARCH32JITOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void AARCH32JITXOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void AARCH32JITAND(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void AARCH32JITNOT(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

void AARCH32JITSHL(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void AARCH32JITSHR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

//Operations.
void AARCH32JITCall(uint32_t FunctionSignature);
void AARCH32JITReturn(void);

void AARCH32JITPush(uint8_t Register, uint8_t RegisterSize);
void AARCH32JITPop(uint8_t Register, uint8_t RegisterSize);

//Conditionals.
void AARCH32JITCMP(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

void AARCH32JITJEQ(uint32_t Location);
void AARCH32JITJNE(uint32_t Location);

void AARCH32JITJLT(uint32_t Location);
void AARCH32JITJGT(uint32_t Location);