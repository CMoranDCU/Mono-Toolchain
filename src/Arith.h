#include "Includes.h"
#include "Assembler.h"

#define BLOCK_FUNCTION_SPECIFIER 'f'

//ALI
#define ALI_SIZE_8      0b00000001
#define ALI_SIZE_16     0b00000010
#define ALI_SIZE_32     0b00000100
#define ALI_SIZE_64     0b00001000

#define ALI_TYPE_FNC    0b00010000
#define ALI_TYPE_FLT    0b00100000
#define ALI_TYPE_PTR    0b01000000
#define ALI_TYPE_SGN    0b10000000

//Global Data.
extern FILE* _wendigoMainGlobalOutputFile;

extern uint8_t _wendigoArithBlockNumber;
extern uint8_t _wendigoArithJumpNumber;

extern uint16_t _wendigoArithFunctionSignature;
extern uint8_t _wendigoArithFunctionType;
extern uint32_t _wendigoArithPrecedenceCount;

extern VariableDescriptor* Variables;
extern uint16_t MaxVariableCount;
extern uint16_t VariableCount;

extern FunctionDescriptor* Functions;
extern StructDescriptor* Structs;

extern uint32_t ConditionalCount;


//Initialisation of Functions.
void initArith(void);
void endArith(void);

//Helper Functions.
uint8_t isOperator(int8_t Character);

uint8_t getVariableSize(uint32_t Type);
uint8_t getTokens(TokenDescriptor* Tokens, StatementDescriptor* Statement);
void getPrecedence(PrecedenceDescriptor* Orders, TokenDescriptor* Tokens);

void optimiseArithmetic(TokenDescriptor* Tokens, PrecedenceDescriptor* Orders);

void addCallFixup(uint32_t Signature);
uint8_t resolveCallFixups(void);

void addBlock(uint8_t Type);
void removeBlock(uint32_t Amount);

//Functions.
uint8_t arithCreateFunction(StatementDescriptor* Statement);
uint8_t arithEndFunction(StatementDescriptor* Statement);
uint8_t arithReturnFunction(StatementDescriptor* Statement);

//Variables.
uint8_t arithCreateVariable(StatementDescriptor* Statement);
uint8_t arithChangeVariable(StatementDescriptor* Statement);
uint8_t arithDereferenceVariable(StatementDescriptor* Statement);

//Data structures.
uint8_t arithDeclareStruct(StatementDescriptor* Statement);
uint8_t arithDeclareUnion(StatementDescriptor* Statement);

//Conditionals.
uint8_t arithConditionalIF(StatementDescriptor* Statement);
uint8_t arithConditionalWHILE(StatementDescriptor* Statement);
uint8_t arithConditionalFOR(StatementDescriptor* Statement);

//Blocks, used with Conditionals.
uint8_t arithCreateBlock(StatementDescriptor* Statement);
uint8_t arithEndBlock(StatementDescriptor* Statement);