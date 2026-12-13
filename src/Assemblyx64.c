#include "Assemblyx64.h"

/*
	x86-64 and x86 (32-bit) backend. Both use the same encoder; x86 mode never emits a REX
	prefix and works at 32 bits.

	Register mapping (abstract -> hardware):
		                    x86-64              x86
		PRIMARY             rax                 eax     (expression result, return value)
		SECONDARY           r10                 ecx
		CONDITIONAL         r11                 edx
		STACKPOINTER        rsp                 esp
		STACKBASEPOINTER    rbp                 ebp     (frame pointer)
		ARGUMENT_0..5       rdi rsi rdx rcx r8 r9 (System V)
		ARGUMENT_0..3       rcx rdx r8 r9 (Windows, with 32 bytes of shadow space)
		                                        none    (cdecl: everything on the stack)

	Scratch registers are pushed and popped around the instruction that needs them, so
	every other register keeps its value.

	Operand sizes: RegisterSize is 0..3 (8, 16, 32 or 64 bit). Loads extend to the
	destination's width, signed or unsigned. Constants are 32-bit; in a 64-bit operation an
	isSigned constant is sign-extended, otherwise zero-extended (via a scratch register when
	an imm32 field would sign-extend it wrongly).

	Fixed sizes: "add/sub sp, imm32" is 7 bytes (x86: 6), jcc rel32 6, jmp rel32 5.
	Bytes go straight into the text buffer: the big-endian flag only applies to ARM.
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

#define MODRM_RM_SIB			0b100
#define MODRM_RM_RIPRELATIVE	0b101
#define SIB_BASE_RSP			0x24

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
#define X64MOVSXD					0x63

#define X64MOVE_REGISTER_TO_RM8		0x88
#define X64MOVE_REGISTER_TO_RM		0x89
#define X64MOVE_RM_TO_REGISTER		0x8B
#define X64LEA						0x8D
#define X64NOP						0x90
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
#define X64MOVSX_BYTE				0xBE
#define X64MOVSX_WORD				0xBF
#define X64JCC_REL32				0x80

//Function.
#define X64CALL_REL32				0xE8
#define X64JMP_REL32				0xE9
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
#define EXT_DIV		6
#define EXT_IDIV	7

#define EXT_SHL		4
#define EXT_SHR		5
#define EXT_SAR		7

#define EXT_MOV		0

//Condition codes (jcc low nibble).
#define X64CONDITION_B	0x2
#define X64CONDITION_AE	0x3
#define X64CONDITION_EQ	0x4
#define X64CONDITION_NE	0x5
#define X64CONDITION_BE	0x6
#define X64CONDITION_A	0x7
#define X64CONDITION_LT	0xC
#define X64CONDITION_GE	0xD
#define X64CONDITION_LE	0xE
#define X64CONDITION_GT	0xF

#define X64_JCC_SIZE	6
#define X64_JMP_SIZE	5
#define X64_CALL_SIZE	5

//x86 (32-bit) mode.
static uint8_t Legacy = 0;

//Bytes a push moves the stack by.
#define PUSH_SIZE	(Legacy ? 4 : 8)

//Width of registers when nothing narrower is wanted: 64-bit, or 32-bit on x86.
#define NATIVE_WIDE	(!Legacy)

//Set when an operand cannot be encoded or the text buffer is full. Every public function
//returns it (and clears it), so Arith sees a non-zero result instead of the process exiting.
static uint8_t _x64Failed = 0;

static uint8_t takeStatus(void)
{
	uint8_t Status = _x64Failed;
	_x64Failed = 0;
	return Status;
}

#ifdef WENDIGO_FREESTANDING
	#define X64_ERROR(MESSAGE)	{ _x64Failed = 1; }
#else
	#define X64_ERROR(MESSAGE)	{ _x64Failed = 1; printf("x86: " MESSAGE "\n"); }
#endif

//Emission.
static void emitByte(uint8_t Byte)
{
	if (_wendigoAssemblerTextBufferLength >= _wendigoAssemblerTextBufferMaxLength)
	{
		_x64Failed = 1;
		return;
	}

	_wendigoAssemblerTextBuffer[_wendigoAssemblerTextBufferLength++] = (char)Byte;
}

static void emitImmediate32(uint32_t Value)
{
	for (uint8_t x = 0; x < 4; x++)
		emitByte((uint8_t)(Value >> (8 * x)));
}

static void writeImmediate32(uint32_t Location, uint32_t Value)
{
	for (uint8_t x = 0; x < 4; x++)
		_wendigoAssemblerTextBuffer[Location + x] = (int8_t)(Value >> (8 * x));
}

//Registers.
static uint8_t registerListToConstant(uint8_t Register)
{
	if (Legacy)
	{
		switch (Register)
		{
			case REGISTER_GENERIC_PRIMARY:		return X64_RAX;
			case REGISTER_GENERIC_SECONDARY:	return X64_RCX;
			case REGISTER_CONDITIONAL:			return X64_RDX;
			case REGISTER_STACKPOINTER:			return X64_RSP;
			case REGISTER_STACKBASEPOINTER:		return X64_RBP;
		}

		X64_ERROR("Register has no x86 mapping!");
		return X64_RAX;
	}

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
		case REGISTER_ARGUMENT_4:			return X64_R8;
		case REGISTER_ARGUMENT_5:			return X64_R9;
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
//RegisterSize should be 0..3. Anything else is treated as the widest size. x86 has no
//64-bit registers, so 64-bit operations run at 32 bits.
static uint8_t normaliseSize(uint8_t RegisterSize)
{
	if (RegisterSize > 3) RegisterSize = 3;
	if (Legacy && RegisterSize == 3) return 2;
	return RegisterSize;
}

static uint8_t isWide(AssemblerDescriptor* Descriptor)
{
	return normaliseSize(Descriptor->RegisterSize) == 3;
}

static uint8_t isWideOperation(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (isWide(LHS)) return 1;
	if (RHS && RHS->Type == ASSEMBLER_TYPE_REGISTER && isWide(RHS)) return 1;
	return 0;
}

//Can a 32-bit constant be used as an imm32 field of this operation? In a 64-bit operation
//the CPU sign-extends it, which is only right for signed constants or values below 2^31.
static uint8_t immediateFits(uint8_t Wide, AssemblerDescriptor* Immediate)
{
	return !Wide || Immediate->isSigned || Immediate->Union.Value <= 0x7FFFFFFF;
}

//Instruction parts.
static void emitPrefixes(uint8_t OperandSize16, uint8_t Wide, uint8_t Reg, uint8_t Rm, uint8_t ForceREX)
{
	if (OperandSize16) emitByte(X64_OPERAND_SIZE_PREFIX);

	uint8_t REXPrefix = REX_BASE;
	if (Wide) REXPrefix |= REX_W;
	if (Reg & 0b1000) REXPrefix |= REX_R;
	if (Rm & 0b1000) REXPrefix |= REX_B;

	if (REXPrefix == REX_BASE && !ForceREX) return;

	if (Legacy)
	{
		X64_ERROR("Operand needs a 64-bit register!");
		return;
	}

	emitByte(REXPrefix);
}

static void emitModRMRegister(uint8_t Reg, uint8_t Rm)
{
	emitByte((uint8_t)((MOD_REGISTER << 6) | ((Reg & 0b111) << 3) | (Rm & 0b111)));
}

//[Base + Displacement] for any base register.
static void emitModRMMemory(uint8_t Reg, uint8_t Base, int32_t Displacement)
{
	uint8_t Mod = MOD_DISP32;

	//rbp/r13 have no displacement-free form.
	if (!Displacement && (Base & 0b111) != X64_RBP) Mod = MOD_INDIRECT;
	else if (Displacement >= -128 && Displacement <= 127) Mod = MOD_DISP8;

	//rsp/r12 need a SIB byte.
	uint8_t isSIB = ((Base & 0b111) == X64_RSP);

	emitByte((uint8_t)((Mod << 6) | ((Reg & 0b111) << 3) | (isSIB ? MODRM_RM_SIB : (Base & 0b111))));
	if (isSIB) emitByte(SIB_BASE_RSP);

	if (Mod == MOD_DISP8) emitByte((uint8_t)Displacement);
	else if (Mod == MOD_DISP32) emitImmediate32((uint32_t)Displacement);
}

//Common instructions.
static void emitMoveRegister(uint8_t Wide, uint8_t Destination, uint8_t Source)
{
	emitPrefixes(0, Wide, Source, Destination, 0);
	emitByte(X64MOVE_REGISTER_TO_RM);
	emitModRMRegister(Source, Destination);
}

//Writes the whole register. In a 64-bit destination, the constant is sign-extended when
//isSigned and zero-extended otherwise.
static void emitMoveImmediate(uint8_t Destination, uint32_t Value, uint8_t Wide, uint8_t isSigned)
{
	//mov r/m64, imm32 sign-extends.
	if (Wide && isSigned && Value > 0x7FFFFFFF)
	{
		emitPrefixes(0, 1, 0, Destination, 0);
		emitByte(X64MOVE_IMMEDIATE_TO_RM);
		emitModRMRegister(EXT_MOV, Destination);
		emitImmediate32(Value);
		return;
	}

	//mov r32, imm32 zero-extends into the upper half.
	emitPrefixes(0, 0, 0, Destination, 0);
	emitByte(X64MOVE_IMMEDIATE_TO_REGISTER + (Destination & 0b111));
	emitImmediate32(Value);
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

//Load Size bytes from [Base + Displacement] into Destination, extended to Wide (64-bit)
//or 32-bit, sign- or zero-extending.
static void emitLoad(uint8_t Destination, uint8_t Size, uint8_t isSigned, uint8_t Wide, uint8_t Base, int32_t Displacement)
{
	switch (Size)
	{
		case 0:
		case 1:
			emitPrefixes(0, Wide && isSigned, Destination, Base, 0);
			emitByte(X64_TWO_BYTE_ESCAPE);
			if (isSigned) emitByte(Size ? X64MOVSX_WORD : X64MOVSX_BYTE);
			else emitByte(Size ? X64MOVZX_WORD : X64MOVZX_BYTE);
			break;

		//movsxd for a signed 32-bit value into 64 bits; mov r32 zero-extends.
		case 2:
			if (Wide && isSigned)
			{
				emitPrefixes(0, 1, Destination, Base, 0);
				emitByte(X64MOVSXD);
				break;
			}

			emitPrefixes(0, 0, Destination, Base, 0);
			emitByte(X64MOVE_RM_TO_REGISTER);
			break;

		default:
			emitPrefixes(0, 1, Destination, Base, 0);
			emitByte(X64MOVE_RM_TO_REGISTER);
			break;
	}

	emitModRMMemory(Destination, Base, Displacement);
}

//Store the low Size bytes of Source to [Base + Displacement].
static void emitStore(uint8_t Source, uint8_t Size, uint8_t Base, int32_t Displacement)
{
	//spl/bpl/sil/dil only exist with a REX prefix. (x86 has no byte form of them at all)
	uint8_t NeedsREX = (Size == 0 && Source >= X64_RSP && Source <= X64_RDI);

	emitPrefixes(Size == 1, Size == 3, Source, Base, NeedsREX);
	emitByte(Size == 0 ? X64MOVE_REGISTER_TO_RM8 : X64MOVE_REGISTER_TO_RM);
	emitModRMMemory(Source, Base, Displacement);
}

//Sign/zero-extends the low FromSize bytes of Source into Destination at Wide.
static void emitExtend(uint8_t Destination, uint8_t Source, uint8_t FromSize, uint8_t isSigned, uint8_t Wide)
{
	switch (FromSize)
	{
		case 0:
		case 1:
		{
			uint8_t NeedsREX = (FromSize == 0 && Source >= X64_RSP && Source <= X64_RDI);
			emitPrefixes(0, Wide && isSigned, Destination, Source, NeedsREX);
			emitByte(X64_TWO_BYTE_ESCAPE);
			if (isSigned) emitByte(FromSize ? X64MOVSX_WORD : X64MOVSX_BYTE);
			else emitByte(FromSize ? X64MOVZX_WORD : X64MOVZX_BYTE);
			emitModRMRegister(Destination, Source);
			return;
		}

		case 2:
			if (Wide && isSigned)
			{
				emitPrefixes(0, 1, Destination, Source, 0);
				emitByte(X64MOVSXD);
				emitModRMRegister(Destination, Source);
				return;
			}

			emitMoveRegister(0, Destination, Source);
			return;
	}

	emitMoveRegister(Wide, Destination, Source);
}

//Saves a scratch register on the stack. Choose one that is neither operand, and never rax/rdx (division).
static uint8_t pickTemporary(uint8_t AvoidA, uint8_t AvoidB)
{
	const uint8_t Candidates[] = { X64_RCX, X64_RBX, X64_RSI, X64_RDI };

	for (uint8_t x = 0; x < sizeof(Candidates); x++)
		if (Candidates[x] != AvoidA && Candidates[x] != AvoidB) return Candidates[x];

	return X64_RDI;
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
		//Always imm32, so stack adjustments fit the fixed-size hole.
		if (immediateFits(Wide, RHS))
		{
			emitPrefixes(0, Wide, 0, Destination, 0);
			emitByte(X64GROUP1_IMMEDIATE32);
			emitModRMRegister(Extension, Destination);
			emitImmediate32(RHS->Union.Value);
			return;
		}

		//Zero-extended constant >= 2^31 in a 64-bit operation: through a scratch register.
		uint8_t Temporary = pickTemporary(Destination, Destination);
		emitPush(Temporary);
		emitMoveImmediate(Temporary, RHS->Union.Value, 0, 0);

		emitPrefixes(0, Wide, Temporary, Destination, 0);
		emitByte(RegisterOpcode);
		emitModRMRegister(Temporary, Destination);

		emitPop(Temporary);
		return;
	}

	X64_ERROR("No suitable operand types for arithmetic!");
	return;
}

uint8_t x64JITMove(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Destination = registerListToConstant(LHS->Union.Register);
		uint8_t Wide = isWide(LHS);

		switch (RHS->Type)
		{
			//mov reg, reg (extending when the source is narrower)
			case ASSEMBLER_TYPE_REGISTER:
			{
				uint8_t Source = registerListToConstant(RHS->Union.Register);
				uint8_t SourceSize = normaliseSize(RHS->RegisterSize);
				uint8_t DestinationSize = normaliseSize(LHS->RegisterSize);

				if (SourceSize < DestinationSize) emitExtend(Destination, Source, SourceSize, RHS->isSigned, Wide);
				else if (Destination != Source || DestinationSize == 2) emitMoveRegister(Wide, Destination, Source);
				return takeStatus();
			}

			//mov reg, imm
			case ASSEMBLER_TYPE_IMMEDIATE:
				emitMoveImmediate(Destination, RHS->Union.Value, Wide, RHS->isSigned);
				return takeStatus();

			//mov reg, [rsp + offset]
			case ASSEMBLER_TYPE_VARIABLE:
				emitLoad(Destination, normaliseSize(RHS->RegisterSize), RHS->isSigned, Wide, X64_RSP, (int32_t)RHS->Union.Value);
				return takeStatus();

			//mov reg, [rbp + offset]: incoming stack argument.
			case ASSEMBLER_TYPE_ARGUMENT:
				emitLoad(Destination, normaliseSize(RHS->RegisterSize), RHS->isSigned, Wide, X64_RBP, (int32_t)RHS->Union.Value);
				return takeStatus();
		}
	}
	else if (LHS->Type == ASSEMBLER_TYPE_VARIABLE)
	{
		uint8_t Size = normaliseSize(LHS->RegisterSize);
		int32_t Displacement = (int32_t)LHS->Union.Value;

		//mov [rsp + offset], reg
		if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
		{
			emitStore(registerListToConstant(RHS->Union.Register), Size, X64_RSP, Displacement);
			return takeStatus();
		}

		//mov [rsp + offset], imm
		if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
		{
			if (Size == 3 && !immediateFits(1, RHS))
			{
				uint8_t Temporary = pickTemporary(X64_RSP, X64_RSP);
				emitPush(Temporary);
				emitMoveImmediate(Temporary, RHS->Union.Value, 0, 0);
				emitStore(Temporary, Size, X64_RSP, Displacement + PUSH_SIZE);
				emitPop(Temporary);
				return takeStatus();
			}

			emitPrefixes(Size == 1, Size == 3, 0, X64_RSP, 0);
			emitByte(Size == 0 ? X64MOVE_IMMEDIATE_TO_RM8 : X64MOVE_IMMEDIATE_TO_RM);
			emitModRMMemory(EXT_MOV, X64_RSP, Displacement);

			if (Size == 0) emitByte((uint8_t)RHS->Union.Value);
			else if (Size == 1)
			{
				emitByte((uint8_t)RHS->Union.Value);
				emitByte((uint8_t)(RHS->Union.Value >> 8));
			}
			else emitImmediate32(RHS->Union.Value);
			return takeStatus();
		}
	}

	X64_ERROR("No suitable operand types for x64JITMove!");
	return takeStatus();
}

//Arithmetic.
uint8_t x64JITAdd(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitGroup1(X64ADD_REGISTER, EXT_ADD, LHS, RHS);
	return takeStatus();
}

uint8_t x64JITSub(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitGroup1(X64SUB_REGISTER, EXT_SUB, LHS, RHS);
	return takeStatus();
}

//imul: LHS = LHS * RHS. (Low half is the same for signed and unsigned)
uint8_t x64JITMul(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		X64_ERROR("x64JITMul needs a register on the left-hand side!");
		return takeStatus();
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
		return takeStatus();
	}

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
	{
		if (immediateFits(Wide, RHS))
		{
			emitPrefixes(0, Wide, Destination, Destination, 0);
			emitByte(X64IMUL_IMMEDIATE32);
			emitModRMRegister(Destination, Destination);
			emitImmediate32(RHS->Union.Value);
			return takeStatus();
		}

		uint8_t Temporary = pickTemporary(Destination, Destination);
		emitPush(Temporary);
		emitMoveImmediate(Temporary, RHS->Union.Value, 0, 0);

		emitPrefixes(0, Wide, Destination, Temporary, 0);
		emitByte(X64_TWO_BYTE_ESCAPE);
		emitByte(X64IMUL_REGISTER);
		emitModRMRegister(Destination, Temporary);

		emitPop(Temporary);
		return takeStatus();
	}

	X64_ERROR("No suitable operand types for x64JITMul!");
	return takeStatus();
}

//idiv/div need the dividend in rdx:rax, so rax/rdx are saved around it unless they hold
//the result. Leaves the quotient (or remainder) in LHS. Signed when LHS->isSigned.
static void emitDivision(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS, uint8_t wantRemainder)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER || (RHS->Type != ASSEMBLER_TYPE_REGISTER && RHS->Type != ASSEMBLER_TYPE_IMMEDIATE))
	{
		X64_ERROR("No suitable operand types for division!");
		return;
	}

	//8/16-bit division uses ah:al, so anything below 64 bits is done at 32 bits.
	uint8_t Wide = isWideOperation(LHS, RHS);
	uint8_t isSigned = LHS->isSigned;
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

	//Copy the divisor somewhere div won't overwrite. Done before rax is replaced.
	uint8_t Temporary = 0;
	if (useTemporary)
	{
		Temporary = pickTemporary(Dividend, Dividend);
		emitPush(Temporary);

		if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE) emitMoveImmediate(Temporary, RHS->Union.Value, Wide, RHS->isSigned);
		else emitMoveRegister(NATIVE_WIDE, Temporary, Divisor);

		Divisor = Temporary;
	}

	if (Dividend != X64_RAX) emitMoveRegister(NATIVE_WIDE, X64_RAX, Dividend);

	if (isSigned)
	{
		//cqo / cdq: sign-extend rax into rdx.
		emitPrefixes(0, Wide, 0, 0, 0);
		emitByte(X64CQO);
	}
	else
	{
		//xor edx, edx
		emitByte(X64XOR_REGISTER);
		emitModRMRegister(X64_RDX, X64_RDX);
	}

	//idiv / div Divisor
	emitPrefixes(0, Wide, 0, Divisor, 0);
	emitByte(X64GROUP3);
	emitModRMRegister(isSigned ? EXT_IDIV : EXT_DIV, Divisor);

	if (useTemporary) emitPop(Temporary);

	uint8_t Result = wantRemainder ? X64_RDX : X64_RAX;
	if (Dividend != Result) emitMoveRegister(Wide, Dividend, Result);

	if (saveRAX) emitPop(X64_RAX);
	if (saveRDX) emitPop(X64_RDX);
	return;
}

uint8_t x64JITDiv(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitDivision(LHS, RHS, 0);
	return takeStatus();
}

uint8_t x64JITMod(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitDivision(LHS, RHS, 1);
	return takeStatus();
}

//Bitwise arithmetic.
uint8_t x64JITOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitGroup1(X64OR_REGISTER, EXT_OR, LHS, RHS);
	return takeStatus();
}

uint8_t x64JITXOR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitGroup1(X64XOR_REGISTER, EXT_XOR, LHS, RHS);
	return takeStatus();
}

uint8_t x64JITAND(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitGroup1(X64AND_REGISTER, EXT_AND, LHS, RHS);
	return takeStatus();
}

//LHS = ~RHS
uint8_t x64JITNOT(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		X64_ERROR("x64JITNOT needs a register on the left-hand side!");
		return takeStatus();
	}

	uint8_t Wide = isWideOperation(LHS, RHS);
	uint8_t Destination = registerListToConstant(LHS->Union.Register);

	if (RHS->Type == ASSEMBLER_TYPE_IMMEDIATE) emitMoveImmediate(Destination, RHS->Union.Value, Wide, RHS->isSigned);
	else if (RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		uint8_t Source = registerListToConstant(RHS->Union.Register);
		if (Source != Destination) emitMoveRegister(Wide, Destination, Source);
	}
	else
	{
		X64_ERROR("No suitable operand types for x64JITNOT!");
		return takeStatus();
	}

	emitPrefixes(0, Wide, 0, Destination, 0);
	emitByte(X64GROUP3);
	emitModRMRegister(EXT_NOT, Destination);
	return takeStatus();
}

//Shifts: immediate count, or a register count (which x86 requires in cl).
static void emitShift(uint8_t Extension, AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	if (LHS->Type != ASSEMBLER_TYPE_REGISTER)
	{
		X64_ERROR("Shifts need a register on the left-hand side!");
		return;
	}

	uint8_t Wide = isWide(LHS);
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
		emitPrefixes(0, NATIVE_WIDE, Count, X64_RCX, 0);
		emitByte(X64XCHG_REGISTER);
		emitModRMRegister(Count, X64_RCX);

		emitPrefixes(0, Wide, 0, Count, 0);
		emitByte(X64SHIFT_CL);
		emitModRMRegister(Extension, Count);

		emitPrefixes(0, NATIVE_WIDE, Count, X64_RCX, 0);
		emitByte(X64XCHG_REGISTER);
		emitModRMRegister(Count, X64_RCX);
		return;
	}

	emitPush(X64_RCX);
	emitMoveRegister(NATIVE_WIDE, X64_RCX, Count);

	emitPrefixes(0, Wide, 0, Destination, 0);
	emitByte(X64SHIFT_CL);
	emitModRMRegister(Extension, Destination);

	emitPop(X64_RCX);
	return;
}

uint8_t x64JITSHL(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitShift(EXT_SHL, LHS, RHS);
	return takeStatus();
}

//Right shift: arithmetic when signed, logical otherwise.
uint8_t x64JITSHR(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitShift(LHS->isSigned ? EXT_SAR : EXT_SHR, LHS, RHS);
	return takeStatus();
}

//Pointers.
//Register = rsp + Descriptor offset. (Address of a stack variable)
uint8_t x64JITReference(uint8_t Register, AssemblerDescriptor* Descriptor)
{
	uint8_t Destination = registerListToConstant(Register);

	emitPrefixes(0, NATIVE_WIDE, Destination, X64_RSP, 0);
	emitByte(X64LEA);
	emitModRMMemory(Destination, X64_RSP, (int32_t)Descriptor->Union.Value);
	return takeStatus();
}

uint8_t x64JITLoadIndirect(uint8_t Register, uint8_t Address, uint8_t Size, uint8_t isSigned, uint8_t Width)
{
	emitLoad(registerListToConstant(Register), normaliseSize(Size), isSigned, normaliseSize(Width) == 3, registerListToConstant(Address), 0);
	return takeStatus();
}

uint8_t x64JITStoreIndirect(uint8_t Register, uint8_t Address, uint8_t Size)
{
	emitStore(registerListToConstant(Register), normaliseSize(Size), registerListToConstant(Address), 0);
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

//x86-64: lea Register, [rip + Section + Offset] (disp32 filled in later).
//x86: mov Register, imm32 (absolute address; REL keeps the offset in the immediate).
//Destination (hardware register) = address of Section + Offset.
static void emitDataAddress(uint8_t Destination, uint8_t Section, uint32_t Offset);

uint8_t x64JITLoadAddress(uint8_t Register, uint8_t Section, uint32_t Offset)
{
	emitDataAddress(registerListToConstant(Register), Section, Offset);
	return takeStatus();
}

static void emitDataAddress(uint8_t Destination, uint8_t Section, uint32_t Offset)
{
	uint32_t Start = _wendigoAssemblerTextBufferLength;

	if (Legacy)
	{
		emitByte(X64MOVE_IMMEDIATE_TO_REGISTER + (Destination & 0b111));
		emitImmediate32(Offset);

		if (assemblerAddRelocation(Start, 1, RELOCATION_ADDRESS_ABS32, sectionTarget(Section), Offset)) _x64Failed = 1;
		return;
	}

	emitPrefixes(0, 1, Destination, 0, 0);
	emitByte(X64LEA);
	emitByte((uint8_t)((MOD_INDIRECT << 6) | ((Destination & 0b111) << 3) | MODRM_RM_RIPRELATIVE));
	emitImmediate32(0);

	uint8_t Field = (uint8_t)(_wendigoAssemblerTextBufferLength - 4 - Start);
	if (assemblerAddRelocation(Start, Field, RELOCATION_ADDRESS_PCREL32, sectionTarget(Section), Offset)) _x64Failed = 1;
}

//Functions.
//call rel32. External functions and functions not generated yet get a relocation.
/*
	Call to something outside the code: an external function or a runtime helper.
	Objects and x86 use call rel32 (x86 addresses wrap, so every target is in reach). An
	x86-64 JIT image may sit anywhere relative to the host's functions, so it loads the
	absolute address: movabs r11, imm64; call r11 (r11 is never an argument register).
*/
static void emitFarCall(uint8_t Target, uint32_t Value)
{
	uint32_t Start = _wendigoAssemblerTextBufferLength;

	if (_wendigoMainGlobalJITFlag && !Legacy)
	{
		emitByte(0x49);
		emitByte(0xB8 | (X64_R11 & 7));
		emitImmediate32(0);
		emitImmediate32(0);
		emitByte(0x41);
		emitByte(0xFF);
		emitByte(0xD0 | (X64_R11 & 7));

		if (assemblerAddRelocation(Start, 2, RELOCATION_ADDRESS_ABS64, Target, Value)) _x64Failed = 1;
		return;
	}

	emitByte(X64CALL_REL32);

	//x86 REL relocations keep the addend in place: -4 (the field is 4 bytes before
	//the next instruction).
	emitImmediate32(Legacy ? (uint32_t)-4 : 0);

	if (assemblerAddRelocation(Start, 1, RELOCATION_CALL, Target, Value)) _x64Failed = 1;
}

