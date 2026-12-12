#pragma once
#include "Includes.h"

#define REGISTER_GENERIC_PRIMARY	0x00
#define REGISTER_GENERIC_SECONDARY	0x03

#define REGISTER_CONDITIONAL		0x20

#define REGISTER_STACKPOINTER		0x04
#define REGISTER_STACKBASEPOINTER	0x05
#define REGISTER_INSTRUCTIONPOINTER	0x06
#define REGISTER_INDEX				0x07

//Argument registers, in calling-convention order. Each backend maps
//these to the real registers of its ABI (System V / Windows x64, AAPCS).
#define REGISTER_ARGUMENT_0			0x30
#define REGISTER_ARGUMENT_1			0x31
#define REGISTER_ARGUMENT_2			0x32
#define REGISTER_ARGUMENT_3			0x33

#define REGISTER_FPU_PRIMARY		0x11
#define REGISTER_FPU_SECONDARY		0x12

#define ASSEMBLER_TYPE_STACKFRAME	0x04
#define ASSEMBLER_TYPE_VARIABLE		0x03
#define ASSEMBLER_TYPE_REGISTER		0x02
#define ASSEMBLER_TYPE_IMMEDIATE	0x01

//For debugging.
#ifdef WENDIGO_FREESTANDING
	#define PRINT_ASSEMBLER_ERROR(OPT)
	#define CHECK_ASSEMBLER_FUNCTION_FOUND(OPT)
#else 
	#define PRINT_ASSEMBLER_ERROR(OPT)				printf("No Suitable Types for Assembler Function: " #OPT "\n"); \
													exit(1);

	#define CHECK_ASSEMBLER_FUNCTION_FOUND(OPT)		if(!OPT) {																			\
														printf("The Function: " #OPT " is not initialised for this architecture!\n");	\
														exit(1);																		\
													}

#endif

extern char* _wendigoAssemblerTextBuffer;
extern uint32_t _wendigoAssemblerTextBufferLength;
extern FunctionDescriptor* Functions;

void changeEndian(uint8_t* Instruction, uint32_t Size);
void assemblerWriteToBuffer(int8_t * Buffer, size_t BufferSize);

extern void(*assemblerMove)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
extern void(*assemblerChange)(uint8_t Register, AssemblerDescriptor* Descriptor);

extern void(*assemblerReference)(uint8_t Register, AssemblerDescriptor* Descriptor);
extern void(*assemblerDereference)(uint8_t Register, AssemblerDescriptor* Descriptor);

extern void(*assemblerPush)(uint8_t Register, uint8_t RegisterSize);
extern void(*assemblerPop)(uint8_t Register, uint8_t RegisterSize);

extern void(*assemblerCall)(uint32_t Signature);
extern void(*assemblerReturn)(void);

//Arithmetic.
extern void(*assemblerAdd)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
extern void(*assemblerSub)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

extern void(*assemblerMul)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
extern void(*assemblerDiv)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
extern void(*assemblerMod)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

//Bitwise.
extern void(*assemblerOR)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
extern void(*assemblerXOR)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

extern void(*assemblerAND)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
extern void(*assemblerNOT)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

extern void(*assemblerSHL)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
extern void(*assemblerSHR)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

//Conditionals.
extern void(*assemblerCMP)(AssemblerDescriptor * LHS, AssemblerDescriptor * RHS);

extern void(*assemblerEQ)(uint32_t Location);
extern void(*assemblerNE)(uint32_t Location);

extern void(*assemblerLT)(uint32_t Location);
extern void(*assemblerGT)(uint32_t Location);