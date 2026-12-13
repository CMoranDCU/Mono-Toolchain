#pragma once

#include "Includes.h"

//Set for JIT images (far calls), and the target byte order.
extern uint8_t _wendigoMainGlobalJITFlag;
extern uint8_t _wendigoMainGlobalEndianFlag;

#ifndef WENDIGO_FREESTANDING
	#include <stdio.h>
#endif

/*
	Backend contract.

	Arith generates code through the function pointers below; JIT.c points them at the
	selected architecture. Every function returns 0 on success and non-zero when the
	operands cannot be encoded or the .text buffer is full. Partial output may already be
	in the buffer on failure, so callers treat non-zero as fatal.

	Abstract registers (each backend maps them to hardware registers):
		PRIMARY      expression result, return value
		SECONDARY    right-hand operand, addresses for indirect stores
		CONDITIONAL  left-hand side of a comparison (only live until the CMP)
		ARGUMENT_n   the n-th register argument of the target's calling convention

	Operands (AssemblerDescriptor):
		REGISTER     Union.Register, RegisterSize = operation width (0..3 = 8..64 bit)
		IMMEDIATE    Union.Value (32-bit), isSigned = sign-extend to 64 bits
		VARIABLE     [sp + Union.Value], RegisterSize = memory size, isSigned = sign-extend loads
		ARGUMENT     [frame pointer + Union.Value]: incoming stack arguments (loads only)

	Fixed-size code: Arith reserves holes and fills them later. The sizes are in
	assemblerABI; a backend may emit less and Arith pads the rest with assemblerNop.
*/

#define REGISTER_GENERIC_PRIMARY	0x00
#define REGISTER_GENERIC_SECONDARY	0x03

#define REGISTER_CONDITIONAL		0x20

#define REGISTER_STACKPOINTER		0x04
#define REGISTER_STACKBASEPOINTER	0x05
#define REGISTER_INSTRUCTIONPOINTER	0x06
#define REGISTER_INDEX				0x07

//Floating-point registers. On targets without an FPU (Thumb-1) these are core registers
//holding the bits (FPU_PRIMARY aliases PRIMARY), so Arith never keeps an integer and a
//float value live at the same time.
#define REGISTER_FPU_PRIMARY		0x11
#define REGISTER_FPU_SECONDARY		0x12

//Float argument registers, in the order the ABI assigns them. (AArch32/Thumb-2: the
//number is an s-register; a double in d(n/2))
#define REGISTER_FARGUMENT_0		0x40

//Abstract argument registers, in order. assemblerABI.ArgumentRegisterCount of them are used.
#define REGISTER_ARGUMENT_0			0x30
#define REGISTER_ARGUMENT_1			0x31
#define REGISTER_ARGUMENT_2			0x32
#define REGISTER_ARGUMENT_3			0x33
#define REGISTER_ARGUMENT_4			0x34
#define REGISTER_ARGUMENT_5			0x35
#define REGISTER_ARGUMENT_6			0x36
#define REGISTER_ARGUMENT_7			0x37
#define REGISTER_ARGUMENT_COUNT		8

#define ASSEMBLER_TYPE_IMMEDIATE	0x01
#define ASSEMBLER_TYPE_REGISTER		0x02
#define ASSEMBLER_TYPE_VARIABLE		0x03
#define ASSEMBLER_TYPE_STACKFRAME	0x04
#define ASSEMBLER_TYPE_ARGUMENT		0x05

//Branch conditions, after CMP a, b. LO/HS/HI/LS are the unsigned forms.
enum AssemblerConditions
{
	CONDITION_ALWAYS	= 0x00,

	CONDITION_EQUAL		= 0x01,
	CONDITION_NOTEQUAL	= 0x02,

	CONDITION_LESS		= 0x03,
	CONDITION_GREATEREQ	= 0x04,
	CONDITION_GREATER	= 0x05,
	CONDITION_LESSEQ	= 0x06,

	CONDITION_LOWER		= 0x07,
	CONDITION_HIGHERSAME= 0x08,
	CONDITION_HIGHER	= 0x09,
	CONDITION_LOWERSAME	= 0x0A,
};

