#include "AssemblyThumb2.h"
extern uint32_t _wendigoArithFunctionCount;
extern uint16_t _wendigoArithFunctionSignature;
extern uint8_t _wendigoMainGlobalEndianFlag;

/*
	Thumb-2 backend (ARMv7-M / ARMv7-A Thumb state, with hardware divide).

	Register mapping (abstract -> ARM):
		REGISTER_GENERIC_PRIMARY	-> r0
		REGISTER_GENERIC_SECONDARY	-> r1
		REGISTER_CONDITIONAL		-> r5	(same as the AArch32 backend)
		REGISTER_STACKBASEPOINTER	-> r7	(Thumb frame pointer)
		REGISTER_STACKPOINTER		-> r13
		ARM_LINKREGISTER			-> r14
		REGISTER_INSTRUCTIONPOINTER	-> r15
		REGISTER_ARGUMENT_0..3		-> r0..r3 (AAPCS)
	r12 (ip) is this backend's scratch register, for large immediates, modulus and dereference.

	32-bit instructions are written as two halfwords, first halfword first. Each halfword goes
	through assemblerWriteToBuffer() separately, so -be swaps bytes within each halfword.

	Fixed-size encodings: Arith reserves holes with addBlock() that removeBlock() fills in later.
	add/sub on SP always use ADDW/SUBW (4 bytes, offset 0-4095), and conditional branches are
	IT + B.W (6 bytes). These sizes match STACK_THUMB2_* in ArithHelper.c.

	Operand sizes: loads and stores honour RegisterSize (byte, halfword, word; 8/16-bit loads
	zero-extend). Registers are 32-bit, so 64-bit operands are handled as 32-bit.
*/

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

#define ARM_LINKREGISTER	R14
#define THUMB_SCRATCH		R12

//THUMB SPECIFIC.
#define THUMB16BIT 2
#define THUMB32BIT 4

#define THUMB_CONDITION_EQ	0b0000
#define THUMB_CONDITION_NE	0b0001
#define THUMB_CONDITION_LT	0b1011
#define THUMB_CONDITION_GT	0b1100

//Single-instruction IT block.
#define THUMB_MASK_SINGLE	0b1000

//Bytes from the start of IT to the PC that B.W sees. (IT is 2 bytes, B.W reads PC as itself + 4)
#define THUMB_IT_BRANCH_PC_OFFSET	6
#define THUMB_PC_OFFSET				4

#define THUMB_MAX_IMMEDIATE12		4095

//16-bit instructions.
#define T16_MOV_IMMEDIATE	0x2000	//MOVS Rd, #imm8 (low registers)
#define T16_MOV_REGISTER	0x4600	//MOV Rd, Rm (any registers)
#define T16_ADD_REGISTER	0x4400	//ADD Rdn, Rm (any registers)
#define T16_CMP_LOW			0x4280	//CMP Rn, Rm (low registers)
#define T16_CMP_HIGH		0x4500	//CMP Rn, Rm (at least one high register)
#define T16_PUSH			0xB400	//PUSH {reglist, (lr)}
#define T16_POP				0xBC00	//POP {reglist, (pc)}
#define T16_IT				0xBF00

#define T16_PUSH_POP_EXTRA	0x0100	//The lr (push) / pc (pop) bit.

//32-bit instructions. (First halfword)
#define T32_MOVW			0xF240
#define T32_MOVT			0xF2C0
#define T32_ADDW			0xF200
#define T32_SUBW			0xF2A0

#define T32_AND_IMMEDIATE	0xF000
#define T32_ORR_IMMEDIATE	0xF040
#define T32_EOR_IMMEDIATE	0xF080
#define T32_CMP_IMMEDIATE	0xF1B0

#define T32_AND_REGISTER	0xEA00
#define T32_ORR_REGISTER	0xEA40
#define T32_EOR_REGISTER	0xEA80
#define T32_ADD_REGISTER	0xEB00
#define T32_SUB_REGISTER	0xEBA0
#define T32_MOV_SHIFTED		0xEA4F	//MOV/LSL/LSR Rd, Rm, #imm
#define T32_MVN_REGISTER	0xEA6F

#define T32_LSL_REGISTER	0xFA00
#define T32_LSR_REGISTER	0xFA20
#define T32_REGISTER_SHIFT_SUFFIX	0xF000

#define T32_MUL				0xFB00	//Also MLS, selected in the second halfword.
#define T32_SDIV			0xFB90

