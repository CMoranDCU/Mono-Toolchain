#include "AssemblyAARCH32.h"
extern FILE* _wendigoMainGlobalOutputFile;
extern uint8_t _wendigoMainGlobalEndianFlag;
extern uint32_t _wendigoArithFunctionCount;
extern uint16_t _wendigoArithFunctionSignature;

#define BUFFER_MAX_SIZE	(uint8_t)4

#define MAKE_OPERAND_REGISTER(Shift, Register)	(uint16_t)(((Shift & 0b11111111) << 4) | (Register & 0b1111))
#define MAKE_OPERAND_IMMEDIATE(Rotate, Immediate)	(uint16_t)(((Rotate & 0b1111) << 8) | (Immediate & 0b11111111))

#define ARM_TRUE		1
#define ARM_FALSE		0

#define AARCH32_INSTRUCTION_SIZE 4

//Registers

enum AARCH32RegisterList
{
	R0		= 0b0000,
	R1		= 0b0001,
	R2		= 0b0010,
	R3		= 0b0011,
	R4		= 0b0100,
	R5		= 0b0101,
	R6		= 0b0110,
	R7		= 0b0111,
	R8		= 0b1000,
	R9		= 0b1001,
	R10		= 0b1010,
	R11		= 0b1011,
	R12		= 0b1100,
	R13		= 0b1101,
	R14		= 0b1110,
	R15		= 0b1111
};

#define ARM_LINKREGISTER R14

//Conditional Clauses
enum AARCH32ConditionalList
{
	CONDITION_EQ	= 0b0000,
	CONDITION_NE	= 0b0001,
	CONDITION_CS	= 0b0010,
	CONDITION_CC	= 0b0011,
	CONDITION_MI	= 0b0100,
	CONDITION_PL	= 0b0101,
	CONDITION_VS	= 0b0110,
	CONDITION_VC	= 0b0111,
	CONDITION_HI	= 0b1000,
	CONDITION_LS	= 0b1001,
	CONDITION_GE	= 0b1010,
	CONDITION_LT	= 0b1011,
	CONDITION_GT	= 0b1100,
	CONDITION_LE	= 0b1101,

	CONDITION_NONE	= 0b1110
};

//Instructions.
#define ARM_MOV			0b1101
#define ARM_LDR			0b01011001
#define ARM_STR			0b01011000

#define ARM_ADD			0b0100
#define ARM_SUB			0b0010

#define ARM_AND			0b0000
#define ARM_NOT			0b1101

#define ARM_XOR			0b0001
#define ARM_OR			0b1100

#define ARM_PUSH		0b0110
#define ARM_POP			0b1110

//LDR/STR Specials
#define SPECIAL_RTR		0b00011000

#define ARM_LSL			0b000
#define ARM_LSR			0b100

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

		//AAPCS argument registers.
		case REGISTER_ARGUMENT_0: return R0;
		case REGISTER_ARGUMENT_1: return R1;
		case REGISTER_ARGUMENT_2: return R2;
		case REGISTER_ARGUMENT_3: return R3;
	}

	return 0;
}

static uint32_t encodeMOVImmediate(uint8_t Condition, uint8_t Register, uint16_t Value, uint8_t useHigher)
{
	uint8_t Opcode = 0;
	if (useHigher) Opcode = 0b00110100;
	else Opcode = 0b00110000;

	uint32_t EncodeOne = (CONDITION_NONE << 12) | (Opcode << 4) | ((Value >> 12) & 0b1111);
	uint16_t EncodeTwo = (Register << 12) | Value & 0b0000111111111111;

	return EncodeTwo | (EncodeOne << 16);
}

static uint16_t encodeInstruction(uint8_t Condition, uint8_t isRegister, uint8_t Instruction, uint8_t setsConditions) 
{
	uint8_t Higher = Condition << 4;
	Higher |= (!isRegister) << 1;
	Higher |= ((Instruction & 0b1000) >> 3);

	uint8_t Lower = ((Instruction & 0b0111)) << 5;
	Lower |= setsConditions << 4;

	return (Higher << 8) | Lower;
}

