#include "AssemblyAARCH32.h"
#include "VFP.h"
extern uint8_t _wendigoMainGlobalEndianFlag;

/*
	AArch32 (A32 / ARM state) backend. Targets ARMv7-A with the integer-divide extension
	(SDIV/UDIV: ARMv7VE, e.g. Cortex-A7/A15 and later).

	Register mapping (abstract -> ARM):
		REGISTER_GENERIC_PRIMARY	-> r0	(expression result and return value)
		REGISTER_GENERIC_SECONDARY	-> r1
		REGISTER_CONDITIONAL		-> r2	(only live between loading a comparison and CMP)
		REGISTER_STACKBASEPOINTER	-> r11	(frame pointer)
		REGISTER_STACKPOINTER		-> r13
		REGISTER_ARGUMENT_0..3		-> r0..r3 (AAPCS)
	r12 (ip) is this backend's scratch register.

	Frame: push {r11, lr}; mov r11, sp. Stack arguments are at [r11 + 8 + 4n].

	Every instruction is 4 bytes and goes through assemblerWriteToBuffer(), so -be produces
	BE-32 (byte-reversed) instructions.

	Operand sizes: loads honour RegisterSize (byte, halfword, word) and sign- or zero-extend.
	Registers are 32-bit, so 64-bit operands are handled as 32-bit.
*/

//Registers.
enum AARCH32RegisterList
{
	R0	= 0b0000,
	R1	= 0b0001,
	R2	= 0b0010,
	R3	= 0b0011,
	R4	= 0b0100,
	R5	= 0b0101,
	R6	= 0b0110,
	R7	= 0b0111,
	R8	= 0b1000,
	R9	= 0b1001,
	R10	= 0b1010,
	R11	= 0b1011,
	R12	= 0b1100,
	R13	= 0b1101,
	R14	= 0b1110,
	R15	= 0b1111
};

#define ARM_FRAMEPOINTER	R11
#define ARM_STACKPOINTER	R13
#define ARM_LINKREGISTER	R14
#define ARM_PROGRAMCOUNTER	R15
#define ARM_SCRATCH			R12

#define AARCH32_INSTRUCTION_SIZE	4

//PC reads as the current instruction + 8.
#define AARCH32_PC_OFFSET			8

#define ARM_MAX_OFFSET12			4095
#define ARM_MAX_OFFSET8				255

//Condition codes. (Bits 31:28)
#define CONDITION_EQ	0b0000
#define CONDITION_NE	0b0001
#define CONDITION_HS	0b0010
#define CONDITION_LO	0b0011
#define CONDITION_HI	0b1000
#define CONDITION_LS	0b1001
#define CONDITION_GE	0b1010
#define CONDITION_LT	0b1011
#define CONDITION_GT	0b1100
#define CONDITION_LE	0b1101
#define CONDITION_AL	0b1110

//Data-processing opcodes. (Bits 24:21)
#define DP_AND	0b0000
#define DP_EOR	0b0001
#define DP_SUB	0b0010
#define DP_ADD	0b0100
#define DP_CMP	0b1010
#define DP_CMN	0b1011
#define DP_ORR	0b1100
#define DP_MOV	0b1101
#define DP_MVN	0b1111

#define DP_IMMEDIATE	(1u << 25)
#define DP_SETFLAGS		(1u << 20)

//Shift types. (Bits 6:5)
#define SHIFT_LSL	0b00
#define SHIFT_LSR	0b01
#define SHIFT_ASR	0b10

//Other instructions. (Condition field left as zero)
#define ARM_MOVW			0x03000000u
#define ARM_MOVT			0x03400000u
#define ARM_MUL				0x00000090u
#define ARM_MLS				0x00600090u
#define ARM_SDIV			0x0710F010u
#define ARM_UDIV			0x0730F010u
#define ARM_SHIFT_REGISTER	0x00000010u

#define ARM_SXTB			0x06AF0070u
#define ARM_SXTH			0x06BF0070u
#define ARM_UXTB			0x06EF0070u
#define ARM_UXTH			0x06FF0070u

#define ARM_LDR				0x05900000u	//LDR  Rt, [Rn, #+imm12]
#define ARM_LDRB			0x05D00000u
#define ARM_STR				0x05800000u
#define ARM_STRB			0x05C00000u
#define ARM_LDRH			0x01D000B0u	//LDRH Rt, [Rn, #+imm8]
#define ARM_LDRSB			0x01D000D0u
#define ARM_LDRSH			0x01D000F0u
#define ARM_STRH			0x01C000B0u

#define ARM_PUSH_ONE		0x052D0004u	//STR Rt, [SP, #-4]!
#define ARM_POP_ONE			0x049D0004u	//LDR Rt, [SP], #4
#define ARM_PUSH_FRAME		0x092D4800u	//PUSH {r11, lr}
#define ARM_POP_FRAME		0x08BD8800u	//POP {r11, pc}
#define ARM_NOP				0x01A00000u	//MOV r0, r0

#define ARM_BRANCH			0x0A000000u
#define ARM_BRANCH_LINK		0x0B000000u

//Set when an operand cannot be encoded or the text buffer is full. Every public function
//returns it (and clears it), so Arith sees a non-zero result.
static uint8_t _AARCH32Failed = 0;

static uint8_t takeStatus(void)
{
	uint8_t Status = _AARCH32Failed;
	_AARCH32Failed = 0;
	return Status;
}

#ifdef WENDIGO_FREESTANDING
	#define AARCH32_ERROR(MESSAGE)	{ _AARCH32Failed = 1; }
#else
	#define AARCH32_ERROR(MESSAGE)	{ _AARCH32Failed = 1; printf("AArch32: " MESSAGE "\n"); }