uint8_t assemblerInvertCondition(uint8_t Condition);

//Sections data can live in.
enum AssemblerSections
{
	SECTION_RODATA	= 0x01,
	SECTION_DATA	= 0x02,
	SECTION_BSS		= 0x03,
};

//What Arith needs to know about the target's calling convention and code layout.
typedef struct _AssemblerABI
{
	uint8_t PointerSize;			//4 or 8
	uint8_t MaximumRegisterSize;	//2 (32-bit target) or 3 (64-bit target)

	uint8_t ArgumentRegisterCount;	//Arguments passed in registers before the stack is used.
	uint8_t StackSlotSize;			//Size of each stack-passed argument.
	uint8_t ShadowSpace;			//Bytes the caller reserves below stack arguments (Win64: 32).
	uint8_t StackAlignment;			//Alignment of sp at a call instruction.

	//Bytes on the stack between the caller's sp at the call and sp after the prologue:
	//return address (x86/x64) plus whatever the prologue pushes.
	uint8_t EntryStackBytes;

	//[frame pointer + this] is the first stack-passed argument.
	uint8_t IncomingArgumentOffset;

	//Hole sizes: stack adjustment ("sub/add sp, N"), conditional branch, unconditional jump.
	uint8_t StackHoleSize;
	uint8_t BranchHoleSize;
	uint8_t JumpHoleSize;

	//Largest frame the stack hole can allocate, and a frame size it can encode that is
	//>= Size (some targets can only encode certain immediates). Null = any size works.
	uint32_t MaximumFrameSize;
	uint32_t (*RoundFrameSize)(uint32_t Size);

	//Floating-point arguments.
	uint8_t FloatArgumentRegisterCount;	//FP registers for float arguments (0: none)
	uint8_t SharedArgumentSlots;		//Win64: argument n uses integer OR float register n
	uint8_t FloatsInCoreRegisters;		//Soft-float: floats travel like integers
	uint8_t VariadicFloatsInCore;		//ARM hard-float: variadic floats use the base (core) ABI
	uint8_t DoublesInEvenPairs;			//ARM: a double in core registers starts at an even register
	uint8_t DoubleStackAlignment;		//Alignment of a double on the stack
	uint8_t VFPBackFilling;				//ARM hard-float: singles fill holes left by doubles
	uint8_t VectorCountInPrimary;		//x64 System V: al = float registers used, for variadic calls
} AssemblerABI;

extern AssemblerABI assemblerABI;

//Buffer to store executable code .text
extern int8_t* _wendigoAssemblerTextBuffer;
extern uint32_t _wendigoAssemblerTextBufferLength;
extern uint32_t _wendigoAssemblerTextBufferMaxLength;

//Buffer to store variables .bss (only its length is used)
extern int8_t* _wendigoAssemblerBSSBuffer;
extern uint32_t _wendigoAssemblerBSSBufferLength;
extern uint32_t _wendigoAssemblerBSSBufferMaxLength;

//Buffer to store initialised globals .data
extern int8_t* _wendigoAssemblerDATABuffer;
extern uint32_t _wendigoAssemblerDATABufferLength;
extern uint32_t _wendigoAssemblerDATABufferMaxLength;

//Buffer to store strings/read only .RODATA
extern int8_t* _wendigoAssemblerRODATABuffer;
extern uint32_t _wendigoAssemblerRODATABufferLength;
extern uint32_t _wendigoAssemblerRODATABufferMaxLength;

extern FunctionDescriptor* Functions;

/*
	Relocations: places in .text the backend could not finish on its own, because the
	target is an external function, a function not generated yet, a runtime helper, or
	data. Calls to functions defined later in the file are patched by Arith once they
	exist; the rest become ELF relocations, or are patched by the JIT image builder.
*/
enum RelocationKinds
{
	RELOCATION_CALL				= 0x01,	//Call/branch-with-link to a function.
	RELOCATION_ADDRESS_PCREL32	= 0x02,	//x64: rip-relative disp32.
	RELOCATION_ADDRESS_LOW16	= 0x03,	//ARM/Thumb-2: MOVW, low half of an absolute address.
	RELOCATION_ADDRESS_HIGH16	= 0x04,	//ARM/Thumb-2: MOVT, high half.
	RELOCATION_ADDRESS_ABS32	= 0x05,	//x86 imm32 / Thumb-1 literal word: absolute address.
	RELOCATION_ADDRESS_PAGE21	= 0x06,	//AArch64 ADRP.
	RELOCATION_ADDRESS_LO12		= 0x07,	//AArch64 ADD, low 12 bits.
	RELOCATION_ADDRESS_ABS64	= 0x08,	//JIT far calls: 64-bit absolute address (x64 movabs / AArch64 literal).
};

