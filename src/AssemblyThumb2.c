#include "AssemblyThumb2.h"
#include "VFP.h"
extern uint8_t _wendigoMainGlobalEndianFlag;

/*
	Thumb-2 backend (ARMv7-M / ARMv7-A Thumb state, with hardware divide).

	Register mapping (abstract -> ARM):
		REGISTER_GENERIC_PRIMARY	-> r0
		REGISTER_GENERIC_SECONDARY	-> r1
		REGISTER_CONDITIONAL		-> r2	(only live between loading a comparison and CMP)
		REGISTER_STACKBASEPOINTER	-> r7	(Thumb frame pointer)
		REGISTER_STACKPOINTER		-> r13
		REGISTER_ARGUMENT_0..3		-> r0..r3 (AAPCS)
	r12 (ip) is this backend's scratch register.

	Frame: push {r7, lr}; mov r7, sp. Stack arguments are at [r7 + 8 + 4n].

	32-bit instructions are written as two halfwords, first halfword first. Each halfword goes
	through assemblerWriteToBuffer() separately, so -be swaps bytes within each halfword.

	Fixed sizes: add/sub on SP are ADDW/SUBW (4 bytes, 0-4095), conditional branches are
	IT + B.W (6 bytes), unconditional ones B.W (4 bytes).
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

#define THUMB_FRAMEPOINTER	R7
#define THUMB_SCRATCH		R12

//THUMB SPECIFIC.
#define THUMB16BIT 2
#define THUMB32BIT 4

#define THUMB_CONDITION_EQ	0b0000
#define THUMB_CONDITION_NE	0b0001
#define THUMB_CONDITION_HS	0b0010
#define THUMB_CONDITION_LO	0b0011
#define THUMB_CONDITION_HI	0b1000
#define THUMB_CONDITION_LS	0b1001
#define THUMB_CONDITION_GE	0b1010
#define THUMB_CONDITION_LT	0b1011
#define THUMB_CONDITION_GT	0b1100
#define THUMB_CONDITION_LE	0b1101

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
#define T16_NOP				0xBF00
#define T16_PUSH_FRAME		0xB580	//PUSH {r7, lr}
#define T16_POP_FRAME		0xBD80	//POP {r7, pc}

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
#define T32_MOV_SHIFTED		0xEA4F	//MOV/LSL/LSR/ASR Rd, Rm, #imm
#define T32_MVN_REGISTER	0xEA6F

#define T32_LSL_REGISTER	0xFA00
#define T32_LSR_REGISTER	0xFA20
#define T32_ASR_REGISTER	0xFA40
#define T32_REGISTER_SHIFT_SUFFIX	0xF000

#define T32_SXTH			0xFA0F
#define T32_UXTH			0xFA1F
#define T32_SXTB			0xFA4F
#define T32_UXTB			0xFA5F
#define T32_EXTEND_SUFFIX	0xF080

#define T32_MUL				0xFB00	//Also MLS, selected in the second halfword.
#define T32_SDIV			0xFB90
#define T32_UDIV			0xFBB0

#define T32_STRB			0xF880
#define T32_STRH			0xF8A0
#define T32_STR				0xF8C0
#define T32_LDRB			0xF890
#define T32_LDRH			0xF8B0
#define T32_LDR				0xF8D0
#define T32_LDRSB			0xF990
#define T32_LDRSH			0xF9B0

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
#define T32_SHIFT_ASR		0b10

//Set when an operand cannot be encoded or the text buffer is full. Every public function
//returns it (and clears it), so Arith sees a non-zero result.
static uint8_t _Thumb2Failed = 0;

static uint8_t takeStatus(void)
{
	uint8_t Status = _Thumb2Failed;
	_Thumb2Failed = 0;
	return Status;
}

#ifdef WENDIGO_FREESTANDING
	#define THUMB2_ERROR(MESSAGE)	{ _Thumb2Failed = 1; }
#else
	#define THUMB2_ERROR(MESSAGE)	{ _Thumb2Failed = 1; printf("Thumb2: " MESSAGE "\n"); }
#endif

static uint8_t registerListToConstant(uint8_t Register)
{
	switch (Register) {
		case REGISTER_GENERIC_PRIMARY:		return R0;
		case REGISTER_GENERIC_SECONDARY:	return R1;
		case REGISTER_CONDITIONAL:			return R2;

		case REGISTER_STACKBASEPOINTER:		return THUMB_FRAMEPOINTER;
		case REGISTER_STACKPOINTER:			return R13;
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

//RegisterSize is 0..3; registers are 32-bit, so 3 behaves like 2.
static uint8_t normaliseSize(uint8_t RegisterSize)
{
	if (RegisterSize >= 2) return 2;
	return RegisterSize;
}

//Emission.
static void emit16(uint16_t Halfword)
{
	int8_t Buffer[THUMB16BIT] = { (int8_t)(Halfword & 0xFF), (int8_t)(Halfword >> 8) };
	if (assemblerWriteToBuffer(Buffer, THUMB16BIT)) _Thumb2Failed = 1;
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
	if (Destination == Source) return;
	emit16(T16_MOV_REGISTER | ((Destination >> 3) << 7) | (Source << 3) | (Destination & 0b111));
}

//MOVW / MOVT with a 16-bit value. (imm4:i:imm3:imm8)
static void emitMoveWide(uint16_t Opcode, uint8_t Destination, uint16_t Value16)
{
	emitWithImmediate12(Opcode | ((Value16 >> 12) & 0xF), (uint16_t)(Destination << 8), Value16 & 0xFFF);
}

static void emitMoveImmediate(uint8_t Destination, uint32_t Value)
{
	if (Destination < R8 && Value <= 0xFF)
	{
		emit16(T16_MOV_IMMEDIATE | (Destination << 8) | Value);
		return;
	}

	//MOVW (lower 16 bits), then MOVT (upper 16 bits) if needed.
	emitMoveWide(T32_MOVW, Destination, (uint16_t)(Value & 0xFFFF));
	if (Value > 0xFFFF) emitMoveWide(T32_MOVT, Destination, (uint16_t)(Value >> 16));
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

	//Stack adjustments have to fit the 4-byte hole.
	if (Destination == R13)
	{
		THUMB2_ERROR("Stack adjustment larger than 4095 bytes!");
		return;
	}

	if (Source == THUMB_SCRATCH && Destination != THUMB_SCRATCH)
	{
		THUMB2_ERROR("Immediate needs the scratch register twice!");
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
		int32_t Encoded = encodeModifiedImmediate(RHS->Union.Value);

		if (Encoded >= 0)
		{
			emitWithImmediate12(ImmediateOpcode | Destination, (uint16_t)(Destination << 8), (uint16_t)Encoded);
			return;
		}

		emitMoveImmediate(THUMB_SCRATCH, RHS->Union.Value);
		emitDataProcessingRegister(RegisterOpcode, Destination, Destination, THUMB_SCRATCH);
		return;
	}

	THUMB2_ERROR("No suitable operand types for bitwise operation!");
	return;
}

//Loads/stores relative to a base register. Offsets above 4095 go through the scratch
//register (which must not be Register for stores).
static void emitMemory(uint16_t Opcode, uint8_t isLoad, uint8_t Register, uint8_t Base, uint32_t Offset)
{
	if (Offset > THUMB_MAX_IMMEDIATE12)
	{
		if (!isLoad && Register == THUMB_SCRATCH)
		{
			THUMB2_ERROR("Stack offset too large for a store from the scratch register!");
			return;
		}

		emitAddSubImmediate(0, THUMB_SCRATCH, Base, Offset);
		Base = THUMB_SCRATCH;
		Offset = 0;
	}

	emit32(Opcode | Base, (uint16_t)((Register << 12) | Offset));
}

static uint16_t loadOpcode(uint8_t Size, uint8_t isSigned)
{
	switch (normaliseSize(Size))
	{
		case 0: return isSigned ? T32_LDRSB : T32_LDRB;
		case 1: return isSigned ? T32_LDRSH : T32_LDRH;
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

	emitMoveImmediate(THUMB_SCRATCH, RHS->Union.Value);
	return THUMB_SCRATCH;
}

//B / BL encoding of a branch from the current position. Offset is relative to PC.
static void emitBranchEncoding(uint16_t Suffix, int32_t Offset)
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

uint8_t Thumb2JITMove(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);

		switch (RHS->Type)
		{
			//MOV Rd, Rm (extending when the source is narrower)
			case ASSEMBLER_TYPE_REGISTER:
			{
				uint8_t Source = registerListToConstant(RHS->Union.Register);
				uint8_t SourceSize = normaliseSize(RHS->RegisterSize);

				if (SourceSize < normaliseSize(LHS->RegisterSize))
				{
					uint16_t Opcode = 0;
					if (SourceSize == 0) Opcode = RHS->isSigned ? T32_SXTB : T32_UXTB;
					else Opcode = RHS->isSigned ? T32_SXTH : T32_UXTH;

					emit32(Opcode, (uint16_t)(T32_EXTEND_SUFFIX | (Destination << 8) | Source));
				}
				else emitMoveRegister(Destination, Source);
				return takeStatus();
			}

			//MOVS / MOVW / MOVW + MOVT
			case ASSEMBLER_TYPE_IMMEDIATE:
				emitMoveImmediate(Destination, RHS->Union.Value);
				return takeStatus();

			//LDR Rt, [SP, #offset]
			case ASSEMBLER_TYPE_VARIABLE:
				emitMemory(loadOpcode(RHS->RegisterSize, RHS->isSigned), 1, Destination, R13, RHS->Union.Value);
				return takeStatus();

			//LDR Rt, [r7, #offset]: incoming stack argument.
			case ASSEMBLER_TYPE_ARGUMENT:
				emitMemory(loadOpcode(RHS->RegisterSize, RHS->isSigned), 1, Destination, THUMB_FRAMEPOINTER, RHS->Union.Value);
				return takeStatus();
		}
	}
	else if(LHS->Type == ASSEMBLER_TYPE_VARIABLE)
	{
		//STR Rt, [SP, #offset]
		if(RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			emitMemory(storeOpcode(LHS->RegisterSize), 0, registerListToConstant(RHS->Union.Register), R13, LHS->Union.Value);
			return takeStatus();
		}
	}

	THUMB2_ERROR("No suitable operand types for Thumb2JITMove!");
	return takeStatus();
}

uint8_t Thumb2JITAdd(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);

		//ADD Rdn, Rm
		if(RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			uint8_t Source = registerListToConstant(RHS->Union.Register);
			emit16(T16_ADD_REGISTER | ((Destination >> 3) << 7) | (Source << 3) | (Destination & 0b111));
			return takeStatus();
		}

		if(RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			emitAddSubImmediate(0, Destination, Destination, RHS->Union.Value);
			return takeStatus();
		}
	}

	THUMB2_ERROR("No suitable operand types for Thumb2JITAdd!");
	return takeStatus();
}

uint8_t Thumb2JITSub(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);

		//SUB.W Rd, Rn, Rm
		if(RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			emitDataProcessingRegister(T32_SUB_REGISTER, Destination, Destination, registerListToConstant(RHS->Union.Register));
			return takeStatus();
		}

		if(RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			emitAddSubImmediate(1, Destination, Destination, RHS->Union.Value);
			return takeStatus();
		}
	}

	THUMB2_ERROR("No suitable operand types for Thumb2JITSub!");
	return takeStatus();
}

//MUL Rd, Rn, Rm: LHS = LHS * RHS.
uint8_t Thumb2JITMul(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER && (RHS->Type == ASSEMBLER_TYPE_REGISTER || RHS->Type == ASSEMBLER_TYPE_IMMEDIATE))
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);
		uint8_t Source = operandToRegister(RHS);

		emit32(T32_MUL | Destination, (uint16_t)(0xF000 | (Destination << 8) | Source));
		return takeStatus();
	}

	THUMB2_ERROR("No suitable operand types for Thumb2JITMul!");
	return takeStatus();
}

//SDIV/UDIV Rd, Rn, Rm: LHS = LHS / RHS.
uint8_t Thumb2JITDiv(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER && (RHS->Type == ASSEMBLER_TYPE_REGISTER || RHS->Type == ASSEMBLER_TYPE_IMMEDIATE))
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);
		uint8_t Source = operandToRegister(RHS);

		emit32((LHS->isSigned ? T32_SDIV : T32_UDIV) | Destination, (uint16_t)(0xF0F0 | (Destination << 8) | Source));
		return takeStatus();
	}

	THUMB2_ERROR("No suitable operand types for Thumb2JITDiv!");
	return takeStatus();
}

//LHS = LHS - (LHS / RHS) * RHS, via SDIV/UDIV r12 then MLS.
uint8_t Thumb2JITMod(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	//The quotient needs the scratch register, so the divisor must already be in a register.
	if(LHS->Type == ASSEMBLER_TYPE_REGISTER && RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Dividend = registerListToConstant(LHS->Union.Register);
		uint8_t Divisor = registerListToConstant(RHS->Union.Register);

		emit32((LHS->isSigned ? T32_SDIV : T32_UDIV) | Dividend, (uint16_t)(0xF0F0 | (THUMB_SCRATCH << 8) | Divisor));

		//MLS Dividend, r12, Divisor, Dividend
		emit32(T32_MUL | THUMB_SCRATCH, (uint16_t)((Dividend << 12) | (Dividend << 8) | T32_MLS_SUFFIX | Divisor));
		return takeStatus();
	}

	THUMB2_ERROR("No suitable operand types for Thumb2JITMod!");
	return takeStatus();
}

uint8_t Thumb2JITOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitLogical(T32_ORR_IMMEDIATE, T32_ORR_REGISTER, LHS, RHS);
	return takeStatus();
}

uint8_t Thumb2JITXOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitLogical(T32_EOR_IMMEDIATE, T32_EOR_REGISTER, LHS, RHS);
	return takeStatus();
}

uint8_t Thumb2JITAND(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitLogical(T32_AND_IMMEDIATE, T32_AND_REGISTER, LHS, RHS);
	return takeStatus();
}

//LHS = ~RHS
uint8_t Thumb2JITNOT(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);

		if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			emit32(T32_MVN_REGISTER, (uint16_t)((Destination << 8) | registerListToConstant(RHS->Union.Register)));
			return takeStatus();
		}

		if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			emitMoveImmediate(Destination, ~RHS->Union.Value);
			return takeStatus();
		}
	}

	THUMB2_ERROR("No suitable operand types for Thumb2JITNOT!");
	return takeStatus();
}

//LSL/LSR/ASR by an immediate or a register.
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
		//LSL.W/LSR.W/ASR.W Rd, Rn, Rm. (Second halfword is 1111 Rd 0000 Rm)
		emit32(RegisterOpcode | Destination, (uint16_t)(T32_REGISTER_SHIFT_SUFFIX | (Destination << 8) | registerListToConstant(RHS->Union.Register)));
		return;
	}

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		uint32_t Amount = RHS->Union.Value;

		//Shifting by 0 changes nothing.
		if (!Amount) return;

		//32 or more: LSL/LSR clear the register; ASR fills it with the sign (ASR #32 = imm5 0).
		if (Amount >= 32)
		{
			if (ShiftType != T32_SHIFT_ASR)
			{
				emitMoveImmediate(Destination, 0);
				return;
			}

			Amount = 0;
		}

		//MOV.W Rd, Rm, <shift> #imm5. (imm5 = imm3:imm2)
		uint16_t Second = (uint16_t)((((Amount >> 2) & 0b111) << 12) | (Destination << 8) | ((Amount & 0b11) << 6) | (ShiftType << 4) | Destination);
		emit32(T32_MOV_SHIFTED, Second);
		return;
	}

	THUMB2_ERROR("No suitable operand types for shift!");
	return;
}

uint8_t Thumb2JITSHL(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitShift(T32_SHIFT_LSL, T32_LSL_REGISTER, LHS, RHS);
	return takeStatus();
}

//Right shift: arithmetic when signed, logical otherwise.
uint8_t Thumb2JITSHR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->isSigned) emitShift(T32_SHIFT_ASR, T32_ASR_REGISTER, LHS, RHS);
	else emitShift(T32_SHIFT_LSR, T32_LSR_REGISTER, LHS, RHS);
	return takeStatus();
}

//Pointers.
//Register = SP + Descriptor offset. (Address of a stack variable)
uint8_t Thumb2JITReference(uint8_t Register, AssemblerDescriptor* Descriptor)
{
	emitAddSubImmediate(0, registerListToConstant(Register), R13, Descriptor->Union.Value);
	return takeStatus();
}

uint8_t Thumb2JITLoadIndirect(uint8_t Register, uint8_t Address, uint8_t Size, uint8_t isSigned, uint8_t Width)
{
	emitMemory(loadOpcode(Size, isSigned), 1, registerListToConstant(Register), registerListToConstant(Address), 0);
	return takeStatus();
}

uint8_t Thumb2JITStoreIndirect(uint8_t Register, uint8_t Address, uint8_t Size)
{
	emitMemory(storeOpcode(Size), 0, registerListToConstant(Register), registerListToConstant(Address), 0);
	return takeStatus();
}

static uint8_t sectionTarget(uint8_t Section)
{
	switch (Section)
	{
		case SECTION_DATA:	return RELOCATION_TARGET_DATA;
		case SECTION_BSS:	return RELOCATION_TARGET_BSS;
	}

	return RELOCATION_TARGET_RODATA;
}

//MOVW/MOVT Register, #(Section + Offset), always both. The addend sits in each immediate.
uint8_t Thumb2JITLoadAddress(uint8_t Register, uint8_t Section, uint32_t Offset)
{
	if (Offset > 0x7FFF)
	{
		THUMB2_ERROR("Data offset too large for an in-place addend!");
		return takeStatus();
	}

	uint8_t Destination = registerListToConstant(Register);
	uint32_t Start = _wendigoAssemblerTextBufferLength;

	emitMoveWide(T32_MOVW, Destination, (uint16_t)Offset);
	emitMoveWide(T32_MOVT, Destination, (uint16_t)Offset);

	if (assemblerAddRelocation(Start, 0, RELOCATION_ADDRESS_LOW16, sectionTarget(Section), Offset)) _Thumb2Failed = 1;
	if (assemblerAddRelocation(Start + THUMB32BIT, 0, RELOCATION_ADDRESS_HIGH16, sectionTarget(Section), Offset)) _Thumb2Failed = 1;
	return takeStatus();
}

//External functions and functions not generated yet get a relocation (R_ARM_THM_CALL).
//REL relocations keep the addend in the instruction: BL to itself encodes -4.
/*
	Call outside the code (external function or runtime helper). JIT images load the
	absolute address (bit 0 set for Thumb targets):
		movw r12, #lo; movt r12, #hi; blx r12
*/
static void emitFarCall(uint8_t Target, uint32_t Value)
{
	uint32_t Start = _wendigoAssemblerTextBufferLength;

	if (_wendigoMainGlobalJITFlag)
	{
		emitMoveWide(T32_MOVW, THUMB_SCRATCH, 0);
		emitMoveWide(T32_MOVT, THUMB_SCRATCH, 0);
		emit16((uint16_t)(0x4780 | (THUMB_SCRATCH << 3)));

		if (assemblerAddRelocation(Start, 0, RELOCATION_ADDRESS_LOW16, Target, Value)) _Thumb2Failed = 1;
		if (assemblerAddRelocation(Start + THUMB32BIT, 0, RELOCATION_ADDRESS_HIGH16, Target, Value)) _Thumb2Failed = 1;
		return;
	}

	emitBranchEncoding(T32_BL_SUFFIX, -THUMB_PC_OFFSET);
	if (assemblerAddRelocation(Start, 0, RELOCATION_CALL, Target, Value)) _Thumb2Failed = 1;
}