#endif

static uint8_t registerListToConstant(uint8_t Register)
{
	switch (Register)
	{
		case REGISTER_GENERIC_PRIMARY:		return R0;
		case REGISTER_GENERIC_SECONDARY:	return R1;
		case REGISTER_CONDITIONAL:			return R2;

		case REGISTER_STACKBASEPOINTER:		return ARM_FRAMEPOINTER;
		case REGISTER_STACKPOINTER:			return ARM_STACKPOINTER;
		case REGISTER_INSTRUCTIONPOINTER:	return ARM_PROGRAMCOUNTER;

		//AAPCS argument registers.
		case REGISTER_ARGUMENT_0:			return R0;
		case REGISTER_ARGUMENT_1:			return R1;
		case REGISTER_ARGUMENT_2:			return R2;
		case REGISTER_ARGUMENT_3:			return R3;
	}

	AARCH32_ERROR("Register has no AArch32 mapping!");
	return R0;
}

//RegisterSize is 0..3; registers are 32-bit, so 3 behaves like 2.
static uint8_t normaliseSize(uint8_t RegisterSize)
{
	if (RegisterSize >= 2) return 2;
	return RegisterSize;
}

//Emission. Always condition AL unless the caller supplies one.
static void emitConditional(uint8_t Condition, uint32_t Instruction)
{
	Instruction |= (uint32_t)Condition << 28;

	int8_t Buffer[AARCH32_INSTRUCTION_SIZE] =
	{
		(int8_t)(Instruction & 0xFF), (int8_t)((Instruction >> 8) & 0xFF),
		(int8_t)((Instruction >> 16) & 0xFF), (int8_t)((Instruction >> 24) & 0xFF)
	};

	if (assemblerWriteToBuffer(Buffer, AARCH32_INSTRUCTION_SIZE)) _AARCH32Failed = 1;
}

static void emit(uint32_t Instruction)
{
	emitConditional(CONDITION_AL, Instruction);
}

//Reverse of ARMExpandImm: an 8-bit value rotated right by an even amount.
//Returns the 12-bit rotate:imm8 field, or -1 if Value has no encoding.
static int32_t encodeModifiedImmediate(uint32_t Value)
{
	for (uint32_t Rotate = 0; Rotate < 16; Rotate++)
	{
		uint32_t Amount = Rotate * 2;
		uint32_t Unrotated = Amount ? ((Value << Amount) | (Value >> (32 - Amount))) : Value;

		if (Unrotated <= 0xFF) return (int32_t)((Rotate << 8) | Unrotated);
	}

	return -1;
}

//Instructions.
static void emitDataProcessingRegister(uint8_t Opcode, uint8_t Destination, uint8_t First, uint8_t Second)
{
	emit(((uint32_t)Opcode << 21) | ((uint32_t)First << 16) | ((uint32_t)Destination << 12) | Second);
}

static void emitDataProcessingImmediate(uint8_t Opcode, uint8_t Destination, uint8_t First, uint32_t Encoded)
{
	emit(DP_IMMEDIATE | ((uint32_t)Opcode << 21) | ((uint32_t)First << 16) | ((uint32_t)Destination << 12) | Encoded);
}

static void emitMoveRegister(uint8_t Destination, uint8_t Source)
{
	if (Destination == Source) return;
	emitDataProcessingRegister(DP_MOV, Destination, 0, Source);
}

static void emitMoveWide(uint32_t Opcode, uint8_t Destination, uint32_t Value16)
{
	emit(Opcode | ((Value16 >> 12) << 16) | ((uint32_t)Destination << 12) | (Value16 & 0xFFF));
}

//MOV / MVN with a modified immediate, otherwise MOVW (+ MOVT).
static void emitMoveImmediate(uint8_t Destination, uint32_t Value)
{
	int32_t Encoded = encodeModifiedImmediate(Value);
	if (Encoded >= 0)
	{
		emitDataProcessingImmediate(DP_MOV, Destination, 0, (uint32_t)Encoded);
		return;
	}

	Encoded = encodeModifiedImmediate(~Value);
	if (Encoded >= 0)
	{
		emitDataProcessingImmediate(DP_MVN, Destination, 0, (uint32_t)Encoded);
		return;
	}

	//MOVW clears the upper half, so it must come before MOVT.
	emitMoveWide(ARM_MOVW, Destination, Value & 0xFFFF);
	if (Value > 0xFFFF) emitMoveWide(ARM_MOVT, Destination, Value >> 16);
}

//Destination = Source +/- Value.
static void emitAddSubImmediate(uint8_t isSubtract, uint8_t Destination, uint8_t Source, uint32_t Value)
{
	int32_t Encoded = encodeModifiedImmediate(Value);
	if (Encoded >= 0)
	{
		emitDataProcessingImmediate(isSubtract ? DP_SUB : DP_ADD, Destination, Source, (uint32_t)Encoded);
		return;
	}

	//Adding a negative is subtracting a positive.
	Encoded = encodeModifiedImmediate((uint32_t)-(int32_t)Value);
	if (Encoded >= 0)
	{
		emitDataProcessingImmediate(isSubtract ? DP_ADD : DP_SUB, Destination, Source, (uint32_t)Encoded);
		return;
	}

	if (Source == ARM_SCRATCH && Destination != ARM_SCRATCH)
	{
		AARCH32_ERROR("Immediate needs the scratch register twice!");
		return;
	}

	emitMoveImmediate(ARM_SCRATCH, Value);
	emitDataProcessingRegister(isSubtract ? DP_SUB : DP_ADD, Destination, Source, ARM_SCRATCH);
}