#define T32_STRB			0xF880
#define T32_STRH			0xF8A0
#define T32_STR				0xF8C0
#define T32_LDRB			0xF890
#define T32_LDRH			0xF8B0
#define T32_LDR				0xF8D0

#define T32_STR_PUSH		0xF84D	//STR Rt, [SP, #-4]!
#define T32_LDR_POP			0xF85D	//LDR Rt, [SP], #4
#define T32_PUSH_SUFFIX		0x0D04
#define T32_POP_SUFFIX		0x0B04

#define T32_BRANCH			0xF000
#define T32_B_SUFFIX		0x9000	//B.W (T4)
#define T32_BL_SUFFIX		0xD000	//BL

#define T32_MLS_SUFFIX		0x0010
#define T32_SHIFT_LSL		0b00
#define T32_SHIFT_LSR		0b01

#ifdef WENDIGO_FREESTANDING
	#define THUMB2_ERROR(MESSAGE)
#else
	#define THUMB2_ERROR(MESSAGE)	printf("Thumb2: " MESSAGE "\n"); \
									exit(1);
#endif

static uint8_t registerListToConstant(uint8_t Register)
{
	switch (Register) {
		case REGISTER_GENERIC_PRIMARY:		return R0;
		case REGISTER_GENERIC_SECONDARY:	return R1;
		case REGISTER_CONDITIONAL:			return R5;

		case REGISTER_STACKBASEPOINTER:		return R7;
		case REGISTER_STACKPOINTER:			return R13;
		case ARM_LINKREGISTER:				return R14;
		case REGISTER_INSTRUCTIONPOINTER:	return R15;

		//AAPCS argument registers.
		case REGISTER_ARGUMENT_0:			return R0;
		case REGISTER_ARGUMENT_1:			return R1;
		case REGISTER_ARGUMENT_2:			return R2;
		case REGISTER_ARGUMENT_3:			return R3;
	}

	THUMB2_ERROR("Register has no Thumb-2 mapping!");
	return R0;
}

//RegisterSize is 0..3; some callers pass the raw CALI size flag (4 or 8) instead.
static uint8_t normaliseSize(uint8_t RegisterSize)
{
	if (RegisterSize <= 3) return RegisterSize;
	if (RegisterSize == CALI_DATATYPE_SIZE32) return 2;
	return 3;
}

//Emission.
static void emit16(uint16_t Halfword)
{
	int8_t Buffer[THUMB16BIT] = { (int8_t)(Halfword & 0xFF), (int8_t)(Halfword >> 8) };
	assemblerWriteToBuffer(Buffer, THUMB16BIT);
}

static void emit32(uint16_t First, uint16_t Second)
{
	emit16(First);
	emit16(Second);
}

//Places a 12-bit i:imm3:imm8 field.
static void emitWithImmediate12(uint16_t First, uint16_t Second, uint16_t Immediate12)
{
	First |= ((Immediate12 >> 11) & 1) << 10;
	Second |= ((Immediate12 >> 8) & 0b111) << 12;
	Second |= Immediate12 & 0xFF;

	emit32(First, Second);
}

//Reverse of ThumbExpandImm. Returns the 12-bit field, or -1 if Value has no encoding.
static int32_t encodeModifiedImmediate(uint32_t Value)
{
	uint32_t Low = Value & 0xFF;
	uint32_t High = (Value >> 8) & 0xFF;

	if (Value <= 0xFF) return (int32_t)Value;
	if (Value == Low * 0x00010001u) return (int32_t)(0x100 | Low);
	if (Value == High * 0x01000100u) return (int32_t)(0x200 | High);
	if (Value == Low * 0x01010101u) return (int32_t)(0x300 | Low);

	//An 8-bit value with its top bit set, rotated right by 8..31.
	for (uint32_t Rotation = 8; Rotation < 32; Rotation++)
	{
		uint32_t Unrotated = (Value << Rotation) | (Value >> (32 - Rotation));
		if (Unrotated >= 0x80 && Unrotated <= 0xFF) return (int32_t)((Rotation << 7) | (Unrotated & 0x7F));
	}

	return -1;
}

//Instructions.
static void emitMoveRegister(uint8_t Destination, uint8_t Source)
{
	emit16(T16_MOV_REGISTER | ((Destination >> 3) << 7) | (Source << 3) | (Destination & 0b111));
}

