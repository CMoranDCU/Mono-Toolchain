#include "Assembler.h"

//Abstract argument registers, in order. The backend maps them to the target ABI.
uint8_t _wendigoArithGlobalCallingConvention[REGISTER_ARGUMENT_COUNT] =
{
	REGISTER_ARGUMENT_0, REGISTER_ARGUMENT_1, REGISTER_ARGUMENT_2, REGISTER_ARGUMENT_3,
	REGISTER_ARGUMENT_4, REGISTER_ARGUMENT_5, REGISTER_ARGUMENT_6, REGISTER_ARGUMENT_7
};

extern uint8_t _wendigoMainGlobalEndianFlag;

AssemblerABI assemblerABI = { 0 };

uint8_t(*assemblerMove)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

uint8_t(*assemblerReference)(uint8_t Register, AssemblerDescriptor* Descriptor);
uint8_t(*assemblerLoadAddress)(uint8_t Register, uint8_t Section, uint32_t Offset);
uint8_t(*assemblerLoadIndirect)(uint8_t Register, uint8_t Address, uint8_t Size, uint8_t isSigned, uint8_t Width);
uint8_t(*assemblerStoreIndirect)(uint8_t Register, uint8_t Address, uint8_t Size);

uint8_t(*assemblerPush)(uint8_t Register, uint8_t RegisterSize);
uint8_t(*assemblerPop)(uint8_t Register, uint8_t RegisterSize);

uint8_t(*assemblerPrologue)(void);
uint8_t(*assemblerReturn)(void);
uint8_t(*assemblerCall)(uint32_t Signature);
uint8_t(*assemblerCallHelper)(uint32_t Helper);
uint8_t(*assemblerYieldRuntime)(uint32_t ContextSlot, uint32_t* ResumeLocation);
uint8_t(*assemblerYieldCall)(void);

//Arithmetic.
uint8_t(*assemblerAdd)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
uint8_t(*assemblerSub)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

uint8_t(*assemblerMul)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
uint8_t(*assemblerDiv)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
uint8_t(*assemblerMod)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

//Bitwise
uint8_t(*assemblerOR)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
uint8_t(*assemblerXOR)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

uint8_t(*assemblerAND)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
uint8_t(*assemblerNOT)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

uint8_t(*assemblerSHL)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
uint8_t(*assemblerSHR)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

//Conditionals.
uint8_t(*assemblerCMP)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
uint8_t(*assemblerBranch)(uint8_t Condition, uint32_t Location);
uint8_t(*assemblerNop)(uint32_t Bytes);

uint8_t(*assemblerPatchRelocation)(RelocationDescriptor* Relocation, uint64_t Target, uint64_t Place);

//Floating point.
uint8_t(*assemblerFloatMove)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
uint8_t(*assemblerFloatLoadConstant)(uint8_t Register, uint32_t RodataOffset, uint8_t Size);
uint8_t(*assemblerFloatLoadIndirect)(uint8_t Register, uint8_t Address, uint8_t Size);
uint8_t(*assemblerFloatStoreIndirect)(uint8_t Register, uint8_t Address, uint8_t Size);
uint8_t(*assemblerFloatArithmetic)(uint8_t Operation, uint8_t Size);
uint8_t(*assemblerFloatCompare)(uint8_t Condition, uint8_t Size);
uint8_t(*assemblerFloatConvert)(uint8_t Conversion, uint8_t FloatSize, uint8_t IntegerSize, uint8_t isSigned);
uint8_t(*assemblerFloatCallResult)(uint8_t Size);
uint8_t(*assemblerFloatFromCore)(uint8_t Size);
uint8_t(*assemblerFloatReturnValue)(uint8_t Size);

uint8_t assemblerInvertCondition(uint8_t Condition)
{
	switch (Condition)
	{
		case CONDITION_EQUAL:		return CONDITION_NOTEQUAL;
		case CONDITION_NOTEQUAL:	return CONDITION_EQUAL;
		case CONDITION_LESS:		return CONDITION_GREATEREQ;
		case CONDITION_GREATEREQ:	return CONDITION_LESS;
		case CONDITION_GREATER:		return CONDITION_LESSEQ;
		case CONDITION_LESSEQ:		return CONDITION_GREATER;
		case CONDITION_LOWER:		return CONDITION_HIGHERSAME;
		case CONDITION_HIGHERSAME:	return CONDITION_LOWER;
		case CONDITION_HIGHER:		return CONDITION_LOWERSAME;
		case CONDITION_LOWERSAME:	return CONDITION_HIGHER;
	}

	return CONDITION_ALWAYS;
}

