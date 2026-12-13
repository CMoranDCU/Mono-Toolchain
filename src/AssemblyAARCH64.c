#include "AssemblyAARCH64.h"

/*
	AArch64 (A64) backend.

	Register mapping (abstract -> AArch64):
		REGISTER_GENERIC_PRIMARY	-> x0	(expression result and return value)
		REGISTER_GENERIC_SECONDARY	-> x1
		REGISTER_CONDITIONAL		-> x2	(only live between loading a comparison and CMP)
		REGISTER_STACKBASEPOINTER	-> x29	(frame pointer)
		REGISTER_STACKPOINTER		-> sp
		REGISTER_ARGUMENT_0..7		-> x0..x7 (AAPCS64)
	x16 and x17 (IP0/IP1) are this backend's scratch registers.

	Frame: stp x29, x30, [sp, #-16]!; mov x29, sp. Stack arguments are at [x29 + 16 + 8n].
	sp stays 16-byte aligned.

	Operand sizes: RegisterSize 3 uses X registers, anything else W registers (which
	zero the upper half). Loads sign- or zero-extend to the operation's width.

	Instructions are always little-endian (AArch64 fetches instructions little-endian even
	on big-endian systems), so they bypass the -be byte swapping.

	Fixed sizes: the stack hole is 8 bytes (two ADD/SUB for frames up to 16 MB), branches
	are 4 bytes (B.cond reaches +-1 MB, B +-128 MB).
*/

#define X0		0
#define X1		1
#define X2		2
#define X3		3
#define X4		4
#define X5		5
#define X6		6
#define X7		7
#define X16		16
#define X17		17
#define X29		29
#define X30		30

//Register 31 is sp or xzr depending on the instruction.
#define XSP		31
#define XZR		31

#define A64_SCRATCH		X16
#define A64_SCRATCH2	X17

#define A64_INSTRUCTION_SIZE	4

#define SF_64	(1u << 31)

//Data processing.
#define A64_ADD_IMMEDIATE		0x11000000u
#define A64_SUB_IMMEDIATE		0x51000000u
#define A64_SUBS_IMMEDIATE		0x71000000u
#define A64_ADDS_IMMEDIATE		0x31000000u
#define A64_IMMEDIATE_LSL12		(1u << 22)

#define A64_ADD_REGISTER		0x0B000000u
#define A64_SUB_REGISTER		0x4B000000u
#define A64_SUBS_REGISTER		0x6B000000u
#define A64_AND_REGISTER		0x0A000000u
#define A64_ORR_REGISTER		0x2A000000u
#define A64_EOR_REGISTER		0x4A000000u
#define A64_ORN_REGISTER		0x2A200000u

#define A64_MADD				0x1B007C00u		//Ra = xzr: MUL
#define A64_MSUB				0x1B008000u
#define A64_SDIV				0x1AC00C00u
#define A64_UDIV				0x1AC00800u

#define A64_LSLV				0x1AC02000u
#define A64_LSRV				0x1AC02400u
#define A64_ASRV				0x1AC02800u

#define A64_UBFM				0x53000000u
#define A64_SBFM				0x13000000u
#define A64_BITFIELD_N			(1u << 22)

#define A64_MOVZ				0x52800000u
#define A64_MOVK				0x72800000u

//Loads/stores, unsigned scaled 12-bit offset. (Size in bits 31:30)
#define A64_STRB				0x39000000u
#define A64_LDRB				0x39400000u
#define A64_LDRSB_X				0x39800000u
#define A64_LDRSB_W				0x39C00000u
#define A64_STRH				0x79000000u
#define A64_LDRH				0x79400000u
#define A64_LDRSH_X				0x79800000u
#define A64_LDRSH_W				0x79C00000u
#define A64_STR_W				0xB9000000u
#define A64_LDR_W				0xB9400000u
#define A64_LDRSW				0xB9800000u
#define A64_STR_X				0xF9000000u
#define A64_LDR_X				0xF9400000u

#define A64_PUSH				0xF81F0FE0u		//STR Xt, [sp, #-16]!
#define A64_POP					0xF84107E0u		//LDR Xt, [sp], #16
#define A64_PUSH_FRAME			0xA9BF7BFDu		//STP x29, x30, [sp, #-16]!
#define A64_POP_FRAME			0xA8C17BFDu		//LDP x29, x30, [sp], #16
#define A64_SET_FRAMEPOINTER	0x910003FDu		//MOV x29, sp
#define A64_RET					0xD65F03C0u
#define A64_NOP					0xD503201Fu

#define A64_B					0x14000000u
#define A64_BL					0x94000000u
#define A64_BCOND				0x54000000u
#define A64_ADRP				0x90000000u

//Condition codes.
#define A64_EQ	0x0
#define A64_NE	0x1
#define A64_HS	0x2
#define A64_LO	0x3
#define A64_HI	0x8
#define A64_LS	0x9
#define A64_GE	0xA
#define A64_LT	0xB
#define A64_GT	0xC
#define A64_LE	0xD

static uint8_t _AARCH64Failed = 0;

static uint8_t takeStatus(void)
{
	uint8_t Status = _AARCH64Failed;
	_AARCH64Failed = 0;
	return Status;
}

#ifdef WENDIGO_FREESTANDING
	#define AARCH64_ERROR(MESSAGE)	{ _AARCH64Failed = 1; }
#else
	#define AARCH64_ERROR(MESSAGE)	{ _AARCH64Failed = 1; printf("AArch64: " MESSAGE "\n"); }
#endif

static uint8_t registerListToConstant(uint8_t Register)
{
	switch (Register)
	{
		case REGISTER_GENERIC_PRIMARY:		return X0;
		case REGISTER_GENERIC_SECONDARY:	return X1;
		case REGISTER_CONDITIONAL:			return X2;

		case REGISTER_STACKBASEPOINTER:		return X29;
		case REGISTER_STACKPOINTER:			return XSP;

		case REGISTER_ARGUMENT_0:			return X0;
		case REGISTER_ARGUMENT_1:			return X1;
		case REGISTER_ARGUMENT_2:			return X2;
		case REGISTER_ARGUMENT_3:			return X3;
		case REGISTER_ARGUMENT_4:			return X4;
		case REGISTER_ARGUMENT_5:			return X5;
		case REGISTER_ARGUMENT_6:			return X6;
		case REGISTER_ARGUMENT_7:			return X7;
	}

	AARCH64_ERROR("Register has no AArch64 mapping!");
	return X0;
}

