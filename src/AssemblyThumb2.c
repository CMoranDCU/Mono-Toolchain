#include "AssemblyThumb2.h"
extern uint32_t _wendigoArithFunctionCount;
extern uint16_t _wendigoArithFunctionSignature;
extern uint8_t _wendigoMainGlobalEndianFlag;

//Registers
enum THUMB2RegisterList
{
	R0 = 0b0000,
	R1 = 0b0001,
	R2 = 0b0010,
	R3 = 0b0011,
	R4 = 0b0100,
	R5 = 0b0101,
	R6 = 0b0110,
	R7 = 0b0111,
	R8 = 0b1000,
	R9 = 0b1001,
	R10 = 0b1010,
	R11 = 0b1011,
	R12 = 0b1100,
	R13 = 0b1101,
	R14 = 0b1110,
	R15 = 0b1111
};

#define ARM_LINKREGISTER R14

//THUMB SPECIFIC.
#define THUMB16BIT 2
#define THUMB32BIT 4

#define THUMB_CONDITION_EQ	0b0000
#define THUMB_CONDITION_NE	0b0001
#define THUMB_CONDITION_HI	0b1000
#define THUMB_CONDITION_LT	0b0000

#define THUMB_MASK_IFELSE	0b1000

static uint8_t registerListToConstant(uint8_t Register)
{
	switch (Register) {
		case REGISTER_GENERIC_PRIMARY:
			Register = R0;
			return R0;

		case REGISTER_GENERIC_SECONDARY:
			Register = R1;
			return R1;

		case REGISTER_CONDITIONAL:
			Register = R5;
			return R5;

		case REGISTER_STACKPOINTER:
			Register = R13;
			return R13;

		case ARM_LINKREGISTER:
			return ARM_LINKREGISTER;

		case REGISTER_INSTRUCTIONPOINTER:
			Register = R15;
			return R15;
	}

	return 0;
}

static void Thumb2IT(uint8_t Condition, uint8_t Mask)
{
	int16_t Instruction = ((0b10111111 << 8) | ((Condition & 0xF) << 4) | (Mask & 0xF));
	
	assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
	return;
}

static void changeImmediateEndian(int32_t* OriginalValue)
{
	if (_wendigoMainGlobalEndianFlag == FLAG_BIG_ENDIAN) return;

	//changeEndian(OriginalValue, 2);
	return;
}

void Thumb2JITMove(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		if(RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			int16_t Instruction = ((0b0000000000 << 6) | (registerListToConstant(RHS->Union.Register) << 3) | registerListToConstant(LHS->Union.Register));

			assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
			return;
		}
		else if(RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			//changeImmediateEndian(&RHS->Union.Value);

			if(RHS->Union.Value <= 255 && RHS->Union.Value >= 0)
			{
				int16_t Instruction = ((0b00100 << 11) | (registerListToConstant(LHS->Union.Register) << 8) | (RHS->Union.Value & 0xFF));
				assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
				return;
			}
			else if(RHS->Union.Value > 255 && RHS->Union.Value <= UINT16_MAX)
			{
				uint32_t Instruction = ((0b11110 >> (11+16)) | (1 >> (10+16)) | (0b100100 << (4+16)) | (((RHS->Union.Value & 0xF00000) >> 12) << 16) | (1 << 12) | ((size_t)registerListToConstant(LHS->Union.Register) << 8) | (RHS->Union.Value & 0xFF));
				assemblerWriteToBuffer((int8_t*)&Instruction, THUMB32BIT);
				return;
			}
			//32bit Immediate
			else
			{
				//MOVW (Lower bits)
				uint32_t Instruction = ((0b11110 >> (11 + 16)) | (1 >> (10 + 16)) | (0b100100 << (4 + 16)) | (((RHS->Union.Value & 0xF00000) >> 12) << 16) | (1 << 12) | ((size_t)registerListToConstant(LHS->Union.Register) << 8) | (RHS->Union.Value & 0xFF));
				assemblerWriteToBuffer((int8_t*)&Instruction, THUMB32BIT);

				//MOVT (Upper bits)
				Instruction = ((0b11110 >> (11 + 16)) | (1 >> (10 + 16)) | (0b101100 << (4 + 16)) | (((RHS->Union.Value & 0xF00000) >> 12) << 16) | (1 << 12) | ((size_t)registerListToConstant(LHS->Union.Register) << 8) | (RHS->Union.Value & 0xFF));
				assemblerWriteToBuffer((int8_t*)&Instruction, THUMB32BIT);
				return;
			}
		}
		//LDR Instruction.
		else if(RHS->Type == ASSEMBLER_TYPE_VARIABLE)
		{
			//changeImmediateEndian(&RHS->Union.Value);

			uint32_t Instruction = ((0b111110001101 << 20) | (R13 << 16) | (registerListToConstant(LHS->Union.Register) << 12) | (RHS->Union.Value & 0xFFF));
			assemblerWriteToBuffer((int8_t*)&Instruction, THUMB32BIT);
			return;
		}
	}
	else if(LHS->Type == ASSEMBLER_TYPE_VARIABLE)
	{
		//changeImmediateEndian(&LHS->Union.Value);

		//STR Instruction.
		if(RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			uint32_t Instruction = ((0b111110001100 << 20) | (R13 << 16) | (registerListToConstant(LHS->Union.Register) << 12) | (LHS->Union.Value & 0xFFF));
			assemblerWriteToBuffer((int8_t*)&Instruction, THUMB32BIT);
			return;
		}
	}

	PRINT_ASSEMBLER_ERROR(Thumb2JITMove);
	return;
}