uint8_t x64JITCallHelper(uint32_t Helper)
{
	emitFarCall(RELOCATION_TARGET_HELPER, Helper);
	return takeStatus();
}

uint8_t x64JITCall(uint32_t FunctionSignature)
{
	FunctionDescriptor* Function = &Functions[FunctionSignature];

	//Not defined yet: a near call, re-emitted in place once the function is (arithResolveCalls).
	if (Function->isExternal || !Function->doesExist)
	{
		if (Function->isExternal)
		{
			emitFarCall(RELOCATION_TARGET_FUNCTION, FunctionSignature);
			return takeStatus();
		}

		uint32_t Start = _wendigoAssemblerTextBufferLength;
		emitByte(X64CALL_REL32);
		emitImmediate32(Legacy ? (uint32_t)-4 : 0);

		if (assemblerAddRelocation(Start, 1, RELOCATION_CALL, RELOCATION_TARGET_FUNCTION, FunctionSignature)) _x64Failed = 1;
		return takeStatus();
	}

	int32_t Displacement = (int32_t)(Function->Location - (_wendigoAssemblerTextBufferLength + X64_CALL_SIZE));

	emitByte(X64CALL_REL32);
	emitImmediate32((uint32_t)Displacement);
	return takeStatus();
}

//push rbp; mov rbp, rsp
uint8_t x64JITPrologue(void)
{
	emitPush(X64_RBP);
	emitMoveRegister(NATIVE_WIDE, X64_RBP, X64_RSP);
	return takeStatus();
}

