#include "Assemblyx64.h"
extern uint32_t _wendigoArithFunctionCount;
extern uint16_t _wendigoArithFunctionSignature;

#define BUFFER_MAX_SIZE	(uint8_t)32

#define REXPREFIX			0b01000000
#define REXPREFIX_X64EXT	REXPREFIX | 0b1000
#define REXPREFIX_MODRMEXT	REXPREFIX | 0b0100	
#define REXPREFIX_SIBEXT	REXPREFIX | 0b0010
#define REXPREFIX_ALLEXT	REXPREFIX | 0b0001

//Transfer
#define X64MOVE_REGISTER_TO_REGISTER	0x89
#define X64MOVE_REGISTER_TO_VARIABLE	0x89

#define X64MOVE_IMMEDIATE_TO_REGISTER	0xB8
#define X64MOVE_IMMEDIATE_TO_VARIABLE	0xC7

//Arithmetic
#define X64ADD_REGISTER_TO_REGISTER		0x03
#define X64ADD_IMMEDIATE_TO_REGISTER	0x81

#define X64SUB_IMMEDIATE_TO_REGISTER	0x81
#define X64SUB_REGISTER_TO_REGISTER		0x29

#define X64MUL_REGISTER_TO_REGISTER		0xF7

#define X64OR_REGISTER_TO_REGISTER		0x09
#define X64OR_IMMEDIATE_TO_REGISTER		0x81

#define X64XOR_REGISTER_TO_REGISTER		0x31
#define X64XOR_IMMEDIATE_TO_REGISTER	0x81

//Function
#define X64LEAVE						0xC9
#define X64RETURN_NEAR					0xC3
#define X64RETURN_FAR					0xCB

//Stack
#define X64PUSH_REGISTER				0x50
#define X64POP_REGISTER					0x58

//MOD (For specifying Mode)
#define MOD_MEMTOREG	0b10
#define MOD_REGTOREG	0b11
#define MOD_MTOREG		0b00

//I have absolutely no idea what I am doing smiley face rawr :)
#define SIB_NOSCALE		0b00
#define SIB_2SCALE		0b01
#define SIB_4SCALE		0b10
#define SIB_8SCALE		0b11

//Register Bits. (Ignore size)
#define REGISTER_RAX	0b000
#define REGISTER_RBX	0b011
#define REGISTER_RCX	0b001
#define REGISTER_RDX	0b010
#define REGISTER_RSP	0b100
#define REGISTER_RBP	0b101
#define REGISTER_RSI	0b110
#define REGISTER_RDI	0b111

extern uint8_t _wendigoMainGlobalInputArch;
extern FILE* _wendigoMainGlobalOutputFile;

static void registerListToConstant(uint8_t* RegisterValue)
{
	switch (*RegisterValue)
	{
		case REGISTER_GENERIC_PRIMARY:
			*RegisterValue = REGISTER_RAX;
			break;

		case REGISTER_GENERIC_SECONDARY:
			*RegisterValue = REGISTER_RDX;
			break;

		case REGISTER_STACKPOINTER:
			*RegisterValue = REGISTER_RSP;
			break;

		case REGISTER_STACKBASEPOINTER:
			*RegisterValue = REGISTER_RBP;
			break;

		default:
			*RegisterValue = 0;
			break;
	}
}

static uint8_t getMaximumRegisterSize(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	uint8_t RegisterSize = 0;

	if (LHS->Type == ASSEMBLER_TYPE_VARIABLE)
	{
		uint8_t x = 0;
		uint8_t TempSize = LHS->RegisterSize;
		while (TempSize)
		{
			TempSize >>= 1;
			x++;
		}

		RegisterSize = x - 1;
	}
	else RegisterSize = LHS->RegisterSize;

	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		if (RHS->RegisterSize > RegisterSize) RegisterSize = RHS->RegisterSize;

	return RegisterSize;
}

