#include "AssemblyThumb1.h"
extern uint8_t _wendigoMainGlobalEndianFlag;

/*
	Thumb-1 backend (the ARMv6-M instruction set: Cortex-M0/M0+/M1, and Thumb state on
	any later ARM core).

	Register mapping (abstract -> ARM):
		REGISTER_GENERIC_PRIMARY	-> r0	(expression result and return value)
		REGISTER_GENERIC_SECONDARY	-> r1
		REGISTER_CONDITIONAL		-> r2	(only live between loading a comparison and CMP)
		REGISTER_STACKBASEPOINTER	-> r7	(frame pointer)
		REGISTER_STACKPOINTER		-> r13
		REGISTER_ARGUMENT_0..3		-> r0..r3 (AAPCS)

	Almost every instruction only reaches r0-r7, so a scratch register is a low register
	that is saved in r12 and restored around the instruction that needs it. Loads use their
	own destination as scratch.

	Constants above 8 bits and data addresses are loaded from a literal word placed in the
	code (LDR Rd, [pc] / B over the word). .text must therefore be 4-byte aligned.

	There is no divide instruction: division and remainder call __aeabi_idiv/__aeabi_uidiv/
	__aeabi_idivmod/__aeabi_uidivmod (libgcc / compiler-rt). Long jumps use BL, which is
	safe because every function saves lr on entry.

	Fixed sizes: stack hole 8 bytes (up to four "sub sp, #508"), conditional branches 6
	(B<!cond> over a BL), unconditional jumps 4 (BL).
*/

#define R0	0
#define R1	1
#define R2	2
#define R3	3
#define R7	7
#define R12	12
#define R13	13
#define R14	14

#define THUMB_FRAMEPOINTER	R7
#define THUMB_SAVE			R12

#define THUMB16BIT	2
#define THUMB_PC_OFFSET	4

//16-bit instructions.
#define T1_MOVS_IMMEDIATE	0x2000		//MOVS Rd, #imm8
#define T1_MOV_REGISTER		0x4600		//MOV Rd, Rm (any registers)
#define T1_ADDS_REGISTER	0x1800		//ADDS Rd, Rn, Rm
#define T1_SUBS_REGISTER	0x1A00
#define T1_ADDS_IMMEDIATE	0x3000		//ADDS Rdn, #imm8
#define T1_SUBS_IMMEDIATE	0x3800
#define T1_ADD_SP_IMMEDIATE	0xB000		//ADD SP, SP, #imm7 * 4
#define T1_SUB_SP_IMMEDIATE	0xB080
#define T1_ADD_RD_SP		0xA800		//ADD Rd, SP, #imm8 * 4
#define T1_ADD_RDM_SP		0x4468		//ADD Rdm, SP, Rdm
#define T1_ANDS				0x4000
#define T1_EORS				0x4040
#define T1_LSLS_REGISTER	0x4080
#define T1_LSRS_REGISTER	0x40C0
#define T1_ASRS_REGISTER	0x4100
#define T1_NEGS				0x4240		//RSBS Rd, Rn, #0
#define T1_CMP_LOW			0x4280
#define T1_ORRS				0x4300
#define T1_MULS				0x4340		//MULS Rdm, Rn, Rdm
#define T1_MVNS				0x43C0
#define T1_CMP_HIGH			0x4500
#define T1_CMP_IMMEDIATE	0x2800
#define T1_LSLS_IMMEDIATE	0x0000
#define T1_LSRS_IMMEDIATE	0x0800
#define T1_ASRS_IMMEDIATE	0x1000

#define T1_STR_IMMEDIATE	0x6000		//[Rn, #imm5 * 4]
#define T1_LDR_IMMEDIATE	0x6800
#define T1_STRB_IMMEDIATE	0x7000		//[Rn, #imm5]
#define T1_LDRB_IMMEDIATE	0x7800
#define T1_STRH_IMMEDIATE	0x8000		//[Rn, #imm5 * 2]
#define T1_LDRH_IMMEDIATE	0x8800
#define T1_STR_SP			0x9000		//[SP, #imm8 * 4]
#define T1_LDR_SP			0x9800
#define T1_LDR_LITERAL		0x4800		//[PC, #imm8 * 4]

#define T1_SXTH				0xB200
#define T1_SXTB				0xB240
#define T1_UXTH				0xB280
#define T1_UXTB				0xB2C0

#define T1_PUSH				0xB400
#define T1_POP				0xBC00
#define T1_PUSH_FRAME		0xB580		//PUSH {r7, lr}
#define T1_POP_FRAME		0xBD80		//POP {r7, pc}
#define T1_SET_FRAMEPOINTER	0x466F		//MOV r7, sp
#define T1_NOP				0x46C0		//MOV r8, r8

#define T1_BCOND			0xD000
#define T1_B				0xE000

#define T32_BRANCH			0xF000
#define T32_BL_SUFFIX		0xD000

//Condition codes.
#define T1_EQ	0x0
#define T1_NE	0x1
#define T1_HS	0x2
#define T1_LO	0x3
#define T1_HI	0x8
#define T1_LS	0x9
#define T1_GE	0xA
#define T1_LT	0xB
#define T1_GT	0xC
#define T1_LE	0xD

#define THUMB1_MAX_SP_STEP	508

static uint8_t _Thumb1Failed = 0;

static uint8_t takeStatus(void)
{
	uint8_t Status = _Thumb1Failed;
	_Thumb1Failed = 0;
	return Status;
}

#ifdef WENDIGO_FREESTANDING
	#define THUMB1_ERROR(MESSAGE)	{ _Thumb1Failed = 1; }
#else
	#define THUMB1_ERROR(MESSAGE)	{ _Thumb1Failed = 1; printf("Thumb1: " MESSAGE "\n"); }
#endif

