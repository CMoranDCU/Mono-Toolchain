#include "Assemblyx64.h"
extern uint32_t _wendigoArithFunctionCount;
extern uint16_t _wendigoArithFunctionSignature;

/*
	x86-64 backend.

	Register mapping (abstract -> x86-64):
		REGISTER_GENERIC_PRIMARY	-> rax	(expression result and return value)
		REGISTER_GENERIC_SECONDARY	-> r10	(right-hand operand)
		REGISTER_CONDITIONAL		-> r11	(left-hand side of a comparison)
		REGISTER_STACKPOINTER		-> rsp
		REGISTER_STACKBASEPOINTER	-> rbp
		REGISTER_ARGUMENT_0..3		-> rdi, rsi, rdx, rcx (System V) or rcx, rdx, r8, r9 (Windows)

	r10 and r11 are caller-saved and carry no arguments in either ABI, so evaluating an
	expression never overwrites an argument register that has already been filled.

	Operand sizes: RegisterSize is 0..3 (8, 16, 32 or 64 bit). Loads and stores honour it,
	and 8/16-bit loads zero-extend. Register arithmetic runs at 64 bits when either register
	operand is 64-bit, otherwise at 32 bits.

	Fixed-size encodings: Arith reserves holes with addBlock() that removeBlock() fills in
	later, so add/sub on rsp always use imm32 (7 bytes) and conditional jumps always use
	rel32 (6 bytes). These sizes match STACK_X64_* in ArithHelper.c.

	Bytes go straight into the text buffer rather than through assemblerWriteToBuffer(),
	because the big-endian flag only applies to ARM targets.
*/

//Hardware register numbers.
#define X64_RAX		0
#define X64_RCX		1
#define X64_RDX		2
#define X64_RBX		3
#define X64_RSP		4
#define X64_RBP		5
#define X64_RSI		6
#define X64_RDI		7
#define X64_R8		8
#define X64_R9		9
#define X64_R10		10
#define X64_R11		11

//REX prefix.
#define REX_BASE	0x40
#define REX_W		0x08
#define REX_R		0x04
#define REX_B		0x01

//ModRM modes.
#define MOD_INDIRECT	0b00
#define MOD_DISP8		0b01
#define MOD_DISP32		0b10
#define MOD_REGISTER	0b11

#define MODRM_RM_SIB	0b100
#define SIB_BASE_RSP	0x24

//Prefixes.
#define X64_OPERAND_SIZE_PREFIX	0x66
#define X64_TWO_BYTE_ESCAPE		0x0F

//Opcodes. (r/m, reg) forms.
#define X64ADD_REGISTER				0x01
#define X64OR_REGISTER				0x09
#define X64AND_REGISTER				0x21
#define X64SUB_REGISTER				0x29
#define X64XOR_REGISTER				0x31
#define X64CMP_REGISTER				0x39
#define X64XCHG_REGISTER			0x87

#define X64MOVE_REGISTER_TO_RM8		0x88
#define X64MOVE_REGISTER_TO_RM		0x89
#define X64MOVE_RM_TO_REGISTER		0x8B
#define X64LEA						0x8D
#define X64MOVE_IMMEDIATE_TO_REGISTER	0xB8
#define X64MOVE_IMMEDIATE_TO_RM8	0xC6
#define X64MOVE_IMMEDIATE_TO_RM		0xC7

#define X64GROUP1_IMMEDIATE32		0x81
#define X64SHIFT_IMMEDIATE8			0xC1
#define X64SHIFT_CL					0xD3
#define X64GROUP3					0xF7
#define X64IMUL_IMMEDIATE32			0x69
#define X64CQO						0x99

//Two-byte opcodes. (After 0x0F)
#define X64IMUL_REGISTER			0xAF
#define X64MOVZX_BYTE				0xB6
#define X64MOVZX_WORD				0xB7
#define X64JCC_REL32				0x80

//Function.
#define X64CALL_REL32				0xE8
#define X64LEAVE					0xC9
#define X64RETURN_NEAR				0xC3

//Stack.
#define X64PUSH_REGISTER			0x50
#define X64POP_REGISTER				0x58