//leave; ret
uint8_t x64JITReturn(void)
{
	emitByte(X64LEAVE);
	emitByte(X64RETURN_NEAR);
	return takeStatus();
}

//Pushes are always pointer-sized, so RegisterSize is ignored.
uint8_t x64JITPush(uint8_t Register, uint8_t RegisterSize)
{
	emitPush(registerListToConstant(Register));
	return takeStatus();
}

uint8_t x64JITPop(uint8_t Register, uint8_t RegisterSize)
{
	emitPop(registerListToConstant(Register));
	return takeStatus();
}

//Conditionals.
//Sets flags from LHS - RHS.
uint8_t x64JITCMP(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
{
	emitGroup1(X64CMP_REGISTER, EXT_CMP, LHS, RHS);
	return takeStatus();
}

static uint8_t conditionCode(uint8_t Condition)
{
	switch (Condition)
	{
		case CONDITION_EQUAL:		return X64CONDITION_EQ;
		case CONDITION_NOTEQUAL:	return X64CONDITION_NE;
		case CONDITION_LESS:		return X64CONDITION_LT;
		case CONDITION_GREATEREQ:	return X64CONDITION_GE;
		case CONDITION_GREATER:		return X64CONDITION_GT;
		case CONDITION_LESSEQ:		return X64CONDITION_LE;
		case CONDITION_LOWER:		return X64CONDITION_B;
		case CONDITION_HIGHERSAME:	return X64CONDITION_AE;
		case CONDITION_HIGHER:		return X64CONDITION_A;
		case CONDITION_LOWERSAME:	return X64CONDITION_BE;
	}

	return 0xFF;
}

//jmp rel32 (5 bytes) or jcc rel32 (6 bytes) to Location.
uint8_t x64JITBranch(uint8_t Condition, uint32_t Location)
{
	if (Condition == CONDITION_ALWAYS)
	{
		int32_t Displacement = (int32_t)(Location - (_wendigoAssemblerTextBufferLength + X64_JMP_SIZE));
		emitByte(X64JMP_REL32);
		emitImmediate32((uint32_t)Displacement);
		return takeStatus();
	}

	uint8_t Code = conditionCode(Condition);
	if (Code == 0xFF)
	{
		X64_ERROR("Unknown branch condition!");
		return takeStatus();
	}

	int32_t Displacement = (int32_t)(Location - (_wendigoAssemblerTextBufferLength + X64_JCC_SIZE));
	emitByte(X64_TWO_BYTE_ESCAPE);
	emitByte(X64JCC_REL32 | Code);
	emitImmediate32((uint32_t)Displacement);
	return takeStatus();
}

uint8_t x64JITNop(uint32_t Bytes)
{
	for (uint32_t x = 0; x < Bytes; x++) emitByte(X64NOP);
	return takeStatus();
}

//JIT: fills in a relocation now that the final addresses are known.
/*
	YIELD routines (see Assembler.h). Layout, so that every jump goes back to a known place:

		Continue:	mov rsp, rax				(the program's saved stack)
		Restore:	pop callee-saved; ret		(host: return from resume; program: back after YIELD)
		Switch:		rcx = context; context.Block = rax; context.Continue = [rsp]; push callee-saved;
					context.ProgramStack = rsp; rsp = context.HostStack; eax = 1; jmp Restore
		Resume:		push callee-saved; slot = context; context.HostStack = rsp;
					if (context.ProgramStack) { rax = it; jmp Continue }
					rsp = context.StackTop; call context.Entry
					context.Result = rax; Finished = 1; ProgramStack = 0;
					rsp = context.HostStack; eax = 0; jmp Restore

	Callee-saved: rbp rbx r12-r15 (System V; Windows adds rdi rsi), x86 ebp ebx esi edi.
	Floating point callee-saved registers (xmm6-15 on Windows) are never used by the
	program's own code, so they hold the host's values throughout.
*/
static uint32_t YieldSwitch = 0;

static const uint8_t* savedRegisters(uint8_t* Count)
{
	static const uint8_t X86[] = { X64_RBP, X64_RBX, X64_RSI, X64_RDI };
#ifdef _WIN32
	static const uint8_t X64[] = { X64_RBP, X64_RBX, X64_RSI, X64_RDI, 12, 13, 14, 15 };
#else
	static const uint8_t X64[] = { X64_RBP, X64_RBX, 12, 13, 14, 15 };
#endif
	*Count = Legacy ? sizeof X86 : sizeof X64;
	return Legacy ? X86 : X64;
}

static void pushSaved(void)
{
	uint8_t Count = 0;
	const uint8_t* Registers = savedRegisters(&Count);
	for (uint8_t x = 0; x < Count; x++) emitPush(Registers[x]);
}

static void popSaved(void)
{
	uint8_t Count = 0;
	const uint8_t* Registers = savedRegisters(&Count);
	for (uint8_t x = Count; x > 0; x--) emitPop(Registers[x - 1]);
}

static void loadWord(uint8_t Destination, uint8_t Base, uint32_t Word)
{
	uint32_t Size = Legacy ? 4 : 8;
	emitLoad(Destination, Legacy ? 2 : 3, 0, !Legacy, Base, (int32_t)(Word * Size));
}

static void storeWord(uint8_t Source, uint8_t Base, uint32_t Word)
{
	uint32_t Size = Legacy ? 4 : 8;
	emitStore(Source, Legacy ? 2 : 3, Base, (int32_t)(Word * Size));
}

uint8_t x64JITYieldRuntime(uint32_t ContextSlot, uint32_t* ResumeLocation)
{
	uint8_t Wide = !Legacy;

	uint32_t Continue = _wendigoAssemblerTextBufferLength;
	emitMoveRegister(Wide, X64_RSP, X64_RAX);

	uint32_t Restore = _wendigoAssemblerTextBufferLength;
	popSaved();
	emitByte(X64RETURN_NEAR);

	//Switch: from YIELD, block in rax.
	YieldSwitch = _wendigoAssemblerTextBufferLength;
	emitDataAddress(X64_RCX, SECTION_BSS, ContextSlot);
	loadWord(X64_RCX, X64_RCX, 0);
	storeWord(X64_RAX, X64_RCX, CONTEXT_BLOCK);
	loadWord(X64_RDX, X64_RSP, 0);
	storeWord(X64_RDX, X64_RCX, CONTEXT_CONTINUE);
	pushSaved();
	storeWord(X64_RSP, X64_RCX, CONTEXT_PROGRAM_STACK);
	loadWord(X64_RSP, X64_RCX, CONTEXT_HOST_STACK);
	emitMoveImmediate(X64_RAX, 1, 0, 0);
	x64JITBranch(CONDITION_ALWAYS, Restore);

	//Resume(context): System V rdi, Windows rcx, x86 on the stack.
	*ResumeLocation = _wendigoAssemblerTextBufferLength;
	pushSaved();

	uint8_t Context = X64_RDI;
#ifdef _WIN32
	Context = X64_RCX;
#endif
	if (Legacy)
	{
		uint8_t Count = 0;
		savedRegisters(&Count);
		Context = X64_RCX;
		emitLoad(X64_RCX, 2, 0, 0, X64_RSP, 4 * Count + 4);
	}

	emitDataAddress(X64_RAX, SECTION_BSS, ContextSlot);
	storeWord(Context, X64_RAX, 0);
	storeWord(X64_RSP, Context, CONTEXT_HOST_STACK);

	//Paused: back to where it yielded.
	loadWord(X64_RAX, Context, CONTEXT_PROGRAM_STACK);
	emitPrefixes(0, Wide, X64_RAX, X64_RAX, 0);
	emitByte(0x85);
	emitModRMRegister(X64_RAX, X64_RAX);
	x64JITBranch(CONDITION_NOTEQUAL, Continue);

	//First time: the entry function on the program's stack.
	loadWord(X64_RSP, Context, CONTEXT_STACK_TOP);
	if (assemblerABI.ShadowSpace)
	{
		emitPrefixes(0, 1, 0, X64_RSP, 0);
		emitByte(0x83);
		emitModRMRegister(5, X64_RSP);
		emitByte((uint8_t)assemblerABI.ShadowSpace);
	}

	emitPrefixes(0, 0, 0, Context, 0);
	emitByte(0xFF);
	emitModRMMemory(2, Context, (int32_t)(CONTEXT_ENTRY * (Legacy ? 4 : 8)));

	//It returned: record the result and finish.
	emitMoveRegister(Wide, X64_RDX, X64_RAX);
	emitDataAddress(X64_RCX, SECTION_BSS, ContextSlot);
	loadWord(X64_RCX, X64_RCX, 0);
	storeWord(X64_RDX, X64_RCX, CONTEXT_RESULT);
	emitMoveImmediate(X64_RDX, 1, 0, 0);
	storeWord(X64_RDX, X64_RCX, CONTEXT_FINISHED);
	emitMoveImmediate(X64_RDX, 0, 0, 0);
	storeWord(X64_RDX, X64_RCX, CONTEXT_PROGRAM_STACK);
	loadWord(X64_RSP, X64_RCX, CONTEXT_HOST_STACK);
	emitMoveImmediate(X64_RAX, 0, 0, 0);
	x64JITBranch(CONDITION_ALWAYS, Restore);

	return takeStatus();
}

//call Switch (block address in rax)
uint8_t x64JITYieldCall(void)
{
	emitByte(X64CALL_REL32);
	emitImmediate32((uint32_t)(YieldSwitch - (_wendigoAssemblerTextBufferLength + 4)));
	return takeStatus();
}

uint8_t x64JITPatchRelocation(RelocationDescriptor* Relocation, uint64_t Target, uint64_t Place)
{
	uint32_t Field = Relocation->Location + Relocation->Field;
	int64_t Value = 0;

	switch (Relocation->Kind)
	{
		//rel32 from the end of the 4-byte field.
		//(x86: the address space is 32-bit, so the difference wraps and always reaches.)
		case RELOCATION_CALL:
		case RELOCATION_ADDRESS_PCREL32:
			Value = (int64_t)(Target - (Place + Relocation->Field + 4));
			if (!Legacy && (Value < INT32_MIN || Value > INT32_MAX)) return 1;
			writeImmediate32(Field, (uint32_t)Value);
			return 0;

		case RELOCATION_ADDRESS_ABS64:
			writeImmediate32(Field, (uint32_t)Target);
			writeImmediate32(Field + 4, (uint32_t)(Target >> 32));
			return 0;

		case RELOCATION_ADDRESS_ABS32:
			if (Target > 0xFFFFFFFFull) return 1;
			writeImmediate32(Field, (uint32_t)Target);
			return 0;
	}

	return 1;
}

/*
	Floating point: SSE2 on both x86-64 and x86.
		FPU_PRIMARY -> xmm0, FPU_SECONDARY -> xmm1, FARGUMENT_n -> xmm n (x86-64)
	x86 returns floats in the x87 register st0, so FloatCallResult/FloatReturnValue move
	values between st0 and xmm0 through the stack.
*/
#define SSE_SINGLE		0xF3
#define SSE_DOUBLE		0xF2
#define SSE_PACKED		0x66

#define SSE_MOVE_LOAD	0x10
#define SSE_MOVE_STORE	0x11
#define SSE_MOVAPS		0x28
#define SSE_CONVERT_INT	0x2A
#define SSE_TRUNCATE	0x2C
#define SSE_UCOMIS		0x2E
#define SSE_ADD			0x58
#define SSE_MULTIPLY	0x59
#define SSE_CONVERT_FP	0x5A
#define SSE_SUBTRACT	0x5C
#define SSE_DIVIDE		0x5E
#define SSE_MOVD		0x6E

static uint8_t floatRegister(uint8_t Register)
{
	switch (Register)
	{
		case REGISTER_FPU_PRIMARY:		return 0;
		case REGISTER_FPU_SECONDARY:	return 1;
	}

	if (Register >= REGISTER_FARGUMENT_0 && Register < REGISTER_FARGUMENT_0 + 8 && !Legacy) return Register - REGISTER_FARGUMENT_0;

	X64_ERROR("Float register has no SSE mapping!");
	return 0;
}

static uint8_t scalarPrefix(uint8_t Size)
{
	return (Size == 3) ? SSE_DOUBLE : SSE_SINGLE;
}

//[mandatory prefix] [REX] 0F opcode
static void emitSSEOpcode(uint8_t Mandatory, uint8_t Wide, uint8_t Reg, uint8_t Rm, uint8_t Opcode)
{
	if (Mandatory) emitByte(Mandatory);
	emitPrefixes(0, Wide, Reg, Rm, 0);
	emitByte(X64_TWO_BYTE_ESCAPE);
	emitByte(Opcode);
}

static void emitSSERegister(uint8_t Mandatory, uint8_t Wide, uint8_t Opcode, uint8_t Reg, uint8_t Rm)
{
	emitSSEOpcode(Mandatory, Wide, Reg, Rm, Opcode);
	emitModRMRegister(Reg, Rm);
}

static void emitSSEMemory(uint8_t Mandatory, uint8_t Opcode, uint8_t Reg, uint8_t Base, int32_t Displacement)
{
	emitSSEOpcode(Mandatory, 0, Reg, Base, Opcode);
	emitModRMMemory(Reg, Base, Displacement);
}

uint8_t x64JITFloatMove(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS)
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
				if (Source != Destination) emitSSERegister(0, 0, SSE_MOVAPS, Destination, Source);
				return takeStatus();
			}

			case ASSEMBLER_TYPE_VARIABLE:
				emitSSEMemory(scalarPrefix(Size), SSE_MOVE_LOAD, Destination, X64_RSP, (int32_t)RHS->Union.Value);
				return takeStatus();

			case ASSEMBLER_TYPE_ARGUMENT:
				emitSSEMemory(scalarPrefix(Size), SSE_MOVE_LOAD, Destination, X64_RBP, (int32_t)RHS->Union.Value);
				return takeStatus();
		}
	}
	else if (LHS->Type == ASSEMBLER_TYPE_VARIABLE && RHS->Type == ASSEMBLER_TYPE_REGISTER)
	{
		emitSSEMemory(scalarPrefix(Size), SSE_MOVE_STORE, floatRegister(RHS->Union.Register), X64_RSP, (int32_t)LHS->Union.Value);
		return takeStatus();
	}

	X64_ERROR("No suitable operand types for x64JITFloatMove!");
	return takeStatus();
}