static uint8_t registerListToConstant(uint8_t Register)
{
	switch (Register)
	{
		case REGISTER_GENERIC_PRIMARY:		return R0;
		case REGISTER_GENERIC_SECONDARY:	return R1;
		case REGISTER_CONDITIONAL:			return R2;

		case REGISTER_STACKBASEPOINTER:		return THUMB_FRAMEPOINTER;
		case REGISTER_STACKPOINTER:			return R13;

		case REGISTER_ARGUMENT_0:			return R0;
		case REGISTER_ARGUMENT_1:			return R1;
		case REGISTER_ARGUMENT_2:			return R2;
		case REGISTER_ARGUMENT_3:			return R3;
	}

	THUMB1_ERROR("Register has no Thumb-1 mapping!");
	return R0;
}

static uint8_t normaliseSize(uint8_t RegisterSize)
{
	return (RegisterSize >= 2) ? 2 : RegisterSize;
}

//Emission.
static void emit16(uint16_t Halfword)
{
	int8_t Buffer[THUMB16BIT] = { (int8_t)(Halfword & 0xFF), (int8_t)(Halfword >> 8) };
	if (assemblerWriteToBuffer(Buffer, THUMB16BIT)) _Thumb1Failed = 1;
}

//A data word in the target's byte order.
static void emitWord(uint32_t Value)
{
	int8_t Buffer[4] = { (int8_t)Value, (int8_t)(Value >> 8), (int8_t)(Value >> 16), (int8_t)(Value >> 24) };
	if (assemblerWriteToBuffer(Buffer, 4)) _Thumb1Failed = 1;
}

static void emitMoveRegister(uint8_t Destination, uint8_t Source)
{
	if (Destination == Source) return;
	emit16(T1_MOV_REGISTER | ((Destination >> 3) << 7) | (Source << 3) | (Destination & 0b111));
}

//LDR Destination, [pc, #x]; B over; .word Value. Returns where the word is.
static uint32_t emitLiteral(uint8_t Destination, uint32_t Value)
{
	if (_wendigoAssemblerTextBufferLength % 4 == 0)
	{
		emit16(T1_LDR_LITERAL | (Destination << 8) | 0);
		emit16(T1_B | 1);
	}
	else
	{
		emit16(T1_LDR_LITERAL | (Destination << 8) | 1);
		emit16(T1_B | 2);
		emit16(T1_NOP);
	}

	uint32_t Location = _wendigoAssemblerTextBufferLength;
	emitWord(Value);
	return Location;
}

//Destination (low register) = Value.
static void emitMoveImmediate(uint8_t Destination, uint32_t Value)
{
	if (Value <= 0xFF)
	{
		emit16(T1_MOVS_IMMEDIATE | (Destination << 8) | Value);
		return;
	}

	//MOVS #~v; MVNS
	if (~Value <= 0xFF)
	{
		emit16(T1_MOVS_IMMEDIATE | (Destination << 8) | (~Value & 0xFF));
		emit16(T1_MVNS | (Destination << 3) | Destination);
		return;
	}

	emitLiteral(Destination, Value);
}

//Scratch: a low register other than the operands, saved in r12 for the duration.
static uint8_t beginScratch(uint8_t AvoidA, uint8_t AvoidB)
{
	uint8_t Scratch = R3;
	while (Scratch == AvoidA || Scratch == AvoidB) Scratch--;

	emitMoveRegister(THUMB_SAVE, Scratch);
	return Scratch;
}

static void endScratch(uint8_t Scratch)
{
	emitMoveRegister(Scratch, THUMB_SAVE);
}

//Destination = sp + Offset. (Destination low)
static void emitStackAddress(uint8_t Destination, uint32_t Offset)
{
	if (!(Offset & 3) && Offset <= 1020)
	{
		emit16(T1_ADD_RD_SP | (Destination << 8) | (Offset >> 2));
		return;
	}

	emitMoveImmediate(Destination, Offset);
	emit16(T1_ADD_RDM_SP | Destination);
}

//Destination = Base + Offset. (Both low)
static void emitBaseAddress(uint8_t Destination, uint8_t Base, uint32_t Offset)
{
	if (Base == R13)
	{
		emitStackAddress(Destination, Offset);
		return;
	}

	if (Destination == Base)
	{
		THUMB1_ERROR("Address register overlaps its base!");
		return;
	}

	emitMoveImmediate(Destination, Offset);
	emit16(T1_ADDS_REGISTER | (Base << 6) | (Destination << 3) | Destination);
}

static void emitExtend(uint8_t Destination, uint8_t Source, uint8_t FromSize, uint8_t isSigned)
{
	if (FromSize >= 2)
	{
		emitMoveRegister(Destination, Source);
		return;
	}

	uint16_t Opcode = 0;
	if (FromSize == 0) Opcode = isSigned ? T1_SXTB : T1_UXTB;
	else Opcode = isSigned ? T1_SXTH : T1_UXTH;

	emit16(Opcode | (Source << 3) | Destination);
}

//Destination = [Base + Offset], Size bytes, extended. Uses Destination as scratch.
static void emitLoad(uint8_t Destination, uint8_t Size, uint8_t isSigned, uint8_t Base, uint32_t Offset)
{
	Size = normaliseSize(Size);

	//Word loads have direct forms.
	if (Size == 2 && !(Offset & 3))
	{
		if (Base == R13 && Offset <= 1020)
		{
			emit16(T1_LDR_SP | (Destination << 8) | (Offset >> 2));
			return;
		}

		if (Base != R13 && Offset <= 124)
		{
			emit16(T1_LDR_IMMEDIATE | ((Offset >> 2) << 6) | (Base << 3) | Destination);
			return;
		}
	}

	//Byte/halfword (or awkward offsets): the address into Destination first.
	uint32_t Limit = (Size == 0) ? 31 : (Size == 1) ? 62 : 124;
	uint32_t Scale = Size;
	uint32_t Immediate = 0;

	if (Base == R13 || Offset > Limit || (Offset & ((1u << Scale) - 1)))
	{
		emitBaseAddress(Destination, Base, Offset);
		Base = Destination;
	}
	else Immediate = Offset >> Scale;

	switch (Size)
	{
		case 0: emit16(T1_LDRB_IMMEDIATE | (Immediate << 6) | (Base << 3) | Destination); break;
		case 1: emit16(T1_LDRH_IMMEDIATE | (Immediate << 6) | (Base << 3) | Destination); break;
		default: emit16(T1_LDR_IMMEDIATE | (Immediate << 6) | (Base << 3) | Destination); break;
	}

	//There are no immediate-offset signed loads; extend afterwards.
	if (isSigned && Size < 2) emitExtend(Destination, Destination, Size, 1);
}