static uint8_t normaliseSize(uint8_t RegisterSize)
{
	return (RegisterSize > 3) ? 3 : RegisterSize;
}


//Emission. (Always little-endian)
static void emit(uint32_t Instruction)
{
	if (_wendigoAssemblerTextBufferLength + A64_INSTRUCTION_SIZE > _wendigoAssemblerTextBufferMaxLength)
	{
		_AARCH64Failed = 1;
		return;
	}

	for (uint8_t x = 0; x < 4; x++)
		_wendigoAssemblerTextBuffer[_wendigoAssemblerTextBufferLength++] = (int8_t)(Instruction >> (8 * x));
}

//Register moves. sp needs ADD #0; everything else ORR with the zero register.
static void emitMoveRegister(uint32_t Flag, uint8_t Destination, uint8_t Source)
{
	if (Destination == XSP || Source == XSP)
	{
		emit(A64_ADD_IMMEDIATE | SF_64 | ((uint32_t)Source << 5) | Destination);
		return;
	}

	if (Destination == Source && Flag) return;
	emit(A64_ORR_REGISTER | Flag | ((uint32_t)Source << 16) | ((uint32_t)XZR << 5) | Destination);
}

//Destination = Value. The constant is built in the W register (which zeroes the upper
//half), then sign-extended to 64 bits when asked.
static void emitMoveImmediate(uint8_t Destination, uint32_t Value, uint8_t Wide, uint8_t isSigned)
{
	emit(A64_MOVZ | ((Value & 0xFFFF) << 5) | Destination);
	if (Value >> 16) emit(A64_MOVK | (1u << 21) | ((Value >> 16) << 5) | Destination);

	//SXTW Xd, Wd
	if (Wide && isSigned && (Value & 0x80000000u))
		emit(A64_SBFM | SF_64 | A64_BITFIELD_N | (31u << 10) | ((uint32_t)Destination << 5) | Destination);
}

//Destination = Source +/- Value (Source/Destination may be sp). Values up to 24 bits use
//one or two immediates; larger ones go through the scratch register.
static void emitAddSubImmediate(uint8_t isSubtract, uint32_t Flag, uint8_t Destination, uint8_t Source, uint32_t Value)
{
	uint32_t Opcode = (isSubtract ? A64_SUB_IMMEDIATE : A64_ADD_IMMEDIATE) | Flag;

	if (Value <= 0xFFF)
	{
		emit(Opcode | (Value << 10) | ((uint32_t)Source << 5) | Destination);
		return;
	}

	if (Value <= 0xFFFFFF)
	{
		emit(Opcode | A64_IMMEDIATE_LSL12 | ((Value >> 12) << 10) | ((uint32_t)Source << 5) | Destination);
		if (Value & 0xFFF) emit(Opcode | ((Value & 0xFFF) << 10) | ((uint32_t)Destination << 5) | Destination);
		return;
	}

	if (Destination == XSP || Source == XSP)
	{
		AARCH64_ERROR("Stack adjustment larger than 16 MB!");
		return;
	}

	emitMoveImmediate(A64_SCRATCH, Value, 0, 0);
	emit((isSubtract ? A64_SUB_REGISTER : A64_ADD_REGISTER) | Flag | ((uint32_t)A64_SCRATCH << 16) | ((uint32_t)Source << 5) | Destination);
}

//Register-form operand for RHS: itself, or the constant in the scratch register.
static uint8_t operandToRegister(AssemblerDescriptor* RHS, uint8_t Wide)
{
	if (RHS->Type == ASSEMBLER_TYPE_REGISTER) return registerListToConstant(RHS->Union.Register);

	emitMoveImmediate(A64_SCRATCH, RHS->Union.Value, Wide, RHS->isSigned);
	return A64_SCRATCH;
}

//Loads/stores: [Base + Offset] with the scaled 12-bit form when the offset allows it,
//otherwise the address goes through x17.
static void emitMemory(uint32_t Opcode, uint8_t Scale, uint8_t Register, uint8_t Base, uint32_t Offset)
{
	if ((Offset & ((1u << Scale) - 1)) || (Offset >> Scale) > 0xFFF)
	{
		emitAddSubImmediate(0, SF_64, A64_SCRATCH2, Base, Offset);
		Base = A64_SCRATCH2;
		Offset = 0;
	}

	emit(Opcode | ((Offset >> Scale) << 10) | ((uint32_t)Base << 5) | Register);
}

static void emitLoad(uint8_t Destination, uint8_t Size, uint8_t isSigned, uint8_t Wide, uint8_t Base, uint32_t Offset)
{
	switch (normaliseSize(Size))
	{
		case 0: emitMemory(isSigned ? (Wide ? A64_LDRSB_X : A64_LDRSB_W) : A64_LDRB, 0, Destination, Base, Offset); return;
		case 1: emitMemory(isSigned ? (Wide ? A64_LDRSH_X : A64_LDRSH_W) : A64_LDRH, 1, Destination, Base, Offset); return;
		case 2: emitMemory((isSigned && Wide) ? A64_LDRSW : A64_LDR_W, 2, Destination, Base, Offset); return;
		default: emitMemory(A64_LDR_X, 3, Destination, Base, Offset); return;
	}
}

static void emitStore(uint8_t Source, uint8_t Size, uint8_t Base, uint32_t Offset)
{
	switch (normaliseSize(Size))
	{
		case 0: emitMemory(A64_STRB, 0, Source, Base, Offset); return;
		case 1: emitMemory(A64_STRH, 1, Source, Base, Offset); return;
		case 2: emitMemory(A64_STR_W, 2, Source, Base, Offset); return;
		default: emitMemory(A64_STR_X, 3, Source, Base, Offset); return;
	}
}