//movss/movsd Register, [rip + .rodata + Offset] (x86: [absolute address]).
uint8_t x64JITFloatLoadConstant(uint8_t Register, uint32_t RodataOffset, uint8_t Size)
{
	uint8_t Destination = floatRegister(Register);
	uint32_t Start = _wendigoAssemblerTextBufferLength;

	emitSSEOpcode(scalarPrefix(Size), 0, Destination, 0, SSE_MOVE_LOAD);
	emitByte((uint8_t)((MOD_INDIRECT << 6) | ((Destination & 0b111) << 3) | MODRM_RM_RIPRELATIVE));
	emitImmediate32(Legacy ? RodataOffset : 0);

	uint8_t Field = (uint8_t)(_wendigoAssemblerTextBufferLength - 4 - Start);
	if (assemblerAddRelocation(Start, Field, Legacy ? RELOCATION_ADDRESS_ABS32 : RELOCATION_ADDRESS_PCREL32, RELOCATION_TARGET_RODATA, RodataOffset)) _x64Failed = 1;
	return takeStatus();
}

uint8_t x64JITFloatLoadIndirect(uint8_t Register, uint8_t Address, uint8_t Size)
{
	emitSSEMemory(scalarPrefix(Size), SSE_MOVE_LOAD, floatRegister(Register), registerListToConstant(Address), 0);
	return takeStatus();
}