//Puts RHS in a register: itself if it is one, otherwise the scratch register.
static uint8_t operandToRegister(AssemblerDescriptor* RHS)
{
	if (RHS->Type == ASSEMBLER_TYPE_REGISTER) return registerListToConstant(RHS->Union.Register);

	emitMoveImmediate(ARM_SCRATCH, RHS->Union.Value);
	return ARM_SCRATCH;
}

//AND/ORR/EOR/ADD/SUB: LHS = LHS (op) RHS.
static void emitDataProcessing(uint8_t Opcode, AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER && LHS->Type != ASSEMBLER_TYPE_STACKFRAME)
	{
		AARCH32_ERROR("Arithmetic needs a register on the left-hand side!");
		return;
	}

	uint8_t Destination = (LHS->Type == ASSEMBLER_TYPE_STACKFRAME) ? ARM_STACKPOINTER : registerListToConstant(LHS->Union.Register);

	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		emitDataProcessingRegister(Opcode, Destination, Destination, registerListToConstant(RHS->Union.Register));
		return;
	}

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		if (Opcode == DP_ADD || Opcode == DP_SUB)
		{
			emitAddSubImmediate(Opcode == DP_SUB, Destination, Destination, RHS->Union.Value);
			return;
		}

		int32_t Encoded = encodeModifiedImmediate(RHS->Union.Value);
		if (Encoded >= 0)
		{
			emitDataProcessingImmediate(Opcode, Destination, Destination, (uint32_t)Encoded);
			return;
		}

		emitMoveImmediate(ARM_SCRATCH, RHS->Union.Value);
		emitDataProcessingRegister(Opcode, Destination, Destination, ARM_SCRATCH);
		return;
	}

	AARCH32_ERROR("No suitable operand types for arithmetic!");
}

//LDR{,B,H,SB,SH} / STR{,B,H} Register, [Base, #Offset]. Offsets the instruction cannot
//hold go through the scratch register (which must not be Register for stores).
static void emitMemory(uint8_t isLoad, uint8_t Size, uint8_t isSigned, uint8_t Register, uint8_t Base, uint32_t Offset)
{
	Size = normaliseSize(Size);

	//Signed loads and halfwords use the 8-bit offset form.
	uint8_t isMiscellaneous = (Size == 1) || (isLoad && isSigned && Size == 0);
	uint32_t Limit = isMiscellaneous ? ARM_MAX_OFFSET8 : ARM_MAX_OFFSET12;

	if (Offset > Limit)
	{
		if (!isLoad && Register == ARM_SCRATCH)
		{
			AARCH32_ERROR("Stack offset too large for a store from the scratch register!");
			return;
		}

		emitAddSubImmediate(0, ARM_SCRATCH, Base, Offset);
		Base = ARM_SCRATCH;
		Offset = 0;
	}

	if (isMiscellaneous)
	{
		uint32_t Opcode = ARM_STRH;
		if (isLoad) Opcode = (Size == 1) ? (isSigned ? ARM_LDRSH : ARM_LDRH) : ARM_LDRSB;

		emit(Opcode | ((uint32_t)Base << 16) | ((uint32_t)Register << 12) | ((Offset >> 4) << 8) | (Offset & 0xF));
		return;
	}

	uint32_t Opcode = 0;
	if (Size == 0) Opcode = isLoad ? ARM_LDRB : ARM_STRB;
	else Opcode = isLoad ? ARM_LDR : ARM_STR;

	emit(Opcode | ((uint32_t)Base << 16) | ((uint32_t)Register << 12) | Offset);
}

//Sign/zero-extends the low byte or halfword of Source into Destination.
static void emitExtend(uint8_t Destination, uint8_t Source, uint8_t FromSize, uint8_t isSigned)
{
	if (FromSize >= 2)
	{
		emitMoveRegister(Destination, Source);
		return;
	}

	uint32_t Opcode = 0;
	if (FromSize == 0) Opcode = isSigned ? ARM_SXTB : ARM_UXTB;
	else Opcode = isSigned ? ARM_SXTH : ARM_UXTH;

	emit(Opcode | ((uint32_t)Destination << 12) | Source);
}

//B / BL / B<cond> to Location, from the current position.
static void emitBranch(uint8_t Condition, uint32_t Opcode, uint32_t Location)
{
	int32_t Offset = (int32_t)(Location - (_wendigoAssemblerTextBufferLength + AARCH32_PC_OFFSET));
	emitConditional(Condition, Opcode | (((uint32_t)(Offset >> 2)) & 0xFFFFFF));
}

uint8_t AARCH32JITMove(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);

		switch (RHS->Type)
		{
			//MOV Rd, Rm (extending when the source is narrower)
			case ASSEMBLER_TYPE_REGISTER:
			{
				uint8_t Source = registerListToConstant(RHS->Union.Register);
				uint8_t SourceSize = normaliseSize(RHS->RegisterSize);

				if (SourceSize < normaliseSize(LHS->RegisterSize)) emitExtend(Destination, Source, SourceSize, RHS->isSigned);
				else emitMoveRegister(Destination, Source);
				return takeStatus();
			}

			//MOV / MVN / MOVW + MOVT
			case ASSEMBLER_TYPE_IMMEDIATE:
				emitMoveImmediate(Destination, RHS->Union.Value);
				return takeStatus();

			//LDR Rt, [SP, #offset]
			case ASSEMBLER_TYPE_VARIABLE:
				emitMemory(1, RHS->RegisterSize, RHS->isSigned, Destination, ARM_STACKPOINTER, RHS->Union.Value);
				return takeStatus();

			//LDR Rt, [r11, #offset]: incoming stack argument.
			case ASSEMBLER_TYPE_ARGUMENT:
				emitMemory(1, RHS->RegisterSize, RHS->isSigned, Destination, ARM_FRAMEPOINTER, RHS->Union.Value);
				return takeStatus();
		}
	}
	else if (LHS->Type == ASSEMBLER_TYPE_VARIABLE)
	{
		//STR Rt, [SP, #offset]
		if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			emitMemory(0, LHS->RegisterSize, 0, registerListToConstant(RHS->Union.Register), ARM_STACKPOINTER, LHS->Union.Value);
			return takeStatus();
		}
	}

	AARCH32_ERROR("No suitable operand types for AARCH32JITMove!");
	return takeStatus();
}