uint8_t Thumb2JITCallHelper(uint32_t Helper)
{
	emitFarCall(RELOCATION_TARGET_HELPER, Helper);
	return takeStatus();
}

uint8_t Thumb2JITCall(uint32_t FunctionSignature)
{
	FunctionDescriptor* Function = &Functions[FunctionSignature];

	if (Function->isExternal)
	{
		emitFarCall(RELOCATION_TARGET_FUNCTION, FunctionSignature);
		return takeStatus();
	}

	//Not defined yet: re-emitted in place once it is.
	if (!Function->doesExist)
	{
		uint32_t Start = _wendigoAssemblerTextBufferLength;
		emitBranchEncoding(T32_BL_SUFFIX, -THUMB_PC_OFFSET);

		if (assemblerAddRelocation(Start, 0, RELOCATION_CALL, RELOCATION_TARGET_FUNCTION, FunctionSignature)) _Thumb2Failed = 1;
		return takeStatus();
	}

	int32_t Offset = (int32_t)(Function->Location - (_wendigoAssemblerTextBufferLength + THUMB_PC_OFFSET));

	emitBranchEncoding(T32_BL_SUFFIX, Offset);
	return takeStatus();
}

//push {r7, lr}; mov r7, sp
uint8_t Thumb2JITPrologue(void)
{
	emit16(T16_PUSH_FRAME);
	emitMoveRegister(THUMB_FRAMEPOINTER, R13);
	return takeStatus();
}