const char* assemblerHelperName(uint32_t Helper)
{
	switch (Helper)
	{
		case HELPER_SIGNED_DIVIDE:		return "__aeabi_idiv";
		case HELPER_UNSIGNED_DIVIDE:	return "__aeabi_uidiv";
		case HELPER_SIGNED_DIVMOD:		return "__aeabi_idivmod";
		case HELPER_UNSIGNED_DIVMOD:	return "__aeabi_uidivmod";
		case HELPER_FADD: return "__aeabi_fadd";
		case HELPER_FSUB: return "__aeabi_fsub";
		case HELPER_FMUL: return "__aeabi_fmul";
		case HELPER_FDIV: return "__aeabi_fdiv";
		case HELPER_DADD: return "__aeabi_dadd";
		case HELPER_DSUB: return "__aeabi_dsub";
		case HELPER_DMUL: return "__aeabi_dmul";
		case HELPER_DDIV: return "__aeabi_ddiv";
		case HELPER_FCMPEQ: return "__aeabi_fcmpeq";
		case HELPER_FCMPLT: return "__aeabi_fcmplt";
		case HELPER_FCMPLE: return "__aeabi_fcmple";
		case HELPER_FCMPGT: return "__aeabi_fcmpgt";
		case HELPER_FCMPGE: return "__aeabi_fcmpge";
		case HELPER_DCMPEQ: return "__aeabi_dcmpeq";
		case HELPER_DCMPLT: return "__aeabi_dcmplt";
		case HELPER_DCMPLE: return "__aeabi_dcmple";
		case HELPER_DCMPGT: return "__aeabi_dcmpgt";
		case HELPER_DCMPGE: return "__aeabi_dcmpge";
		case HELPER_I2F: return "__aeabi_i2f";
		case HELPER_UI2F: return "__aeabi_ui2f";
		case HELPER_F2IZ: return "__aeabi_f2iz";
		case HELPER_F2UIZ: return "__aeabi_f2uiz";
		case HELPER_I2D: return "__aeabi_i2d";
		case HELPER_UI2D: return "__aeabi_ui2d";
		case HELPER_D2IZ: return "__aeabi_d2iz";
		case HELPER_D2UIZ: return "__aeabi_d2uiz";
		case HELPER_F2D: return "__aeabi_f2d";
		case HELPER_D2F: return "__aeabi_d2f";
	}

	return 0;
}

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

uint8_t assemblerWriteToBuffer(int8_t* Buffer, uint32_t BufferSize)
{
	if (_wendigoAssemblerTextBufferMaxLength < (_wendigoAssemblerTextBufferLength + BufferSize)) return 1;

	if (_wendigoMainGlobalEndianFlag == FLAG_BIG_ENDIAN)
		changeEndian((uint8_t*)Buffer, (uint32_t)BufferSize);

	for (uint32_t x = 0; x < BufferSize; x++)
		_wendigoAssemblerTextBuffer[_wendigoAssemblerTextBufferLength++] = Buffer[x];

	return 0;
}

#define WENDIGO_MAX_RELOCATIONS 4096

static RelocationDescriptor _wendigoRelocations[WENDIGO_MAX_RELOCATIONS];
static uint32_t _wendigoRelocationCount = 0;

uint8_t assemblerAddRelocation(uint32_t Location, uint8_t Field, uint8_t Kind, uint8_t Target, uint32_t Value)
{
	if (_wendigoRelocationCount >= WENDIGO_MAX_RELOCATIONS) return 1;

	RelocationDescriptor* Relocation = &_wendigoRelocations[_wendigoRelocationCount++];
	Relocation->Location = Location;
	Relocation->Field = Field;
	Relocation->Kind = Kind;
	Relocation->Target = Target;
	Relocation->Value = Value;
	Relocation->isResolved = 0;
	return 0;
}

RelocationDescriptor* assemblerGetRelocations(uint32_t* Count)
{
	*Count = _wendigoRelocationCount;
	return _wendigoRelocations;
}

void assemblerReset(void)
{
	_wendigoRelocationCount = 0;
}