//Arithmetic.
uint8_t AARCH32JITAdd(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitDataProcessing(DP_ADD, LHS, RHS);
	return takeStatus();
}

uint8_t AARCH32JITSub(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitDataProcessing(DP_SUB, LHS, RHS);
	return takeStatus();
}

//MUL Rd, Rn, Rm: LHS = LHS * RHS.
uint8_t AARCH32JITMul(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type == ASSEMBLER_TYPE_REGISTER && (RHS->Type == ASSEMBLER_TYPE_REGISTER || RHS->Type == ASSEMBLER_TYPE_IMMEDIATE))
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);
		uint8_t Source = operandToRegister(RHS);

		emit(ARM_MUL | ((uint32_t)Destination << 16) | ((uint32_t)Source << 8) | Destination);
		return takeStatus();
	}

	AARCH32_ERROR("No suitable operand types for AARCH32JITMul!");
	return takeStatus();
}

//SDIV/UDIV Rd, Rn, Rm: LHS = LHS / RHS.
uint8_t AARCH32JITDiv(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type == ASSEMBLER_TYPE_REGISTER && (RHS->Type == ASSEMBLER_TYPE_REGISTER || RHS->Type == ASSEMBLER_TYPE_IMMEDIATE))
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);
		uint8_t Source = operandToRegister(RHS);

		emit((LHS->isSigned ? ARM_SDIV : ARM_UDIV) | ((uint32_t)Destination << 16) | ((uint32_t)Source << 8) | Destination);
		return takeStatus();
	}

	AARCH32_ERROR("No suitable operand types for AARCH32JITDiv!");
	return takeStatus();
}

//LHS = LHS - (LHS / RHS) * RHS, via SDIV/UDIV r12 then MLS.
uint8_t AARCH32JITMod(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	//The quotient needs the scratch register, so the divisor must already be in a register.
	if (LHS->Type == ASSEMBLER_TYPE_REGISTER && RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Dividend = registerListToConstant(LHS->Union.Register);
		uint8_t Divisor = registerListToConstant(RHS->Union.Register);

		emit((LHS->isSigned ? ARM_SDIV : ARM_UDIV) | ((uint32_t)ARM_SCRATCH << 16) | ((uint32_t)Divisor << 8) | Dividend);

		//MLS Dividend, r12, Divisor, Dividend
		emit(ARM_MLS | ((uint32_t)Dividend << 16) | ((uint32_t)Dividend << 12) | ((uint32_t)Divisor << 8) | ARM_SCRATCH);
		return takeStatus();
	}

	AARCH32_ERROR("No suitable operand types for AARCH32JITMod!");
	return takeStatus();
}

//Bitwise.
uint8_t AARCH32JITOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitDataProcessing(DP_ORR, LHS, RHS);
	return takeStatus();
}

uint8_t AARCH32JITXOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitDataProcessing(DP_EOR, LHS, RHS);
	return takeStatus();
}

uint8_t AARCH32JITAND(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitDataProcessing(DP_AND, LHS, RHS);
	return takeStatus();
}

//LHS = ~RHS
uint8_t AARCH32JITNOT(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);

		//MVN Rd, Rm
		if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			emitDataProcessingRegister(DP_MVN, Destination, 0, registerListToConstant(RHS->Union.Register));
			return takeStatus();
		}

		if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			emitMoveImmediate(Destination, ~RHS->Union.Value);
			return takeStatus();
		}
	}

	AARCH32_ERROR("No suitable operand types for AARCH32JITNOT!");
	return takeStatus();
}

//LSL/LSR/ASR by an immediate or a register. (MOV Rd, Rm, <shift> ...)
static void emitShift(uint8_t ShiftType, AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		AARCH32_ERROR("Shifts need a register on the left-hand side!");
		return;
	}

	uint8_t Destination = registerListToConstant(LHS->Union.Register);
	uint32_t Base = ((uint32_t)DP_MOV << 21) | ((uint32_t)Destination << 12) | ((uint32_t)ShiftType << 5) | Destination;

	//Register shifts use the bottom byte of Rs, so 32 or more clears the register
	//(or fills it with the sign for ASR).
	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		emit(Base | ARM_SHIFT_REGISTER | ((uint32_t)registerListToConstant(RHS->Union.Register) << 8));
		return;
	}

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		uint32_t Amount = RHS->Union.Value;

		//Shifting by 0 changes nothing.
		if (!Amount) return;

		//32 or more: LSL/LSR clear the register; ASR #32 is encoded as imm5 = 0.
		if (Amount >= 32)
		{
			if (ShiftType == SHIFT_ASR) emit(Base);
			else emitMoveImmediate(Destination, 0);
			return;
		}

		emit(Base | (Amount << 7));
		return;
	}

	AARCH32_ERROR("No suitable operand types for shift!");
}

uint8_t AARCH32JITSHL(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitShift(SHIFT_LSL, LHS, RHS);
	return takeStatus();
}

//Right shift: arithmetic when signed, logical otherwise.
uint8_t AARCH32JITSHR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitShift(LHS->isSigned ? SHIFT_ASR : SHIFT_LSR, LHS, RHS);
	return takeStatus();
}

