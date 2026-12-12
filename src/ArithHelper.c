#include "Arith.h"
#include "JIT.h"

//How much to change stack based on different types.
enum _StackChangeArchs
{
    STACK_AARCH32_CONDITIONLESS = 0x04,
    STACK_AARCH32_CONDITIONAL = 0x04,

    STACK_AARCH64_CONDITIONLESS = 0x08,
    STACK_AARCH64_CONDITIONAL = 0x08,

    STACK_THUMB2_CONDITIONLESS = 0x04,
    STACK_THUMB2_CONDITIONAL = 0x06,

    //sub rsp, imm32 (REX.W 81 /5 id) and jcc rel32 (0F 8x cd).
    STACK_X64_CONDITIONLESS = 0x07,
    STACK_X64_CONDITIONAL = 0x06,
} StackChangeArchs;

enum _ArchVariableMaxSize
{
    ARCH_X64_MAXSIZE = 0x04,
    ARCH_X86_MAXSIZE = 0x08,

    ARCH_AARCH64_MAXSIZE = 0x08,
    ARCH_AARCH32_MAXSIZE = 0x04,

    ARCH_THUMB2_MAXSIZE = 0x04,
    ARCH_THUMB_MAXSIZE = 0x02,
} ArchVariableMaxSize;

static int8_t ArchVariableMaxSizes[] =
{
    //x64, x86
    ARCH_X64_MAXSIZE, ARCH_X86_MAXSIZE,

    //AARCH64/32
    ARCH_AARCH64_MAXSIZE, ARCH_AARCH32_MAXSIZE,

    //THUMB2/1
    ARCH_THUMB2_MAXSIZE, ARCH_THUMB_MAXSIZE
};

extern uint8_t _wendigoMainGlobalInputArch;
extern uint8_t _wendigoMainGlobalJITFlag;

//Function Data.
uint16_t _wendigoArithFunctionSignature = 0;
uint8_t _wendigoArithFunctionType = 0;

uint8_t _wendigoArithBlockNumber = 0;
uint8_t _wendigoArithJumpNumber = 0;

uint32_t _wendigoArithPrecedenceCount = 1;

//Variables.
VariableDescriptor* Variables = 0;
uint16_t MaxVariableCount = 0;
uint16_t VariableCount = 0;
uint32_t _wendigoArithGlobalHighestStackOffset = 0;

//Functions.
FunctionDescriptor* Functions = 0;
uint32_t _wendigoArithFunctionCount = 0;

//Structs.
StructDescriptor* Structs = 0;
uint16_t StructCount = 0;

//Conditionals.
uint32_t ConditionalCount = 0;

//Calls to functions not yet defined, patched in resolveCallFixups().
#define MAX_CALL_FIXUPS 256
static uint32_t CallFixupLocations[MAX_CALL_FIXUPS];
static uint32_t CallFixupSignatures[MAX_CALL_FIXUPS];
static uint32_t CallFixupCount = 0;

//Blocks.
static uint16_t BlockVariableListCount = 0;
static BlockDescriptor* BlockVariableList = { 0 };

//Buffer to store .text.
char* _wendigoAssemblerTextBuffer = 0;
uint32_t _wendigoAssemblerTextBufferLength = 0;

//Buffer to store variables .bss
char* _wendigoAssemblerBSSBuffer = 0;
uint32_t _wendigoAssemblerBSSBufferLength = 0;

//Buffer to store strings/read only .RODATA
char* _wendigoAssemblerRODATABuffer = 0;
uint32_t _wendigoAssemblerRODATABufferLength = 0;

uint8_t isOperator(int8_t Character)
{
    switch (Character)
    {
        //Arithmetic.
        case '*': return ORDER_MULTIPLY;
        case '+': return ORDER_ADDITION;
        case '-': return ORDER_SUBSTRACTION;
        case '/': return ORDER_DIVIDE;
        case '%': return ORDER_MODULUS;

        //Bitwise.
        case '^': return ORDER_XOR;
        case '|': return ORDER_OR;
        case '~': return ORDER_NOT;

        //Conditionals.
        case '>': return ORDER_GREATERTHAN;
        case '<': return ORDER_LESSTHAN;
        case '=': return ORDER_EQUALTO;

        case '&': return ORDER_REFERENCE;

        //Precedence.
        case '(': return 0;
        case ')': return 0;
    }

    return 0;
}