static uint32_t encodeFinal(uint16_t Instruction, uint8_t SourceRegister, uint8_t ReturnRegister, uint16_t Operand)
{
	uint16_t LowerHalf = Instruction;
	LowerHalf |= (SourceRegister & 0b1111);

	uint16_t UpperHalf = ReturnRegister << 12;
	UpperHalf |= Operand;

	return UpperHalf | (LowerHalf << 16);
}

static uint16_t encodeMemoryInstruction(uint8_t Condition, uint8_t Special, uint8_t SourceRegister)
{
	uint8_t Upper = (Condition) << 4 | ((Special & 0xF0) >> 4);
	uint8_t Lower = (Special & 0x0F) << 4 | (SourceRegister & 0x0F);

	return (uint16_t)(Lower | (Upper << 8));
}

static uint32_t encodeMemoryFinal(uint16_t Instruction, uint8_t DestinationRegister, uint16_t Offset)
{
	uint16_t Lower = (DestinationRegister << 12) | Offset;

	uint16_t Upper = Instruction;
	return (Upper << 16)| Lower;
}

static uint32_t encodeShiftInstruction(uint8_t Condition, uint8_t ShiftDirection, uint8_t SourceRegister, uint8_t ReturnRegister, uint8_t ShiftAmount)
{
	uint32_t Value = ((Condition << 28) | (0b000110100000 << 16) | (ReturnRegister << 12) | (ShiftAmount << 7) | ((ShiftDirection) << 4) | SourceRegister);

	uint8_t Arr[4] = { 0 };

	for(uint8_t x = 0; x < 4; x++)
		Arr[x] = *((char*)&Value + 3 - x);

	for(uint8_t x = 0; x < 4; x++)
	{
		char* Ptr = (char*)&Value;
		*(Ptr + x) = Arr[x];
	}

	return Value;
}

static uint32_t encodePushInstruction(uint8_t Condition, uint16_t Register)
{
	uint32_t Value = ((Condition << 28) | (0b100100101101 << 16) | Register);
	return Value;
}

static uint32_t encodePopInstruction(uint8_t Condition, uint16_t Register)
{
	uint32_t Value = ((Condition << 28) | (0b100010111101 << 16) | Register);

	changeEndian((uint8_t*)&Value, sizeof(Value));
	return Value;
}

void AARCH32JITMove(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };

	uint16_t Temp = 0;
	uint32_t Instruction = 0;

	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			Instruction = ((CONDITION_NONE << 28) | (0b000110100000 << 16) | (registerListToConstant(LHS->Union.Register) << 12) | (registerListToConstant(RHS->Union.Register)));
		}	
		else if(RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			if(RHS->Union.Value > 0xFFFF)
			{
				//MOVT INSTRUCTION
				Instruction = encodeMOVImmediate(CONDITION_NONE, registerListToConstant(LHS->Union.Register), (uint16_t)((RHS->Union.Value >> 16) & 0xFFFF), ARM_TRUE);

				for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
				{
					int8_t* Ptr = (int8_t*)&Instruction;
					Buffer[x] = Ptr[x];
				}

				assemblerWriteToBuffer(Buffer, AARCH32_INSTRUCTION_SIZE);
			}

			Instruction = encodeMOVImmediate(CONDITION_NONE, registerListToConstant(LHS->Union.Register), (uint16_t)RHS->Union.Value, ARM_FALSE);
		}
		else if(RHS->Type == ASSEMBLER_TYPE_VARIABLE)
		{
			Temp = encodeMemoryInstruction(CONDITION_NONE, ARM_LDR, registerListToConstant(REGISTER_STACKPOINTER));
			Instruction = encodeMemoryFinal(Temp, registerListToConstant(LHS->Union.Register), (uint16_t)RHS->Union.Value);
		}

		for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
		{
			int8_t* Ptr = (int8_t*)&Instruction;
			Buffer[x] = Ptr[x];
		}

		assemblerWriteToBuffer(Buffer, AARCH32_INSTRUCTION_SIZE);
		return;
	}
	else if (LHS->Type == ASSEMBLER_TYPE_VARIABLE)
	{
		Temp = encodeMemoryInstruction(CONDITION_NONE, ARM_STR, registerListToConstant(REGISTER_STACKPOINTER));
		Instruction = encodeMemoryFinal(Temp, registerListToConstant(RHS->Union.Register), (uint16_t)LHS->Union.Value);

		for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
		{
			int8_t* Ptr = (int8_t*)&Instruction;
			Buffer[x] = Ptr[x];
		}

		assemblerWriteToBuffer(Buffer, AARCH32_INSTRUCTION_SIZE);
		return;
	}

	return;
}