//Sign/zero-extends the low FromSize bytes of Source to Wide (X) or W.
static void emitExtend(uint8_t Destination, uint8_t Source, uint8_t FromSize, uint8_t isSigned, uint8_t Wide)
{
	if (FromSize >= 3)
	{
		emitMoveRegister(SF_64, Destination, Source);
		return;
	}

	//UXTW: a W move zeroes the upper half.
	if (FromSize == 2 && !isSigned)
	{
		emitMoveRegister(0, Destination, Source);
		return;
	}

	uint32_t Top = (FromSize == 0) ? 7 : (FromSize == 1) ? 15 : 31;

	if (isSigned)
	{
		//SXTB/SXTH/SXTW: SBFM Rd, Rn, #0, #Top
		uint32_t Flag = Wide ? (SF_64 | A64_BITFIELD_N) : 0;
		emit(A64_SBFM | Flag | (Top << 10) | ((uint32_t)Source << 5) | Destination);
		return;
	}

	//UXTB/UXTH: UBFM Wd, Wn, #0, #Top (zeroes the upper half too).
	emit(A64_UBFM | (Top << 10) | ((uint32_t)Source << 5) | Destination);
}

uint8_t AARCH64JITMove(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);
		uint8_t Wide = (normaliseSize(LHS->RegisterSize) == 3);

		switch (RHS->Type)
		{
			case ASSEMBLER_TYPE_REGISTER:
			{
				uint8_t Source = registerListToConstant(RHS->Union.Register);
				uint8_t SourceSize = normaliseSize(RHS->RegisterSize);

				if (SourceSize < normaliseSize(LHS->RegisterSize)) emitExtend(Destination, Source, SourceSize, RHS->isSigned, Wide);
				else emitMoveRegister(Wide ? SF_64 : 0, Destination, Source);
				return takeStatus();
			}

			case ASSEMBLER_TYPE_IMMEDIATE:
				emitMoveImmediate(Destination, RHS->Union.Value, Wide, RHS->isSigned);
				return takeStatus();

			case ASSEMBLER_TYPE_VARIABLE:
				emitLoad(Destination, RHS->RegisterSize, RHS->isSigned, Wide, XSP, RHS->Union.Value);
				return takeStatus();

			case ASSEMBLER_TYPE_ARGUMENT:
				emitLoad(Destination, RHS->RegisterSize, RHS->isSigned, Wide, X29, RHS->Union.Value);
				return takeStatus();
		}
	}
	else if (LHS->Type == ASSEMBLER_TYPE_VARIABLE && RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		emitStore(registerListToConstant(RHS->Union.Register), LHS->RegisterSize, XSP, LHS->Union.Value);
		return takeStatus();
	}

	AARCH64_ERROR("No suitable operand types for AARCH64JITMove!");
	return takeStatus();
}

static uint8_t destinationOf(AssemblerDescriptor* LHS)
{
	if (LHS->Type == ASSEMBLER_TYPE_STACKFRAME) return XSP;
	return registerListToConstant(LHS->Union.Register);
}

static uint8_t isWideOperation(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (normaliseSize(LHS->RegisterSize) == 3) return 1;
	if (RHS->Type == ASSEMBLER_TYPE_REGISTER && normaliseSize(RHS->RegisterSize) == 3) return 1;
	return 0;
}

//ADD/SUB: LHS (op)= RHS.
static void emitAddSub(uint8_t isSubtract, AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER && LHS->Type != ASSEMBLER_TYPE_STACKFRAME)
	{
		AARCH64_ERROR("Arithmetic needs a register on the left-hand side!");
		return;
	}

	uint8_t Destination = destinationOf(LHS);
	uint8_t Wide = isWideOperation(LHS, RHS) || Destination == XSP;
	uint32_t Flag = Wide ? SF_64 : 0;

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		uint32_t Value = RHS->Union.Value;

		//A signed negative constant in a 64-bit operation: subtract its magnitude instead.
		if (Wide && RHS->isSigned && (Value & 0x80000000u))
		{
			emitAddSubImmediate(!isSubtract, Flag, Destination, Destination, (uint32_t)-(int32_t)Value);
			return;
		}

		emitAddSubImmediate(isSubtract, Flag, Destination, Destination, Value);
		return;
	}

	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Source = registerListToConstant(RHS->Union.Register);
		emit((isSubtract ? A64_SUB_REGISTER : A64_ADD_REGISTER) | Flag | ((uint32_t)Source << 16) | ((uint32_t)Destination << 5) | Destination);
		return;
	}

	AARCH64_ERROR("No suitable operand types for arithmetic!");
}

uint8_t AARCH64JITAdd(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitAddSub(0, LHS, RHS);
	return takeStatus();
}

uint8_t AARCH64JITSub(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitAddSub(1, LHS, RHS);
	return takeStatus();
}

//Three-register operations: LHS = LHS (op) RHS.
static void emitThreeRegister(uint32_t Opcode, AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER || (RHS->Type != ASSEMBLER_TYPE_REGISTER && RHS->Type != ASSEMBLER_TYPE_IMMEDIATE))
	{
		AARCH64_ERROR("No suitable operand types!");
		return;
	}

	uint8_t Wide = isWideOperation(LHS, RHS);
	uint8_t Destination = registerListToConstant(LHS->Union.Register);
	uint8_t Source = operandToRegister(RHS, Wide);

	emit(Opcode | (Wide ? SF_64 : 0) | ((uint32_t)Source << 16) | ((uint32_t)Destination << 5) | Destination);
}

uint8_t AARCH64JITMul(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitThreeRegister(A64_MADD, LHS, RHS);
	return takeStatus();
}

uint8_t AARCH64JITDiv(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitThreeRegister(LHS->isSigned ? A64_SDIV : A64_UDIV, LHS, RHS);
	return takeStatus();
}