//[Base + Offset] = low Size bytes of Source.
static void emitStore(uint8_t Source, uint8_t Size, uint8_t Base, uint32_t Offset)
{
	Size = normaliseSize(Size);

	if (Size == 2 && !(Offset & 3) && Base == R13 && Offset <= 1020)
	{
		emit16(T1_STR_SP | (Source << 8) | (Offset >> 2));
		return;
	}

	uint32_t Limit = (Size == 0) ? 31 : (Size == 1) ? 62 : 124;
	uint8_t Scratch = 0xFF;
	uint32_t Immediate = Offset >> Size;

	if (Base == R13 || Offset > Limit || (Offset & ((1u << Size) - 1)))
	{
		Scratch = beginScratch(Source, Base);
		emitBaseAddress(Scratch, Base, Offset);
		Base = Scratch;
		Immediate = 0;
	}

	switch (Size)
	{
		case 0: emit16(T1_STRB_IMMEDIATE | (Immediate << 6) | (Base << 3) | Source); break;
		case 1: emit16(T1_STRH_IMMEDIATE | (Immediate << 6) | (Base << 3) | Source); break;
		default: emit16(T1_STR_IMMEDIATE | (Immediate << 6) | (Base << 3) | Source); break;
	}

	if (Scratch != 0xFF) endScratch(Scratch);
}

//sp +/- Amount in steps of 508. (Amount is a multiple of 4)
static void emitStackAdjust(uint8_t isSubtract, uint32_t Amount)
{
	if (Amount & 3)
	{
		THUMB1_ERROR("Stack adjustment is not a multiple of 4!");
		return;
	}

	while (Amount)
	{
		uint32_t Step = (Amount > THUMB1_MAX_SP_STEP) ? THUMB1_MAX_SP_STEP : Amount;
		emit16((isSubtract ? T1_SUB_SP_IMMEDIATE : T1_ADD_SP_IMMEDIATE) | (Step >> 2));
		Amount -= Step;
	}
}

uint8_t Thumb1JITMove(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);

		switch (RHS->Type)
		{
			case ASSEMBLER_TYPE_REGISTER:
			{
				uint8_t Source = registerListToConstant(RHS->Union.Register);
				uint8_t SourceSize = normaliseSize(RHS->RegisterSize);

				if (SourceSize < normaliseSize(LHS->RegisterSize)) emitExtend(Destination, Source, SourceSize, RHS->isSigned);
				else emitMoveRegister(Destination, Source);
				return takeStatus();
			}

			case ASSEMBLER_TYPE_IMMEDIATE:
				emitMoveImmediate(Destination, RHS->Union.Value);
				return takeStatus();

			case ASSEMBLER_TYPE_VARIABLE:
				emitLoad(Destination, RHS->RegisterSize, RHS->isSigned, R13, RHS->Union.Value);
				return takeStatus();

			case ASSEMBLER_TYPE_ARGUMENT:
				emitLoad(Destination, RHS->RegisterSize, RHS->isSigned, THUMB_FRAMEPOINTER, RHS->Union.Value);
				return takeStatus();
		}
	}
	else if (LHS->Type == ASSEMBLER_TYPE_VARIABLE && RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		emitStore(registerListToConstant(RHS->Union.Register), LHS->RegisterSize, R13, LHS->Union.Value);
		return takeStatus();
	}

	THUMB1_ERROR("No suitable operand types for Thumb1JITMove!");
	return takeStatus();
}

static uint8_t isStackPointer(AssemblerDescriptor* LHS)
{
	if (LHS->Type == ASSEMBLER_TYPE_STACKFRAME) return 1;
	return LHS->Type == ASSEMBLER_TYPE_REGISTER && LHS->Union.Register == REGISTER_STACKPOINTER;
}

//Two-register ALU operation Destination (op)= Source, with an immediate going through
//a scratch register.
static void emitAluOperation(uint16_t Opcode, AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		THUMB1_ERROR("Arithmetic needs a register on the left-hand side!");
		return;
	}

	uint8_t Destination = registerListToConstant(LHS->Union.Register);

	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		emit16(Opcode | (registerListToConstant(RHS->Union.Register) << 3) | Destination);
		return;
	}

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		uint8_t Scratch = beginScratch(Destination, Destination);
		emitMoveImmediate(Scratch, RHS->Union.Value);
		emit16(Opcode | (Scratch << 3) | Destination);
		endScratch(Scratch);
		return;
	}

	THUMB1_ERROR("No suitable operand types for arithmetic!");
}

static void emitAddSub(uint8_t isSubtract, AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (isStackPointer(LHS))
	{
		if (RHS->Type != ASSEMBLER_TYPE_IMMEDIATE)
		{
			THUMB1_ERROR("Stack adjustments must be immediates!");
			return;
		}

		emitStackAdjust(isSubtract, RHS->Union.Value);
		return;
	}

	if (LHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		THUMB1_ERROR("Arithmetic needs a register on the left-hand side!");
		return;
	}

	uint8_t Destination = registerListToConstant(LHS->Union.Register);

	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Source = registerListToConstant(RHS->Union.Register);
		emit16((isSubtract ? T1_SUBS_REGISTER : T1_ADDS_REGISTER) | (Source << 6) | (Destination << 3) | Destination);
		return;
	}

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		uint32_t Value = RHS->Union.Value;

		if (Value <= 0xFF)
		{
			emit16((isSubtract ? T1_SUBS_IMMEDIATE : T1_ADDS_IMMEDIATE) | (Destination << 8) | Value);
			return;
		}

		//-1..-255: the opposite operation.
		if ((uint32_t)-(int32_t)Value <= 0xFF)
		{
			emit16((isSubtract ? T1_ADDS_IMMEDIATE : T1_SUBS_IMMEDIATE) | (Destination << 8) | ((uint32_t)-(int32_t)Value));
			return;
		}

		uint8_t Scratch = beginScratch(Destination, Destination);
		emitMoveImmediate(Scratch, Value);
		emit16((isSubtract ? T1_SUBS_REGISTER : T1_ADDS_REGISTER) | (Scratch << 6) | (Destination << 3) | Destination);
		endScratch(Scratch);
		return;
	}

	THUMB1_ERROR("No suitable operand types for arithmetic!");
}