void AARCH32JITAdd(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint16_t Temp = 0;
	uint32_t Instruction = 0;

	if (LHS->Type == ASSEMBLER_TYPE_REGISTER) 
	{
		if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			Temp = encodeInstruction(CONDITION_NONE, ARM_TRUE, ARM_ADD, ARM_FALSE);
			Instruction = encodeFinal(Temp, registerListToConstant(LHS->Union.Register), registerListToConstant(LHS->Union.Register), MAKE_OPERAND_REGISTER(0, registerListToConstant(RHS->Union.Register)));
		}
		else
		{
			Temp = encodeInstruction(CONDITION_NONE, ARM_FALSE, ARM_ADD, ARM_FALSE);
			Instruction = encodeFinal(Temp, registerListToConstant(LHS->Union.Register), registerListToConstant(LHS->Union.Register), MAKE_OPERAND_IMMEDIATE(0, RHS->Union.Value));
		}

		for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
		{
			int8_t* Ptr = (int8_t*)&Instruction;
			Buffer[BufferSize++] = Ptr[x];
		}

		assemblerWriteToBuffer(Buffer, BufferSize);
		return;
	}

	return;
}

void AARCH32JITSub(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint16_t Temp = 0;
	uint32_t Instruction = 0;

	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			Temp = encodeInstruction(CONDITION_NONE, ARM_TRUE, ARM_SUB, ARM_FALSE);
			Instruction = encodeFinal(Temp, registerListToConstant(LHS->Union.Register), registerListToConstant(LHS->Union.Register), MAKE_OPERAND_REGISTER(0, registerListToConstant(RHS->Union.Register)));
		}
		else
		{
			Temp = encodeInstruction(CONDITION_NONE, ARM_FALSE, ARM_SUB, ARM_FALSE);
			Instruction = encodeFinal(Temp, registerListToConstant(LHS->Union.Register), registerListToConstant(LHS->Union.Register), MAKE_OPERAND_IMMEDIATE(0, RHS->Union.Value));
		}

		for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
		{
			int8_t* Ptr = (int8_t*)&Instruction;
			Buffer[BufferSize++] = Ptr[x];
		}

		assemblerWriteToBuffer(Buffer, BufferSize);
		return;
	}

	return;
}

void AARCH32JITMul(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint32_t Instruction = ((CONDITION_NONE << 28) | (registerListToConstant(LHS->Union.Register) << 16) | (registerListToConstant(LHS->Union.Register) << 8) | (0b1001 << 4) | registerListToConstant(RHS->Union.Register));

	for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
	{
		int8_t* Ptr = (int8_t*)&Instruction;
		Buffer[BufferSize++] = Ptr[x];
	}

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

void AARCH32JITDiv(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint32_t Instruction = ((CONDITION_NONE << 28) | (0b01110001 << 20) | ((registerListToConstant(LHS->Union.Register) << 16) | (0b1111 << 12) | (registerListToConstant(RHS->Union.Register) << 8) | (0b0001 << 4) | registerListToConstant(LHS->Union.Register)));
	
	for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
	{
		int8_t* Ptr = (int8_t*)&Instruction;
		Buffer[BufferSize++] = Ptr[x];
	}

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

void AARCH32JITMod(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	AARCH32JITDiv(LHS, RHS);
	LHS->Type = ASSEMBLER_TYPE_REGISTER;
	LHS->Union.Register = REGISTER_GENERIC_PRIMARY;

	RHS->Type = ASSEMBLER_TYPE_REGISTER;
	RHS->Union.Register = REGISTER_GENERIC_SECONDARY;
	
	AARCH32JITMove(LHS, RHS);
	return;
}

//Bitwise
void AARCH32JITOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint16_t Temp = 0;
	uint32_t Instruction = 0;

	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			Temp = encodeInstruction(CONDITION_NONE, ARM_TRUE, ARM_OR, ARM_FALSE);
			Instruction = encodeFinal(Temp, LHS->Union.Register, LHS->Union.Register, MAKE_OPERAND_REGISTER(0, registerListToConstant(RHS->Union.Register)));
		}
		else
		{
			Temp = encodeInstruction(CONDITION_NONE, ARM_FALSE, ARM_OR, ARM_FALSE);
			Instruction = encodeFinal(Temp, LHS->Union.Register, LHS->Union.Register, MAKE_OPERAND_IMMEDIATE(0, RHS->Union.Value));
		}

		for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
		{
			int8_t* Ptr = (int8_t*)&Instruction;
			Buffer[BufferSize++] = Ptr[x];
		}

		assemblerWriteToBuffer(Buffer, BufferSize);
		return;
	}

	return;
}