//pop {r7, pc}
uint8_t Thumb2JITReturn(void)
{
	emit16(T16_POP_FRAME);
	return takeStatus();
}

//Registers are 32-bit, so RegisterSize is ignored.
uint8_t Thumb2JITPush(uint8_t Register, uint8_t RegisterSize)
{
	uint8_t Source = registerListToConstant(Register);

	if (Source < R8)
	{
		emit16(T16_PUSH | (1 << Source));
		return takeStatus();
	}

	if (Source == R13 || Source == R15)
	{
		THUMB2_ERROR("SP and PC cannot be pushed in Thumb state!");
		return takeStatus();
	}

	emit32(T32_STR_PUSH, (uint16_t)((Source << 12) | T32_PUSH_SUFFIX));
	return takeStatus();
}

uint8_t Thumb2JITPop(uint8_t Register, uint8_t RegisterSize)
{
	uint8_t Destination = registerListToConstant(Register);

	if (Destination < R8)
	{
		emit16(T16_POP | (1 << Destination));
		return takeStatus();
	}

	if (Destination == R13)
	{
		THUMB2_ERROR("SP cannot be popped in Thumb state!");
		return takeStatus();
	}

	emit32(T32_LDR_POP, (uint16_t)((Destination << 12) | T32_POP_SUFFIX));
	return takeStatus();
}