//LHS = LHS - (LHS / RHS) * RHS: SDIV/UDIV x17, then MSUB.
uint8_t AARCH64JITMod(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER || (RHS->Type != ASSEMBLER_TYPE_REGISTER && RHS->Type != ASSEMBLER_TYPE_IMMEDIATE))
	{
		AARCH64_ERROR("No suitable operand types for AARCH64JITMod!");
		return takeStatus();
	}

	uint8_t Wide = isWideOperation(LHS, RHS);
	uint32_t Flag = Wide ? SF_64 : 0;
	uint8_t Dividend = registerListToConstant(LHS->Union.Register);
	uint8_t Divisor = operandToRegister(RHS, Wide);

	emit((LHS->isSigned ? A64_SDIV : A64_UDIV) | Flag | ((uint32_t)Divisor << 16) | ((uint32_t)Dividend << 5) | A64_SCRATCH2);

	//MSUB Dividend, x17, Divisor, Dividend
	emit(A64_MSUB | Flag | ((uint32_t)Divisor << 16) | ((uint32_t)Dividend << 10) | ((uint32_t)A64_SCRATCH2 << 5) | Dividend);
	return takeStatus();
}

//Logical operations go through a register (A64 logical immediates are bit patterns).
uint8_t AARCH64JITOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitThreeRegister(A64_ORR_REGISTER, LHS, RHS);
	return takeStatus();
}

uint8_t AARCH64JITXOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitThreeRegister(A64_EOR_REGISTER, LHS, RHS);
	return takeStatus();
}

uint8_t AARCH64JITAND(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitThreeRegister(A64_AND_REGISTER, LHS, RHS);
	return takeStatus();
}

//LHS = ~RHS: ORN Rd, xzr, Rm.
uint8_t AARCH64JITNOT(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER || (RHS->Type != ASSEMBLER_TYPE_REGISTER && RHS->Type != ASSEMBLER_TYPE_IMMEDIATE))
	{
		AARCH64_ERROR("No suitable operand types for AARCH64JITNOT!");
		return takeStatus();
	}

	uint8_t Wide = isWideOperation(LHS, RHS);
	uint8_t Destination = registerListToConstant(LHS->Union.Register);
	uint8_t Source = operandToRegister(RHS, Wide);

	emit(A64_ORN_REGISTER | (Wide ? SF_64 : 0) | ((uint32_t)Source << 16) | ((uint32_t)XZR << 5) | Destination);
	return takeStatus();
}

//Shifts by a register (LSLV/LSRV/ASRV), or by an immediate (UBFM/SBFM aliases).
static void emitShift(uint8_t Kind, AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		AARCH64_ERROR("Shifts need a register on the left-hand side!");
		return;
	}

	uint8_t Wide = (normaliseSize(LHS->RegisterSize) == 3);
	uint32_t Flag = Wide ? SF_64 : 0;
	uint32_t Width = Wide ? 64 : 32;
	uint8_t Destination = registerListToConstant(LHS->Union.Register);

	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint32_t Opcode = (Kind == 0) ? A64_LSLV : (Kind == 1) ? A64_LSRV : A64_ASRV;
		emit(Opcode | Flag | ((uint32_t)registerListToConstant(RHS->Union.Register) << 16) | ((uint32_t)Destination << 5) | Destination);
		return;
	}

	if (RHS->Type != ASSEMBLER_TYPE_IMMEDIATE)
	{
		AARCH64_ERROR("No suitable operand types for shift!");
		return;
	}

	uint32_t Amount = RHS->Union.Value;
	if (!Amount) return;

	//Whole width or more: logical shifts clear, arithmetic fills with the sign.
	if (Amount >= Width)
	{
		if (Kind != 2)
		{
			emitMoveImmediate(Destination, 0, 0, 0);
			return;
		}

		Amount = Width - 1;
	}

	uint32_t BitfieldFlag = Wide ? (SF_64 | A64_BITFIELD_N) : 0;
	uint32_t Immr = 0, Imms = 0;

	//LSL #s = UBFM #(-s mod width), #(width - 1 - s); LSR/ASR #s = UBFM/SBFM #s, #(width - 1).
	if (Kind == 0) { Immr = (Width - Amount) % Width; Imms = Width - 1 - Amount; }
	else { Immr = Amount; Imms = Width - 1; }

	emit(((Kind == 2) ? A64_SBFM : A64_UBFM) | BitfieldFlag | (Immr << 16) | (Imms << 10) | ((uint32_t)Destination << 5) | Destination);
}

uint8_t AARCH64JITSHL(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitShift(0, LHS, RHS);
	return takeStatus();
}

uint8_t AARCH64JITSHR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitShift(LHS->isSigned ? 2 : 1, LHS, RHS);
	return takeStatus();
}

//Register = sp + offset.
uint8_t AARCH64JITReference(uint8_t Register, AssemblerDescriptor* Descriptor)
{
	emitAddSubImmediate(0, SF_64, registerListToConstant(Register), XSP, Descriptor->Union.Value);
	return takeStatus();
}

uint8_t AARCH64JITLoadIndirect(uint8_t Register, uint8_t Address, uint8_t Size, uint8_t isSigned, uint8_t Width)
{
	emitLoad(registerListToConstant(Register), Size, isSigned, normaliseSize(Width) == 3, registerListToConstant(Address), 0);
	return takeStatus();
}

