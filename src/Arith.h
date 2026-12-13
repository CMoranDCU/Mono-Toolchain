#pragma once
#include "Includes.h"
#include "Assembler.h"

#define BLOCK_PLAIN             0
#define BLOCK_FUNCTION_SPECIFIER 'f'
#define BLOCK_IF                'i'
#define BLOCK_ELSE              'e'
#define BLOCK_WHILE             'w'
#define BLOCK_FOR               'o'

//ALI
#define ALI_SIZE_8      0b00000001
#define ALI_SIZE_16     0b00000010
#define ALI_SIZE_32     0b00000100
#define ALI_SIZE_64     0b00001000

#define ALI_TYPE_FNC    0b00010000
#define ALI_TYPE_FLT    0b00100000
#define ALI_TYPE_PTR    0b01000000
#define ALI_TYPE_SGN    0b10000000

#define WENDIGO_MAX_STRINGS     16384
#define WENDIGO_MAX_GLOBALS     1024

//Global Data.
extern uint16_t _wendigoArithFunctionSignature;

extern VariableDescriptor* Variables;
extern FunctionDescriptor* Functions;
extern StructDescriptor* Structs;

extern uint32_t MaxVariableSlots;
extern uint32_t MaxFunctionSlots;
extern uint32_t MaxStructSlots;
extern uint32_t MaxBlockSlots;

extern uint8_t _wendigoArithGlobalCallingConvention[REGISTER_ARGUMENT_COUNT];

//Read-only strings: .rodata offset of each DECLARESTRING, by signature.
extern uint32_t _wendigoStringOffsets[WENDIGO_MAX_STRINGS];
extern uint8_t _wendigoStringDefined[WENDIGO_MAX_STRINGS];

//Globals, by signature.
typedef struct _GlobalDescriptor
{
    uint8_t isDefined;
    uint8_t Section;        //SECTION_DATA or SECTION_BSS
    uint32_t Offset;
    uint32_t Type;
} GlobalDescriptor;

extern GlobalDescriptor _wendigoGlobals[WENDIGO_MAX_GLOBALS];

//Initialisation of Functions.
uint8_t initArith(WILDescriptor* WILDetails, AllocatorDescriptor* AllocationDetails);
void endArith(WILDescriptor* WILDetails);

//Helper Functions.
uint8_t isOperator(int8_t Character);

//Size in bytes of a value of Type (pointers: the target's pointer size; structs: their size).
uint32_t getVariableSize(uint32_t Type);
uint8_t getTypeAlignment(uint32_t Type);
uint8_t isStructType(uint32_t Type);

uint8_t getTokens(TokenDescriptor* Tokens, StatementDescriptor* Statement);
uint8_t addFloatLiteral(uint64_t Bits, uint8_t Size, uint32_t* Offset);
void getPrecedence(PrecedenceDescriptor* Orders, TokenDescriptor* Tokens);
void optimiseArithmetic(TokenDescriptor* Tokens, PrecedenceDescriptor* Orders);

//Stack frames.
extern uint32_t _wendigoArithStackTop;
extern uint32_t _wendigoArithGlobalHighestStackOffset;

uint32_t allocateStackSlot(uint32_t Size);
uint32_t getFrameSize(void);

//Holes: fixed-size space filled in later.
uint32_t reserveHole(uint32_t Size);
uint8_t patchStackAdjustment(uint32_t Location, uint8_t isAdd, uint32_t Amount);
uint8_t patchBranch(uint32_t Location, uint8_t Condition, uint32_t Target);

//Emits a branch now (target already known), at its fixed size.
uint8_t emitBranch(uint8_t Condition, uint32_t Target);

//Blocks.
BlockDescriptor* addBlock(uint8_t Type);
BlockDescriptor* currentBlock(void);
BlockDescriptor* blockAt(uint32_t Depth);    //0 = innermost
uint32_t blockDepth(void);
uint8_t popBlock(void);
uint8_t currentBlockType(void);

//Jumps to targets not known yet (block exits, break, continue, condition chains).
enum PendingJumpKinds
{
    JUMP_FALSE      = 0x01,     //Condition false: leave the block (if/while/for) or go to the else.
    JUMP_BREAK      = 0x02,
    JUMP_CONTINUE   = 0x03,
    JUMP_TRUE       = 0x04,     //Condition true: enter the block.
    JUMP_NEXTTERM   = 0x05,     //Condition term false: try the next "or" term.
    JUMP_ELSEEXIT   = 0x06,     //End of an if's body: skip the else.
};

uint8_t addPendingJump(uint32_t Location, uint8_t Condition, uint8_t Kind, uint32_t Owner);

//Patches every unresolved pending jump of Kind owned by Owner to Target. With
//includeResolved, re-patches ones already resolved too (else re-targets an if's exits).
uint8_t resolvePendingJumps(uint32_t Owner, uint8_t Kind, uint32_t Target, uint8_t includeResolved);

uint32_t newBlockIdentity(void);

//Functions.
uint8_t arithCreateFunction(StatementDescriptor* Statement);
uint8_t arithEndFunction(StatementDescriptor* Statement);
uint8_t arithFinishFunction(void);
uint8_t arithReturnFunction(StatementDescriptor* Statement);

//External functions, symbol names, read-only strings, call statements.
uint8_t arithDeclareFunction(StatementDescriptor* Statement);
uint8_t arithNameFunction(StatementDescriptor* Statement);
uint8_t arithDeclareString(StatementDescriptor* Statement);
uint8_t arithCallFunction(StatementDescriptor* Statement);
uint8_t arithYield(StatementDescriptor* Statement);
uint8_t arithYieldRuntime(void);
extern uint32_t _wendigoYieldResume;

//Patches calls to functions that were defined after the call. Non-zero if a called
//function was never defined or declared.
uint8_t arithResolveCalls(void);
uint8_t arithIsInFunction(void);

//Variables.
uint8_t arithCreateVariable(StatementDescriptor* Statement);
uint8_t arithChangeVariable(StatementDescriptor* Statement);
uint8_t arithDereferenceVariable(StatementDescriptor* Statement);

//Globals.
uint8_t arithCreateGlobal(StatementDescriptor* Statement);
uint8_t arithChangeGlobal(StatementDescriptor* Statement);

//Data structures.
uint8_t arithDeclareStruct(StatementDescriptor* Statement);
uint8_t arithDeclareUnion(StatementDescriptor* Statement);

//Control flow.
uint8_t arithConditionalIF(StatementDescriptor* Statement);
uint8_t arithConditionalELSE(StatementDescriptor* Statement);
uint8_t arithConditionalWHILE(StatementDescriptor* Statement);
uint8_t arithConditionalFOR(StatementDescriptor* Statement);
uint8_t arithForStep(StatementDescriptor* Statement);
uint8_t arithBreak(StatementDescriptor* Statement);
uint8_t arithContinue(StatementDescriptor* Statement);

//Blocks, used with Conditionals.
uint8_t arithCreateBlock(StatementDescriptor* Statement);
uint8_t arithEndBlock(StatementDescriptor* Statement);

//Called before every statement; an ELSE is only valid right after its IF closed.
void arithBeginStatement(uint8_t Opcode);