//Conditionals.
//Sets flags from LHS - RHS.
uint8_t Thumb2JITCMP(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		THUMB2_ERROR("CMP needs a register on the left-hand side!");
		return takeStatus();
	}

	uint8_t First = registerListToConstant(LHS->Union.Register);

	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Second = registerListToConstant(RHS->Union.Register);

		if (First < R8 && Second < R8) emit16(T16_CMP_LOW | (Second << 3) | First);
		else emit16(T16_CMP_HIGH | ((First >> 3) << 7) | (Second << 3) | (First & 0b111));
		return takeStatus();
	}

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		int32_t Encoded = encodeModifiedImmediate(RHS->Union.Value);

		if (Encoded >= 0)
		{
			emitWithImmediate12(T32_CMP_IMMEDIATE | First, 0x0F00, (uint16_t)Encoded);
			return takeStatus();
		}

		emitMoveImmediate(THUMB_SCRATCH, RHS->Union.Value);
		emit16(T16_CMP_HIGH | ((First >> 3) << 7) | (THUMB_SCRATCH << 3) | (First & 0b111));
		return takeStatus();
	}

	THUMB2_ERROR("No suitable operand types for Thumb2JITCMP!");
	return takeStatus();
}

static uint8_t conditionCode(uint8_t Condition)
{
	switch (Condition)
	{
		case CONDITION_EQUAL:		return THUMB_CONDITION_EQ;
		case CONDITION_NOTEQUAL:	return THUMB_CONDITION_NE;
		case CONDITION_LESS:		return THUMB_CONDITION_LT;
		case CONDITION_GREATEREQ:	return THUMB_CONDITION_GE;
		case CONDITION_GREATER:		return THUMB_CONDITION_GT;
		case CONDITION_LESSEQ:		return THUMB_CONDITION_LE;
		case CONDITION_LOWER:		return THUMB_CONDITION_LO;
		case CONDITION_HIGHERSAME:	return THUMB_CONDITION_HS;
		case CONDITION_HIGHER:		return THUMB_CONDITION_HI;
		case CONDITION_LOWERSAME:	return THUMB_CONDITION_LS;
	}

	return 0xFF;
}