void Thumb2JITAdd(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		if(RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			int16_t Instruction = ((0b0001100 << 9) | (registerListToConstant(RHS->Union.Register) << 6) | (registerListToConstant(LHS->Union.Register) << 3) | registerListToConstant(LHS->Union.Register));
			assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
			return;
		}
		else if(RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			//changeImmediateEndian(&RHS->Union.Value);

			//Special case for SP.
			if (LHS->Union.Register == REGISTER_STACKPOINTER)
			{
				uint32_t Instruction = ((0b111100010000 << 20) | (R13 << 16) | (0b0000 << 12) | (R13 << 8) | (RHS->Union.Value & 0xFF));
				assemblerWriteToBuffer((int8_t*)&Instruction, THUMB32BIT);
				return;
			}

			//If RHS is 8 bit immediate.
			if(RHS->Union.Value <= UINT8_MAX && RHS->Union.Value >= 0)
			{
				int16_t Instruction = ((0b00110 << 11) | (registerListToConstant(LHS->Union.Register) << 8) | (RHS->Union.Value & 0xFF));
				assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
				return;
			}
			//Looping until fully added
			else
			{
				int16_t Instruction = 0;
				uint32_t Value = (uint32_t)RHS->Union.Value;

				for(; Value > UINT8_MAX; Value -= UINT8_MAX)
				{
					Instruction = ((0b00110 << 11) | (registerListToConstant(LHS->Union.Register) << 8) | (UINT8_MAX & 0xFF));
					assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
				}

				Instruction = ((0b00110 << 11) | (registerListToConstant(LHS->Union.Register) << 8) | (Value & 0xFF));
				assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
				return;
			}
		}
	}

	PRINT_ASSEMBLER_ERROR(Thumb2JITAdd);
	return;
}

void Thumb2JITSub(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		if(RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			int16_t Instruction = ((0b0001101 << 9) | (registerListToConstant(RHS->Union.Register) << 6) | (registerListToConstant(LHS->Union.Register) << 3) | registerListToConstant(LHS->Union.Register));
			assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
			return;
		}
		else if(RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			//changeImmediateEndian(&RHS->Union.Value);

			//Special case for SP.
			if (LHS->Union.Register == REGISTER_STACKPOINTER)
			{
				uint32_t Instruction = ((0b111100011010 << 20) | (R13 << 16) | (0b0000 << 12) | (R13 << 8) | (RHS->Union.Value & 0xFF));
				assemblerWriteToBuffer((int8_t*)&Instruction, THUMB32BIT);
				return;
			}

			//8 bit immediate sub.
			if(RHS->Union.Value <= UINT8_MAX && RHS->Union.Value >= 0)
			{
				int16_t Instruction = ((0b00111 << 11) | (registerListToConstant(LHS->Union.Register) << 8) | (RHS->Union.Value & 0xFF));
				assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
				return;
			}
			else
			{
				int16_t Instruction = 0;
				uint32_t Value = (uint32_t)RHS->Union.Value;

				for (; Value > UINT8_MAX; Value -= UINT8_MAX)
				{
					Instruction = ((0b00111 << 11) | (registerListToConstant(LHS->Union.Register) << 8) | (UINT8_MAX & 0xFF));
					assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
				}

				Instruction = ((0b00111 << 11) | (registerListToConstant(LHS->Union.Register) << 8) | (Value & 0xFF));
				assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
				return;

			}
		}
	}

	PRINT_ASSEMBLER_ERROR(Thumb2JITSub);
	return;
}