uint8_t AARCH64JITStoreIndirect(uint8_t Register, uint8_t Address, uint8_t Size)
{
	emitStore(registerListToConstant(Register), Size, registerListToConstant(Address), 0);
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

//ADRP Register, Section + Offset; ADD Register, Register, :lo12:(Section + Offset).
uint8_t AARCH64JITLoadAddress(uint8_t Register, uint8_t Section, uint32_t Offset)
{
	uint8_t Destination = registerListToConstant(Register);
	uint32_t Start = _wendigoAssemblerTextBufferLength;

	emit(A64_ADRP | Destination);
	emit(A64_ADD_IMMEDIATE | SF_64 | ((uint32_t)Destination << 5) | Destination);

	if (assemblerAddRelocation(Start, 0, RELOCATION_ADDRESS_PAGE21, sectionTarget(Section), Offset)) _AARCH64Failed = 1;
	if (assemblerAddRelocation(Start + A64_INSTRUCTION_SIZE, 0, RELOCATION_ADDRESS_LO12, sectionTarget(Section), Offset)) _AARCH64Failed = 1;
	return takeStatus();
}

//BL to the function; external and not-yet-generated ones get a relocation (CALL26).
/*
	Call outside the code (external function or runtime helper). JIT images cannot rely on
	BL's +-128MB reach, so they load the address from a literal:
		ldr x16, #8; b #12; .quad Target; blr x16
*/
static void emitFarCall(uint8_t Target, uint32_t Value)
{
	uint32_t Start = _wendigoAssemblerTextBufferLength;

	if (_wendigoMainGlobalJITFlag)
	{
		emit(0x58000050u);
		emit(0x14000003u);
		emit(0);
		emit(0);
		emit(0xD63F0200u);

		if (assemblerAddRelocation(Start + 8, 0, RELOCATION_ADDRESS_ABS64, Target, Value)) _AARCH64Failed = 1;
		return;
	}

	emit(A64_BL);
	if (assemblerAddRelocation(Start, 0, RELOCATION_CALL, Target, Value)) _AARCH64Failed = 1;
}

uint8_t AARCH64JITCallHelper(uint32_t Helper)
{
	emitFarCall(RELOCATION_TARGET_HELPER, Helper);
	return takeStatus();
}

uint8_t AARCH64JITCall(uint32_t FunctionSignature)
{
	FunctionDescriptor* Function = &Functions[FunctionSignature];
	uint32_t Start = _wendigoAssemblerTextBufferLength;

	if (Function->isExternal)
	{
		emitFarCall(RELOCATION_TARGET_FUNCTION, FunctionSignature);
		return takeStatus();
	}

	//Not defined yet: re-emitted in place once it is.
	if (!Function->doesExist)
	{
		emit(A64_BL);
		if (assemblerAddRelocation(Start, 0, RELOCATION_CALL, RELOCATION_TARGET_FUNCTION, FunctionSignature)) _AARCH64Failed = 1;
		return takeStatus();
	}

	int32_t Offset = (int32_t)(Function->Location - Start);
	emit(A64_BL | (((uint32_t)(Offset >> 2)) & 0x3FFFFFF));
	return takeStatus();
}

uint8_t AARCH64JITPrologue(void)
{
	emit(A64_PUSH_FRAME);
	emit(A64_SET_FRAMEPOINTER);
	return takeStatus();
}

uint8_t AARCH64JITReturn(void)
{
	emit(A64_POP_FRAME);
	emit(A64_RET);
	return takeStatus();
}

//16-byte slots keep sp aligned.
uint8_t AARCH64JITPush(uint8_t Register, uint8_t RegisterSize)
{
	emit(A64_PUSH | registerListToConstant(Register));
	return takeStatus();
}

uint8_t AARCH64JITPop(uint8_t Register, uint8_t RegisterSize)
{
	emit(A64_POP | registerListToConstant(Register));
	return takeStatus();
}

//Sets flags from LHS - RHS. (SUBS xzr, ...)
uint8_t AARCH64JITCMP(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		AARCH64_ERROR("CMP needs a register on the left-hand side!");
		return takeStatus();
	}

	uint8_t Wide = isWideOperation(LHS, RHS);
	uint32_t Flag = Wide ? SF_64 : 0;
	uint8_t First = registerListToConstant(LHS->Union.Register);

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE && RHS->Union.Value <= 0xFFF)
	{
		emit(A64_SUBS_IMMEDIATE | Flag | (RHS->Union.Value << 10) | ((uint32_t)First << 5) | XZR);
		return takeStatus();
	}

	uint8_t Second = operandToRegister(RHS, Wide);
	emit(A64_SUBS_REGISTER | Flag | ((uint32_t)Second << 16) | ((uint32_t)First << 5) | XZR);
	return takeStatus();
}

static uint8_t conditionCode(uint8_t Condition)
{
	switch (Condition)
	{
		case CONDITION_EQUAL:		return A64_EQ;
		case CONDITION_NOTEQUAL:	return A64_NE;
		case CONDITION_LESS:		return A64_LT;
		case CONDITION_GREATEREQ:	return A64_GE;
		case CONDITION_GREATER:		return A64_GT;
		case CONDITION_LESSEQ:		return A64_LE;
		case CONDITION_LOWER:		return A64_LO;
		case CONDITION_HIGHERSAME:	return A64_HS;
		case CONDITION_HIGHER:		return A64_HI;
		case CONDITION_LOWERSAME:	return A64_LS;
	}

	return 0xFF;
}

//B (+-128 MB) or B.cond (+-1 MB). Always 4 bytes.
uint8_t AARCH64JITBranch(uint8_t Condition, uint32_t Location)
{
	int32_t Offset = (int32_t)(Location - _wendigoAssemblerTextBufferLength);

	if (Condition == CONDITION_ALWAYS)
	{
		emit(A64_B | (((uint32_t)(Offset >> 2)) & 0x3FFFFFF));
		return takeStatus();
	}

	uint8_t Code = conditionCode(Condition);
	if (Code == 0xFF || Offset < -(1 << 20) || Offset >= (1 << 20))
	{
		AARCH64_ERROR("Branch condition unknown or out of range!");
		return takeStatus();
	}

	emit(A64_BCOND | ((((uint32_t)(Offset >> 2)) & 0x7FFFF) << 5) | Code);
	return takeStatus();
}

uint8_t AARCH64JITNop(uint32_t Bytes)
{
	for (uint32_t x = 0; x < Bytes; x += A64_INSTRUCTION_SIZE) emit(A64_NOP);
	return takeStatus();
}

static void writeInstruction(uint32_t Location, uint32_t Instruction)
{
	for (uint8_t x = 0; x < 4; x++)
		_wendigoAssemblerTextBuffer[Location + x] = (int8_t)(Instruction >> (8 * x));
}

static uint32_t readInstruction(uint32_t Location)
{
	uint8_t* Bytes = (uint8_t*)_wendigoAssemblerTextBuffer + Location;
	return (uint32_t)Bytes[0] | ((uint32_t)Bytes[1] << 8) | ((uint32_t)Bytes[2] << 16) | ((uint32_t)Bytes[3] << 24);
}