//B.W (4 bytes), or IT<cond> + B.W (6 bytes), to Location.
uint8_t Thumb2JITBranch(uint8_t Condition, uint32_t Location)
{
	if (Condition == CONDITION_ALWAYS)
	{
		int32_t Offset = (int32_t)(Location - (_wendigoAssemblerTextBufferLength + THUMB_PC_OFFSET));
		emitBranchEncoding(T32_B_SUFFIX, Offset);
		return takeStatus();
	}

	uint8_t Code = conditionCode(Condition);
	if (Code == 0xFF)
	{
		THUMB2_ERROR("Unknown branch condition!");
		return takeStatus();
	}

	int32_t Offset = (int32_t)(Location - (_wendigoAssemblerTextBufferLength + THUMB_IT_BRANCH_PC_OFFSET));

	emit16(T16_IT | (Code << 4) | THUMB_MASK_SINGLE);
	emitBranchEncoding(T32_B_SUFFIX, Offset);
	return takeStatus();
}

uint8_t Thumb2JITNop(uint32_t Bytes)
{
	for (uint32_t x = 0; x < Bytes; x += THUMB16BIT) emit16(T16_NOP);
	return takeStatus();
}

//JIT: fills in a relocation now that the final addresses are known.
//Thumb (16-bit) loads/stores of word Word: [Rn, #Word * 4]
#define T16_STR(T, N, Word)	((uint16_t)(0x6000 | ((Word) << 6) | ((N) << 3) | (T)))
#define T16_LDR(T, N, Word)	((uint16_t)(0x6800 | ((Word) << 6) | ((N) << 3) | (T)))

/*
	YIELD routines (see Assembler.h). Every jump goes back to a known place:

		Continue:	mov sp, r1
		Restore:	pop.w {r4-r11, pc}
		Switch:		r3 = context; Block = r0; Continue = lr; push.w {r4-r11, lr};
					ProgramStack = sp; sp = HostStack; r0 = 1; b Restore
		Resume:		push.w {r4-r11, lr}; slot = r0; HostStack = sp;
					r1 = ProgramStack; bne Continue
					sp = StackTop; blx Entry; Result = r0; Finished = 1; ProgramStack = 0;
					sp = HostStack; r0 = 0; b Restore
*/
static uint32_t YieldSwitch = 0;