//ModRM.reg extensions (/digit).
#define EXT_ADD		0
#define EXT_OR		1
#define EXT_AND		4
#define EXT_SUB		5
#define EXT_XOR		6
#define EXT_CMP		7

#define EXT_NOT		2
#define EXT_IDIV	7

#define EXT_SHL		4
#define EXT_SHR		5

#define EXT_MOV		0

//Condition codes. (Signed comparisons)
#define X64CONDITION_EQ	0x4
#define X64CONDITION_NE	0x5
#define X64CONDITION_LT	0xC
#define X64CONDITION_GT	0xF

#define X64_JCC_SIZE	6
#define X64_CALL_SIZE	5
#define X64_PUSH_SIZE	8

extern uint8_t _wendigoMainGlobalInputArch;

#ifdef WENDIGO_FREESTANDING
	#define X64_ERROR(MESSAGE)
#else
	#define X64_ERROR(MESSAGE)	printf("x64: " MESSAGE "\n"); \
								exit(1);
#endif

//Emission.
static void emitByte(uint8_t Byte)
{
	_wendigoAssemblerTextBuffer[_wendigoAssemblerTextBufferLength++] = (char)Byte;
}

static void emitImmediate32(uint32_t Value)
{
	for (uint8_t x = 0; x < 4; x++)
		emitByte((uint8_t)(Value >> (8 * x)));
}

static void emitImmediate64(uint64_t Value)
{
	for (uint8_t x = 0; x < 8; x++)
		emitByte((uint8_t)(Value >> (8 * x)));
}

//Registers.
static uint8_t registerListToConstant(uint8_t Register)
{
	switch (Register)
	{
		case REGISTER_GENERIC_PRIMARY:		return X64_RAX;
		case REGISTER_GENERIC_SECONDARY:	return X64_R10;
		case REGISTER_CONDITIONAL:			return X64_R11;

		case REGISTER_STACKPOINTER:			return X64_RSP;
		case REGISTER_STACKBASEPOINTER:		return X64_RBP;

#ifdef _WIN32
		case REGISTER_ARGUMENT_0:			return X64_RCX;
		case REGISTER_ARGUMENT_1:			return X64_RDX;
		case REGISTER_ARGUMENT_2:			return X64_R8;
		case REGISTER_ARGUMENT_3:			return X64_R9;
#else
		case REGISTER_ARGUMENT_0:			return X64_RDI;
		case REGISTER_ARGUMENT_1:			return X64_RSI;
		case REGISTER_ARGUMENT_2:			return X64_RDX;
		case REGISTER_ARGUMENT_3:			return X64_RCX;
#endif
	}

	X64_ERROR("Register has no x86-64 mapping!");
	return X64_RAX;
}

static uint8_t descriptorRegister(AssemblerDescriptor* Descriptor)
{
	//A stack frame operand is the stack pointer itself.
	if (Descriptor->Type == ASSEMBLER_TYPE_STACKFRAME) return X64_RSP;
	return registerListToConstant(Descriptor->Union.Register);
}

//Sizes.
//RegisterSize should be 0..3. Some callers pass the raw CALI size flag (4 or 8) instead,
//so map those too. Anything unknown is treated as 64-bit.
static uint8_t normaliseSize(uint8_t RegisterSize)
{
	if (RegisterSize <= 3) return RegisterSize;
	if (RegisterSize == CALI_DATATYPE_SIZE32) return 2;
	return 3;
}

static uint8_t isWideOperation(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (normaliseSize(LHS->RegisterSize) == 3) return 1;
	if (RHS && RHS->Type == ASSEMBLER_TYPE_REGISTER && normaliseSize(RHS->RegisterSize) == 3) return 1;
	return 0;
}

static uint8_t fitsSigned32(size_t Value)
{
	int64_t Signed = (int64_t)Value;
	return Signed >= INT32_MIN && Signed <= INT32_MAX;
}