enum RelocationTargets
{
	RELOCATION_TARGET_FUNCTION	= 0x01,	//Value is a function signature.
	RELOCATION_TARGET_RODATA	= 0x02,	//Value is an offset into .rodata.
	RELOCATION_TARGET_DATA		= 0x03,	//Value is an offset into .data.
	RELOCATION_TARGET_BSS		= 0x04,	//Value is an offset into .bss.
	RELOCATION_TARGET_HELPER	= 0x05,	//Value is a runtime helper (enum AssemblerHelpers).
};

//Runtime helpers a backend may call (targets without hardware division).
enum AssemblerHelpers
{
	HELPER_SIGNED_DIVIDE		= 0x00,	//__aeabi_idiv
	HELPER_UNSIGNED_DIVIDE		= 0x01,	//__aeabi_uidiv
	HELPER_SIGNED_DIVMOD		= 0x02,	//__aeabi_idivmod (remainder in r1)
	HELPER_UNSIGNED_DIVMOD		= 0x03,	//__aeabi_uidivmod

	//Software floating point (Thumb-1). Arguments and results as the soft-float AAPCS:
	//floats in r0/r1, doubles in r0:r1 and r2:r3.
	HELPER_FADD            = 0x04,	//__aeabi_fadd
	HELPER_FSUB            = 0x05,	//__aeabi_fsub
	HELPER_FMUL            = 0x06,	//__aeabi_fmul
	HELPER_FDIV            = 0x07,	//__aeabi_fdiv
	HELPER_DADD            = 0x08,	//__aeabi_dadd
	HELPER_DSUB            = 0x09,	//__aeabi_dsub
	HELPER_DMUL            = 0x0A,	//__aeabi_dmul
	HELPER_DDIV            = 0x0B,	//__aeabi_ddiv
	HELPER_FCMPEQ          = 0x0C,	//__aeabi_fcmpeq
	HELPER_FCMPLT          = 0x0D,	//__aeabi_fcmplt
	HELPER_FCMPLE          = 0x0E,	//__aeabi_fcmple
	HELPER_FCMPGT          = 0x0F,	//__aeabi_fcmpgt
	HELPER_FCMPGE          = 0x10,	//__aeabi_fcmpge
	HELPER_DCMPEQ          = 0x11,	//__aeabi_dcmpeq
	HELPER_DCMPLT          = 0x12,	//__aeabi_dcmplt
	HELPER_DCMPLE          = 0x13,	//__aeabi_dcmple
	HELPER_DCMPGT          = 0x14,	//__aeabi_dcmpgt
	HELPER_DCMPGE          = 0x15,	//__aeabi_dcmpge
	HELPER_I2F             = 0x16,	//__aeabi_i2f
	HELPER_UI2F            = 0x17,	//__aeabi_ui2f
	HELPER_F2IZ            = 0x18,	//__aeabi_f2iz
	HELPER_F2UIZ           = 0x19,	//__aeabi_f2uiz
	HELPER_I2D             = 0x1A,	//__aeabi_i2d
	HELPER_UI2D            = 0x1B,	//__aeabi_ui2d
	HELPER_D2IZ            = 0x1C,	//__aeabi_d2iz
	HELPER_D2UIZ           = 0x1D,	//__aeabi_d2uiz
	HELPER_F2D             = 0x1E,	//__aeabi_f2d
	HELPER_D2F             = 0x1F,	//__aeabi_d2f
	HELPER_COUNT				= 0x20,
};

const char* assemblerHelperName(uint32_t Helper);