static uint8_t writeModRM(uint8_t Mod, uint8_t LHS, uint8_t RHS)
{
	uint8_t Result = (Mod << 6) | (RHS << 3) | LHS;
	return Result;
}

static uint8_t writeSIB(uint8_t Scale, uint8_t Index, uint8_t Base)
{
	uint8_t Result = (Scale << 6) | (Index << 3) | Base;
	return Result;
}

void x64JITMove(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint8_t RegisterSize = getMaximumRegisterSize(LHS, RHS);

	//64 BIT REGISTER.
	if (RegisterSize == 3)
	{
		uint8_t REXPrefixValue = REXPREFIX | REXPREFIX_X64EXT;
		Buffer[BufferSize++] = REXPrefixValue;
	}

	if (LHS->Type == ASSEMBLER_TYPE_VARIABLE)
	{
		//Getting the Offset.
		uint32_t VariableOffset = (uint32_t)LHS->Union.Value;

		if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			Buffer[BufferSize++] = X64MOVE_IMMEDIATE_TO_VARIABLE;
			
			Buffer[BufferSize++] = writeModRM(MOD_MEMTOREG, 0, REGISTER_RSP);
			Buffer[BufferSize++] = writeSIB(SIB_NOSCALE, REGISTER_RSP, REGISTER_RSP);

			char* VarPtr = (char*)&VariableOffset;
			char* RHSPtr = (char*)&RHS->Union.Value;

			RegisterSize = (RegisterSize > 2) ? 2 : RegisterSize;

			uint8_t x = 0;
			for (; x < (1 << RegisterSize); x++)
				Buffer[BufferSize++] = VarPtr[x];

			for (x = 0; x < (1 << RegisterSize); x++)
				Buffer[BufferSize++] = RHSPtr[x];

			assemblerWriteToBuffer(Buffer, BufferSize);
			return;
		}
		else if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			Buffer[BufferSize++] = X64MOVE_REGISTER_TO_VARIABLE;

			//Getting Register that is holding value.
			uint8_t RHSRegister = RHS->Union.Register;
			registerListToConstant(&RHSRegister);

			Buffer[BufferSize++] = writeModRM(MOD_MTOREG, REGISTER_RSP, RHSRegister);
			Buffer[BufferSize++] = writeSIB(SIB_NOSCALE, 5, 5);

			char* LHSPtr = (char*)&LHS->Union.Value;

			RegisterSize = (RegisterSize > 2) ? 2 : RegisterSize;

			uint8_t x = 0;
			for (; x < (1 << RegisterSize); x++)
				Buffer[BufferSize++] = LHSPtr[x];

			assemblerWriteToBuffer(Buffer, BufferSize);
			return;
		}
		else return;
	}

	uint8_t LHSRegister = LHS->Union.Register;
	registerListToConstant(&LHSRegister);

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		Buffer[BufferSize++] = X64MOVE_IMMEDIATE_TO_REGISTER + LHSRegister;

		char* RHSPtr = (char*)&RHS->Union.Value;
		
		RegisterSize = (RegisterSize > 2) ? 2 : RegisterSize;

		for (uint8_t x = 0; x < (1 << RegisterSize); x++)
			Buffer[BufferSize++] = RHSPtr[x];

		if (LHS->RegisterSize == 3) BufferSize += 4;

		assemblerWriteToBuffer(Buffer, BufferSize);
		return;
	}
	else if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		Buffer[BufferSize++] = X64MOVE_REGISTER_TO_REGISTER;

		uint8_t RHSRegister = RHS->Union.Register;
		registerListToConstant(&RHSRegister);

		Buffer[BufferSize++] = writeModRM(MOD_REGTOREG, LHSRegister, RHSRegister);

		assemblerWriteToBuffer(Buffer, BufferSize);
		return;
	}
	else return;

	return;
}