//Instruction parts.
static void emitPrefixes(uint8_t OperandSize16, uint8_t Wide, uint8_t Reg, uint8_t Rm, uint8_t ForceREX)
{
	if (OperandSize16) emitByte(X64_OPERAND_SIZE_PREFIX);

	uint8_t REXPrefix = REX_BASE;
	if (Wide) REXPrefix |= REX_W;
	if (Reg & 0b1000) REXPrefix |= REX_R;
	if (Rm & 0b1000) REXPrefix |= REX_B;

	if (REXPrefix != REX_BASE || ForceREX) emitByte(REXPrefix);
}

static void emitModRMRegister(uint8_t Reg, uint8_t Rm)
{
	emitByte((uint8_t)((MOD_REGISTER << 6) | ((Reg & 0b111) << 3) | (Rm & 0b111)));
}

//[rsp + Displacement]
static void emitModRMStack(uint8_t Reg, uint32_t Displacement)
{
	uint8_t Mod = (Displacement <= 127) ? MOD_DISP8 : MOD_DISP32;

	emitByte((uint8_t)((Mod << 6) | ((Reg & 0b111) << 3) | MODRM_RM_SIB));
	emitByte(SIB_BASE_RSP);

	if (Mod == MOD_DISP8) emitByte((uint8_t)Displacement);
	else emitImmediate32(Displacement);
}

//[Base], where Base is not rsp/rbp/r12/r13. (Those need a SIB or displacement)
static void emitModRMIndirect(uint8_t Reg, uint8_t Base)
{
	emitByte((uint8_t)((MOD_INDIRECT << 6) | ((Reg & 0b111) << 3) | (Base & 0b111)));
}

//Common instructions.
static void emitMoveRegister(uint8_t Wide, uint8_t Destination, uint8_t Source)
{
	emitPrefixes(0, Wide, Source, Destination, 0);
	emitByte(X64MOVE_REGISTER_TO_RM);
	emitModRMRegister(Source, Destination);
}

//Writes the full register. mov r32, imm32 zero-extends; mov r64, imm32 sign-extends;
//anything else needs movabs.
static void emitMoveImmediate(uint8_t Destination, size_t Value)
{
	if ((uint64_t)Value > 0xFFFFFFFF)
	{
		emitPrefixes(0, 1, 0, Destination, 0);

		if (fitsSigned32(Value))
		{
			emitByte(X64MOVE_IMMEDIATE_TO_RM);
			emitModRMRegister(EXT_MOV, Destination);
			emitImmediate32((uint32_t)Value);
			return;
		}

		emitByte(X64MOVE_IMMEDIATE_TO_REGISTER + (Destination & 0b111));
		emitImmediate64((uint64_t)Value);
		return;
	}

	emitPrefixes(0, 0, 0, Destination, 0);
	emitByte(X64MOVE_IMMEDIATE_TO_REGISTER + (Destination & 0b111));
	emitImmediate32((uint32_t)Value);
}

static void emitPush(uint8_t Register)
{
	emitPrefixes(0, 0, 0, Register, 0);
	emitByte(X64PUSH_REGISTER + (Register & 0b111));
}

static void emitPop(uint8_t Register)
{
	emitPrefixes(0, 0, 0, Register, 0);
	emitByte(X64POP_REGISTER + (Register & 0b111));
}

//Load Size bytes from [rsp + Displacement]. 8/16-bit loads zero-extend.
static void emitLoad(uint8_t Destination, uint8_t Size, uint32_t Displacement)
{
	switch (Size)
	{
		case 0:
		case 1:
			emitPrefixes(0, 0, Destination, X64_RSP, 0);
			emitByte(X64_TWO_BYTE_ESCAPE);
			emitByte(Size ? X64MOVZX_WORD : X64MOVZX_BYTE);
			break;

		default:
			emitPrefixes(0, Size == 3, Destination, X64_RSP, 0);
			emitByte(X64MOVE_RM_TO_REGISTER);
			break;
	}

	emitModRMStack(Destination, Displacement);
}