uint8_t getVariableSize(uint32_t Type)
{
    if (Type & CALI_DATATYPE_POINTER) return ArchVariableMaxSizes[_wendigoMainGlobalInputArch];
    return Type & CALI_DATATYPE_ALLSIZE;
}

uint8_t getTokens(TokenDescriptor* Tokens, StatementDescriptor* Statement)
{
    for (uint16_t x = 0; x < Statement->ArithmeticLength && Statement->Arithmetic[x] != ','; x++)
    {
        switch (Statement->Arithmetic[x])
        {
            //Constants.
            case '#':
            {
                uint32_t* ValuePtr = (uint32_t*)(Statement->Arithmetic + x + 1);
                Tokens->Type[Tokens->TokenCount] = TOKEN_TYPE_CONSTANT;
                Tokens->Tokens[Tokens->TokenCount++] = *ValuePtr;
                x += 4;
                continue;
            }

            //Variables.
            case '$':
            {
                uint32_t* ValuePtr = (uint32_t*)(Statement->Arithmetic + x + 1);
                Tokens->Type[Tokens->TokenCount] = TOKEN_TYPE_VARIABLE;
                Tokens->Tokens[Tokens->TokenCount++] = *ValuePtr;
                x += 4;
                continue;
            }

            //High-level datastructures.
            case '_':
            {
                //First byte determines which data structure it is.
                switch(Statement->Arithmetic[++x])
                {
                    //Struct.
                    case 's':
                        Tokens->Type[Tokens->TokenCount] = TOKEN_TYPE_STRUCT;
                        break;

                    //Union.
                    case 'u':
                        Tokens->Type[Tokens->TokenCount] = TOKEN_TYPE_UNION;
                        break;
                }

                uint32_t* ValuePtr = (uint32_t*)(Statement->Arithmetic + x + 1);
                Tokens->Tokens[Tokens->TokenCount++] = *ValuePtr;
                x += 4;
                continue;
            }

            //Functions.
            case '@':
            {
                uint32_t* ValuePtr = (uint32_t*)(Statement->Arithmetic + x + 1);
                Tokens->Type[Tokens->TokenCount] = TOKEN_TYPE_FUNCTION;
                Tokens->Tokens[Tokens->TokenCount] = *ValuePtr;
                
                //Getting Function Info.
                uint8_t ParamCount = *((char*)Statement->Arithmetic + x + 5);
                Tokens->FunctionParamCounts[Tokens->TokenCount] = ParamCount;

                x += 6;

                for(uint8_t y = 0; y < ParamCount; y++)
                {
                    uint8_t StringSize = *((char*)Statement->Arithmetic + x);

                    StatementDescriptor TempDescriptor = { 0 };
                    TempDescriptor.Arithmetic = Statement->Arithmetic + x + 1;
                    TempDescriptor.ArithmeticLength = StringSize;
                    TempDescriptor.Type = Functions[Tokens->Tokens[Tokens->TokenCount]].ParamTypes[y];

                    //Putting it into Token Descriptor.
                    Tokens->Functions[Tokens->TokenCount][y] = TempDescriptor;

                    x += 1 + TempDescriptor.ArithmeticLength;
                }

                Tokens->TokenCount++;
                x--;
                continue;
            }
        }

        if (isOperator(Statement->Arithmetic[x]))
        {
            Tokens->Type[Tokens->TokenCount] = TOKEN_TYPE_OPERATOR;
            Tokens->Tokens[Tokens->TokenCount++] = (*(Statement->Arithmetic + x));
            continue;
        }

        //Did not find Suitable Character.
        return 1;
    }

    Tokens->ReturnType = Statement->Type;
    return 0;
}

void getPrecedence(PrecedenceDescriptor* Orders, TokenDescriptor* Tokens)
{
    for (uint32_t x = 0; x < Tokens->TokenCount; x++)
        if (Tokens->Type[x] == TOKEN_TYPE_OPERATOR)
        {
            printf("Precedence: %d\n", Tokens->Tokens[x]);
            char* Pointer = (char*)&Tokens->Tokens[x];

            uint8_t Offset = isOperator(*Pointer);
            Orders->OperatorLocations[Offset][Orders->OperatorCounts[Offset]++] = x;
        }

    return;
}