//JIT: fills in a relocation now that the final addresses are known.
/*
	YIELD routines (see Assembler.h). Every jump goes back to a known place:

		Continue:	mov sp, x9
		Restore:	ldp x29..x19 (12 registers, x30 included); ret
		Switch:		x9 = context; Block = x0; Continue = x30; stp x19..x30;
					ProgramStack = sp; sp = HostStack; x0 = 1; b Restore
		Resume:		stp x19..x30; slot = x0; HostStack = sp;
					x9 = ProgramStack; cbnz -> Continue
					sp = StackTop; blr Entry; Result = x0; Finished = 1; ProgramStack = 0;
					sp = HostStack; x0 = 0; b Restore

	d8-d15 are never used by the program's own code, so they keep the host's values.
*/
static uint32_t YieldSwitch = 0;

#define A64_STP_PRE(A, B)		(0xA9BF0000u | ((uint32_t)(B) << 10) | (31u << 5) | (A))
#define A64_LDP_POST(A, B)		(0xA8C10000u | ((uint32_t)(B) << 10) | (31u << 5) | (A))
#define A64_STR(T, N, Word)		(0xF9000000u | ((uint32_t)(Word) << 10) | ((uint32_t)(N) << 5) | (T))
#define A64_LDR(T, N, Word)		(0xF9400000u | ((uint32_t)(Word) << 10) | ((uint32_t)(N) << 5) | (T))
#define A64_MOV_FROM_SP(D)		(0x910003E0u | (D))
#define A64_MOV_TO_SP(N)		(0x9100001Fu | ((uint32_t)(N) << 5))
#define A64_MOVZ_YIELD(D, Value)		(0xD2800000u | ((uint32_t)(Value) << 5) | (D))

static void pushSaved(void) { for (uint8_t r = 19; r < 31; r += 2) emit(A64_STP_PRE(r, r + 1)); }
static void popSaved(void) { for (int r = 29; r >= 19; r -= 2) emit(A64_LDP_POST(r, r + 1)); }

//x9 = the context (from the .bss slot)
static void loadContext(uint32_t ContextSlot, uint8_t Dereference)
{
	uint32_t Start = _wendigoAssemblerTextBufferLength;
	emit(A64_ADRP | 9);
	emit(A64_ADD_IMMEDIATE | SF_64 | (9u << 5) | 9);
	if (assemblerAddRelocation(Start, 0, RELOCATION_ADDRESS_PAGE21, RELOCATION_TARGET_BSS, ContextSlot)) _AARCH64Failed = 1;
	if (assemblerAddRelocation(Start + A64_INSTRUCTION_SIZE, 0, RELOCATION_ADDRESS_LO12, RELOCATION_TARGET_BSS, ContextSlot)) _AARCH64Failed = 1;
	if (Dereference) emit(A64_LDR(9, 9, 0));
}

uint8_t AARCH64JITYieldRuntime(uint32_t ContextSlot, uint32_t* ResumeLocation)
{
	uint32_t Continue = _wendigoAssemblerTextBufferLength;
	emit(A64_MOV_TO_SP(9));

	uint32_t Restore = _wendigoAssemblerTextBufferLength;
	popSaved();
	emit(0xD65F03C0u);

	//Switch: from YIELD, block in x0, return address in x30.
	YieldSwitch = _wendigoAssemblerTextBufferLength;
	loadContext(ContextSlot, 1);
	emit(A64_STR(0, 9, CONTEXT_BLOCK));
	emit(A64_STR(30, 9, CONTEXT_CONTINUE));
	pushSaved();
	emit(A64_MOV_FROM_SP(10));
	emit(A64_STR(10, 9, CONTEXT_PROGRAM_STACK));
	emit(A64_LDR(10, 9, CONTEXT_HOST_STACK));
	emit(A64_MOV_TO_SP(10));
	emit(A64_MOVZ_YIELD(0, 1));
	AARCH64JITBranch(CONDITION_ALWAYS, Restore);

	//Resume(x0 = context)
	*ResumeLocation = _wendigoAssemblerTextBufferLength;
	pushSaved();
	loadContext(ContextSlot, 0);
	emit(A64_STR(0, 9, 0));
	emit(A64_MOV_FROM_SP(10));
	emit(A64_STR(10, 0, CONTEXT_HOST_STACK));
	emit(A64_LDR(9, 0, CONTEXT_PROGRAM_STACK));
	emit(0xF100013Fu);										//cmp x9, #0
	AARCH64JITBranch(CONDITION_NOTEQUAL, Continue);

	emit(A64_LDR(10, 0, CONTEXT_STACK_TOP));
	emit(A64_MOV_TO_SP(10));
	emit(A64_LDR(10, 0, CONTEXT_ENTRY));
	emit(0xD63F0140u);										//blr x10

	loadContext(ContextSlot, 1);
	emit(A64_STR(0, 9, CONTEXT_RESULT));
	emit(A64_MOVZ_YIELD(10, 1));
	emit(A64_STR(10, 9, CONTEXT_FINISHED));
	emit(A64_STR(31, 9, CONTEXT_PROGRAM_STACK));			//xzr
	emit(A64_LDR(10, 9, CONTEXT_HOST_STACK));
	emit(A64_MOV_TO_SP(10));
	emit(A64_MOVZ_YIELD(0, 0));
	AARCH64JITBranch(CONDITION_ALWAYS, Restore);

	return takeStatus();
}

uint8_t AARCH64JITYieldCall(void)
{
	int32_t Offset = (int32_t)(YieldSwitch - _wendigoAssemblerTextBufferLength);
	emit(A64_BL | (((uint32_t)(Offset >> 2)) & 0x3FFFFFF));
	return takeStatus();
}