//Store the low Size bytes of Source. Base is X64_RSP for [rsp + Displacement], or any other
//register for [Base] (Displacement ignored).
static void emitStore(uint8_t Source, uint8_t Size, uint8_t Base, uint32_t Displacement)
{
	//spl/bpl/sil/dil only exist with a REX prefix.
	uint8_t NeedsREX = (Size == 0 && Source >= X64_RSP && Source <= X64_RDI);

	emitPrefixes(Size == 1, Size == 3, Source, Base, NeedsREX);
	emitByte(Size == 0 ? X64MOVE_REGISTER_TO_RM8 : X64MOVE_REGISTER_TO_RM);

	if (Base == X64_RSP) emitModRMStack(Source, Displacement);
	else emitModRMIndirect(Source, Base);
}

//Saves a scratch register on the stack. Choose one that is neither operand, and never rax/rdx (division).
static uint8_t pickTemporary(uint8_t AvoidA, uint8_t AvoidB)
{
	const uint8_t Candidates[] = { X64_RCX, X64_RBX, X64_RSI };

	for (uint8_t x = 0; x < sizeof(Candidates); x++)
		if (Candidates[x] != AvoidA && Candidates[x] != AvoidB) return Candidates[x];

	return X64_RDI;
}

static uint8_t beginTemporaryImmediate(uint8_t Avoid, size_t Value)
{
	uint8_t Temporary = pickTemporary(Avoid, Avoid);

	emitPush(Temporary);
	emitMoveImmediate(Temporary, Value);
	return Temporary;
}

//add/or/and/sub/xor/cmp: LHS (op)= RHS.
static void emitGroup1(uint8_t RegisterOpcode, uint8_t Extension, AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER && LHS->Type != ASSEMBLER_TYPE_STACKFRAME)
	{
		X64_ERROR("Arithmetic needs a register on the left-hand side!");
		return;
	}

	uint8_t Wide = isWideOperation(LHS, RHS);
	uint8_t Destination = descriptorRegister(LHS);

	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Source = registerListToConstant(RHS->Union.Register);

		emitPrefixes(0, Wide, Source, Destination, 0);
		emitByte(RegisterOpcode);
		emitModRMRegister(Source, Destination);
		return;
	}

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		//Always imm32, so stack adjustments fit the 7-byte hole Arith reserves.
		if (!Wide || fitsSigned32(RHS->Union.Value))
		{
			emitPrefixes(0, Wide, 0, Destination, 0);
			emitByte(X64GROUP1_IMMEDIATE32);
			emitModRMRegister(Extension, Destination);
			emitImmediate32((uint32_t)RHS->Union.Value);
			return;
		}

		//64-bit immediate: go through a scratch register.
		uint8_t Temporary = beginTemporaryImmediate(Destination, RHS->Union.Value);

		emitPrefixes(0, Wide, Temporary, Destination, 0);
		emitByte(RegisterOpcode);
		emitModRMRegister(Temporary, Destination);

		emitPop(Temporary);
		return;
	}

	X64_ERROR("No suitable operand types for arithmetic!");
	return;
}

void x64JITMove(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);

		switch (RHS->Type)
		{
			//mov reg, reg
			case ASSEMBLER_TYPE_REGISTER:
				emitMoveRegister(isWideOperation(LHS, RHS), Destination, registerListToConstant(RHS->Union.Register));
				return;

			//mov reg, imm
			case ASSEMBLER_TYPE_IMMEDIATE:
				emitMoveImmediate(Destination, RHS->Union.Value);
				return;

			//mov reg, [rsp + offset]
			case ASSEMBLER_TYPE_VARIABLE:
				emitLoad(Destination, normaliseSize(RHS->RegisterSize), (uint32_t)RHS->Union.Value);
				return;
		}
	}
	else if (LHS->Type == ASSEMBLER_TYPE_VARIABLE)
	{
		uint8_t Size = normaliseSize(LHS->RegisterSize);
		uint32_t Displacement = (uint32_t)LHS->Union.Value;

		//mov [rsp + offset], reg
		if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			emitStore(registerListToConstant(RHS->Union.Register), Size, X64_RSP, Displacement);
			return;
		}

		//mov [rsp + offset], imm
		if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			if (Size == 3 && !fitsSigned32(RHS->Union.Value))
			{
				uint8_t Temporary = beginTemporaryImmediate(X64_RSP, RHS->Union.Value);
				emitStore(Temporary, Size, X64_RSP, Displacement + X64_PUSH_SIZE);
				emitPop(Temporary);
				return;
			}

			emitPrefixes(Size == 1, Size == 3, 0, X64_RSP, 0);
			emitByte(Size == 0 ? X64MOVE_IMMEDIATE_TO_RM8 : X64MOVE_IMMEDIATE_TO_RM);
			emitModRMStack(EXT_MOV, Displacement);

			if (Size == 0) emitByte((uint8_t)RHS->Union.Value);
			else if (Size == 1)
			{
				emitByte((uint8_t)RHS->Union.Value);
				emitByte((uint8_t)(RHS->Union.Value >> 8));
			}
			else emitImmediate32((uint32_t)RHS->Union.Value);
			return;
		}
	}

	X64_ERROR("No suitable operand types for x64JITMove!");
	return;
}