uint8_t Thumb1JITAdd(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitAddSub(0, LHS, RHS);
	return takeStatus();
}

uint8_t Thumb1JITSub(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitAddSub(1, LHS, RHS);
	return takeStatus();
}

//MULS Rdm, Rn, Rdm
uint8_t Thumb1JITMul(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitAluOperation(T1_MULS, LHS, RHS);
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

//BL encoding (same as Thumb-2's). Offset is relative to the BL + 4.
static void emitBranchLink(int32_t Offset)
{
	uint32_t Value = (uint32_t)Offset;

	uint16_t S = (Value >> 24) & 1;
	uint16_t I1 = (Value >> 23) & 1;
	uint16_t I2 = (Value >> 22) & 1;

	uint16_t J1 = (~(I1 ^ S)) & 1;
	uint16_t J2 = (~(I2 ^ S)) & 1;

	emit16(T32_BRANCH | (S << 10) | ((Value >> 12) & 0x3FF));
	emit16(T32_BL_SUFFIX | (J1 << 13) | (J2 << 11) | ((Value >> 1) & 0x7FF));
}

/*
	Call outside the code (external function or runtime helper). BL reaches +-4MB, so JIT
	images load the absolute address from a literal into lr (r0-r3 hold arguments and r7 is
	the frame pointer; r3 is parked in r12 meanwhile) and call through it:
		mov r12, r3; ldr r3, =Target; mov lr, r3; mov r3, r12; blx lr
*/
static void emitFarCall(uint8_t Target, uint32_t Value)
{
	uint32_t Start = _wendigoAssemblerTextBufferLength;

	if (_wendigoMainGlobalJITFlag)
	{
		emitMoveRegister(THUMB_SAVE, R3);
		uint32_t Literal = emitLiteral(R3, 0);
		emitMoveRegister(R14, R3);
		emitMoveRegister(R3, THUMB_SAVE);
		emit16(0x4780 | (R14 << 3));

		if (assemblerAddRelocation(Literal, 0, RELOCATION_ADDRESS_ABS32, Target, Value)) _Thumb1Failed = 1;
		return;
	}

	emitBranchLink(-THUMB_PC_OFFSET);
	if (assemblerAddRelocation(Start, 0, RELOCATION_CALL, Target, Value)) _Thumb1Failed = 1;
}

uint8_t Thumb1JITCallHelper(uint32_t Helper)
{
	emitFarCall(RELOCATION_TARGET_HELPER, Helper);
	return takeStatus();
}

//Division: r0 = r0 / r1 (or r0 % r1) through the EABI runtime helpers.
static void emitDivision(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS, uint8_t wantRemainder)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER || RHS->Type != ASSEMBLER_TYPE_REGISTER
		|| registerListToConstant(LHS->Union.Register) != R0 || registerListToConstant(RHS->Union.Register) != R1)
	{
		THUMB1_ERROR("Division expects the dividend in r0 and the divisor in r1!");
		return;
	}

	uint32_t Helper = 0;
	if (wantRemainder) Helper = LHS->isSigned ? HELPER_SIGNED_DIVMOD : HELPER_UNSIGNED_DIVMOD;
	else Helper = LHS->isSigned ? HELPER_SIGNED_DIVIDE : HELPER_UNSIGNED_DIVIDE;

	emitFarCall(RELOCATION_TARGET_HELPER, Helper);

	//The *divmod helpers return the remainder in r1.
	if (wantRemainder) emitMoveRegister(R0, R1);
}

uint8_t Thumb1JITDiv(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitDivision(LHS, RHS, 0);
	return takeStatus();
}

uint8_t Thumb1JITMod(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitDivision(LHS, RHS, 1);
	return takeStatus();
}

uint8_t Thumb1JITOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitAluOperation(T1_ORRS, LHS, RHS);
	return takeStatus();
}

uint8_t Thumb1JITXOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitAluOperation(T1_EORS, LHS, RHS);
	return takeStatus();
}

uint8_t Thumb1JITAND(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitAluOperation(T1_ANDS, LHS, RHS);
	return takeStatus();
}

//MVNS Rd, Rm
uint8_t Thumb1JITNOT(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type == ASSEMBLER_TYPE_REGISTER && RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		emitMoveImmediate(registerListToConstant(LHS->Union.Register), ~RHS->Union.Value);
		return takeStatus();
	}

	emitAluOperation(T1_MVNS, LHS, RHS);
	return takeStatus();
}

static void emitShift(uint16_t ImmediateOpcode, uint16_t RegisterOpcode, uint8_t isArithmetic, AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		THUMB1_ERROR("Shifts need a register on the left-hand side!");
		return;
	}

	uint8_t Destination = registerListToConstant(LHS->Union.Register);

	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		emit16(RegisterOpcode | (registerListToConstant(RHS->Union.Register) << 3) | Destination);
		return;
	}

	if (RHS->Type != ASSEMBLER_TYPE_IMMEDIATE)
	{
		THUMB1_ERROR("No suitable operand types for shift!");
		return;
	}

	uint32_t Amount = RHS->Union.Value;
	if (!Amount) return;

	//32 or more: logical shifts clear; ASRS #32 (imm5 = 0) fills with the sign.
	if (Amount >= 32)
	{
		if (!isArithmetic)
		{
			emitMoveImmediate(Destination, 0);
			return;
		}

		Amount = 0;
	}

	emit16(ImmediateOpcode | (Amount << 6) | (Destination << 3) | Destination);
}