void Thumb2JITMul(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		// For now must be register-register.
		if(RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			int16_t Instruction = ((0b0100001101 << 6) | (registerListToConstant(RHS->Union.Register) << 3) | registerListToConstant(LHS->Union.Register));
			assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
			return;
		}
	}

	PRINT_ASSEMBLER_ERROR(Thumb2JITMul);
	return;
}

void Thumb2JITDiv(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		//For now must be register-register.
		if(RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			uint32_t Instruction = ((0b111110111011 << (4 + 16)) | (registerListToConstant(LHS->Union.Register) << 16) | (0b1111 << 12) | (registerListToConstant(LHS->Union.Register) << 8) | (0b1111 << 4) | registerListToConstant(RHS->Union.Register));
			assemblerWriteToBuffer((int8_t*)&Instruction, THUMB32BIT);
			return;
		}
	}

	PRINT_ASSEMBLER_ERROR(Thumb2JITDiv);
	return;
}

void Thumb2JITMod(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	Thumb2JITDiv(LHS, RHS);
	LHS->Type = ASSEMBLER_TYPE_REGISTER;
	LHS->Union.Register = REGISTER_GENERIC_PRIMARY;

	RHS->Type = ASSEMBLER_TYPE_REGISTER;
	RHS->Union.Register = REGISTER_GENERIC_SECONDARY;
	Thumb2JITMove(LHS, RHS);
	return;
}

void Thumb2JITOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		if(RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			int16_t Instruction = ((0b0100001100 << 6) | (registerListToConstant(LHS->Union.Register) << 3) | registerListToConstant(RHS->Union.Register));
			assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
			return;
		}
	}
	
	PRINT_ASSEMBLER_ERROR(Thumb2JITOR);
	return;
}

void Thumb2JITXOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			int16_t Instruction = ((0b0100000001 << 6) | (registerListToConstant(LHS->Union.Register) << 3) | registerListToConstant(RHS->Union.Register));
			assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
			return;
		}
		else if(RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			//changeImmediateEndian(&RHS->Union.Value);

			uint32_t Instruction = ((0b111100001000 << 20) | (registerListToConstant(LHS->Union.Register) << 16) | ((RHS->Union.Value & 0b11100000000) << 12) | ((size_t)registerListToConstant(LHS->Union.Register) << 8) | (RHS->Union.Value & 0xFF));
			assemblerWriteToBuffer((int8_t*)&Instruction, THUMB32BIT);
			return;
		}
	}

	PRINT_ASSEMBLER_ERROR(Thumb2JITXOR);
	return;
}

void Thumb2JITAND(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			int16_t Instruction = ((0b0100000001 << 6) | (registerListToConstant(LHS->Union.Register) << 3) | registerListToConstant(RHS->Union.Register));
			assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
			return;
		}
	}

	PRINT_ASSEMBLER_ERROR(Thumb2JITAND);
	return;
}

void Thumb2JITNOT(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			int16_t Instruction = ((0b0100001111 << 6) | (registerListToConstant(LHS->Union.Register) << 3) | registerListToConstant(RHS->Union.Register));
			assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
			return;
		}
	}

	PRINT_ASSEMBLER_ERROR(Thumb2JITNOT);
	return;
}

void Thumb2JITSHL(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			int16_t Instruction = ((0b0100000010 << 6) | (registerListToConstant(LHS->Union.Register) << 3) | registerListToConstant(RHS->Union.Register));
			assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
			return;
		}
		else if(RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			//changeImmediateEndian(&RHS->Union.Value);

			int16_t Instruction = ((0b00000 << 11) | ((RHS->Union.Value & 0b11111) << 6) | ((size_t)registerListToConstant(LHS->Union.Register) << 3) | registerListToConstant(LHS->Union.Register));
			assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
			return;
		}
	}

	PRINT_ASSEMBLER_ERROR(Thumb2JITSHL);
	return;
}