//Arithmetic.
void x64JITAdd(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitGroup1(X64ADD_REGISTER, EXT_ADD, LHS, RHS);
	return;
}

void x64JITSub(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitGroup1(X64SUB_REGISTER, EXT_SUB, LHS, RHS);
	return;
}

//imul: LHS = LHS * RHS. (Low half is the same for signed and unsigned)
void x64JITMul(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		X64_ERROR("x64JITMul needs a register on the left-hand side!");
		return;
	}

	uint8_t Wide = isWideOperation(LHS, RHS);
	uint8_t Destination = registerListToConstant(LHS->Union.Register);

	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Source = registerListToConstant(RHS->Union.Register);

		emitPrefixes(0, Wide, Destination, Source, 0);
		emitByte(X64_TWO_BYTE_ESCAPE);
		emitByte(X64IMUL_REGISTER);
		emitModRMRegister(Destination, Source);
		return;
	}

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		if (!Wide || fitsSigned32(RHS->Union.Value))
		{
			emitPrefixes(0, Wide, Destination, Destination, 0);
			emitByte(X64IMUL_IMMEDIATE32);
			emitModRMRegister(Destination, Destination);
			emitImmediate32((uint32_t)RHS->Union.Value);
			return;
		}

		uint8_t Temporary = beginTemporaryImmediate(Destination, RHS->Union.Value);

		emitPrefixes(0, Wide, Destination, Temporary, 0);
		emitByte(X64_TWO_BYTE_ESCAPE);
		emitByte(X64IMUL_REGISTER);
		emitModRMRegister(Destination, Temporary);

		emitPop(Temporary);
		return;
	}

	X64_ERROR("No suitable operand types for x64JITMul!");
	return;
}

//Signed division. idiv needs the dividend in rdx:rax, so rax/rdx are saved around it
//unless they hold the result. Leaves the quotient (or remainder) in LHS.
static void emitDivision(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS, uint8_t wantRemainder)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER || (RHS->Type != ASSEMBLER_TYPE_REGISTER && RHS->Type != ASSEMBLER_TYPE_IMMEDIATE))
	{
		X64_ERROR("No suitable operand types for division!");
		return;
	}

	//8/16-bit division uses ah:al, so anything below 64 bits is done at 32 bits.
	uint8_t Wide = isWideOperation(LHS, RHS);
	uint8_t Dividend = registerListToConstant(LHS->Union.Register);

	uint8_t Divisor = 0;
	uint8_t useTemporary = 1;

	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		Divisor = registerListToConstant(RHS->Union.Register);
		useTemporary = (Divisor == X64_RAX || Divisor == X64_RDX);
	}

	uint8_t saveRAX = (Dividend != X64_RAX);
	uint8_t saveRDX = (Dividend != X64_RDX);

	if (saveRDX) emitPush(X64_RDX);
	if (saveRAX) emitPush(X64_RAX);

	//Copy the divisor somewhere idiv won't overwrite. Done before rax is replaced.
	uint8_t Temporary = 0;
	if (useTemporary)
	{
		Temporary = pickTemporary(Dividend, Dividend);
		emitPush(Temporary);

		if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE) emitMoveImmediate(Temporary, RHS->Union.Value);
		else emitMoveRegister(1, Temporary, Divisor);

		Divisor = Temporary;
	}

	if (Dividend != X64_RAX) emitMoveRegister(1, X64_RAX, Dividend);

	//cqo / cdq: sign-extend rax into rdx.
	emitPrefixes(0, Wide, 0, 0, 0);
	emitByte(X64CQO);

	//idiv Divisor
	emitPrefixes(0, Wide, 0, Divisor, 0);
	emitByte(X64GROUP3);
	emitModRMRegister(EXT_IDIV, Divisor);

	if (useTemporary) emitPop(Temporary);

	uint8_t Result = wantRemainder ? X64_RDX : X64_RAX;
	if (Dividend != Result) emitMoveRegister(Wide, Dividend, Result);

	if (saveRAX) emitPop(X64_RAX);
	if (saveRDX) emitPop(X64_RDX);
	return;
}