static void emitMoveImmediate(uint8_t Destination, uint32_t Value)
{
	if (Destination < R8 && Value <= 0xFF)
	{
		emit16(T16_MOV_IMMEDIATE | (Destination << 8) | Value);
		return;
	}

	//MOVW (lower 16 bits), then MOVT (upper 16 bits) if needed. Same imm4:i:imm3:imm8 split.
	uint16_t Lower = Value & 0xFFFF;
	emitWithImmediate12(T32_MOVW | ((Lower >> 12) & 0xF), (uint16_t)(Destination << 8), Lower & 0xFFF);

	if (Value > 0xFFFF)
	{
		uint16_t Upper = (uint16_t)(Value >> 16);
		emitWithImmediate12(T32_MOVT | ((Upper >> 12) & 0xF), (uint16_t)(Destination << 8), Upper & 0xFFF);
	}
}

//Rd = Rn (op) Rm, 32-bit register form.
static void emitDataProcessingRegister(uint16_t Opcode, uint8_t Destination, uint8_t First, uint8_t Second)
{
	emit32(Opcode | First, (uint16_t)((Destination << 8) | Second));
}

//ADDW/SUBW Rd, Rn, #imm12. Anything larger goes through the scratch register.
static void emitAddSubImmediate(uint8_t isSubtract, uint8_t Destination, uint8_t Source, uint32_t Value)
{
	if (Value <= THUMB_MAX_IMMEDIATE12)
	{
		emitWithImmediate12((isSubtract ? T32_SUBW : T32_ADDW) | Source, (uint16_t)(Destination << 8), (uint16_t)Value);
		return;
	}

	//Stack adjustments have to fit the 4-byte hole Arith reserves.
	if (Destination == R13)
	{
		THUMB2_ERROR("Stack adjustment larger than 4095 bytes!");
		return;
	}

	emitMoveImmediate(THUMB_SCRATCH, Value);
	emitDataProcessingRegister(isSubtract ? T32_SUB_REGISTER : T32_ADD_REGISTER, Destination, Source, THUMB_SCRATCH);
}

//AND/ORR/EOR with a register or immediate. LHS = LHS (op) RHS.
static void emitLogical(uint16_t ImmediateOpcode, uint16_t RegisterOpcode, AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		THUMB2_ERROR("Bitwise operations need a register on the left-hand side!");
		return;
	}

	uint8_t Destination = registerListToConstant(LHS->Union.Register);

	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		emitDataProcessingRegister(RegisterOpcode, Destination, Destination, registerListToConstant(RHS->Union.Register));
		return;
	}

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		int32_t Encoded = encodeModifiedImmediate((uint32_t)RHS->Union.Value);

		if (Encoded >= 0)
		{
			emitWithImmediate12(ImmediateOpcode | Destination, (uint16_t)(Destination << 8), (uint16_t)Encoded);
			return;
		}

		emitMoveImmediate(THUMB_SCRATCH, (uint32_t)RHS->Union.Value);
		emitDataProcessingRegister(RegisterOpcode, Destination, Destination, THUMB_SCRATCH);
		return;
	}

	THUMB2_ERROR("No suitable operand types for bitwise operation!");
	return;
}

//Loads/stores relative to a base register. Offset must be 0..4095.
static void emitMemory(uint16_t Opcode, uint8_t Register, uint8_t Base, uint32_t Offset)
{
	if (Offset > THUMB_MAX_IMMEDIATE12)
	{
		THUMB2_ERROR("Stack offset larger than 4095 bytes!");
		return;
	}

	emit32(Opcode | Base, (uint16_t)((Register << 12) | Offset));
}

static uint16_t loadOpcode(uint8_t Size)
{
	switch (normaliseSize(Size))
	{
		case 0: return T32_LDRB;
		case 1: return T32_LDRH;
		default: return T32_LDR;
	}
}

static uint16_t storeOpcode(uint8_t Size)
{
	switch (normaliseSize(Size))
	{
		case 0: return T32_STRB;
		case 1: return T32_STRH;
		default: return T32_STR;
	}
}

//Puts RHS in a register: itself if it is one, otherwise the scratch register.
static uint8_t operandToRegister(AssemblerDescriptor* RHS)
{
	if (RHS->Type == ASSEMBLER_TYPE_REGISTER) return registerListToConstant(RHS->Union.Register);

	emitMoveImmediate(THUMB_SCRATCH, (uint32_t)RHS->Union.Value);
	return THUMB_SCRATCH;
}