//Pointers.
//Register = SP + Descriptor offset. (Address of a stack variable)
uint8_t AARCH32JITReference(uint8_t Register, AssemblerDescriptor* Descriptor)
{
	emitAddSubImmediate(0, registerListToConstant(Register), ARM_STACKPOINTER, Descriptor->Union.Value);
	return takeStatus();
}

uint8_t AARCH32JITLoadIndirect(uint8_t Register, uint8_t Address, uint8_t Size, uint8_t isSigned, uint8_t Width)
{
	emitMemory(1, Size, isSigned, registerListToConstant(Register), registerListToConstant(Address), 0);
	return takeStatus();
}

uint8_t AARCH32JITStoreIndirect(uint8_t Register, uint8_t Address, uint8_t Size)
{
	emitMemory(0, Size, 0, registerListToConstant(Register), registerListToConstant(Address), 0);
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

//MOVW/MOVT Register, #(Section + Offset). Always both instructions, so the linker can
//fill in either half. The addend (Offset) sits in each instruction's immediate.
uint8_t AARCH32JITLoadAddress(uint8_t Register, uint8_t Section, uint32_t Offset)
{
	if (Offset > 0x7FFF)
	{
		AARCH32_ERROR("Data offset too large for an in-place addend!");
		return takeStatus();
	}

	uint8_t Destination = registerListToConstant(Register);
	uint32_t Start = _wendigoAssemblerTextBufferLength;

	emitMoveWide(ARM_MOVW, Destination, Offset);
	emitMoveWide(ARM_MOVT, Destination, Offset);

	if (assemblerAddRelocation(Start, 0, RELOCATION_ADDRESS_LOW16, sectionTarget(Section), Offset)) _AARCH32Failed = 1;
	if (assemblerAddRelocation(Start + AARCH32_INSTRUCTION_SIZE, 0, RELOCATION_ADDRESS_HIGH16, sectionTarget(Section), Offset)) _AARCH32Failed = 1;
	return takeStatus();
}

//Functions.
//External functions and functions not generated yet get a relocation (R_ARM_CALL).
//REL relocations keep the addend in the instruction: BL to itself encodes -8.
/*
	Call outside the code (external function or runtime helper). JIT images load the
	absolute address, which also switches to Thumb when the target is a Thumb function:
		movw r12, #lo; movt r12, #hi; blx r12
*/
static void emitFarCall(uint8_t Target, uint32_t Value)
{
	uint32_t Start = _wendigoAssemblerTextBufferLength;

	if (_wendigoMainGlobalJITFlag)
	{
		emitMoveWide(ARM_MOVW, ARM_SCRATCH, 0);
		emitMoveWide(ARM_MOVT, ARM_SCRATCH, 0);
		emit(0x012FFF30u | ARM_SCRATCH);

		if (assemblerAddRelocation(Start, 0, RELOCATION_ADDRESS_LOW16, Target, Value)) _AARCH32Failed = 1;
		if (assemblerAddRelocation(Start + AARCH32_INSTRUCTION_SIZE, 0, RELOCATION_ADDRESS_HIGH16, Target, Value)) _AARCH32Failed = 1;
		return;
	}

	emitBranch(CONDITION_AL, ARM_BRANCH_LINK, Start);
	if (assemblerAddRelocation(Start, 0, RELOCATION_CALL, Target, Value)) _AARCH32Failed = 1;
}

uint8_t AARCH32JITCallHelper(uint32_t Helper)
{
	emitFarCall(RELOCATION_TARGET_HELPER, Helper);
	return takeStatus();
}

uint8_t AARCH32JITCall(uint32_t FunctionSignature)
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
		emitBranch(CONDITION_AL, ARM_BRANCH_LINK, Start);

		if (assemblerAddRelocation(Start, 0, RELOCATION_CALL, RELOCATION_TARGET_FUNCTION, FunctionSignature)) _AARCH32Failed = 1;
		return takeStatus();
	}

	emitBranch(CONDITION_AL, ARM_BRANCH_LINK, Function->Location);
	return takeStatus();
}

//push {r11, lr}; mov r11, sp
uint8_t AARCH32JITPrologue(void)
{
	emit(ARM_PUSH_FRAME);
	emitMoveRegister(ARM_FRAMEPOINTER, ARM_STACKPOINTER);
	return takeStatus();
}

//pop {r11, pc}
uint8_t AARCH32JITReturn(void)
{
	emit(ARM_POP_FRAME);
	return takeStatus();
}

//Registers are 32-bit, so RegisterSize is ignored.
uint8_t AARCH32JITPush(uint8_t Register, uint8_t RegisterSize)
{
	emit(ARM_PUSH_ONE | ((uint32_t)registerListToConstant(Register) << 12));
	return takeStatus();
}

uint8_t AARCH32JITPop(uint8_t Register, uint8_t RegisterSize)
{
	emit(ARM_POP_ONE | ((uint32_t)registerListToConstant(Register) << 12));
	return takeStatus();
}