//r3 = the context (from the .bss slot)
static void loadContext(uint32_t ContextSlot, uint8_t Dereference)
{
	uint32_t Start = _wendigoAssemblerTextBufferLength;
	emitMoveWide(T32_MOVW, 3, 0);
	emitMoveWide(T32_MOVT, 3, 0);
	if (assemblerAddRelocation(Start, 0, RELOCATION_ADDRESS_LOW16, RELOCATION_TARGET_BSS, ContextSlot)) _Thumb2Failed = 1;
	if (assemblerAddRelocation(Start + THUMB32BIT, 0, RELOCATION_ADDRESS_HIGH16, RELOCATION_TARGET_BSS, ContextSlot)) _Thumb2Failed = 1;
	if (Dereference) emit16(T16_LDR(3, 3, 0));
}

uint8_t Thumb2JITYieldRuntime(uint32_t ContextSlot, uint32_t* ResumeLocation)
{
	uint32_t Continue = _wendigoAssemblerTextBufferLength;
	emit16(0x468D);										//mov sp, r1

	uint32_t Restore = _wendigoAssemblerTextBufferLength;
	emit32(0xE8BD, 0x8FF0);								//pop.w {r4-r11, pc}

	YieldSwitch = _wendigoAssemblerTextBufferLength;
	loadContext(ContextSlot, 1);
	emit16(T16_STR(0, 3, CONTEXT_BLOCK));
	emit16(0x4671);										//mov r1, lr
	emit16(T16_STR(1, 3, CONTEXT_CONTINUE));
	emit32(0xE92D, 0x4FF0);								//push.w {r4-r11, lr}
	emit16(0x4669);										//mov r1, sp
	emit16(T16_STR(1, 3, CONTEXT_PROGRAM_STACK));
	emit16(T16_LDR(1, 3, CONTEXT_HOST_STACK));
	emit16(0x468D);
	emit16(0x2001);										//movs r0, #1
	Thumb2JITBranch(CONDITION_ALWAYS, Restore);

	*ResumeLocation = _wendigoAssemblerTextBufferLength;
	emit32(0xE92D, 0x4FF0);
	loadContext(ContextSlot, 0);
	emit16(T16_STR(0, 3, 0));
	emit16(0x4669);
	emit16(T16_STR(1, 0, CONTEXT_HOST_STACK));
	emit16(T16_LDR(1, 0, CONTEXT_PROGRAM_STACK));
	emit16(0x2900);										//cmp r1, #0
	Thumb2JITBranch(CONDITION_NOTEQUAL, Continue);

	emit16(T16_LDR(1, 0, CONTEXT_STACK_TOP));
	emit16(0x468D);
	emit16(T16_LDR(2, 0, CONTEXT_ENTRY));
	emit16(0x4790);										//blx r2

	loadContext(ContextSlot, 1);
	emit16(T16_STR(0, 3, CONTEXT_RESULT));
	emit16(0x2101);										//movs r1, #1
	emit16(T16_STR(1, 3, CONTEXT_FINISHED));
	emit16(0x2100);										//movs r1, #0
	emit16(T16_STR(1, 3, CONTEXT_PROGRAM_STACK));
	emit16(T16_LDR(1, 3, CONTEXT_HOST_STACK));
	emit16(0x468D);
	emit16(0x2000);										//movs r0, #0
	Thumb2JITBranch(CONDITION_ALWAYS, Restore);

	return takeStatus();
}

uint8_t Thumb2JITYieldCall(void)
{
	emitBranchEncoding(T32_BL_SUFFIX, (int32_t)(YieldSwitch - (_wendigoAssemblerTextBufferLength + THUMB_PC_OFFSET)));
	return takeStatus();
}

uint8_t Thumb2JITPatchRelocation(RelocationDescriptor* Relocation, uint64_t Target, uint64_t Place)
{
	uint32_t Temp = _wendigoAssemblerTextBufferLength;
	_wendigoAssemblerTextBufferLength = Relocation->Location;

	//MOVW/MOVT: the destination register is bits 11:8 of the second halfword.
	uint8_t* Instruction = (uint8_t*)_wendigoAssemblerTextBuffer + Relocation->Location;
	uint8_t Destination = ((_wendigoMainGlobalEndianFlag == FLAG_BIG_ENDIAN) ? Instruction[2] : Instruction[3]) & 0xF;

	uint8_t Result = 0;

	switch (Relocation->Kind)
	{
		//Thumb targets: bit 0 is the Thumb bit, not part of the offset.
		case RELOCATION_CALL:
		{
			int64_t Offset = (int64_t)((Target & ~1ull) - (Place + THUMB_PC_OFFSET));
			if (Offset < -(1 << 24) || Offset >= (1 << 24)) Result = 1;
			else emitBranchEncoding(T32_BL_SUFFIX, (int32_t)Offset);
			break;
		}

		case RELOCATION_ADDRESS_LOW16:
			emitMoveWide(T32_MOVW, Destination, (uint16_t)(Target & 0xFFFF));
			break;

		case RELOCATION_ADDRESS_HIGH16:
			emitMoveWide(T32_MOVT, Destination, (uint16_t)((Target >> 16) & 0xFFFF));
			break;

		default:
			Result = 1;
			break;
	}

	_wendigoAssemblerTextBufferLength = Temp;
	return Result | takeStatus();
}

/*
	Floating point: VFP with the hard-float calling convention (see VFP.h).
*/
static void emitVFP(uint32_t Word)
{
	emit32((uint16_t)(Word >> 16), (uint16_t)Word);
}