uint8_t Thumb1JITSHL(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitShift(T1_LSLS_IMMEDIATE, T1_LSLS_REGISTER, 0, LHS, RHS);
	return takeStatus();
}

uint8_t Thumb1JITSHR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->isSigned) emitShift(T1_ASRS_IMMEDIATE, T1_ASRS_REGISTER, 1, LHS, RHS);
	else emitShift(T1_LSRS_IMMEDIATE, T1_LSRS_REGISTER, 0, LHS, RHS);
	return takeStatus();
}

uint8_t Thumb1JITReference(uint8_t Register, AssemblerDescriptor* Descriptor)
{
	emitStackAddress(registerListToConstant(Register), Descriptor->Union.Value);
	return takeStatus();
}

uint8_t Thumb1JITLoadIndirect(uint8_t Register, uint8_t Address, uint8_t Size, uint8_t isSigned, uint8_t Width)
{
	emitLoad(registerListToConstant(Register), Size, isSigned, registerListToConstant(Address), 0);
	return takeStatus();
}

uint8_t Thumb1JITStoreIndirect(uint8_t Register, uint8_t Address, uint8_t Size)
{
	emitStore(registerListToConstant(Register), Size, registerListToConstant(Address), 0);
	return takeStatus();
}

//Literal word holding the address (R_ARM_ABS32; the offset is the in-place addend).
uint8_t Thumb1JITLoadAddress(uint8_t Register, uint8_t Section, uint32_t Offset)
{
	uint32_t Literal = emitLiteral(registerListToConstant(Register), Offset);
	if (assemblerAddRelocation(Literal, 0, RELOCATION_ADDRESS_ABS32, sectionTarget(Section), Offset)) _Thumb1Failed = 1;
	return takeStatus();
}

uint8_t Thumb1JITCall(uint32_t FunctionSignature)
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
		emitBranchLink(-THUMB_PC_OFFSET);
		if (assemblerAddRelocation(Start, 0, RELOCATION_CALL, RELOCATION_TARGET_FUNCTION, FunctionSignature)) _Thumb1Failed = 1;
		return takeStatus();
	}

	emitBranchLink((int32_t)(Function->Location - (Start + THUMB_PC_OFFSET)));
	return takeStatus();
}

uint8_t Thumb1JITPrologue(void)
{
	emit16(T1_PUSH_FRAME);
	emit16(T1_SET_FRAMEPOINTER);
	return takeStatus();
}

uint8_t Thumb1JITReturn(void)
{
	emit16(T1_POP_FRAME);
	return takeStatus();
}

uint8_t Thumb1JITPush(uint8_t Register, uint8_t RegisterSize)
{
	uint8_t Source = registerListToConstant(Register);
	if (Source > R7)
	{
		THUMB1_ERROR("Only r0-r7 can be pushed!");
		return takeStatus();
	}

	emit16(T1_PUSH | (1 << Source));
	return takeStatus();
}

uint8_t Thumb1JITPop(uint8_t Register, uint8_t RegisterSize)
{
	uint8_t Destination = registerListToConstant(Register);
	if (Destination > R7)
	{
		THUMB1_ERROR("Only r0-r7 can be popped!");
		return takeStatus();
	}

	emit16(T1_POP | (1 << Destination));
	return takeStatus();
}

uint8_t Thumb1JITCMP(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		THUMB1_ERROR("CMP needs a register on the left-hand side!");
		return takeStatus();
	}

	uint8_t First = registerListToConstant(LHS->Union.Register);

	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		emit16(T1_CMP_LOW | (registerListToConstant(RHS->Union.Register) << 3) | First);
		return takeStatus();
	}

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		if (RHS->Union.Value <= 0xFF)
		{
			emit16(T1_CMP_IMMEDIATE | (First << 8) | RHS->Union.Value);
			return takeStatus();
		}

		uint8_t Scratch = beginScratch(First, First);
		emitMoveImmediate(Scratch, RHS->Union.Value);
		emit16(T1_CMP_LOW | (Scratch << 3) | First);
		endScratch(Scratch);
		return takeStatus();
	}

	THUMB1_ERROR("No suitable operand types for Thumb1JITCMP!");
	return takeStatus();
}

static uint8_t conditionCode(uint8_t Condition)
{
	switch (Condition)
	{
		case CONDITION_EQUAL:		return T1_EQ;
		case CONDITION_NOTEQUAL:	return T1_NE;
		case CONDITION_LESS:		return T1_LT;
		case CONDITION_GREATEREQ:	return T1_GE;
		case CONDITION_GREATER:		return T1_GT;
		case CONDITION_LESSEQ:		return T1_LE;
		case CONDITION_LOWER:		return T1_LO;
		case CONDITION_HIGHERSAME:	return T1_HS;
		case CONDITION_HIGHER:		return T1_HI;
		case CONDITION_LOWERSAME:	return T1_LS;
	}

	return 0xFF;
}

//Unconditional: BL (4 bytes, +-4 MB). Conditional: B<!cond> over a BL (6 bytes).
uint8_t Thumb1JITBranch(uint8_t Condition, uint32_t Location)
{
	if (Condition != CONDITION_ALWAYS)
	{
		uint8_t Code = conditionCode(assemblerInvertCondition(Condition));
		if (Code == 0xFF)
		{
			THUMB1_ERROR("Unknown branch condition!");
			return takeStatus();
		}

		//Skip the BL (target = this + 6 = PC + 2).
		emit16(T1_BCOND | (Code << 8) | 1);
	}

	int32_t Offset = (int32_t)(Location - (_wendigoAssemblerTextBufferLength + THUMB_PC_OFFSET));
	emitBranchLink(Offset);
	return takeStatus();
}

uint8_t Thumb1JITNop(uint32_t Bytes)
{
	for (uint32_t x = 0; x < Bytes; x += THUMB16BIT) emit16(T1_NOP);
	return takeStatus();
}

//JIT: fills in a relocation now that the final addresses are known.
//Thumb (16-bit) loads/stores of word Word: [Rn, #Word * 4]
#define T16_STR(T, N, Word)	((uint16_t)(0x6000 | ((Word) << 6) | ((N) << 3) | (T)))
#define T16_LDR(T, N, Word)	((uint16_t)(0x6800 | ((Word) << 6) | ((N) << 3) | (T)))