void x64JITDiv(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitDivision(LHS, RHS, 0);
	return;
}

void x64JITMod(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitDivision(LHS, RHS, 1);
	return;
}

//Bitwise arithmetic.
void x64JITOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitGroup1(X64OR_REGISTER, EXT_OR, LHS, RHS);
	return;
}

void x64JITXOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitGroup1(X64XOR_REGISTER, EXT_XOR, LHS, RHS);
	return;
}

void x64JITAND(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitGroup1(X64AND_REGISTER, EXT_AND, LHS, RHS);
	return;
}

//LHS = ~RHS
void x64JITNOT(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		X64_ERROR("x64JITNOT needs a register on the left-hand side!");
		return;
	}

	uint8_t Wide = isWideOperation(LHS, RHS);
	uint8_t Destination = registerListToConstant(LHS->Union.Register);

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		size_t Value = ~RHS->Union.Value;
		if (!Wide) Value &= 0xFFFFFFFF;

		emitMoveImmediate(Destination, Value);
		return;
	}

	if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Source = registerListToConstant(RHS->Union.Register);
		if (Source != Destination) emitMoveRegister(Wide, Destination, Source);

		emitPrefixes(0, Wide, 0, Destination, 0);
		emitByte(X64GROUP3);
		emitModRMRegister(EXT_NOT, Destination);
		return;
	}

	X64_ERROR("No suitable operand types for x64JITNOT!");
	return;
}

//Shifts: immediate count, or a register count (which x86 requires in cl).
static void emitShift(uint8_t Extension, AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		X64_ERROR("Shifts need a register on the left-hand side!");
		return;
	}

	uint8_t Wide = isWideOperation(LHS, RHS);
	uint8_t Destination = registerListToConstant(LHS->Union.Register);

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		emitPrefixes(0, Wide, 0, Destination, 0);
		emitByte(X64SHIFT_IMMEDIATE8);
		emitModRMRegister(Extension, Destination);
		emitByte((uint8_t)(RHS->Union.Value & (Wide ? 63 : 31)));
		return;
	}

	if (RHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		X64_ERROR("No suitable operand types for shift!");
		return;
	}

	uint8_t Count = registerListToConstant(RHS->Union.Register);

	if (Count == X64_RCX)
	{
		emitPrefixes(0, Wide, 0, Destination, 0);
		emitByte(X64SHIFT_CL);
		emitModRMRegister(Extension, Destination);
		return;
	}

	//Value lives in rcx: swap it with the count, shift, swap back.
	if (Destination == X64_RCX)
	{
		emitPrefixes(0, 1, Count, X64_RCX, 0);
		emitByte(X64XCHG_REGISTER);
		emitModRMRegister(Count, X64_RCX);

		emitPrefixes(0, Wide, 0, Count, 0);
		emitByte(X64SHIFT_CL);
		emitModRMRegister(Extension, Count);

		emitPrefixes(0, 1, Count, X64_RCX, 0);
		emitByte(X64XCHG_REGISTER);
		emitModRMRegister(Count, X64_RCX);
		return;
	}

	emitPush(X64_RCX);
	emitMoveRegister(1, X64_RCX, Count);

	emitPrefixes(0, Wide, 0, Destination, 0);
	emitByte(X64SHIFT_CL);
	emitModRMRegister(Extension, Destination);

	emitPop(X64_RCX);
	return;
}