void AARCH32JITXOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint16_t Temp = 0;
	uint32_t Instruction = 0;

	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			Temp = encodeInstruction(CONDITION_NONE, ARM_TRUE, ARM_XOR, ARM_FALSE);
			Instruction = encodeFinal(Temp, LHS->Union.Register, LHS->Union.Register, MAKE_OPERAND_REGISTER(0, registerListToConstant(RHS->Union.Register)));
		}
		else
		{
			Temp = encodeInstruction(CONDITION_NONE, ARM_FALSE, ARM_XOR, ARM_FALSE);
			Instruction = encodeFinal(Temp, LHS->Union.Register, LHS->Union.Register, MAKE_OPERAND_IMMEDIATE(0, RHS->Union.Value));
		}

		for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
		{
			int8_t* Ptr = (int8_t*)&Instruction;
			Buffer[BufferSize++] = Ptr[x];
		}

		assemblerWriteToBuffer(Buffer, BufferSize);
		return;
	}

	return;
}

void AARCH32JITAND(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint16_t Temp = 0;
	uint32_t Instruction = 0;

	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			Temp = encodeInstruction(CONDITION_NONE, ARM_TRUE, ARM_AND, ARM_FALSE);
			Instruction = encodeFinal(Temp, LHS->Union.Register, LHS->Union.Register, MAKE_OPERAND_REGISTER(0, registerListToConstant(RHS->Union.Register)));
		}
		else
		{
			Temp = encodeInstruction(CONDITION_NONE, ARM_FALSE, ARM_AND, ARM_FALSE);
			Instruction = encodeFinal(Temp, LHS->Union.Register, LHS->Union.Register, MAKE_OPERAND_IMMEDIATE(0, RHS->Union.Value));
		}
	}

	for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
	{
		int8_t* Ptr = (int8_t*)&Instruction;
		Buffer[BufferSize++] = Ptr[x];
	}

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

void AARCH32JITNOT(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint16_t Temp = 0;
	uint32_t Instruction = 0;

	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		Temp = encodeInstruction(CONDITION_NONE, ARM_TRUE, ARM_XOR, ARM_FALSE);
		Instruction = encodeFinal(Temp, LHS->Union.Register, LHS->Union.Register, MAKE_OPERAND_REGISTER(0, registerListToConstant(RHS->Union.Register)));
	}
	else
	{
		Temp = encodeInstruction(CONDITION_NONE, ARM_FALSE, ARM_XOR, ARM_FALSE);
		Instruction = encodeFinal(Temp, LHS->Union.Register, LHS->Union.Register, MAKE_OPERAND_IMMEDIATE(0, RHS->Union.Value));
	}

	for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
	{
		int8_t* Ptr = (int8_t*)&Instruction;
		Buffer[BufferSize++] = Ptr[x];
	}

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