//VLDR/VSTR, with large or unaligned offsets through the scratch register.
static void emitVFPMemory(uint32_t Opcode, uint8_t isDouble, uint8_t Register, uint8_t Base, uint32_t Offset)
{
	if (Offset > 1020 || (Offset & 3))
	{
		emitAddSubImmediate(0, THUMB_SCRATCH, Base, Offset);
		Base = THUMB_SCRATCH;
		Offset = 0;
	}

	emitVFP(vfpMemory(Opcode, isDouble, Register, Base, Offset));
}

static uint8_t floatRegister(uint8_t Register)
{
	uint8_t Number = vfpRegister(Register);
	if (Number == 0xFF) THUMB2_ERROR("Float register has no VFP mapping!");
	return (Number == 0xFF) ? 0 : Number;
}

uint8_t Thumb2JITFloatMove(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	uint8_t isDouble = (LHS->RegisterSize == 3 || RHS->RegisterSize == 3);

	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Destination = floatRegister(LHS->Union.Register);

		switch (RHS->Type)
		{
			case ASSEMBLER_TYPE_REGISTER:
			{
				uint8_t Source = floatRegister(RHS->Union.Register);
				if (Source != Destination) emitVFP(VFP_VMOV_REGISTER | vfpSize(isDouble) | vfpD(Destination, isDouble) | vfpM(Source, isDouble));
				return takeStatus();
			}

			case ASSEMBLER_TYPE_VARIABLE:
				emitVFPMemory(VFP_VLDR, isDouble, Destination, 13, RHS->Union.Value);
				return takeStatus();

			case ASSEMBLER_TYPE_ARGUMENT:
				emitVFPMemory(VFP_VLDR, isDouble, Destination, THUMB_FRAMEPOINTER, RHS->Union.Value);
				return takeStatus();
		}
	}
	else if (LHS->Type == ASSEMBLER_TYPE_VARIABLE && RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		emitVFPMemory(VFP_VSTR, isDouble, floatRegister(RHS->Union.Register), 13, LHS->Union.Value);
		return takeStatus();
	}

	THUMB2_ERROR("No suitable operand types for FloatMove!");
	return takeStatus();
}

//MOVW/MOVT scratch, #(.rodata + Offset); VLDR Register, [scratch]
uint8_t Thumb2JITFloatLoadConstant(uint8_t Register, uint32_t RodataOffset, uint8_t Size)
{
	if (RodataOffset > 0x7FFF)
	{
		THUMB2_ERROR("Data offset too large for an in-place addend!");
		return takeStatus();
	}

	uint32_t Start = _wendigoAssemblerTextBufferLength;
	emitMoveWide(T32_MOVW, THUMB_SCRATCH, (uint16_t)RodataOffset);
	emitMoveWide(T32_MOVT, THUMB_SCRATCH, (uint16_t)RodataOffset);

	if (assemblerAddRelocation(Start, 0, RELOCATION_ADDRESS_LOW16, RELOCATION_TARGET_RODATA, RodataOffset)) _Thumb2Failed = 1;
	if (assemblerAddRelocation(Start + THUMB32BIT, 0, RELOCATION_ADDRESS_HIGH16, RELOCATION_TARGET_RODATA, RodataOffset)) _Thumb2Failed = 1;

	emitVFPMemory(VFP_VLDR, Size == 3, floatRegister(Register), THUMB_SCRATCH, 0);
	return takeStatus();
}

uint8_t Thumb2JITFloatLoadIndirect(uint8_t Register, uint8_t Address, uint8_t Size)
{
	emitVFPMemory(VFP_VLDR, Size == 3, floatRegister(Register), registerListToConstant(Address), 0);
	return takeStatus();
}

uint8_t Thumb2JITFloatStoreIndirect(uint8_t Register, uint8_t Address, uint8_t Size)
{
	emitVFPMemory(VFP_VSTR, Size == 3, floatRegister(Register), registerListToConstant(Address), 0);
	return takeStatus();
}

uint8_t Thumb2JITFloatArithmetic(uint8_t Operation, uint8_t Size)
{
	uint8_t isDouble = (Size == 3);

	switch (Operation)
	{
		case FLOAT_ADD:			emitVFP(vfpArithmetic(VFP_VADD, isDouble, 0, 0, 2)); break;
		case FLOAT_SUBTRACT:	emitVFP(vfpArithmetic(VFP_VSUB, isDouble, 0, 0, 2)); break;
		case FLOAT_MULTIPLY:	emitVFP(vfpArithmetic(VFP_VMUL, isDouble, 0, 0, 2)); break;
		case FLOAT_DIVIDE:		emitVFP(vfpArithmetic(VFP_VDIV, isDouble, 0, 0, 2)); break;
		case FLOAT_NEGATE:		emitVFP(VFP_VNEG | vfpSize(isDouble) | vfpD(0, isDouble) | vfpM(0, isDouble)); break;

		default:
			THUMB2_ERROR("Unknown float operation!");
			break;
	}

	return takeStatus();
}

//VCMP; VMRS; r0 = 0; r0 = 1 if the condition holds.
uint8_t Thumb2JITFloatCompare(uint8_t Condition, uint8_t Size)
{
	uint8_t isDouble = (Size == 3);
	uint8_t Code = vfpCondition(Condition);

	if (Code == 0xFF)
	{
		THUMB2_ERROR("Unknown float condition!");
		return takeStatus();
	}

	emitVFP(VFP_VCMP | vfpSize(isDouble) | vfpD(0, isDouble) | vfpM(2, isDouble));
	emitVFP(VFP_VMRS);
	//MOV.W r0, #0 (keeps the flags); IT <cond>; MOV r0, #1
	emit32(0xF04F, 0x0000);
	emit16(T16_IT | (Code << 4) | THUMB_MASK_SINGLE);
	emit16(T16_MOV_IMMEDIATE | 1);
	return takeStatus();
}