//Have to fix this.
void optimiseArithmetic(TokenDescriptor* Tokens, PrecedenceDescriptor* Orders)
{
    if (Tokens->TokenCount == 1) return;

    for (uint8_t x = 0; x < OPERATOR_COUNT; x++)
        for (uint8_t y = 0; y < Orders->OperatorCounts[x]; y++)
        {
            uint32_t Offset = Orders->OperatorLocations[x][y];

            if (!Offset) continue;

            if (Tokens->Type[Offset - 1] == TOKEN_TYPE_CONSTANT && Tokens->Type[Offset + 1] == TOKEN_TYPE_CONSTANT)
            {
                uint32_t Value = 0;

                //Performing Calculation.
                switch (isOperator(*(char*)(Tokens->Tokens + Offset)))
                {
                    case ORDER_MULTIPLY:
                        Value = Tokens->Tokens[Offset - 1] * Tokens->Tokens[Offset + 1];
                        break;

                    case ORDER_DIVIDE:
                        Value = Tokens->Tokens[Offset - 1] / Tokens->Tokens[Offset + 1];
                        break;

                    case ORDER_ADDITION:
                        Value = Tokens->Tokens[Offset - 1] + Tokens->Tokens[Offset + 1];
                        break;

                    case ORDER_SUBSTRACTION:
                        Value = Tokens->Tokens[Offset - 1] + Tokens->Tokens[Offset + 1];
                        break;

                    default: return;
                }

                //Repairing Tokens.
                Tokens->TokenCount -= 2;
                Tokens->Tokens[Offset - 1] = Value;

                for (uint32_t z = Offset; Tokens->TokenCount; z++)
                    Tokens->Tokens[z] = Tokens->Tokens[z + 1];

                //Repairing Orders.
                Orders->OperatorCounts[x]--;
                for (uint32_t z = 0; z < Orders->OperatorCounts[x]; z++)
                    Orders->OperatorLocations[x][z] = Orders->OperatorLocations[x][z + 1];

                optimiseArithmetic(Tokens, Orders);
            }
            else continue;
        }

    return;
}

void addBlock(uint8_t Type)
{
    //Adding to the block.
    BlockVariableList[BlockVariableListCount].Location = _wendigoAssemblerTextBufferLength;
    BlockVariableList[BlockVariableListCount++].Type = Type;

    switch(_wendigoMainGlobalInputArch)
    {
        case ARCH_AARCH32:
            if (!Type) _wendigoAssemblerTextBufferLength += STACK_AARCH32_CONDITIONLESS;
            else if (Type == BLOCK_FUNCTION_SPECIFIER) _wendigoAssemblerTextBufferLength += STACK_AARCH32_CONDITIONLESS;
            else _wendigoAssemblerTextBufferLength += STACK_AARCH32_CONDITIONAL;
            return;

        case ARCH_AARCH64:
            if (!Type) _wendigoAssemblerTextBufferLength += STACK_AARCH64_CONDITIONLESS;
            else if (Type == BLOCK_FUNCTION_SPECIFIER) _wendigoAssemblerTextBufferLength += STACK_AARCH64_CONDITIONLESS;
            else _wendigoAssemblerTextBufferLength += STACK_AARCH64_CONDITIONAL;
            return;

        case ARCH_THUMB2:
            if(!Type) _wendigoAssemblerTextBufferLength += STACK_THUMB2_CONDITIONLESS;
            else if (Type == BLOCK_FUNCTION_SPECIFIER) _wendigoAssemblerTextBufferLength += STACK_THUMB2_CONDITIONLESS;
            else _wendigoAssemblerTextBufferLength += STACK_THUMB2_CONDITIONAL;
            return;
        
        case ARCH_X86:
            return;

        case ARCH_X64:
            if (!Type) _wendigoAssemblerTextBufferLength += STACK_X64_CONDITIONLESS;
            else if (Type == BLOCK_FUNCTION_SPECIFIER) _wendigoAssemblerTextBufferLength += STACK_X64_CONDITIONLESS;
            else _wendigoAssemblerTextBufferLength += STACK_X64_CONDITIONAL;
            return;

        default: 
            printf("MALLOC STACK CHANGE NOT SET, UNKNOWN ARCH!\n");
            exit(101);
            return;
    }

    return;
}