uint8_t x64JITFloatStoreIndirect(uint8_t Register, uint8_t Address, uint8_t Size)
{
	emitSSEMemory(scalarPrefix(Size), SSE_MOVE_STORE, floatRegister(Register), registerListToConstant(Address), 0);
	return takeStatus();
}

//sub rsp, imm8 / add rsp, imm8 (32-bit on x86).
static void emitStackByte(uint8_t isSubtract, uint8_t Amount)
{
	emitPrefixes(0, NATIVE_WIDE, 0, X64_RSP, 0);
	emitByte(0x83);
	emitModRMRegister(isSubtract ? EXT_SUB : EXT_ADD, X64_RSP);
	emitByte(Amount);
}

uint8_t x64JITFloatArithmetic(uint8_t Operation, uint8_t Size)
{
	uint8_t Opcode = 0;

	switch (Operation)
	{
		case FLOAT_ADD:			Opcode = SSE_ADD; break;
		case FLOAT_SUBTRACT:	Opcode = SSE_SUBTRACT; break;
		case FLOAT_MULTIPLY:	Opcode = SSE_MULTIPLY; break;
		case FLOAT_DIVIDE:		Opcode = SSE_DIVIDE; break;

		//Flip the sign bit through memory: works the same for float and double, and for -0.
		case FLOAT_NEGATE:
			emitStackByte(1, 16);
			emitSSEMemory(scalarPrefix(Size), SSE_MOVE_STORE, 0, X64_RSP, 0);

			//xor byte [rsp + top byte], 0x80
			emitByte(0x80);
			emitModRMMemory(6, X64_RSP, (Size == 3) ? 7 : 3);
			emitByte(0x80);

			emitSSEMemory(scalarPrefix(Size), SSE_MOVE_LOAD, 0, X64_RSP, 0);
			emitStackByte(0, 16);
			return takeStatus();

		default:
			X64_ERROR("Unknown float operation!");
			return takeStatus();
	}

	emitSSERegister(scalarPrefix(Size), 0, Opcode, 0, 1);
	return takeStatus();
}