uint8_t AARCH64JITPatchRelocation(RelocationDescriptor* Relocation, uint64_t Target, uint64_t Place)
{
	uint32_t Instruction = readInstruction(Relocation->Location);

	switch (Relocation->Kind)
	{
		case RELOCATION_CALL:
		{
			int64_t Offset = (int64_t)(Target - Place);
			if ((Offset & 3) || Offset < -(1ll << 27) || Offset >= (1ll << 27)) return 1;

			writeInstruction(Relocation->Location, (Instruction & 0xFC000000u) | (((uint32_t)(Offset >> 2)) & 0x3FFFFFF));
			return 0;
		}

		//ADRP: page difference, split into immlo (bits 30:29) and immhi (bits 23:5).
		case RELOCATION_ADDRESS_PAGE21:
		{
			int64_t Pages = (int64_t)(Target >> 12) - (int64_t)(Place >> 12);
			if (Pages < -(1ll << 20) || Pages >= (1ll << 20)) return 1;

			uint32_t Value = (uint32_t)Pages & 0x1FFFFF;
			Instruction &= ~((0x3u << 29) | (0x7FFFFu << 5));
			Instruction |= ((Value & 0x3) << 29) | ((Value >> 2) << 5);

			writeInstruction(Relocation->Location, Instruction);
			return 0;
		}

		//The literal of a far call (the data byte order is little-endian here).
		case RELOCATION_ADDRESS_ABS64:
			writeInstruction(Relocation->Location, (uint32_t)Target);
			writeInstruction(Relocation->Location + 4, (uint32_t)(Target >> 32));
			return 0;

		case RELOCATION_ADDRESS_LO12:
			Instruction &= ~(0xFFFu << 10);
			Instruction |= ((uint32_t)Target & 0xFFF) << 10;

			writeInstruction(Relocation->Location, Instruction);
			return 0;
	}

	return 1;
}

/*
	Floating point (A64 FP/SIMD registers).
		FPU_PRIMARY -> v0, FPU_SECONDARY -> v1, FARGUMENT_n -> v n
	s registers for floats, d registers for doubles (the ftype field).
*/
#define A64_FTYPE_DOUBLE	(1u << 22)

#define A64_FMOV			0x1E204000u
#define A64_FADD			0x1E202800u
#define A64_FSUB			0x1E203800u
#define A64_FMUL			0x1E200800u
#define A64_FDIV			0x1E201800u
#define A64_FNEG			0x1E214000u
#define A64_FCMP			0x1E202000u
#define A64_FCVT_S_TO_D		0x1E22C000u
#define A64_FCVT_D_TO_S		0x1E624000u
#define A64_SCVTF			0x1E220000u
#define A64_UCVTF			0x1E230000u
#define A64_FCVTZS			0x1E380000u
#define A64_FCVTZU			0x1E390000u
#define A64_CSET			0x1A9F07E0u		//CSINC Wd, wzr, wzr, cond

#define A64_LDR_S			0xBD400000u
#define A64_STR_S			0xBD000000u
#define A64_LDR_D			0xFD400000u
#define A64_STR_D			0xFD000000u

#define A64_MI				0x4

static uint8_t floatRegister(uint8_t Register)
{
	switch (Register)
	{
		case REGISTER_FPU_PRIMARY:		return 0;
		case REGISTER_FPU_SECONDARY:	return 1;
	}

	if (Register >= REGISTER_FARGUMENT_0 && Register < REGISTER_FARGUMENT_0 + 8) return Register - REGISTER_FARGUMENT_0;

	AARCH64_ERROR("Float register has no AArch64 mapping!");
	return 0;
}

static uint32_t floatType(uint8_t Size)
{
	return (Size == 3) ? A64_FTYPE_DOUBLE : 0;
}

static void emitFloatMemory(uint8_t isLoad, uint8_t Size, uint8_t Register, uint8_t Base, uint32_t Offset)
{
	if (Size == 3) emitMemory(isLoad ? A64_LDR_D : A64_STR_D, 3, Register, Base, Offset);
	else emitMemory(isLoad ? A64_LDR_S : A64_STR_S, 2, Register, Base, Offset);
}

uint8_t AARCH64JITFloatMove(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	uint8_t Size = (LHS->RegisterSize == 3 || RHS->RegisterSize == 3) ? 3 : 2;

	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Destination = floatRegister(LHS->Union.Register);

		switch (RHS->Type)
		{
			case ASSEMBLER_TYPE_REGISTER:
			{
				uint8_t Source = floatRegister(RHS->Union.Register);
				if (Source != Destination) emit(A64_FMOV | floatType(Size) | ((uint32_t)Source << 5) | Destination);
				return takeStatus();
			}

			case ASSEMBLER_TYPE_VARIABLE:
				emitFloatMemory(1, Size, Destination, XSP, RHS->Union.Value);
				return takeStatus();

			case ASSEMBLER_TYPE_ARGUMENT:
				emitFloatMemory(1, Size, Destination, X29, RHS->Union.Value);
				return takeStatus();
		}
	}
	else if (LHS->Type == ASSEMBLER_TYPE_VARIABLE && RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		emitFloatMemory(0, Size, floatRegister(RHS->Union.Register), XSP, LHS->Union.Value);
		return takeStatus();
	}

	AARCH64_ERROR("No suitable operand types for AARCH64JITFloatMove!");
	return takeStatus();
}

//ADRP x16, .rodata + Offset; ADD x16, x16, :lo12:; LDR s/d, [x16]
uint8_t AARCH64JITFloatLoadConstant(uint8_t Register, uint32_t RodataOffset, uint8_t Size)
{
	uint32_t Start = _wendigoAssemblerTextBufferLength;

	emit(A64_ADRP | A64_SCRATCH);
	emit(A64_ADD_IMMEDIATE | SF_64 | ((uint32_t)A64_SCRATCH << 5) | A64_SCRATCH);
	emitFloatMemory(1, Size, floatRegister(Register), A64_SCRATCH, 0);

	if (assemblerAddRelocation(Start, 0, RELOCATION_ADDRESS_PAGE21, RELOCATION_TARGET_RODATA, RodataOffset)) _AARCH64Failed = 1;
	if (assemblerAddRelocation(Start + A64_INSTRUCTION_SIZE, 0, RELOCATION_ADDRESS_LO12, RELOCATION_TARGET_RODATA, RodataOffset)) _AARCH64Failed = 1;
	return takeStatus();
}

uint8_t AARCH64JITFloatLoadIndirect(uint8_t Register, uint8_t Address, uint8_t Size)
{
	emitFloatMemory(1, Size, floatRegister(Register), registerListToConstant(Address), 0);
	return takeStatus();
}

uint8_t AARCH64JITFloatStoreIndirect(uint8_t Register, uint8_t Address, uint8_t Size)
{
	emitFloatMemory(0, Size, floatRegister(Register), registerListToConstant(Address), 0);
	return takeStatus();
}