void x64JITAdd(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint8_t RegisterSize = getMaximumRegisterSize(LHS, RHS);

	uint8_t LHSRegister = LHS->Union.Register;
	registerListToConstant(&LHSRegister);

	//64 BIT REGISTER.
	if (RegisterSize == 3)
	{
		//Writing 64 Bit Extension.
		uint8_t REXPrefixValue = REXPREFIX | REXPREFIX_X64EXT;
		Buffer[BufferSize++] = REXPrefixValue;
	}

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		//Writing opcode.
		Buffer[BufferSize++] = X64ADD_IMMEDIATE_TO_REGISTER;
		Buffer[BufferSize++] = writeModRM(MOD_REGTOREG, LHSRegister, 0);

		char* RHSPtr = (char*)&RHS->Union.Value;
		uint8_t x = 0;

		RegisterSize = (RegisterSize > 2) ? 2 : RegisterSize;

		for (; x < (1 << RegisterSize); x++)
			Buffer[BufferSize++] = RHSPtr[x];
	}
	else if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t RHSRegister = RHS->Union.Register;
		registerListToConstant(&RHSRegister);

		Buffer[BufferSize++] = X64ADD_REGISTER_TO_REGISTER;
		Buffer[BufferSize++] = writeModRM(MOD_REGTOREG, LHSRegister, RHSRegister);
	}

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

void x64JITSub(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint8_t RegisterSize = getMaximumRegisterSize(LHS, RHS);

	uint8_t LHSRegister = LHS->Union.Register;
	registerListToConstant(&LHSRegister);

	//64 BIT.
	if (RegisterSize == 3)
	{
		//Writing 64 Bit Extension.
		uint8_t REXPrefixValue = REXPREFIX | REXPREFIX_X64EXT;
		Buffer[BufferSize++] = REXPrefixValue;
	}

	//MUST BE DONE BEFORE ALL OTHER INSTRUCTIONS ARE PRESENT.
	if (LHS->Type == ASSEMBLER_TYPE_STACKFRAME)
	{
		uint8_t Opcode = X64SUB_IMMEDIATE_TO_REGISTER;

		Buffer[BufferSize++] = Opcode;
		Buffer[BufferSize++] = writeModRM(MOD_REGTOREG, LHSRegister, REGISTER_RSP);

		RegisterSize = (RegisterSize > 2) ? 2 : RegisterSize;

		for(uint8_t x = 0; x < (1 << RegisterSize); x++)
		{
			char* RHSPtr = (char*)&RHS->Union.Value;
			Buffer[BufferSize++] = RHSPtr[x];
		}
	}
	else if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		//Writing opcode.
		Buffer[BufferSize++] = X64SUB_IMMEDIATE_TO_REGISTER;
		Buffer[BufferSize++] = writeModRM(MOD_REGTOREG, LHSRegister, 0x05);

		char* RHSPtr = (char*)&RHS->Union.Value;
		uint8_t x = 0;

		RegisterSize = (RegisterSize > 2) ? 2 : RegisterSize;

		for (; x < (1 << RegisterSize); x++)
			Buffer[BufferSize++] = RHSPtr[x];
	}
	else if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t RHSRegister = RHS->Union.Register;
		registerListToConstant(&RHSRegister);

		Buffer[BufferSize++] = X64SUB_REGISTER_TO_REGISTER;
		Buffer[BufferSize++] = writeModRM(MOD_REGTOREG, LHSRegister, RHSRegister);
	}

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

void x64JITMul(AssemblerDescriptor* LHS, AssemblerDescriptor * RHS)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	int8_t BufferSize = 0;

	uint8_t LHSRegister = LHS->Union.Register;
	uint8_t RHSRegister = RHS->Union.Register;

	registerListToConstant(&LHSRegister);
	registerListToConstant(&RHSRegister);

	if(LHS->RegisterSize == 3 || RHS->RegisterSize == 3)
	{
		uint8_t REXPrefix = REXPREFIX | REXPREFIX_X64EXT;
		Buffer[BufferSize++] = REXPrefix;
	}
	
	//32 bit.
	uint8_t Opcode = X64MUL_REGISTER_TO_REGISTER;
	Buffer[BufferSize++] = Opcode;

	uint8_t ModRM = writeModRM(0x07, LHSRegister, RHSRegister);
	Buffer[BufferSize++] = ModRM;

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