//ucomiss/ucomisd First, Second
static void emitUnorderedCompare(uint8_t Size, uint8_t First, uint8_t Second)
{
	emitSSERegister((Size == 3) ? SSE_PACKED : 0, 0, SSE_UCOMIS, First, Second);
}

//setcc on al (0) or ah (4).
static void emitSetCondition(uint8_t Code, uint8_t Register)
{
	emitByte(X64_TWO_BYTE_ESCAPE);
	emitByte(0x90 | Code);
	emitByte((uint8_t)((MOD_REGISTER << 6) | Register));
}

//ucomis* sets CF/ZF like an unsigned compare, and PF (with CF and ZF) when unordered.
//Each condition is chosen so that NaN gives false (true for not-equal).
uint8_t x64JITFloatCompare(uint8_t Condition, uint8_t Size)
{
	switch (Condition)
	{
		case CONDITION_GREATER:		emitUnorderedCompare(Size, 0, 1); emitSetCondition(0x7, 0); break;
		case CONDITION_GREATEREQ:	emitUnorderedCompare(Size, 0, 1); emitSetCondition(0x3, 0); break;
		case CONDITION_LESS:		emitUnorderedCompare(Size, 1, 0); emitSetCondition(0x7, 0); break;
		case CONDITION_LESSEQ:		emitUnorderedCompare(Size, 1, 0); emitSetCondition(0x3, 0); break;

		//Equal and ordered: sete al; setnp ah; and al, ah
		case CONDITION_EQUAL:
			emitUnorderedCompare(Size, 0, 1);
			emitSetCondition(0x4, 0);
			emitSetCondition(0xB, 4);
			emitByte(0x20);
			emitByte(0xE0);
			break;

		//Not equal or unordered: setne al; setp ah; or al, ah
		case CONDITION_NOTEQUAL:
			emitUnorderedCompare(Size, 0, 1);
			emitSetCondition(0x5, 0);
			emitSetCondition(0xA, 4);
			emitByte(0x08);
			emitByte(0xE0);
			break;

		default:
			X64_ERROR("Unknown float condition!");
			return takeStatus();
	}

	//movzx eax, al
	emitByte(X64_TWO_BYTE_ESCAPE);
	emitByte(X64MOVZX_BYTE);
	emitByte(0xC0);
	return takeStatus();
}