void AARCH32JITSHL(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint32_t Instruction = encodeShiftInstruction(CONDITION_NONE, ARM_LSL, registerListToConstant(LHS->Union.Register), registerListToConstant(LHS->Union.Register), (uint8_t)RHS->Union.Value);

	for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
	{
		int8_t* Ptr = (int8_t*)&Instruction;
		Buffer[BufferSize++] = Ptr[x];
	}

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

void AARCH32JITSHR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint32_t Instruction = encodeShiftInstruction(CONDITION_NONE, ARM_LSR, registerListToConstant(LHS->Union.Register), registerListToConstant(LHS->Union.Register), (uint8_t)RHS->Union.Value);
	
	for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
	{
		int8_t* Ptr = (int8_t*)&Instruction;
		Buffer[BufferSize++] = Ptr[x];
	}

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

//Functionality
void AARCH32JITPush(uint8_t Register, uint8_t RegisterSize)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint32_t Instruction = encodePushInstruction(CONDITION_NONE, 1 << registerListToConstant(Register));
	
	for(uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
	{
		int8_t* Ptr = (int8_t*)&Instruction;
		Buffer[BufferSize++] = Ptr[x];
	}

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

void AARCH32JITPop(uint8_t Register, uint8_t RegisterSize)
{
	uint32_t Final = encodePopInstruction(CONDITION_NONE, 1 << registerListToConstant(Register));

	for (uint8_t x = 0; x < 4; x++)
	{
		char* Ptr = (char*)&Final;
		//_wendigoAssemblerFileBuffer[x + _wendigoAssemblerFileBufferLength] = Ptr[x];
	}

	_wendigoAssemblerTextBufferLength += 4;
	return;
}

void AARCH32JITCall(uint32_t FunctionSignature)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	//Functions[].Location is the function's first byte; ARM reads PC as this instruction + 8.
	int32_t Offset = (int32_t)(Functions[FunctionSignature].Location - (_wendigoAssemblerTextBufferLength + 8));
	uint32_t Instruction = ((CONDITION_NONE << 28) | (0b1010 << 24) | (Offset / 4 & 0xFFFFFF));

	for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
	{
		int8_t* Ptr = (int8_t*)&Instruction;
		Buffer[BufferSize++] = Ptr[x];
	}

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

void AARCH32JITReturn(void)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	AARCH32JITPop(ARM_LINKREGISTER, 0);
	uint32_t Instruction = ((CONDITION_NONE << 28) | (0b000100101111111111110001 << 4) | ARM_LINKREGISTER);

	for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
	{
		int8_t* Ptr = (int8_t*)&Instruction;
		Buffer[BufferSize++] = Ptr[x];
	}

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

//Conditionals
void AARCH32JITCMP(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	if(LHS->Type == ASSEMBLER_TYPE_REGISTER && RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint32_t Instruction = ((CONDITION_NONE << 28) | (0b00010101 << 20) | ((registerListToConstant(LHS->Union.Register) & 0xF) << 16) | (0b000000000000 << 4) | (registerListToConstant(RHS->Union.Register) & 0xF));
		
		for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
		{
			int8_t* Ptr = (int8_t*)&Instruction;
			Buffer[BufferSize++] = Ptr[x];
		}

		assemblerWriteToBuffer(Buffer, BufferSize);
		return;
	}

	PRINT_ASSEMBLER_ERROR(AARCH32JITCMP);
	return;
}

void AARCH32JITJEQ(uint32_t Location)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	int32_t Offset = Location - _wendigoAssemblerTextBufferLength - 8;
	uint32_t Instruction = ((CONDITION_EQ << 28) | (0b1010 << 24) | (Offset / 4 & 0xFFFFFF));
	
	for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
	{
		int8_t* Ptr = (int8_t*)&Instruction;
		Buffer[BufferSize++] = Ptr[x];
	}

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

void AARCH32JITJNE(uint32_t Location)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint32_t Offset = Location - _wendigoAssemblerTextBufferLength - 8;
	uint32_t Instruction = ((CONDITION_NE << 28) | (0b1010 << 24) | (Offset / 4 & 0xFFFFFF));

	for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
	{
		int8_t* Ptr = (int8_t*)&Instruction;
		Buffer[BufferSize++] = Ptr[x];
	}

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

void AARCH32JITJLT(uint32_t Location)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint32_t Offset = Location - _wendigoAssemblerTextBufferLength - 8;
	uint32_t Instruction = ((CONDITION_LT << 28) | (0b1010 << 24) | (Offset / 4 & 0xFFFFFF));
	
	for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
	{
		int8_t* Ptr = (int8_t*)&Instruction;
		Buffer[BufferSize++] = Ptr[x];
	}

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

void AARCH32JITJGT(uint32_t Location)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint32_t Offset = Location - _wendigoAssemblerTextBufferLength - 8;
	uint32_t Instruction = ((CONDITION_GT << 28) | (0b1010 << 24) | (Offset / 4 & 0xFFFFFF));
	
	for (uint8_t x = 0; x < BUFFER_MAX_SIZE; x++)
	{
		int8_t* Ptr = (int8_t*)&Instruction;
		Buffer[BufferSize++] = Ptr[x];
	}

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}