//B / BL encoding of a branch from the current position. Offset is relative to PC.
static void emitBranch(uint16_t Suffix, int32_t Offset)
{
	uint32_t Value = (uint32_t)Offset;

	uint16_t S = (Value >> 24) & 1;
	uint16_t I1 = (Value >> 23) & 1;
	uint16_t I2 = (Value >> 22) & 1;

	uint16_t J1 = (~(I1 ^ S)) & 1;
	uint16_t J2 = (~(I2 ^ S)) & 1;

	uint16_t First = T32_BRANCH | (S << 10) | ((Value >> 12) & 0x3FF);
	uint16_t Second = Suffix | (J1 << 13) | (J2 << 11) | ((Value >> 1) & 0x7FF);

	emit32(First, Second);
}

void Thumb2JITMove(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);

		//MOV Rd, Rm
		if(RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			emitMoveRegister(Destination, registerListToConstant(RHS->Union.Register));
			return;
		}

		//MOVS / MOVW / MOVW + MOVT
		if(RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			emitMoveImmediate(Destination, (uint32_t)RHS->Union.Value);
			return;
		}

		//LDR Rt, [SP, #offset]
		if(RHS->Type == ASSEMBLER_TYPE_VARIABLE)
		{
			emitMemory(loadOpcode(RHS->RegisterSize), Destination, R13, (uint32_t)RHS->Union.Value);
			return;
		}
	}
	else if(LHS->Type == ASSEMBLER_TYPE_VARIABLE)
	{
		//STR Rt, [SP, #offset]
		if(RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			emitMemory(storeOpcode(LHS->RegisterSize), registerListToConstant(RHS->Union.Register), R13, (uint32_t)LHS->Union.Value);
			return;
		}

		//Through the scratch register.
		if(RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			emitMoveImmediate(THUMB_SCRATCH, (uint32_t)RHS->Union.Value);
			emitMemory(storeOpcode(LHS->RegisterSize), THUMB_SCRATCH, R13, (uint32_t)LHS->Union.Value);
			return;
		}
	}

	THUMB2_ERROR("No suitable operand types for Thumb2JITMove!");
	return;
}

void Thumb2JITAdd(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);

		//ADD Rdn, Rm
		if(RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			uint8_t Source = registerListToConstant(RHS->Union.Register);
			emit16(T16_ADD_REGISTER | ((Destination >> 3) << 7) | (Source << 3) | (Destination & 0b111));
			return;
		}

		if(RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			emitAddSubImmediate(0, Destination, Destination, (uint32_t)RHS->Union.Value);
			return;
		}
	}

	THUMB2_ERROR("No suitable operand types for Thumb2JITAdd!");
	return;
}

void Thumb2JITSub(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);

		//SUB.W Rd, Rn, Rm
		if(RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			emitDataProcessingRegister(T32_SUB_REGISTER, Destination, Destination, registerListToConstant(RHS->Union.Register));
			return;
		}

		if(RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			emitAddSubImmediate(1, Destination, Destination, (uint32_t)RHS->Union.Value);
			return;
		}
	}

	THUMB2_ERROR("No suitable operand types for Thumb2JITSub!");
	return;
}

//MUL Rd, Rn, Rm: LHS = LHS * RHS.
void Thumb2JITMul(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER && (RHS->Type == ASSEMBLER_TYPE_REGISTER || RHS->Type == ASSEMBLER_TYPE_IMMEDIATE))
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);
		uint8_t Source = operandToRegister(RHS);

		emit32(T32_MUL | Destination, (uint16_t)(0xF000 | (Destination << 8) | Source));
		return;
	}

	THUMB2_ERROR("No suitable operand types for Thumb2JITMul!");
	return;
}

//SDIV Rd, Rn, Rm: LHS = LHS / RHS. (Signed, like the AArch32 backend)
void Thumb2JITDiv(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER && (RHS->Type == ASSEMBLER_TYPE_REGISTER || RHS->Type == ASSEMBLER_TYPE_IMMEDIATE))
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);
		uint8_t Source = operandToRegister(RHS);

		emit32(T32_SDIV | Destination, (uint16_t)(0xF0F0 | (Destination << 8) | Source));
		return;
	}

	THUMB2_ERROR("No suitable operand types for Thumb2JITDiv!");
	return;
}