//Conditionals.
//Sets flags from LHS - RHS.
uint8_t AARCH32JITCMP(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		AARCH32_ERROR("CMP needs a register on the left-hand side!");
		return takeStatus();
	}

	uint8_t First = registerListToConstant(LHS->Union.Register);

	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		emit(DP_SETFLAGS | ((uint32_t)DP_CMP << 21) | ((uint32_t)First << 16) | registerListToConstant(RHS->Union.Register));
		return takeStatus();
	}

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		uint32_t Value = RHS->Union.Value;

		int32_t Encoded = encodeModifiedImmediate(Value);
		if (Encoded >= 0)
		{
			emitDataProcessingImmediate(DP_CMP, 0, First, DP_SETFLAGS | (uint32_t)Encoded);
			return takeStatus();
		}

		//CMP Rn, #-x is CMN Rn, #x.
		Encoded = encodeModifiedImmediate((uint32_t)-(int32_t)Value);
		if (Encoded >= 0)
		{
			emitDataProcessingImmediate(DP_CMN, 0, First, DP_SETFLAGS | (uint32_t)Encoded);
			return takeStatus();
		}

		emitMoveImmediate(ARM_SCRATCH, Value);
		emit(DP_SETFLAGS | ((uint32_t)DP_CMP << 21) | ((uint32_t)First << 16) | ARM_SCRATCH);
		return takeStatus();
	}

	AARCH32_ERROR("No suitable operand types for AARCH32JITCMP!");
	return takeStatus();
}

static uint8_t conditionCode(uint8_t Condition)
{
	switch (Condition)
	{
		case CONDITION_ALWAYS:		return CONDITION_AL;
		case CONDITION_EQUAL:		return CONDITION_EQ;
		case CONDITION_NOTEQUAL:	return CONDITION_NE;
		case CONDITION_LESS:		return CONDITION_LT;
		case CONDITION_GREATEREQ:	return CONDITION_GE;
		case CONDITION_GREATER:		return CONDITION_GT;
		case CONDITION_LESSEQ:		return CONDITION_LE;
		case CONDITION_LOWER:		return CONDITION_LO;
		case CONDITION_HIGHERSAME:	return CONDITION_HS;
		case CONDITION_HIGHER:		return CONDITION_HI;
		case CONDITION_LOWERSAME:	return CONDITION_LS;
	}

	return 0xFF;
}

//B<cond> to Location. Always 4 bytes.
uint8_t AARCH32JITBranch(uint8_t Condition, uint32_t Location)
{
	uint8_t Code = conditionCode(Condition);
	if (Code == 0xFF)
	{
		AARCH32_ERROR("Unknown branch condition!");
		return takeStatus();
	}

	emitBranch(Code, ARM_BRANCH, Location);
	return takeStatus();
}

uint8_t AARCH32JITNop(uint32_t Bytes)
{
	for (uint32_t x = 0; x < Bytes; x += AARCH32_INSTRUCTION_SIZE) emit(ARM_NOP);
	return takeStatus();
}

//JIT: fills in a relocation now that the final addresses are known. Re-emits the
//instruction in place, so endianness is handled the same way as everywhere else.
/*
	YIELD routines (see Assembler.h), ARM state. Every jump goes back to a known place:

		Continue:	mov sp, r1
		Restore:	pop {r4-r11, pc}
		Switch:		r12 = context; Block = r0; Continue = lr; push {r4-r11, lr};
					ProgramStack = sp; sp = HostStack; r0 = 1; b Restore
		Resume:		push {r4-r11, lr}; slot = r0; HostStack = sp;
					r1 = ProgramStack; bne Continue
					sp = StackTop; blx Entry; Result = r0; Finished = 1; ProgramStack = 0;
					sp = HostStack; r0 = 0; b Restore

	d8-d15 are never used by the program's own code, so they keep the host's values.
*/
static uint32_t YieldSwitch = 0;

#define YIELD_STR(T, N, Word)	(0xE5800000u | ((uint32_t)(N) << 16) | ((uint32_t)(T) << 12) | ((Word) * 4u))
#define YIELD_LDR(T, N, Word)	(0xE5900000u | ((uint32_t)(N) << 16) | ((uint32_t)(T) << 12) | ((Word) * 4u))

//r12 = the context (from the .bss slot)
static void loadContext(uint32_t ContextSlot, uint8_t Dereference)
{
	uint32_t Start = _wendigoAssemblerTextBufferLength;
	emitMoveWide(ARM_MOVW, ARM_SCRATCH, 0);
	emitMoveWide(ARM_MOVT, ARM_SCRATCH, 0);
	if (assemblerAddRelocation(Start, 0, RELOCATION_ADDRESS_LOW16, RELOCATION_TARGET_BSS, ContextSlot)) _AARCH32Failed = 1;
	if (assemblerAddRelocation(Start + AARCH32_INSTRUCTION_SIZE, 0, RELOCATION_ADDRESS_HIGH16, RELOCATION_TARGET_BSS, ContextSlot)) _AARCH32Failed = 1;
	if (Dereference) emit(YIELD_LDR(12, 12, 0));
}

