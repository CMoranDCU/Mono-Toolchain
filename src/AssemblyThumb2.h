#include "Assembler.h"

void Thumb2JITMove(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

//Arithmetic.
void Thumb2JITAdd(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void Thumb2JITSub(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void Thumb2JITMul(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void Thumb2JITDiv(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void Thumb2JITMod(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

//Bitwise.
void Thumb2JITOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void Thumb2JITXOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void Thumb2JITAND(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void Thumb2JITNOT(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

void Thumb2JITSHL(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void Thumb2JITSHR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

//Pointers.
void Thumb2JITReference(uint8_t Register, AssemblerDescriptor* Descriptor);
void Thumb2JITDereference(uint8_t Register, AssemblerDescriptor* Descriptor);

//Operations.
void Thumb2JITCall(uint32_t FunctionSignature);
void Thumb2JITReturn(void);

void Thumb2JITPush(uint8_t Register, uint8_t RegisterSize);
void Thumb2JITPop(uint8_t Register, uint8_t RegisterSize);

//Conditionals.
void Thumb2JITCMP(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

void Thumb2JITJEQ(uint32_t Location);
void Thumb2JITJNE(uint32_t Location);

void Thumb2JITJLT(uint32_t Location);
void Thumb2JITJGT(uint32_t Location);