//Bitwise arithmetic.
void x64OR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint8_t RegisterSize = getMaximumRegisterSize(LHS, RHS);

	uint8_t LHSRegister = LHS->Union.Register;
	registerListToConstant(&LHSRegister);

	if(RegisterSize == 3)
	{	
		uint8_t REXPrefix = REXPREFIX | REXPREFIX_X64EXT;
		Buffer[BufferSize++] = REXPrefix;
	}

	if(RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t RHSRegister = RHS->Union.Register;
		registerListToConstant(&RHSRegister);

		uint8_t Opcode = X64OR_REGISTER_TO_REGISTER;
		Buffer[BufferSize++] = Opcode;
		Buffer[BufferSize++] = writeModRM(0x01, LHSRegister, RHSRegister);
	}
	else if(RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		uint8_t Opcode = X64OR_IMMEDIATE_TO_REGISTER;
		Buffer[BufferSize++] = Opcode;
		
		char* RHSPtr = (char*)&RHS->Union.Value;
		uint8_t x = 0;

		RegisterSize = (RegisterSize > 2) ? 2 : RegisterSize;

		for (; x < (1 << RegisterSize); x++)
			Buffer[BufferSize++] = RHSPtr[x];
	}

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

void x64XOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	uint8_t RegisterSize = getMaximumRegisterSize(LHS, RHS);

	uint8_t LHSRegister = LHS->Union.Register;
	registerListToConstant(&LHSRegister);

	if(RegisterSize == 3)
	{
		uint8_t REXPrefix = REXPREFIX | REXPREFIX_X64EXT;
		Buffer[BufferSize++] = REXPrefix;
	}

	if(RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
	
	} 
	else if(RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{

	}

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

void x64JITCall(uint32_t FunctionSignature)
{

	return;
}

void x64JITReturn(void)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	Buffer[BufferSize++] = X64LEAVE;
	Buffer[BufferSize++] = X64RETURN_NEAR;
	
	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

void x64JITPush(uint8_t Register, uint8_t RegisterSize)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;
	uint8_t REXPrefix = 0;

	switch (RegisterSize)
	{
		case 1:
			REXPrefix = REXPREFIX;
			Buffer[BufferSize++] = REXPrefix;
			break;

		case 2:
			REXPrefix = REXPREFIX;
			Buffer[BufferSize++] = REXPrefix;
			break;

		case 3:
			REXPrefix = REXPREFIX | REXPREFIX_X64EXT;
			Buffer[BufferSize++] = REXPrefix;
			break;
	}

	registerListToConstant(&Register);
	Buffer[BufferSize++] = X64PUSH_REGISTER + Register;

	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

void x64JITPop(uint8_t Register, uint8_t RegisterSize)
{
	int8_t Buffer[BUFFER_MAX_SIZE] = { 0 };
	uint8_t BufferSize = 0;

	//REX if 64bit
	if (RegisterSize == 3)
	{
		uint8_t REXPrefixValue = REXPREFIX | REXPREFIX_X64EXT;
		Buffer[BufferSize++] = REXPrefixValue;
	}

	Buffer[BufferSize++] = X64POP_REGISTER + Register;
	
	assemblerWriteToBuffer(Buffer, BufferSize);
	return;
}

//Conditionals.
void x64JITCMP(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{

	return;
}

void x64JITJEQ(uint32_t Location)
{

	return;
}

void x64JITJNE(uint32_t Location)
{

	return;
}

void x64JITJLT(uint32_t Location)
{

	return;
}

void x64JITJGT(uint32_t Location)
{

	return;
}