void x64JITSHL(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitShift(EXT_SHL, LHS, RHS);
	return;
}

//Logical shift right.
void x64JITSHR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitShift(EXT_SHR, LHS, RHS);
	return;
}

//Pointers.
//Register = rsp + Descriptor offset. (Address of a stack variable)
void x64JITReference(uint8_t Register, AssemblerDescriptor* Descriptor)
{
	uint8_t Destination = registerListToConstant(Register);

	emitPrefixes(0, 1, Destination, X64_RSP, 0);
	emitByte(X64LEA);
	emitModRMStack(Destination, (uint32_t)Descriptor->Union.Value);
	return;
}

//*(pointer stored at rsp + Descriptor offset) = Register, using Descriptor's size.
void x64JITDereference(uint8_t Register, AssemblerDescriptor* Descriptor)
{
	uint8_t Source = registerListToConstant(Register);
	uint8_t Pointer = pickTemporary(Source, Source);

	emitPush(Pointer);
	emitLoad(Pointer, 3, (uint32_t)Descriptor->Union.Value + X64_PUSH_SIZE);
	emitStore(Source, normaliseSize(Descriptor->RegisterSize), Pointer, 0);
	emitPop(Pointer);
	return;
}

//Functions.
void x64JITCall(uint32_t FunctionSignature)
{
	int32_t Displacement = (int32_t)(Functions[FunctionSignature].Location - (_wendigoAssemblerTextBufferLength + X64_CALL_SIZE));

	emitByte(X64CALL_REL32);
	emitImmediate32((uint32_t)Displacement);
	return;
}

//Closes the frame opened by x64JITPush(REGISTER_STACKPOINTER) and returns.
void x64JITReturn(void)
{
	emitByte(X64LEAVE);
	emitByte(X64RETURN_NEAR);
	return;
}

//Arith calls Push(REGISTER_STACKPOINTER) once on function entry to save the caller's frame.
//On x64 that is "push rbp; mov rbp, rsp", which x64JITReturn's "leave" undoes.
//Pushes are always 64-bit in long mode, so RegisterSize is ignored.
void x64JITPush(uint8_t Register, uint8_t RegisterSize)
{
	if (Register == REGISTER_STACKPOINTER)
	{
		emitPush(X64_RBP);
		emitMoveRegister(1, X64_RBP, X64_RSP);
		return;
	}

	emitPush(registerListToConstant(Register));
	return;
}

void x64JITPop(uint8_t Register, uint8_t RegisterSize)
{
	//Frame close, the counterpart of x64JITPush(REGISTER_STACKPOINTER).
	if (Register == REGISTER_STACKPOINTER)
	{
		emitByte(X64LEAVE);
		return;
	}

	emitPop(registerListToConstant(Register));
	return;
}

//Conditionals.
//Sets flags from LHS - RHS.
void x64JITCMP(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitGroup1(X64CMP_REGISTER, EXT_CMP, LHS, RHS);
	return;
}

//jcc rel32 to Location. Always 6 bytes, the size of the hole Arith reserves.
static void emitConditionalJump(uint8_t Condition, uint32_t Location)
{
	int32_t Displacement = (int32_t)(Location - (_wendigoAssemblerTextBufferLength + X64_JCC_SIZE));

	emitByte(X64_TWO_BYTE_ESCAPE);
	emitByte(X64JCC_REL32 | Condition);
	emitImmediate32((uint32_t)Displacement);
	return;
}

void x64JITJEQ(uint32_t Location)
{
	emitConditionalJump(X64CONDITION_EQ, Location);
	return;
}

void x64JITJNE(uint32_t Location)
{
	emitConditionalJump(X64CONDITION_NE, Location);
	return;
}

void x64JITJLT(uint32_t Location)
{
	emitConditionalJump(X64CONDITION_LT, Location);
	return;
}

void x64JITJGT(uint32_t Location)
{
	emitConditionalJump(X64CONDITION_GT, Location);
	return;
}