/*
	YIELD routines (see Assembler.h). ARMv6-M cannot push r8-r11 directly, so they go
	through r4-r7. Every jump goes back to a known place:

		Continue:	mov sp, r1
		Restore:	pop {r4-r7}; r8-r11 = r4-r7; pop {r4-r7, pc}
		Switch:		r3 = context; Block = r0; Continue = lr; push r4-r11, lr;
					ProgramStack = sp; sp = HostStack; r0 = 1; b Restore
		Resume:		push r4-r11, lr; slot = r0; HostStack = sp;
					r1 = ProgramStack; bne Continue
					sp = StackTop; blx Entry; Result = r0; Finished = 1; ProgramStack = 0;
					sp = HostStack; r0 = 0; b Restore

	(The branches are BLs; lr is not needed at any of their targets.)
*/
static uint32_t YieldSwitch = 0;

static void pushSaved(void)
{
	emit16(0xB5F0);			//push {r4-r7, lr}
	emit16(0x4644);			//mov r4, r8
	emit16(0x464D);			//mov r5, r9
	emit16(0x4656);			//mov r6, r10
	emit16(0x465F);			//mov r7, r11
	emit16(0xB4F0);			//push {r4-r7}
}

//r3 = the context (from the .bss slot)
static void loadContext(uint32_t ContextSlot, uint8_t Dereference)
{
	uint32_t Literal = emitLiteral(R3, ContextSlot);
	if (assemblerAddRelocation(Literal, 0, RELOCATION_ADDRESS_ABS32, RELOCATION_TARGET_BSS, ContextSlot)) _Thumb1Failed = 1;
	if (Dereference) emit16(T16_LDR(3, 3, 0));
}

uint8_t Thumb1JITYieldRuntime(uint32_t ContextSlot, uint32_t* ResumeLocation)
{
	uint32_t Continue = _wendigoAssemblerTextBufferLength;
	emit16(0x468D);			//mov sp, r1

	uint32_t Restore = _wendigoAssemblerTextBufferLength;
	emit16(0xBCF0);			//pop {r4-r7}
	emit16(0x46A0);			//mov r8, r4
	emit16(0x46A9);			//mov r9, r5
	emit16(0x46B2);			//mov r10, r6
	emit16(0x46BB);			//mov r11, r7
	emit16(0xBDF0);			//pop {r4-r7, pc}

	YieldSwitch = _wendigoAssemblerTextBufferLength;
	loadContext(ContextSlot, 1);
	emit16(T16_STR(0, 3, CONTEXT_BLOCK));
	emit16(0x4671);			//mov r1, lr
	emit16(T16_STR(1, 3, CONTEXT_CONTINUE));
	pushSaved();
	emit16(0x4669);			//mov r1, sp
	emit16(T16_STR(1, 3, CONTEXT_PROGRAM_STACK));
	emit16(T16_LDR(1, 3, CONTEXT_HOST_STACK));
	emit16(0x468D);
	emit16(0x2001);			//movs r0, #1
	Thumb1JITBranch(CONDITION_ALWAYS, Restore);

	*ResumeLocation = _wendigoAssemblerTextBufferLength;
	pushSaved();
	loadContext(ContextSlot, 0);
	emit16(T16_STR(0, 3, 0));
	emit16(0x4669);
	emit16(T16_STR(1, 0, CONTEXT_HOST_STACK));
	emit16(T16_LDR(1, 0, CONTEXT_PROGRAM_STACK));
	emit16(0x2900);			//cmp r1, #0
	Thumb1JITBranch(CONDITION_NOTEQUAL, Continue);

	emit16(T16_LDR(1, 0, CONTEXT_STACK_TOP));
	emit16(0x468D);
	emit16(T16_LDR(2, 0, CONTEXT_ENTRY));
	emit16(0x4790);			//blx r2

	loadContext(ContextSlot, 1);
	emit16(T16_STR(0, 3, CONTEXT_RESULT));
	emit16(0x2101);			//movs r1, #1
	emit16(T16_STR(1, 3, CONTEXT_FINISHED));
	emit16(0x2100);			//movs r1, #0
	emit16(T16_STR(1, 3, CONTEXT_PROGRAM_STACK));
	emit16(T16_LDR(1, 3, CONTEXT_HOST_STACK));
	emit16(0x468D);
	emit16(0x2000);			//movs r0, #0
	Thumb1JITBranch(CONDITION_ALWAYS, Restore);

	return takeStatus();
}

uint8_t Thumb1JITYieldCall(void)
{
	emitBranchLink((int32_t)(YieldSwitch - (_wendigoAssemblerTextBufferLength + THUMB_PC_OFFSET)));
	return takeStatus();
}

uint8_t Thumb1JITPatchRelocation(RelocationDescriptor* Relocation, uint64_t Target, uint64_t Place)
{
	uint32_t Temp = _wendigoAssemblerTextBufferLength;
	_wendigoAssemblerTextBufferLength = Relocation->Location;
	uint8_t Result = 0;

	switch (Relocation->Kind)
	{
		case RELOCATION_CALL:
		{
			int64_t Offset = (int64_t)((Target & ~1ull) - (Place + THUMB_PC_OFFSET));
			if (Offset < -(1 << 22) || Offset >= (1 << 22)) Result = 1;
			else emitBranchLink((int32_t)Offset);
			break;
		}

		case RELOCATION_ADDRESS_ABS32:
			if (Target > 0xFFFFFFFFull) Result = 1;
			else emitWord((uint32_t)Target);
			break;

		default:
			Result = 1;
			break;
	}

	_wendigoAssemblerTextBufferLength = Temp;
	return Result | takeStatus();
}