typedef struct _RelocationDescriptor
{
	//Start of the instruction (or literal), and of the field inside it that gets patched.
	uint32_t Location;
	uint8_t Field;

	uint8_t Kind;
	uint8_t Target;
	uint32_t Value;

	uint8_t isResolved;
} RelocationDescriptor;

uint8_t assemblerAddRelocation(uint32_t Location, uint8_t Field, uint8_t Kind, uint8_t Target, uint32_t Value);
RelocationDescriptor* assemblerGetRelocations(uint32_t* Count);

//Forgets every relocation. (Start of a compilation)
void assemblerReset(void);

void changeEndian(uint8_t* Instruction, uint32_t Size);
uint8_t assemblerWriteToBuffer(int8_t * Buffer, uint32_t BufferSize);

//Data movement.
extern uint8_t(*assemblerMove)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

//Register = sp + Descriptor offset.
extern uint8_t(*assemblerReference)(uint8_t Register, AssemblerDescriptor* Descriptor);

//Register = address of Section + Offset.
extern uint8_t(*assemblerLoadAddress)(uint8_t Register, uint8_t Section, uint32_t Offset);

//Register = *(Address), reading Size (0..3) bytes, extended to Width.
extern uint8_t(*assemblerLoadIndirect)(uint8_t Register, uint8_t Address, uint8_t Size, uint8_t isSigned, uint8_t Width);

//*(Address) = low Size (0..3) bytes of Register.
extern uint8_t(*assemblerStoreIndirect)(uint8_t Register, uint8_t Address, uint8_t Size);

extern uint8_t(*assemblerPush)(uint8_t Register, uint8_t RegisterSize);
extern uint8_t(*assemblerPop)(uint8_t Register, uint8_t RegisterSize);

//Function entry (save frame pointer / return address, set up the frame pointer), and
//function exit (undo it and return). The frame itself is allocated by Arith.
extern uint8_t(*assemblerPrologue)(void);
extern uint8_t(*assemblerReturn)(void);

extern uint8_t(*assemblerCall)(uint32_t Signature);

/*
	YIELD support, generated into the program itself (no host assembly):

	assemblerYieldRuntime emits two routines at the current position (before the first
	function) and returns the resume routine's location:
		resume(WendigoContext*)  C calling convention. Saves the host's callee-saved registers
		                         and stack pointer in the context, then starts the entry
		                         function on Context->StackTop (first time) or switches back to
		                         the program where it yielded. Returns 1 when the program yields,
		                         0 when the entry function returns (Result, Finished set).
		switch                   called by YIELD with the block address in PRIMARY: records the
		                         block and its own return address (where the program will
		                         continue), saves the program's callee-saved registers and
		                         stack pointer, and returns 1 from resume on the host's stack.
	ContextSlot is a pointer-sized .bss word holding the running context.
	assemblerYieldCall emits the call from a YIELD to the switch routine.

	The context is pointer-sized words, in this order (see Freestanding.h, WendigoContext).
*/
enum YieldContextWords
{
	CONTEXT_HOST_STACK, CONTEXT_PROGRAM_STACK, CONTEXT_STACK_TOP, CONTEXT_ENTRY,
	CONTEXT_BLOCK, CONTEXT_RESULT, CONTEXT_FINISHED, CONTEXT_CONTINUE, CONTEXT_WORDS,
};

extern uint8_t(*assemblerYieldRuntime)(uint32_t ContextSlot, uint32_t* ResumeLocation);
extern uint8_t(*assemblerYieldCall)(void);

//Calls a runtime helper (enum AssemblerHelpers). In JIT images, calls to external functions
//and helpers load the absolute address first, so the target may be anywhere in memory.
extern uint8_t(*assemblerCallHelper)(uint32_t Helper);

//Arithmetic.
extern uint8_t(*assemblerAdd)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
extern uint8_t(*assemblerSub)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

extern uint8_t(*assemblerMul)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
extern uint8_t(*assemblerDiv)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
extern uint8_t(*assemblerMod)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

//Bitwise.
extern uint8_t(*assemblerOR)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
extern uint8_t(*assemblerXOR)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

extern uint8_t(*assemblerAND)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
extern uint8_t(*assemblerNOT)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

