#include "Assembler.h"

uint32_t _wendigoArithGlobalBufferOffsetCount = 0;

//Abstract argument registers; each backend maps them to its target ABI.
uint8_t _wendigoArithGlobalCallingConvention[12] =
{
	REGISTER_ARGUMENT_0, REGISTER_ARGUMENT_1, REGISTER_ARGUMENT_2, REGISTER_ARGUMENT_3
};

extern uint8_t _wendigoMainGlobalInputArch;
extern FILE* _wendigoMainGlobalOutputFile;
extern uint32_t _wendigoGlobalJump;
extern uint32_t _wendigoArithGlobalHighestStackOffset;
extern uint32_t _wendigoAssemblerTextBufferLength;

extern uint8_t _wendigoMainGlobalEndianFlag;

void(*assemblerMove)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

void(*assemblerReference)(uint8_t Register, AssemblerDescriptor* Descriptor);
void(*assemblerDereference)(uint8_t Register, AssemblerDescriptor* Descriptor);

void(*assemblerPush)(uint8_t Register, uint8_t RegisterSize);
void(*assemblerPop)(uint8_t Register, uint8_t RegisterSize);

void(*assemblerCall)(uint32_t Signature);
void(*assemblerReturn)(void);

//Arithmetic.
void(*assemblerAdd)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void(*assemblerSub)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

void (*assemblerMul)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void (*assemblerDiv)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void (*assemblerMod)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

//Bitwise
void (*assemblerOR)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void (*assemblerXOR)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

void (*assemblerAND)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void (*assemblerNOT)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

void (*assemblerSHL)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
void (*assemblerSHR)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

//Conditionals.
void(*assemblerCMP)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

void(*assemblerEQ)(uint32_t FunctionSignature);
void(*assemblerNE)(uint32_t FunctionSignature);

void(*assemblerLT)(uint32_t FunctionSignature);
void(*assemblerGT)(uint32_t FunctionSignature);

void changeEndian(uint8_t* Instruction, uint32_t Size)
{
	uint8_t Arr[32] = { 0 };

	for (uint8_t x = 0; x < Size; x++)
		Arr[x] = *(Instruction + ((Size - 1) - x));

	for (uint8_t x = 0; x < Size; x++)
	{
		uint8_t* Ptr = Instruction;
		*(Ptr + x) = Arr[x];
	}

	return;
}

void assemblerWriteToBuffer(int8_t* Buffer, size_t BufferSize)
{
	if (_wendigoMainGlobalEndianFlag == FLAG_BIG_ENDIAN)
		changeEndian((uint8_t*)Buffer, (uint32_t)BufferSize);

	for (size_t x = 0; x < BufferSize; x++) 
		_wendigoAssemblerTextBuffer[_wendigoAssemblerTextBufferLength++] = Buffer[x];
	
	return;
}