uint8_t AARCH32JITYieldRuntime(uint32_t ContextSlot, uint32_t* ResumeLocation)
{
	uint32_t Continue = _wendigoAssemblerTextBufferLength;
	emit(0xE1A0D001u);									//mov sp, r1

	uint32_t Restore = _wendigoAssemblerTextBufferLength;
	emit(0xE8BD8FF0u);									//pop {r4-r11, pc}

	YieldSwitch = _wendigoAssemblerTextBufferLength;
	loadContext(ContextSlot, 1);
	emit(YIELD_STR(0, 12, CONTEXT_BLOCK));
	emit(YIELD_STR(14, 12, CONTEXT_CONTINUE));
	emit(0xE92D4FF0u);									//push {r4-r11, lr}
	emit(0xE1A0100Du);									//mov r1, sp
	emit(YIELD_STR(1, 12, CONTEXT_PROGRAM_STACK));
	emit(YIELD_LDR(1, 12, CONTEXT_HOST_STACK));
	emit(0xE1A0D001u);
	emit(0xE3A00001u);									//mov r0, #1
	AARCH32JITBranch(CONDITION_ALWAYS, Restore);

	*ResumeLocation = _wendigoAssemblerTextBufferLength;
	emit(0xE92D4FF0u);
	loadContext(ContextSlot, 0);
	emit(YIELD_STR(0, 12, 0));
	emit(0xE1A0100Du);
	emit(YIELD_STR(1, 0, CONTEXT_HOST_STACK));
	emit(YIELD_LDR(1, 0, CONTEXT_PROGRAM_STACK));
	emit(0xE3510000u);									//cmp r1, #0
	AARCH32JITBranch(CONDITION_NOTEQUAL, Continue);

	emit(YIELD_LDR(1, 0, CONTEXT_STACK_TOP));
	emit(0xE1A0D001u);
	emit(YIELD_LDR(2, 0, CONTEXT_ENTRY));
	emit(0xE12FFF32u);									//blx r2

	loadContext(ContextSlot, 1);
	emit(YIELD_STR(0, 12, CONTEXT_RESULT));
	emit(0xE3A01001u);									//mov r1, #1
	emit(YIELD_STR(1, 12, CONTEXT_FINISHED));
	emit(0xE3A01000u);									//mov r1, #0
	emit(YIELD_STR(1, 12, CONTEXT_PROGRAM_STACK));
	emit(YIELD_LDR(1, 12, CONTEXT_HOST_STACK));
	emit(0xE1A0D001u);
	emit(0xE3A00000u);									//mov r0, #0
	AARCH32JITBranch(CONDITION_ALWAYS, Restore);

	return takeStatus();
}

uint8_t AARCH32JITYieldCall(void)
{
	emitBranch(CONDITION_AL, ARM_BRANCH_LINK, YieldSwitch);
	return takeStatus();
}

uint8_t AARCH32JITPatchRelocation(RelocationDescriptor* Relocation, uint64_t Target, uint64_t Place)
{
	uint32_t Temp = _wendigoAssemblerTextBufferLength;
	_wendigoAssemblerTextBufferLength = Relocation->Location;

	//The destination register is bits 15:12 of the instruction being replaced.
	uint8_t* Instruction = (uint8_t*)_wendigoAssemblerTextBuffer + Relocation->Location;
	uint8_t Destination = (_wendigoMainGlobalEndianFlag == FLAG_BIG_ENDIAN) ? (Instruction[2] >> 4) : (Instruction[1] >> 4);

	uint8_t Result = 0;

	switch (Relocation->Kind)
	{
		case RELOCATION_CALL:
		{
			int64_t Offset = (int64_t)(Target - (Place + AARCH32_PC_OFFSET));
			if ((Offset & 3) || Offset < -(1 << 25) || Offset >= (1 << 25)) Result = 1;
			else emitConditional(CONDITION_AL, ARM_BRANCH_LINK | (((uint32_t)(Offset >> 2)) & 0xFFFFFF));
			break;
		}

		case RELOCATION_ADDRESS_LOW16:
			emitMoveWide(ARM_MOVW, Destination, (uint32_t)Target & 0xFFFF);
			break;

		case RELOCATION_ADDRESS_HIGH16:
			emitMoveWide(ARM_MOVT, Destination, (uint32_t)(Target >> 16) & 0xFFFF);
			break;

		default:
			Result = 1;
			break;
	}

	_wendigoAssemblerTextBufferLength = Temp;
	return Result | takeStatus();
}

//The frame must be encodable as one "sub sp, sp, #imm" (and stay a multiple of 8).
static uint32_t roundFrameSize(uint32_t Size)
{
	while (encodeModifiedImmediate(Size) < 0) Size += 8;
	return Size;
}

/*
	Floating point: VFP with the hard-float calling convention (see VFP.h).
*/
static void emitVFP(uint32_t Word)
{
	emitConditional(CONDITION_AL, Word);
}

//VLDR/VSTR, with large or unaligned offsets through the scratch register.
static void emitVFPMemory(uint32_t Opcode, uint8_t isDouble, uint8_t Register, uint8_t Base, uint32_t Offset)
{
	if (Offset > 1020 || (Offset & 3))
	{
		emitAddSubImmediate(0, ARM_SCRATCH, Base, Offset);
		Base = ARM_SCRATCH;
		Offset = 0;
	}

	emitVFP(vfpMemory(Opcode, isDouble, Register, Base, Offset));
}

static uint8_t floatRegister(uint8_t Register)
{
	uint8_t Number = vfpRegister(Register);
	if (Number == 0xFF) AARCH32_ERROR("Float register has no VFP mapping!");
	return (Number == 0xFF) ? 0 : Number;
}

uint8_t AARCH32JITFloatMove(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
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
				emitVFPMemory(VFP_VLDR, isDouble, Destination, ARM_FRAMEPOINTER, RHS->Union.Value);
				return takeStatus();
		}
	}
	else if (LHS->Type == ASSEMBLER_TYPE_VARIABLE && RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		emitVFPMemory(VFP_VSTR, isDouble, floatRegister(RHS->Union.Register), 13, LHS->Union.Value);
		return takeStatus();
	}

	AARCH32_ERROR("No suitable operand types for FloatMove!");
	return takeStatus();
}