extern uint8_t(*assemblerSHL)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
extern uint8_t(*assemblerSHR)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);

//Conditionals. Branch is always exactly BranchHoleSize (conditional) or JumpHoleSize
//(CONDITION_ALWAYS) bytes, or less with Arith padding.
extern uint8_t(*assemblerCMP)(AssemblerDescriptor * LHS, AssemblerDescriptor * RHS);
extern uint8_t(*assemblerBranch)(uint8_t Condition, uint32_t Location);

//Bytes of no-op instructions. (Bytes is a multiple of the target's smallest instruction)
extern uint8_t(*assemblerNop)(uint32_t Bytes);

/*
	Floating point. Sizes are 2 (float) or 3 (double).

	FloatMove: between FP registers, FP register <-> VARIABLE slot, FP register <-
	ARGUMENT (incoming stack argument). Never converts.
	FloatArithmetic: FPU_PRIMARY = FPU_PRIMARY (op) FPU_SECONDARY, or FPU_PRIMARY = -FPU_PRIMARY.
	FloatCompare: PRIMARY = (FPU_PRIMARY (condition) FPU_SECONDARY) ? 1 : 0, with IEEE-754
	semantics (any comparison with NaN is false, except not-equal). Conditions are the
	signed ones: EQUAL, NOTEQUAL, LESS, LESSEQ, GREATER, GREATEREQ.
	FloatConvert:
		FLOAT_FROM_INTEGER:	FPU_PRIMARY (FloatSize) = PRIMARY (IntegerSize, isSigned)
		FLOAT_TO_INTEGER:	PRIMARY (IntegerSize, isSigned) = FPU_PRIMARY (FloatSize), truncating
		FLOAT_TO_FLOAT:		FPU_PRIMARY (IntegerSize holds the new size) = FPU_PRIMARY (FloatSize)
	FloatCallResult/FloatReturnValue: move a float return value between the ABI's place
	(x87 st0 on x86) and FPU_PRIMARY, after a call / before a return.
*/
enum AssemblerFloatOperations
{
	FLOAT_ADD		= 0x01,
	FLOAT_SUBTRACT	= 0x02,
	FLOAT_MULTIPLY	= 0x03,
	FLOAT_DIVIDE	= 0x04,
	FLOAT_NEGATE	= 0x05,
};

enum AssemblerFloatConversions
{
	FLOAT_FROM_INTEGER	= 0x01,
	FLOAT_TO_INTEGER	= 0x02,
	FLOAT_TO_FLOAT		= 0x03,
};

extern uint8_t(*assemblerFloatMove)(AssemblerDescriptor* LHS, AssemblerDescriptor* RHS);
extern uint8_t(*assemblerFloatLoadConstant)(uint8_t Register, uint32_t RodataOffset, uint8_t Size);
extern uint8_t(*assemblerFloatLoadIndirect)(uint8_t Register, uint8_t Address, uint8_t Size);
extern uint8_t(*assemblerFloatStoreIndirect)(uint8_t Register, uint8_t Address, uint8_t Size);
extern uint8_t(*assemblerFloatArithmetic)(uint8_t Operation, uint8_t Size);
extern uint8_t(*assemblerFloatCompare)(uint8_t Condition, uint8_t Size);
extern uint8_t(*assemblerFloatConvert)(uint8_t Conversion, uint8_t FloatSize, uint8_t IntegerSize, uint8_t isSigned);
extern uint8_t(*assemblerFloatCallResult)(uint8_t Size);
extern uint8_t(*assemblerFloatReturnValue)(uint8_t Size);
//Only with VariadicFloatsInCore: a variadic callee returned its float in r0 (r0:r1); move it to FPU_PRIMARY.
extern uint8_t(*assemblerFloatFromCore)(uint8_t Size);

/*
	JIT: rewrites a relocation's instruction so it reaches Target, now that the code's
	final address is known. Place is the address the instruction (Location) will run at.
	Fails if the target is out of the instruction's range.
*/
extern uint8_t(*assemblerPatchRelocation)(RelocationDescriptor* Relocation, uint64_t Target, uint64_t Place);