/*
	Floating point: soft-float through the EABI runtime helpers (__aeabi_*).

	The FP registers are core registers, in memory (LDM) order on either endianness:
		FPU_PRIMARY:	float r0, double r0:r1
		FPU_SECONDARY:	float r1, double r2:r3
	which are exactly the helpers' argument and result registers.
*/
static void floatRegisters(uint8_t Register, uint8_t Size, uint8_t* Low, uint8_t* High)
{
	uint8_t isDouble = (Size == 3);

	switch (Register)
	{
		case REGISTER_FPU_PRIMARY:		*Low = R0; *High = R1; break;
		case REGISTER_FPU_SECONDARY:	*Low = isDouble ? R2 : R1; *High = R3; break;

		default:
			THUMB1_ERROR("Float register has no soft-float mapping!");
			*Low = R0; *High = R1;
			break;
	}
}

static void emitHelperCall(uint32_t Helper)
{
	emitFarCall(RELOCATION_TARGET_HELPER, Helper);
}

//Loads Size from [Base + Offset] into the register (pair); the word that overlaps the base goes last.
static void emitFloatLoad(uint8_t Low, uint8_t High, uint8_t Size, uint8_t Base, uint32_t Offset)
{
	if (Size != 3)
	{
		emitLoad(Low, 2, 0, Base, Offset);
		return;
	}

	if (Low == Base)
	{
		emitLoad(High, 2, 0, Base, Offset + 4);
		emitLoad(Low, 2, 0, Base, Offset);
		return;
	}

	emitLoad(Low, 2, 0, Base, Offset);
	emitLoad(High, 2, 0, Base, Offset + 4);
}

static void emitFloatStore(uint8_t Low, uint8_t High, uint8_t Size, uint8_t Base, uint32_t Offset)
{
	emitStore(Low, 2, Base, Offset);
	if (Size == 3) emitStore(High, 2, Base, Offset + 4);
}

uint8_t Thumb1JITFloatMove(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	uint8_t Size = (LHS->RegisterSize == 3 || RHS->RegisterSize == 3) ? 3 : 2;
	uint8_t Low = 0, High = 0;

	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		floatRegisters(LHS->Union.Register, Size, &Low, &High);

		switch (RHS->Type)
		{
			case ASSEMBLER_TYPE_REGISTER:
			{
				uint8_t SourceLow = 0, SourceHigh = 0;
				floatRegisters(RHS->Union.Register, Size, &SourceLow, &SourceHigh);

				//Pairs never partly overlap (r0:r1 and r2:r3).
				emitMoveRegister(Low, SourceLow);
				if (Size == 3) emitMoveRegister(High, SourceHigh);
				return takeStatus();
			}

			case ASSEMBLER_TYPE_VARIABLE:
				emitFloatLoad(Low, High, Size, R13, RHS->Union.Value);
				return takeStatus();

			case ASSEMBLER_TYPE_ARGUMENT:
				emitFloatLoad(Low, High, Size, THUMB_FRAMEPOINTER, RHS->Union.Value);
				return takeStatus();
		}
	}
	else if (LHS->Type == ASSEMBLER_TYPE_VARIABLE && RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		floatRegisters(RHS->Union.Register, Size, &Low, &High);
		emitFloatStore(Low, High, Size, R13, LHS->Union.Value);
		return takeStatus();
	}

	THUMB1_ERROR("No suitable operand types for FloatMove!");
	return takeStatus();
}

//The literal's address into the destination's last word, then the load.
uint8_t Thumb1JITFloatLoadConstant(uint8_t Register, uint32_t RodataOffset, uint8_t Size)
{
	uint8_t Low = 0, High = 0;
	floatRegisters(Register, Size, &Low, &High);

	uint8_t Address = (Size == 3) ? High : Low;
	uint32_t Literal = emitLiteral(Address, RodataOffset);
	if (assemblerAddRelocation(Literal, 0, RELOCATION_ADDRESS_ABS32, RELOCATION_TARGET_RODATA, RodataOffset)) _Thumb1Failed = 1;

	if (Size == 3)
	{
		emitLoad(Low, 2, 0, Address, 0);
		emitLoad(High, 2, 0, Address, 4);
	}
	else emitLoad(Low, 2, 0, Address, 0);

	return takeStatus();
}

uint8_t Thumb1JITFloatLoadIndirect(uint8_t Register, uint8_t Address, uint8_t Size)
{
	uint8_t Low = 0, High = 0;
	floatRegisters(Register, Size, &Low, &High);

	emitFloatLoad(Low, High, Size, registerListToConstant(Address), 0);
	return takeStatus();
}

uint8_t Thumb1JITFloatStoreIndirect(uint8_t Register, uint8_t Address, uint8_t Size)
{
	uint8_t Low = 0, High = 0;
	floatRegisters(Register, Size, &Low, &High);
	emitFloatStore(Low, High, Size, registerListToConstant(Address), 0);
	return takeStatus();
}

uint8_t Thumb1JITFloatArithmetic(uint8_t Operation, uint8_t Size)
{
	uint8_t isDouble = (Size == 3);

	switch (Operation)
	{
		case FLOAT_ADD:			emitHelperCall(isDouble ? HELPER_DADD : HELPER_FADD); break;
		case FLOAT_SUBTRACT:	emitHelperCall(isDouble ? HELPER_DSUB : HELPER_FSUB); break;
		case FLOAT_MULTIPLY:	emitHelperCall(isDouble ? HELPER_DMUL : HELPER_FMUL); break;
		case FLOAT_DIVIDE:		emitHelperCall(isDouble ? HELPER_DDIV : HELPER_FDIV); break;

		//Flip the sign bit, in the word that holds it.
		case FLOAT_NEGATE:
		{
			uint8_t isBig = (_wendigoMainGlobalEndianFlag == FLAG_BIG_ENDIAN);
			uint8_t Target = (isDouble && !isBig) ? R1 : R0;
			uint8_t Scratch = beginScratch(R0, R1);

			emit16(T1_MOVS_IMMEDIATE | (Scratch << 8) | 1);
			emit16(T1_LSLS_IMMEDIATE | (31 << 6) | (Scratch << 3) | Scratch);
			emit16(T1_EORS | (Scratch << 3) | Target);

			endScratch(Scratch);
			break;
		}

		default:
			THUMB1_ERROR("Unknown float operation!");
			break;
	}

	return takeStatus();
}