void removeBlock(uint32_t Amount)
{
    uint32_t Temp = _wendigoAssemblerTextBufferLength;
    AssemblerDescriptor LHS = { 0 }, RHS = { 0 };

    //Removal from block. (LAST IN FIRST OUT)
    uint8_t Type = BlockVariableList[--BlockVariableListCount].Type;
    _wendigoAssemblerTextBufferLength = BlockVariableList[BlockVariableListCount].Location;

    uint32_t ActualStackSize = 8;

    switch(Type)
    {
        case '!':
            assemblerEQ(Temp);
            break;

        case '=':
            assemblerNE(Temp);
            break;

        case '<':
            assemblerGT(Temp);
            break;

        case '>':
            assemblerLT(Temp);
            break;

        case 0:
            LHS.Type = ASSEMBLER_TYPE_REGISTER;
            LHS.RegisterSize = 3;
            LHS.Union.Register = REGISTER_STACKPOINTER;

           
            while (ActualStackSize <= Amount) ActualStackSize <<= 1;

            RHS.Type = ASSEMBLER_TYPE_IMMEDIATE;
            RHS.Union.Value = Amount;
            RHS.RegisterSize = 3;

            assemblerSub(&LHS, &RHS);
            break;

        default:
            LHS.Type = ASSEMBLER_TYPE_REGISTER;
            LHS.RegisterSize = 3;
            LHS.Union.Register = REGISTER_STACKPOINTER;

            while (ActualStackSize <= Amount) ActualStackSize <<= 1;

            RHS.Type = ASSEMBLER_TYPE_IMMEDIATE;
            RHS.Union.Value = Amount;
            RHS.RegisterSize = 3;

            assemblerSub(&LHS, &RHS);
            break;
    }

    _wendigoAssemblerTextBufferLength = Temp;
    return;
}

uint8_t arithCreateBlock(StatementDescriptor* Statement)
{
    ++_wendigoArithJumpNumber;
    ++_wendigoArithPrecedenceCount;

    addBlock(0);
    return 0;
}

uint8_t arithEndBlock(StatementDescriptor* Statement)
{
    removeBlock(BlockVariableList[BlockVariableListCount].Location);
    return 0;
}

uint8_t arithDeclareStruct(StatementDescriptor* Statement)
{
    uint16_t Signature = Statement->Signature;
    Structs[Signature].ByteSize = 0;

    //Parsing Types, making sure they're valid.
    uint16_t x = 0;
    for(; x < Statement->ArithmeticLength / 4; x++)
    {
        uint32_t Type = *((uint32_t*)(Statement->Arithmetic + x * 4));

        if (Type & CALI_DATATYPE_POINTER) Structs[Signature].ByteSize += 8;
        else if (Type & (CALI_DATATYPE_STRUCTURE << 16)) 
        {
            //Is a fancy data structure.
        }
        else Structs[Signature].ByteSize += Type & CALI_DATATYPE_ALLSIZE;
        
        Structs[Signature].ParamTypes[x] = Type;
    }

    Structs[Signature].ParamCount = x;
    return 0;
}

void addCallFixup(uint32_t Signature)
{
    if (CallFixupCount >= MAX_CALL_FIXUPS)
    {
        printf("Too many calls to functions that are not defined yet!\n");
        exit(1);
    }

    CallFixupLocations[CallFixupCount] = _wendigoAssemblerTextBufferLength;
    CallFixupSignatures[CallFixupCount++] = Signature;
}

//Re-emits each recorded call in place, now that its target has an address.
//Call instructions are a fixed size on every backend, so this overwrites exactly the original.
uint8_t resolveCallFixups(void)
{
    uint32_t End = _wendigoAssemblerTextBufferLength;

    for (uint32_t x = 0; x < CallFixupCount; x++)
    {
        if (!Functions[CallFixupSignatures[x]].doesExist)
        {
            printf("Call to function %u, which is never defined!\n", CallFixupSignatures[x]);
            return 1;
        }

        _wendigoAssemblerTextBufferLength = CallFixupLocations[x];
        assemblerCall(CallFixupSignatures[x]);
    }

    _wendigoAssemblerTextBufferLength = End;
    CallFixupCount = 0;
    return 0;
}

void initArith(void)
{
    if (_wendigoMainGlobalJITFlag) initJIT();

    //Zeroed, so doesExist is 0 for functions not defined yet.
    Functions = calloc(128, sizeof(FunctionDescriptor));
    if (!Functions) return;

    Structs = malloc(sizeof(StructDescriptor) * 128);
    if (!Structs) return;

    BlockVariableList = malloc(sizeof(StructDescriptor) * 128);
    if (!BlockVariableList) return;
    return;
}

void endArith(void)
{
    resolveCallFixups();
    fwrite(_wendigoAssemblerTextBuffer, 1, _wendigoAssemblerTextBufferLength, _wendigoMainGlobalOutputFile);

    free(_wendigoAssemblerTextBuffer);
    free(Functions);
    free(Structs);
    
    free(BlockVariableList);
    return;
}