void Thumb2JITSHR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			int16_t Instruction = ((0b0100000011 << 6) | (registerListToConstant(LHS->Union.Register) << 3) | registerListToConstant(RHS->Union.Register));
			assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
			return;
		}
		else if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			//changeImmediateEndian(&RHS->Union.Value);

			int16_t Instruction = ((0b00001 << 11) | ((RHS->Union.Value & 0b11111) << 6) | ((size_t)registerListToConstant(LHS->Union.Register) << 3) | registerListToConstant(LHS->Union.Register));
			assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
			return;
		}
	}

	PRINT_ASSEMBLER_ERROR(Thumb2JITSHR);
	return;
}

void Thumb2JITCall(uint32_t FunctionSignature)
{
	uint32_t Offset = (Functions[FunctionSignature].Location - (_wendigoAssemblerTextBufferLength + 4 * (_wendigoArithFunctionCount + 1 - _wendigoArithFunctionSignature)));

	uint32_t Instruction = ((0b11110 << (27)) | (((Offset & (1 << 31) >> 31) << (26))) | (0 << 16) | (0b11 << 14) | (0 << 13) | (0b1 << 12) | (0 << 11) | (Offset & 0b11111111111));
	assemblerWriteToBuffer((int8_t*)&Instruction, THUMB32BIT);
	return;
}

void Thumb2JITReturn(void)
{
	return;
}

void Thumb2JITPush(uint8_t Register, uint8_t RegisterSize)
{

	return;
}

void Thumb2JITPop(uint8_t Register, uint8_t RegisterSize)
{

	return;
}

//Conditionals.
void Thumb2JITCMP(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER && RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		int16_t Instruction = ((0b0100001010 << 6) | (registerListToConstant(LHS->Union.Register) << 3) | registerListToConstant(RHS->Union.Register));
		assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
		return;
	}

	PRINT_ASSEMBLER_ERROR(Thumb2JITCMP);
	return;
}

void Thumb2JITJNE(uint32_t Location)
{
	Thumb2IT(THUMB_CONDITION_NE, THUMB_MASK_IFELSE);

	int32_t Value = Location - _wendigoAssemblerTextBufferLength;
	uint32_t Instruction = ((0b11110 << (27)) | (0 << 26) | (0 << 16) | (0b11 << 14) | (1 << 13) | (0b1 << 12) | (1 << 11) | ((Location - _wendigoAssemblerTextBufferLength + 2) / 4));
	assemblerWriteToBuffer((int8_t*)&Instruction, THUMB32BIT);
	return;
}

void Thumb2JITJEQ(uint32_t Location)
{
	Thumb2IT(THUMB_CONDITION_EQ, THUMB_MASK_IFELSE);

	int32_t Value = Location - _wendigoAssemblerTextBufferLength;
	
	uint32_t Instruction = ((0b11110 << (27)) | (0 << 26) | (0 << 16) | (0b11 << 14) | (1 << 13) | (0b1 << 12) | (1 << 11) | ((Location - _wendigoAssemblerTextBufferLength + 2) / 4));
	assemblerWriteToBuffer((int8_t*)&Instruction, THUMB16BIT);
	return;
}

void Thumb2JITJLT(uint32_t Location)
{
	Thumb2IT(THUMB_CONDITION_LT, THUMB_MASK_IFELSE);

	uint32_t Instruction = ((0b11110 << (27)) | (0 << 26) | (0 << 16) | (0b11 << 14) | (1 << 13) | (0b1 << 12) | (1 << 11) | ((Location - _wendigoAssemblerTextBufferLength + 2) / 4));
	assemblerWriteToBuffer((int8_t*)&Instruction, THUMB32BIT);
	return;
}

void Thumb2JITJGT(uint32_t Location)
{
	Thumb2IT(THUMB_CONDITION_HI, THUMB_MASK_IFELSE);

	//changeEndian(&Location, sizeof(Location));

	uint32_t Instruction = ((0b11110 << (27)) | (0 << 26) | (0 << 16) | (0b11 << 14) | (1 << 13) | (0b1 << 12) | (1 << 11) | ((Location - _wendigoAssemblerTextBufferLength + 4) / 4));
	assemblerWriteToBuffer((int8_t*)&Instruction, THUMB32BIT);
	return;
}