//LHS = LHS - (LHS / RHS) * RHS, via SDIV r12 then MLS.
void Thumb2JITMod(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	//The quotient needs the scratch register, so the divisor must already be in a register.
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER && RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Dividend = registerListToConstant(LHS->Union.Register);
		uint8_t Divisor = registerListToConstant(RHS->Union.Register);

		//SDIV r12, Dividend, Divisor
		emit32(T32_SDIV | Dividend, (uint16_t)(0xF0F0 | (THUMB_SCRATCH << 8) | Divisor));

		//MLS Dividend, r12, Divisor, Dividend
		emit32(T32_MUL | THUMB_SCRATCH, (uint16_t)((Dividend << 12) | (Dividend << 8) | T32_MLS_SUFFIX | Divisor));
		return;
	}

	THUMB2_ERROR("No suitable operand types for Thumb2JITMod!");
	return;
}

void Thumb2JITOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitLogical(T32_ORR_IMMEDIATE, T32_ORR_REGISTER, LHS, RHS);
	return;
}

void Thumb2JITXOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitLogical(T32_EOR_IMMEDIATE, T32_EOR_REGISTER, LHS, RHS);
	return;
}

void Thumb2JITAND(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitLogical(T32_AND_IMMEDIATE, T32_AND_REGISTER, LHS, RHS);
	return;
}

//LHS = ~RHS
void Thumb2JITNOT(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);

		if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			emit32(T32_MVN_REGISTER, (uint16_t)((Destination << 8) | registerListToConstant(RHS->Union.Register)));
			return;
		}

		if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			emitMoveImmediate(Destination, ~(uint32_t)RHS->Union.Value);
			return;
		}
	}

	THUMB2_ERROR("No suitable operand types for Thumb2JITNOT!");
	return;
}

//LSL/LSR by an immediate or a register.
static void emitShift(uint8_t ShiftType, uint16_t RegisterOpcode, AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		THUMB2_ERROR("Shifts need a register on the left-hand side!");
		return;
	}

	uint8_t Destination = registerListToConstant(LHS->Union.Register);

	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		//LSL.W/LSR.W Rd, Rn, Rm. (Second halfword is 1111 Rd 0000 Rm)
		emit32(RegisterOpcode | Destination, (uint16_t)(T32_REGISTER_SHIFT_SUFFIX | (Destination << 8) | registerListToConstant(RHS->Union.Register)));
		return;
	}

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		size_t Amount = RHS->Union.Value;

		//Shifting by 0 changes nothing. 32 or more clears the register.
		if (!Amount) return;
		if (Amount >= 32)
		{
			emitMoveImmediate(Destination, 0);
			return;
		}

		//MOV.W Rd, Rm, <shift> #imm5. (imm5 = imm3:imm2)
		uint16_t Second = (uint16_t)((((Amount >> 2) & 0b111) << 12) | (Destination << 8) | ((Amount & 0b11) << 6) | (ShiftType << 4) | Destination);
		emit32(T32_MOV_SHIFTED, Second);
		return;
	}

	THUMB2_ERROR("No suitable operand types for shift!");
	return;
}

void Thumb2JITSHL(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitShift(T32_SHIFT_LSL, T32_LSL_REGISTER, LHS, RHS);
	return;
}

//Logical shift right.
void Thumb2JITSHR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitShift(T32_SHIFT_LSR, T32_LSR_REGISTER, LHS, RHS);
	return;
}

//Pointers.
//Register = SP + Descriptor offset. (Address of a stack variable)
void Thumb2JITReference(uint8_t Register, AssemblerDescriptor* Descriptor)
{
	emitAddSubImmediate(0, registerListToConstant(Register), R13, (uint32_t)Descriptor->Union.Value);
	return;
}

//*(pointer stored at SP + Descriptor offset) = Register, using Descriptor's size.
void Thumb2JITDereference(uint8_t Register, AssemblerDescriptor* Descriptor)
{
	emitMemory(T32_LDR, THUMB_SCRATCH, R13, (uint32_t)Descriptor->Union.Value);
	emitMemory(storeOpcode(Descriptor->RegisterSize), registerListToConstant(Register), THUMB_SCRATCH, 0);
	return;
}

//BL to the function's location.
void Thumb2JITCall(uint32_t FunctionSignature)
{
	int32_t Offset = (int32_t)(Functions[FunctionSignature].Location - (_wendigoAssemblerTextBufferLength + THUMB_PC_OFFSET));

	emitBranch(T32_BL_SUFFIX, Offset);
	return;
}