uint8_t AARCH64JITFloatArithmetic(uint8_t Operation, uint8_t Size)
{
	uint32_t Type = floatType(Size);

	switch (Operation)
	{
		case FLOAT_ADD:			emit(A64_FADD | Type | (1u << 16)); break;
		case FLOAT_SUBTRACT:	emit(A64_FSUB | Type | (1u << 16)); break;
		case FLOAT_MULTIPLY:	emit(A64_FMUL | Type | (1u << 16)); break;
		case FLOAT_DIVIDE:		emit(A64_FDIV | Type | (1u << 16)); break;
		case FLOAT_NEGATE:		emit(A64_FNEG | Type); break;

		default:
			AARCH64_ERROR("Unknown float operation!");
			break;
	}

	return takeStatus();
}

//FCMP v0, v1; CSET w0, cond. MI/LS/GT/GE/EQ are false for unordered operands, NE true.
uint8_t AARCH64JITFloatCompare(uint8_t Condition, uint8_t Size)
{
	uint8_t Code = 0;

	switch (Condition)
	{
		case CONDITION_EQUAL:		Code = A64_EQ; break;
		case CONDITION_NOTEQUAL:	Code = A64_NE; break;
		case CONDITION_LESS:		Code = A64_MI; break;
		case CONDITION_LESSEQ:		Code = A64_LS; break;
		case CONDITION_GREATER:		Code = A64_GT; break;
		case CONDITION_GREATEREQ:	Code = A64_GE; break;

		default:
			AARCH64_ERROR("Unknown float condition!");
			return takeStatus();
	}

	emit(A64_FCMP | floatType(Size) | (1u << 16));
	emit(A64_CSET | ((uint32_t)(Code ^ 1) << 12) | X0);
	return takeStatus();
}

uint8_t AARCH64JITFloatConvert(uint8_t Conversion, uint8_t FloatSize, uint8_t IntegerSize, uint8_t isSigned)
{
	uint32_t IntegerFlag = (IntegerSize == 3) ? SF_64 : 0;

	switch (Conversion)
	{
		case FLOAT_TO_FLOAT:
			if (FloatSize != IntegerSize) emit((FloatSize == 2) ? A64_FCVT_S_TO_D : A64_FCVT_D_TO_S);
			break;

		case FLOAT_FROM_INTEGER:
			emit((isSigned ? A64_SCVTF : A64_UCVTF) | IntegerFlag | floatType(FloatSize) | ((uint32_t)X0 << 5));
			break;

		//Truncates toward zero; out-of-range values saturate.
		case FLOAT_TO_INTEGER:
			emit((isSigned ? A64_FCVTZS : A64_FCVTZU) | IntegerFlag | floatType(FloatSize) | X0);
			break;

		default:
			AARCH64_ERROR("Unknown float conversion!");
			break;
	}

	return takeStatus();
}

//Floats return in v0, which is FPU_PRIMARY.
uint8_t AARCH64JITFloatPassThrough(uint8_t Size)
{
	return takeStatus();
}

uint8_t AARCH64Initialise(void)
{
	assemblerMove = AARCH64JITMove;

	assemblerAdd = AARCH64JITAdd;
	assemblerSub = AARCH64JITSub;
	assemblerMul = AARCH64JITMul;
	assemblerDiv = AARCH64JITDiv;
	assemblerMod = AARCH64JITMod;

	assemblerOR = AARCH64JITOR;
	assemblerXOR = AARCH64JITXOR;
	assemblerAND = AARCH64JITAND;
	assemblerNOT = AARCH64JITNOT;

	assemblerSHL = AARCH64JITSHL;
	assemblerSHR = AARCH64JITSHR;

	assemblerReference = AARCH64JITReference;
	assemblerLoadAddress = AARCH64JITLoadAddress;
	assemblerLoadIndirect = AARCH64JITLoadIndirect;
	assemblerStoreIndirect = AARCH64JITStoreIndirect;

	assemblerPush = AARCH64JITPush;
	assemblerPop = AARCH64JITPop;
	assemblerPrologue = AARCH64JITPrologue;
	assemblerReturn = AARCH64JITReturn;
	assemblerCall = AARCH64JITCall;
	assemblerCallHelper = AARCH64JITCallHelper;
	assemblerYieldRuntime = AARCH64JITYieldRuntime;
	assemblerYieldCall = AARCH64JITYieldCall;

	assemblerCMP = AARCH64JITCMP;
	assemblerBranch = AARCH64JITBranch;
	assemblerNop = AARCH64JITNop;
	assemblerPatchRelocation = AARCH64JITPatchRelocation;

	assemblerFloatMove = AARCH64JITFloatMove;
	assemblerFloatLoadConstant = AARCH64JITFloatLoadConstant;
	assemblerFloatLoadIndirect = AARCH64JITFloatLoadIndirect;
	assemblerFloatStoreIndirect = AARCH64JITFloatStoreIndirect;
	assemblerFloatArithmetic = AARCH64JITFloatArithmetic;
	assemblerFloatCompare = AARCH64JITFloatCompare;
	assemblerFloatConvert = AARCH64JITFloatConvert;
	assemblerFloatCallResult = AARCH64JITFloatPassThrough;
	assemblerFloatReturnValue = AARCH64JITFloatPassThrough;

	AssemblerABI ABI = { 0 };
	ABI.PointerSize = 8;
	ABI.MaximumRegisterSize = 3;
	ABI.ArgumentRegisterCount = 8;
	ABI.FloatArgumentRegisterCount = 8;
	ABI.DoubleStackAlignment = 8;
	ABI.StackSlotSize = 8;
	ABI.StackAlignment = 16;

	//stp x29, x30 (16 bytes); arguments start above them.
	ABI.EntryStackBytes = 16;
	ABI.IncomingArgumentOffset = 16;

	ABI.StackHoleSize = 8;
	ABI.BranchHoleSize = 4;
	ABI.JumpHoleSize = 4;
	ABI.MaximumFrameSize = 0xFFFFFF;

	assemblerABI = ABI;
	return 0;
}