//Patches a rel8 jump emitted at Location to land at the current position.
static void patchJump8(uint32_t Location)
{
	_wendigoAssemblerTextBuffer[Location + 1] = (int8_t)(_wendigoAssemblerTextBufferLength - (Location + 2));
}

static uint32_t emitJump8(uint8_t Opcode)
{
	uint32_t Location = _wendigoAssemblerTextBufferLength;
	emitByte(Opcode);
	emitByte(0);
	return Location;
}

//x86: moves the 64-bit value pushed as two words through x87 (exact for unsigned 32-bit).
static void emitStackPushImmediate(uint32_t Value)
{
	emitByte(0x68);
	emitImmediate32(Value);
}

//xmm1 = the float/double power of two 2^Exponent (31 or 63). Uses rax/eax.
static void emitPowerOfTwo(uint8_t Size, uint8_t Exponent)
{
	//Single: biased exponent (127 + e) << 23, through eax.
	if (Size == 2)
	{
		emitMoveImmediate(X64_RAX, (uint32_t)(127 + Exponent) << 23, 0, 0);
		emitSSERegister(SSE_PACKED, 0, SSE_MOVD, 1, X64_RAX);
		return;
	}

	uint32_t High = (uint32_t)(1023 + Exponent) << 20;

	//Double on x86-64: rax = High << 32; movq xmm1, rax.
	if (!Legacy)
	{
		emitMoveImmediate(X64_RAX, High, 0, 0);
		emitPrefixes(0, 1, 0, X64_RAX, 0);
		emitByte(X64SHIFT_IMMEDIATE8);
		emitModRMRegister(EXT_SHL, X64_RAX);
		emitByte(32);
		emitSSERegister(SSE_PACKED, 1, SSE_MOVD, 1, X64_RAX);
		return;
	}

	//Double on x86: through the stack (high word pushed first).
	emitStackPushImmediate(High);
	emitStackPushImmediate(0);
	emitSSEMemory(SSE_DOUBLE, SSE_MOVE_LOAD, 1, X64_RSP, 0);
	emitStackByte(0, 8);
}