//MOVW/MOVT scratch, #(.rodata + Offset); VLDR Register, [scratch]
uint8_t AARCH32JITFloatLoadConstant(uint8_t Register, uint32_t RodataOffset, uint8_t Size)
{
	if (RodataOffset > 0x7FFF)
	{
		AARCH32_ERROR("Data offset too large for an in-place addend!");
		return takeStatus();
	}

	uint32_t Start = _wendigoAssemblerTextBufferLength;
	emitMoveWide(ARM_MOVW, ARM_SCRATCH, RodataOffset);
	emitMoveWide(ARM_MOVT, ARM_SCRATCH, RodataOffset);

	if (assemblerAddRelocation(Start, 0, RELOCATION_ADDRESS_LOW16, RELOCATION_TARGET_RODATA, RodataOffset)) _AARCH32Failed = 1;
	if (assemblerAddRelocation(Start + AARCH32_INSTRUCTION_SIZE, 0, RELOCATION_ADDRESS_HIGH16, RELOCATION_TARGET_RODATA, RodataOffset)) _AARCH32Failed = 1;

	emitVFPMemory(VFP_VLDR, Size == 3, floatRegister(Register), ARM_SCRATCH, 0);
	return takeStatus();
}

uint8_t AARCH32JITFloatLoadIndirect(uint8_t Register, uint8_t Address, uint8_t Size)
{
	emitVFPMemory(VFP_VLDR, Size == 3, floatRegister(Register), registerListToConstant(Address), 0);
	return takeStatus();
}

uint8_t AARCH32JITFloatStoreIndirect(uint8_t Register, uint8_t Address, uint8_t Size)
{
	emitVFPMemory(VFP_VSTR, Size == 3, floatRegister(Register), registerListToConstant(Address), 0);
	return takeStatus();
}

uint8_t AARCH32JITFloatArithmetic(uint8_t Operation, uint8_t Size)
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
			AARCH32_ERROR("Unknown float operation!");
			break;
	}

	return takeStatus();
}

//VCMP; VMRS; r0 = 0; r0 = 1 if the condition holds.
uint8_t AARCH32JITFloatCompare(uint8_t Condition, uint8_t Size)
{
	uint8_t isDouble = (Size == 3);
	uint8_t Code = vfpCondition(Condition);

	if (Code == 0xFF)
	{
		AARCH32_ERROR("Unknown float condition!");
		return takeStatus();
	}

	emitVFP(VFP_VCMP | vfpSize(isDouble) | vfpD(0, isDouble) | vfpM(2, isDouble));
	emitVFP(VFP_VMRS);
	emit(0x03A00000u);
	emitConditional(Code, 0x03A00001u);
	return takeStatus();
}

uint8_t AARCH32JITFloatConvert(uint8_t Conversion, uint8_t FloatSize, uint8_t IntegerSize, uint8_t isSigned)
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
			AARCH32_ERROR("Unknown float conversion!");
			break;
	}

	return takeStatus();
}

//VMOV s0, r0 / VMOV d0, r0, r1
uint8_t AARCH32JITFloatFromCore(uint8_t Size)
{
	emitVFP((Size == 3) ? VFP_VMOV_D0_R0_R1 : (VFP_VMOV_TO_SINGLE | vfpN(0, 0)));
	return takeStatus();
}

//Hard-float: values return in s0/d0, which is FPU_PRIMARY.
uint8_t AARCH32JITFloatPassThrough(uint8_t Size)
{
	return takeStatus();
}

uint8_t AARCH32Initialise(void)
{
	assemblerMove = AARCH32JITMove;

	assemblerAdd = AARCH32JITAdd;
	assemblerSub = AARCH32JITSub;
	assemblerMul = AARCH32JITMul;
	assemblerDiv = AARCH32JITDiv;
	assemblerMod = AARCH32JITMod;

	assemblerOR = AARCH32JITOR;
	assemblerXOR = AARCH32JITXOR;
	assemblerAND = AARCH32JITAND;
	assemblerNOT = AARCH32JITNOT;

	assemblerSHL = AARCH32JITSHL;
	assemblerSHR = AARCH32JITSHR;

	assemblerReference = AARCH32JITReference;
	assemblerLoadAddress = AARCH32JITLoadAddress;
	assemblerLoadIndirect = AARCH32JITLoadIndirect;
	assemblerStoreIndirect = AARCH32JITStoreIndirect;

	assemblerPush = AARCH32JITPush;
	assemblerPop = AARCH32JITPop;
	assemblerPrologue = AARCH32JITPrologue;
	assemblerReturn = AARCH32JITReturn;
	assemblerCall = AARCH32JITCall;
	assemblerCallHelper = AARCH32JITCallHelper;
	assemblerYieldRuntime = AARCH32JITYieldRuntime;
	assemblerYieldCall = AARCH32JITYieldCall;

	assemblerCMP = AARCH32JITCMP;
	assemblerBranch = AARCH32JITBranch;
	assemblerNop = AARCH32JITNop;
	assemblerPatchRelocation = AARCH32JITPatchRelocation;

	assemblerFloatMove = AARCH32JITFloatMove;
	assemblerFloatLoadConstant = AARCH32JITFloatLoadConstant;
	assemblerFloatLoadIndirect = AARCH32JITFloatLoadIndirect;
	assemblerFloatStoreIndirect = AARCH32JITFloatStoreIndirect;
	assemblerFloatArithmetic = AARCH32JITFloatArithmetic;
	assemblerFloatCompare = AARCH32JITFloatCompare;
	assemblerFloatConvert = AARCH32JITFloatConvert;
	assemblerFloatCallResult = AARCH32JITFloatPassThrough;
	assemblerFloatReturnValue = AARCH32JITFloatPassThrough;
	assemblerFloatFromCore = AARCH32JITFloatFromCore;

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

	//push {r11, lr}; arguments start above them.
	ABI.EntryStackBytes = 8;
	ABI.IncomingArgumentOffset = 8;

	ABI.StackHoleSize = 4;
	ABI.BranchHoleSize = 4;
	ABI.JumpHoleSize = 4;
	ABI.MaximumFrameSize = 0xFF000000u;
	ABI.RoundFrameSize = roundFrameSize;

	assemblerABI = ABI;
	return 0;
}