//The cmp helpers return 1 when the relation holds (0 for unordered); NE is !EQ.
uint8_t Thumb1JITFloatCompare(uint8_t Condition, uint8_t Size)
{
	uint8_t isDouble = (Size == 3);
	uint32_t Helper = 0;

	switch (Condition)
	{
		case CONDITION_EQUAL:
		case CONDITION_NOTEQUAL:	Helper = isDouble ? HELPER_DCMPEQ : HELPER_FCMPEQ; break;
		case CONDITION_LESS:		Helper = isDouble ? HELPER_DCMPLT : HELPER_FCMPLT; break;
		case CONDITION_LESSEQ:		Helper = isDouble ? HELPER_DCMPLE : HELPER_FCMPLE; break;
		case CONDITION_GREATER:		Helper = isDouble ? HELPER_DCMPGT : HELPER_FCMPGT; break;
		case CONDITION_GREATEREQ:	Helper = isDouble ? HELPER_DCMPGE : HELPER_FCMPGE; break;

		default:
			THUMB1_ERROR("Unknown float condition!");
			return takeStatus();
	}

	emitHelperCall(Helper);

	if (Condition == CONDITION_NOTEQUAL)
	{
		emit16(T1_MOVS_IMMEDIATE | (R1 << 8) | 1);
		emit16(T1_EORS | (R1 << 3) | R0);
	}

	return takeStatus();
}

//Integers are 32-bit here.
uint8_t Thumb1JITFloatConvert(uint8_t Conversion, uint8_t FloatSize, uint8_t IntegerSize, uint8_t isSigned)
{
	uint8_t isDouble = (FloatSize == 3);

	switch (Conversion)
	{
		case FLOAT_FROM_INTEGER:
			if (isDouble) emitHelperCall(isSigned ? HELPER_I2D : HELPER_UI2D);
			else emitHelperCall(isSigned ? HELPER_I2F : HELPER_UI2F);
			break;

		case FLOAT_TO_INTEGER:
			if (isDouble) emitHelperCall(isSigned ? HELPER_D2IZ : HELPER_D2UIZ);
			else emitHelperCall(isSigned ? HELPER_F2IZ : HELPER_F2UIZ);
			break;

		case FLOAT_TO_FLOAT:
			if (FloatSize != IntegerSize) emitHelperCall(isDouble ? HELPER_D2F : HELPER_F2D);
			break;

		default:
			THUMB1_ERROR("Unknown float conversion!");
			break;
	}

	return takeStatus();
}

//Soft-float: values already return in r0 (r0:r1), which is FPU_PRIMARY.
uint8_t Thumb1JITFloatPassThrough(uint8_t Size)
{
	return takeStatus();
}

uint8_t Thumb1Initialise(void)
{
	assemblerMove = Thumb1JITMove;

	assemblerAdd = Thumb1JITAdd;
	assemblerSub = Thumb1JITSub;
	assemblerMul = Thumb1JITMul;
	assemblerDiv = Thumb1JITDiv;
	assemblerMod = Thumb1JITMod;

	assemblerOR = Thumb1JITOR;
	assemblerXOR = Thumb1JITXOR;
	assemblerAND = Thumb1JITAND;
	assemblerNOT = Thumb1JITNOT;

	assemblerSHL = Thumb1JITSHL;
	assemblerSHR = Thumb1JITSHR;

	assemblerReference = Thumb1JITReference;
	assemblerLoadAddress = Thumb1JITLoadAddress;
	assemblerLoadIndirect = Thumb1JITLoadIndirect;
	assemblerStoreIndirect = Thumb1JITStoreIndirect;

	assemblerPush = Thumb1JITPush;
	assemblerPop = Thumb1JITPop;
	assemblerPrologue = Thumb1JITPrologue;
	assemblerReturn = Thumb1JITReturn;
	assemblerCall = Thumb1JITCall;
	assemblerCallHelper = Thumb1JITCallHelper;
	assemblerYieldRuntime = Thumb1JITYieldRuntime;
	assemblerYieldCall = Thumb1JITYieldCall;

	assemblerCMP = Thumb1JITCMP;
	assemblerBranch = Thumb1JITBranch;
	assemblerNop = Thumb1JITNop;
	assemblerPatchRelocation = Thumb1JITPatchRelocation;

	assemblerFloatMove = Thumb1JITFloatMove;
	assemblerFloatLoadConstant = Thumb1JITFloatLoadConstant;
	assemblerFloatLoadIndirect = Thumb1JITFloatLoadIndirect;
	assemblerFloatStoreIndirect = Thumb1JITFloatStoreIndirect;
	assemblerFloatArithmetic = Thumb1JITFloatArithmetic;
	assemblerFloatCompare = Thumb1JITFloatCompare;
	assemblerFloatConvert = Thumb1JITFloatConvert;
	assemblerFloatCallResult = Thumb1JITFloatPassThrough;
	assemblerFloatReturnValue = Thumb1JITFloatPassThrough;
	assemblerFloatFromCore = Thumb1JITFloatPassThrough;

	AssemblerABI ABI = { 0 };
	ABI.PointerSize = 4;
	ABI.MaximumRegisterSize = 2;
	ABI.ArgumentRegisterCount = 4;
	ABI.StackSlotSize = 4;
	ABI.StackAlignment = 8;

	//Soft-float AAPCS: floats travel like integers, doubles in even register pairs.
	ABI.FloatsInCoreRegisters = 1;
	ABI.DoublesInEvenPairs = 1;
	ABI.DoubleStackAlignment = 8;

	//push {r7, lr}; arguments start above them.
	ABI.EntryStackBytes = 8;
	ABI.IncomingArgumentOffset = 8;

	ABI.StackHoleSize = 8;
	ABI.BranchHoleSize = 6;
	ABI.JumpHoleSize = 4;
	ABI.MaximumFrameSize = 4 * THUMB1_MAX_SP_STEP;

	assemblerABI = ABI;
	return 0;
}