uint8_t x64JITFloatConvert(uint8_t Conversion, uint8_t FloatSize, uint8_t IntegerSize, uint8_t isSigned)
{
	uint8_t Prefix = scalarPrefix(FloatSize);
	uint8_t Wide = (IntegerSize == 3) && !Legacy;

	switch (Conversion)
	{
		case FLOAT_TO_FLOAT:
			if (FloatSize == IntegerSize) return takeStatus();
			emitSSERegister(Prefix, 0, SSE_CONVERT_FP, 0, 0);
			return takeStatus();

		case FLOAT_FROM_INTEGER:
		{
			if (isSigned)
			{
				emitSSERegister(Prefix, Wide, SSE_CONVERT_INT, 0, X64_RAX);
				return takeStatus();
			}

			//x86, unsigned: through x87, which converts a 64-bit signed integer exactly.
			if (Legacy)
			{
				emitStackPushImmediate(0);
				emitPush(X64_RAX);
				emitByte(0xDF);
				emitModRMMemory(5, X64_RSP, 0);			//fild qword [esp]
				emitByte((FloatSize == 3) ? 0xDD : 0xD9);
				emitModRMMemory(3, X64_RSP, 0);			//fstp [esp]
				emitSSEMemory(Prefix, SSE_MOVE_LOAD, 0, X64_RSP, 0);
				emitStackByte(0, 8);
				return takeStatus();
			}

			//Unsigned 32-bit: zero-extend, convert as 64-bit signed.
			if (IntegerSize < 3)
			{
				emitMoveRegister(0, X64_RAX, X64_RAX);
				emitSSERegister(Prefix, 1, SSE_CONVERT_INT, 0, X64_RAX);
				return takeStatus();
			}

			//Unsigned 64-bit: values with the top bit set are halved (keeping the low bit
			//for rounding), converted, and doubled.
			emitPrefixes(0, 1, X64_RAX, X64_RAX, 0);
			emitByte(0x85);
			emitModRMRegister(X64_RAX, X64_RAX);					//test rax, rax
			uint32_t Negative = emitJump8(0x78);						//js

			emitSSERegister(Prefix, 1, SSE_CONVERT_INT, 0, X64_RAX);
			uint32_t Done = emitJump8(0xEB);

			patchJump8(Negative);
			emitPush(X64_RCX);
			emitMoveRegister(1, X64_RCX, X64_RAX);
			emitPrefixes(0, 1, 0, X64_RCX, 0);
			emitByte(0xD1);
			emitModRMRegister(EXT_SHR, X64_RCX);					//shr rcx, 1
			emitByte(0x83);
			emitModRMRegister(EXT_AND, X64_RAX);
			emitByte(1);											//and eax, 1
			emitPrefixes(0, 1, X64_RAX, X64_RCX, 0);
			emitByte(X64OR_REGISTER);
			emitModRMRegister(X64_RAX, X64_RCX);					//or rcx, rax
			emitSSERegister(Prefix, 1, SSE_CONVERT_INT, 0, X64_RCX);
			emitSSERegister(Prefix, 0, SSE_ADD, 0, 0);
			emitPop(X64_RCX);

			patchJump8(Done);
			return takeStatus();
		}

		case FLOAT_TO_INTEGER:
		{
			uint8_t NarrowUnsigned = !isSigned && IntegerSize < 3;

			//Signed, or unsigned 32-bit on x86-64 (a 64-bit conversion covers it).
			if (isSigned || (NarrowUnsigned && !Legacy))
			{
				emitSSERegister(Prefix, Wide || NarrowUnsigned, SSE_TRUNCATE, X64_RAX, 0);
				return takeStatus();
			}

			//Unsigned beyond the signed range: subtract 2^(n-1) first, then set the top bit.
			uint8_t Exponent = Legacy ? 31 : 63;
			emitPowerOfTwo(FloatSize, Exponent);
			emitUnorderedCompare(FloatSize, 0, 1);
			uint32_t Large = emitJump8(0x73);						//jae

			emitSSERegister(Prefix, !Legacy, SSE_TRUNCATE, X64_RAX, 0);
			uint32_t Done = emitJump8(0xEB);

			patchJump8(Large);
			emitSSERegister(Prefix, 0, SSE_SUBTRACT, 0, 1);
			emitSSERegister(Prefix, !Legacy, SSE_TRUNCATE, X64_RAX, 0);

			if (Legacy)
			{
				emitByte(0x35);
				emitImmediate32(0x80000000u);						//xor eax, 0x80000000
			}
			else
			{
				emitPrefixes(0, 1, 0, X64_RAX, 0);
				emitByte(X64_TWO_BYTE_ESCAPE);
				emitByte(0xBA);
				emitModRMRegister(7, X64_RAX);
				emitByte(63);										//btc rax, 63
			}

			patchJump8(Done);
			return takeStatus();
		}
	}

	X64_ERROR("Unknown float conversion!");
	return takeStatus();
}

//x86: st0 -> xmm0 after a call.
uint8_t x64JITFloatCallResult(uint8_t Size)
{
	if (!Legacy) return takeStatus();

	emitStackByte(1, 8);
	emitByte((Size == 3) ? 0xDD : 0xD9);
	emitModRMMemory(3, X64_RSP, 0);			//fstp [esp]
	emitSSEMemory(scalarPrefix(Size), SSE_MOVE_LOAD, 0, X64_RSP, 0);
	emitStackByte(0, 8);
	return takeStatus();
}

//x86: xmm0 -> st0 before returning.
uint8_t x64JITFloatReturnValue(uint8_t Size)
{
	if (!Legacy) return takeStatus();

	emitStackByte(1, 8);
	emitSSEMemory(scalarPrefix(Size), SSE_MOVE_STORE, 0, X64_RSP, 0);
	emitByte((Size == 3) ? 0xDD : 0xD9);
	emitModRMMemory(0, X64_RSP, 0);			//fld [esp]
	emitStackByte(0, 8);
	return takeStatus();
}

static void installCommon(void)
{
	assemblerMove = x64JITMove;

	assemblerAdd = x64JITAdd;
	assemblerSub = x64JITSub;
	assemblerMul = x64JITMul;
	assemblerDiv = x64JITDiv;
	assemblerMod = x64JITMod;

	assemblerOR = x64JITOR;
	assemblerXOR = x64JITXOR;
	assemblerAND = x64JITAND;
	assemblerNOT = x64JITNOT;

	assemblerSHL = x64JITSHL;
	assemblerSHR = x64JITSHR;

	assemblerReference = x64JITReference;
	assemblerLoadAddress = x64JITLoadAddress;
	assemblerLoadIndirect = x64JITLoadIndirect;
	assemblerStoreIndirect = x64JITStoreIndirect;

	assemblerPush = x64JITPush;
	assemblerPop = x64JITPop;
	assemblerPrologue = x64JITPrologue;
	assemblerReturn = x64JITReturn;
	assemblerCall = x64JITCall;
	assemblerCallHelper = x64JITCallHelper;
	assemblerYieldRuntime = x64JITYieldRuntime;
	assemblerYieldCall = x64JITYieldCall;

	assemblerCMP = x64JITCMP;
	assemblerBranch = x64JITBranch;
	assemblerNop = x64JITNop;

	assemblerPatchRelocation = x64JITPatchRelocation;

	assemblerFloatMove = x64JITFloatMove;
	assemblerFloatLoadConstant = x64JITFloatLoadConstant;
	assemblerFloatLoadIndirect = x64JITFloatLoadIndirect;
	assemblerFloatStoreIndirect = x64JITFloatStoreIndirect;
	assemblerFloatArithmetic = x64JITFloatArithmetic;
	assemblerFloatCompare = x64JITFloatCompare;
	assemblerFloatConvert = x64JITFloatConvert;
	assemblerFloatCallResult = x64JITFloatCallResult;
	assemblerFloatReturnValue = x64JITFloatReturnValue;
}

uint8_t x64Initialise(void)
{
	Legacy = 0;
	installCommon();

	AssemblerABI ABI = { 0 };
	ABI.PointerSize = 8;
	ABI.MaximumRegisterSize = 3;
	ABI.StackSlotSize = 8;
	ABI.StackAlignment = 16;

	//Return address + saved rbp.
	ABI.EntryStackBytes = 16;

#ifdef _WIN32
	ABI.ArgumentRegisterCount = 4;
	ABI.ShadowSpace = 32;
	ABI.IncomingArgumentOffset = 16 + 32;
	ABI.SharedArgumentSlots = 1;
	ABI.FloatArgumentRegisterCount = 4;
#else
	ABI.ArgumentRegisterCount = 6;
	ABI.IncomingArgumentOffset = 16;
	ABI.FloatArgumentRegisterCount = 8;
	ABI.VectorCountInPrimary = 1;
#endif
	ABI.DoubleStackAlignment = 8;

	ABI.StackHoleSize = 7;
	ABI.BranchHoleSize = X64_JCC_SIZE;
	ABI.JumpHoleSize = X64_JMP_SIZE;
	ABI.MaximumFrameSize = 0x7FFFFFFF;

	assemblerABI = ABI;
	return 0;
}

//x86 (32-bit), cdecl: every argument on the stack, caller cleans up, eax returns.
uint8_t x86Initialise(void)
{
	Legacy = 1;
	installCommon();

	AssemblerABI ABI = { 0 };
	ABI.PointerSize = 4;
	ABI.MaximumRegisterSize = 2;
	ABI.ArgumentRegisterCount = 0;
	ABI.StackSlotSize = 4;

	//The i386 System V ABI keeps esp 16-byte aligned at calls.
	ABI.StackAlignment = 16;

	//Return address + saved ebp; arguments start above them.
	ABI.EntryStackBytes = 8;
	ABI.IncomingArgumentOffset = 8;
	ABI.DoubleStackAlignment = 4;

	ABI.StackHoleSize = 6;
	ABI.BranchHoleSize = X64_JCC_SIZE;
	ABI.JumpHoleSize = X64_JMP_SIZE;
	ABI.MaximumFrameSize = 0x7FFFFFFF;

	assemblerABI = ABI;
	return 0;
}