//POP {pc}: returns through the link register saved by Thumb2JITPush(REGISTER_STACKPOINTER).
void Thumb2JITReturn(void)
{
	emit16(T16_POP | T16_PUSH_POP_EXTRA);
	return;
}

//Arith calls Push(REGISTER_STACKPOINTER) once on function entry to save the caller's frame.
//Thumb cannot push SP, and what the epilogue needs is the return address, so save lr;
//Thumb2JITReturn pops it straight into pc. Registers are 32-bit, so RegisterSize is ignored.
void Thumb2JITPush(uint8_t Register, uint8_t RegisterSize)
{
	uint8_t Source = (Register == REGISTER_STACKPOINTER) ? ARM_LINKREGISTER : registerListToConstant(Register);

	if (Source < R8)
	{
		emit16(T16_PUSH | (1 << Source));
		return;
	}

	if (Source == ARM_LINKREGISTER)
	{
		emit16(T16_PUSH | T16_PUSH_POP_EXTRA);
		return;
	}

	if (Source == R13 || Source == R15)
	{
		THUMB2_ERROR("SP and PC cannot be pushed in Thumb state!");
		return;
	}

	emit32(T32_STR_PUSH, (uint16_t)((Source << 12) | T32_PUSH_SUFFIX));
	return;
}

void Thumb2JITPop(uint8_t Register, uint8_t RegisterSize)
{
	//Counterpart of Thumb2JITPush(REGISTER_STACKPOINTER).
	uint8_t Destination = (Register == REGISTER_STACKPOINTER) ? ARM_LINKREGISTER : registerListToConstant(Register);

	if (Destination < R8)
	{
		emit16(T16_POP | (1 << Destination));
		return;
	}

	if (Destination == R15)
	{
		emit16(T16_POP | T16_PUSH_POP_EXTRA);
		return;
	}

	if (Destination == R13)
	{
		THUMB2_ERROR("SP cannot be popped in Thumb state!");
		return;
	}

	emit32(T32_LDR_POP, (uint16_t)((Destination << 12) | T32_POP_SUFFIX));
	return;
}

//Conditionals.
//Sets flags from LHS - RHS.
void Thumb2JITCMP(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		THUMB2_ERROR("CMP needs a register on the left-hand side!");
		return;
	}

	uint8_t First = registerListToConstant(LHS->Union.Register);

	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Second = registerListToConstant(RHS->Union.Register);

		if (First < R8 && Second < R8) emit16(T16_CMP_LOW | (Second << 3) | First);
		else emit16(T16_CMP_HIGH | ((First >> 3) << 7) | (Second << 3) | (First & 0b111));
		return;
	}

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		int32_t Encoded = encodeModifiedImmediate((uint32_t)RHS->Union.Value);

		if (Encoded >= 0)
		{
			emitWithImmediate12(T32_CMP_IMMEDIATE | First, 0x0F00, (uint16_t)Encoded);
			return;
		}

		emitMoveImmediate(THUMB_SCRATCH, (uint32_t)RHS->Union.Value);
		emit16(T16_CMP_HIGH | ((First >> 3) << 7) | (THUMB_SCRATCH << 3) | (First & 0b111));
		return;
	}

	THUMB2_ERROR("No suitable operand types for Thumb2JITCMP!");
	return;
}

//IT<cond> + B.W to Location. Always 6 bytes, the size of the hole Arith reserves.
static void emitConditionalBranch(uint8_t Condition, uint32_t Location)
{
	int32_t Offset = (int32_t)(Location - (_wendigoAssemblerTextBufferLength + THUMB_IT_BRANCH_PC_OFFSET));

	emit16(T16_IT | (Condition << 4) | THUMB_MASK_SINGLE);
	emitBranch(T32_B_SUFFIX, Offset);
	return;
}

void Thumb2JITJEQ(uint32_t Location)
{
	emitConditionalBranch(THUMB_CONDITION_EQ, Location);
	return;
}

void Thumb2JITJNE(uint32_t Location)
{
	emitConditionalBranch(THUMB_CONDITION_NE, Location);
	return;
}

void Thumb2JITJLT(uint32_t Location)
{
	emitConditionalBranch(THUMB_CONDITION_LT, Location);
	return;
}

void Thumb2JITJGT(uint32_t Location)
{
	emitConditionalBranch(THUMB_CONDITION_GT, Location);
	return;
}