uint8_t Thumb2JITFloatConvert(uint8_t Conversion, uint8_t FloatSize, uint8_t IntegerSize, uint8_t isSigned)
{
	uint8_t isDouble = (FloatSize == 3);

	switch (Conversion)
	{
		//Integers are 32-bit: VMOV s0, r0; VCVT
		case FLOAT_FROM_INTEGER:
			emitVFP(VFP_VMOV_TO_SINGLE | vfpN(0, 0));
			emitVFP(VFP_VCVT_FROM_INT | (isSigned ? (1u << 7) : 0) | vfpSize(isDouble) | vfpD(0, isDouble) | vfpM(0, 0));
			break;

		//VCVT (round toward zero) into s0; VMOV r0, s0
		case FLOAT_TO_INTEGER:
			emitVFP((isSigned ? VFP_VCVT_TO_SINT : VFP_VCVT_TO_UINT) | vfpSize(isDouble) | vfpD(0, 0) | vfpM(0, isDouble));
			emitVFP(VFP_VMOV_TO_CORE | vfpN(0, 0));
			break;

		case FLOAT_TO_FLOAT:
			if (FloatSize != IntegerSize) emitVFP(VFP_VCVT_PRECISION | vfpSize(isDouble) | vfpD(0, !isDouble) | vfpM(0, isDouble));
			break;

		default:
			THUMB2_ERROR("Unknown float conversion!");
			break;
	}

	return takeStatus();
}

//VMOV s0, r0 / VMOV d0, r0, r1
uint8_t Thumb2JITFloatFromCore(uint8_t Size)
{
	emitVFP((Size == 3) ? VFP_VMOV_D0_R0_R1 : (VFP_VMOV_TO_SINGLE | vfpN(0, 0)));
	return takeStatus();
}

//Hard-float: values return in s0/d0, which is FPU_PRIMARY.
uint8_t Thumb2JITFloatPassThrough(uint8_t Size)
{
	return takeStatus();
}

uint8_t Thumb2Initialise(void)
{
	assemblerMove = Thumb2JITMove;

	assemblerAdd = Thumb2JITAdd;
	assemblerSub = Thumb2JITSub;
	assemblerMul = Thumb2JITMul;
	assemblerDiv = Thumb2JITDiv;
	assemblerMod = Thumb2JITMod;

	assemblerOR = Thumb2JITOR;
	assemblerXOR = Thumb2JITXOR;
	assemblerAND = Thumb2JITAND;
	assemblerNOT = Thumb2JITNOT;

	assemblerSHL = Thumb2JITSHL;
	assemblerSHR = Thumb2JITSHR;

	assemblerReference = Thumb2JITReference;
	assemblerLoadAddress = Thumb2JITLoadAddress;
	assemblerLoadIndirect = Thumb2JITLoadIndirect;
	assemblerStoreIndirect = Thumb2JITStoreIndirect;

	assemblerPush = Thumb2JITPush;
	assemblerPop = Thumb2JITPop;
	assemblerPrologue = Thumb2JITPrologue;
	assemblerReturn = Thumb2JITReturn;
	assemblerCall = Thumb2JITCall;
	assemblerCallHelper = Thumb2JITCallHelper;
	assemblerYieldRuntime = Thumb2JITYieldRuntime;
	assemblerYieldCall = Thumb2JITYieldCall;

	assemblerCMP = Thumb2JITCMP;
	assemblerBranch = Thumb2JITBranch;
	assemblerNop = Thumb2JITNop;
	assemblerPatchRelocation = Thumb2JITPatchRelocation;

	assemblerFloatMove = Thumb2JITFloatMove;
	assemblerFloatLoadConstant = Thumb2JITFloatLoadConstant;
	assemblerFloatLoadIndirect = Thumb2JITFloatLoadIndirect;
	assemblerFloatStoreIndirect = Thumb2JITFloatStoreIndirect;
	assemblerFloatArithmetic = Thumb2JITFloatArithmetic;
	assemblerFloatCompare = Thumb2JITFloatCompare;
	assemblerFloatConvert = Thumb2JITFloatConvert;
	assemblerFloatCallResult = Thumb2JITFloatPassThrough;
	assemblerFloatReturnValue = Thumb2JITFloatPassThrough;
	assemblerFloatFromCore = Thumb2JITFloatFromCore;

	AssemblerABI ABI = { 0 };
	ABI.PointerSize = 4;
	ABI.MaximumRegisterSize = 2;
	ABI.ArgumentRegisterCount = 4;
	ABI.StackSlotSize = 4;
	ABI.StackAlignment = 8;

	//Hard-float AAPCS: s0-s15 (singles back-fill around doubles); variadic floats use
	//the base ABI (core registers, doubles in even pairs, 8-aligned on the stack).
	ABI.FloatArgumentRegisterCount = 16;
	ABI.VFPBackFilling = 1;
	ABI.VariadicFloatsInCore = 1;
	ABI.DoublesInEvenPairs = 1;
	ABI.DoubleStackAlignment = 8;

	//push {r7, lr}; arguments start above them.
	ABI.EntryStackBytes = 8;
	ABI.IncomingArgumentOffset = 8;

	ABI.StackHoleSize = 4;
	ABI.BranchHoleSize = 6;
	ABI.JumpHoleSize = 4;
	ABI.MaximumFrameSize = THUMB_MAX_IMMEDIATE12;

	assemblerABI = ABI;
	return 0;
}
