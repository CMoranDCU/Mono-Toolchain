#include "Arith.h"
#include "JIT.h"

extern uint8_t _wendigoMainGlobalInputArch;
extern uint8_t _wendigoMainGlobalJITFlag;

//Function Data.
uint16_t _wendigoArithFunctionSignature = 0;
uint32_t _wendigoArithFunctionCount = 0;

//Variables.
VariableDescriptor* Variables = 0;
uint32_t _wendigoArithGlobalHighestStackOffset = 0;

//Next free byte in the current function's frame.
uint32_t _wendigoArithStackTop = 0;

//How many entries each caller-provided buffer holds. (Indexed by signature)
uint32_t MaxVariableSlots = 0;
uint32_t MaxFunctionSlots = 0;
uint32_t MaxStructSlots = 0;
uint32_t MaxBlockSlots = 0;

//Read-only strings: .rodata offset of each DECLARESTRING, by signature.
uint32_t _wendigoStringOffsets[WENDIGO_MAX_STRINGS] = { 0 };
uint8_t _wendigoStringDefined[WENDIGO_MAX_STRINGS] = { 0 };

//Globals, by signature.
GlobalDescriptor _wendigoGlobals[WENDIGO_MAX_GLOBALS];

//Functions.
FunctionDescriptor* Functions = 0;

//Structs.
StructDescriptor* Structs = 0;

//Blocks.
static uint32_t BlockVariableListCount = 0;
static BlockDescriptor* BlockVariableList = 0;
static uint32_t _wendigoBlockIdentity = 0;

//Pending jumps of the current function.
typedef struct _PendingJump
{
    uint32_t Location;
    uint32_t Owner;
    uint8_t Condition;
    uint8_t Kind;
    uint8_t isResolved;
} PendingJump;

#define WENDIGO_MAX_PENDING_JUMPS 4096
static PendingJump _wendigoPendingJumps[WENDIGO_MAX_PENDING_JUMPS];
static uint32_t _wendigoPendingJumpCount = 0;

//Buffer to store .text.
int8_t* _wendigoAssemblerTextBuffer = 0;
uint32_t _wendigoAssemblerTextBufferLength = 0;
uint32_t _wendigoAssemblerTextBufferMaxLength = 0;

//Buffer to store variables .bss
int8_t* _wendigoAssemblerBSSBuffer = 0;
uint32_t _wendigoAssemblerBSSBufferLength = 0;
uint32_t _wendigoAssemblerBSSBufferMaxLength = 0;

//Buffer to store initialised globals .data
int8_t* _wendigoAssemblerDATABuffer = 0;
uint32_t _wendigoAssemblerDATABufferLength = 0;
uint32_t _wendigoAssemblerDATABufferMaxLength = 0;

//Buffer to store strings/read only .RODATA
int8_t* _wendigoAssemblerRODATABuffer = 0;
uint32_t _wendigoAssemblerRODATABufferLength = 0;
uint32_t _wendigoAssemblerRODATABufferMaxLength = 0;

static void zeroMemory(void* Destination, uint32_t Size)
{
    uint8_t* Bytes = (uint8_t*)Destination;
    for (uint32_t x = 0; x < Size; x++) Bytes[x] = 0;
}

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
        case '&': return ORDER_AND;

        case '[': return ORDER_SHIFTLEFT;
        case ']': return ORDER_SHIFTRIGHT;
    }

    return 0;
}

uint8_t isStructType(uint32_t Type)
{
    return !(Type & (CALI_DATATYPE_ALLSIZE | CALI_DATATYPE_POINTER));
}

uint32_t getVariableSize(uint32_t Type)
{
    if (Type & CALI_DATATYPE_POINTER) return assemblerABI.PointerSize;

    if (isStructType(Type))
    {
        uint16_t Structure = CALI_GETSTRUCTURE(Type);
        if (Structure >= MaxStructSlots || !Structs[Structure].isDeclared) return 0;
        return Structs[Structure].ByteSize;
    }

    return Type & CALI_DATATYPE_ALLSIZE;
}

uint8_t getTypeAlignment(uint32_t Type)
{
    if (isStructType(Type))
    {
        uint16_t Structure = CALI_GETSTRUCTURE(Type);
        if (Structure >= MaxStructSlots || !Structs[Structure].isDeclared) return 1;
        return Structs[Structure].Alignment;
    }

    uint32_t Size = getVariableSize(Type);
    return (uint8_t)(Size ? Size : 1);
}

static uint32_t readWord(char* Bytes)
{
    uint8_t* Data = (uint8_t*)Bytes;
    return (uint32_t)Data[0] | ((uint32_t)Data[1] << 8) | ((uint32_t)Data[2] << 16) | ((uint32_t)Data[3] << 24);
}

//Float literals in .rodata, shared between uses of the same value.
#define WENDIGO_MAX_FLOAT_LITERALS 256
static struct
{
    uint64_t Bits;
    uint32_t Offset;
    uint8_t Size;
} _wendigoFloatLiterals[WENDIGO_MAX_FLOAT_LITERALS];
static uint32_t _wendigoFloatLiteralCount = 0;

extern uint8_t _wendigoMainGlobalEndianFlag;

//Places a 4- or 8-byte IEEE-754 value in .rodata (aligned, in the target's byte order).
uint8_t addFloatLiteral(uint64_t Bits, uint8_t Size, uint32_t* Offset)
{
    for (uint32_t x = 0; x < _wendigoFloatLiteralCount; x++)
        if (_wendigoFloatLiterals[x].Bits == Bits && _wendigoFloatLiterals[x].Size == Size)
        {
            *Offset = _wendigoFloatLiterals[x].Offset;
            return 0;
        }

    uint32_t Position = (_wendigoAssemblerRODATABufferLength + Size - 1) & ~(uint32_t)(Size - 1);
    if (_wendigoFloatLiteralCount >= WENDIGO_MAX_FLOAT_LITERALS || Position + Size > _wendigoAssemblerRODATABufferMaxLength) return 1;

    for (uint32_t x = _wendigoAssemblerRODATABufferLength; x < Position; x++) _wendigoAssemblerRODATABuffer[x] = 0;

    for (uint8_t x = 0; x < Size; x++)
    {
        uint8_t Shift = (_wendigoMainGlobalEndianFlag == FLAG_BIG_ENDIAN) ? 8 * (Size - 1 - x) : 8 * x;
        _wendigoAssemblerRODATABuffer[Position + x] = (int8_t)(Bits >> Shift);
    }

    _wendigoAssemblerRODATABufferLength = Position + Size;

    _wendigoFloatLiterals[_wendigoFloatLiteralCount].Bits = Bits;
    _wendigoFloatLiterals[_wendigoFloatLiteralCount].Size = Size;
    _wendigoFloatLiterals[_wendigoFloatLiteralCount++].Offset = Position;

    *Offset = Position;
    return 0;
}

uint8_t getTokens(TokenDescriptor* Tokens, StatementDescriptor* Statement)
{
    for (uint16_t x = 0; x < Statement->ArithmeticLength && Statement->Arithmetic[x] != ','; x++)
    {
        if (Tokens->TokenCount >= WENDIGO_MAX_TOKENS) return 1;

        //Every prefixed token carries a 4-byte value (8 for a double literal).
        char Prefix = Statement->Arithmetic[x];
        if ((Prefix == '#' || Prefix == '$' || Prefix == '"' || Prefix == '`' || Prefix == '@' || Prefix == ':') && x + 4 >= Statement->ArithmeticLength) return 1;
        if (Prefix == '.' && x + 8 >= Statement->ArithmeticLength) return 1;

        switch (Prefix)
        {
            //Float / double literals: placed in .rodata, the token holds their offset.
            case ':':
            case '.':
            {
                uint8_t Size = (Prefix == ':') ? 4 : 8;
                uint64_t Bits = readWord(Statement->Arithmetic + x + 1);
                if (Size == 8) Bits |= (uint64_t)readWord(Statement->Arithmetic + x + 5) << 32;

                uint32_t Offset = 0;
                if (addFloatLiteral(Bits, Size, &Offset)) return 1;

                Tokens->Type[Tokens->TokenCount] = (Size == 4) ? TOKEN_TYPE_FLOAT32 : TOKEN_TYPE_FLOAT64;
                Tokens->Tokens[Tokens->TokenCount++] = Offset;
                x += Size;
                continue;
            }

            //Constants.
            case '#':
                Tokens->Type[Tokens->TokenCount] = TOKEN_TYPE_CONSTANT;
                Tokens->Tokens[Tokens->TokenCount++] = readWord(Statement->Arithmetic + x + 1);
                x += 4;
                continue;

            //Variables. (Member index in the upper 16 bits for structs)
            case '$':
            {
                uint32_t Value = readWord(Statement->Arithmetic + x + 1);
                if (CALI_GETSIGNATURE(Value) >= MaxVariableSlots) return 1;

                Tokens->Type[Tokens->TokenCount] = TOKEN_TYPE_VARIABLE;
                Tokens->Tokens[Tokens->TokenCount++] = Value;
                x += 4;
                continue;
            }

            //Globals.
            case '`':
            {
                uint32_t Value = readWord(Statement->Arithmetic + x + 1);
                if (CALI_GETSIGNATURE(Value) >= WENDIGO_MAX_GLOBALS || !_wendigoGlobals[CALI_GETSIGNATURE(Value)].isDefined) return 1;

                Tokens->Type[Tokens->TokenCount] = TOKEN_TYPE_GLOBAL;
                Tokens->Tokens[Tokens->TokenCount++] = Value;
                x += 4;
                continue;
            }

            //Address of a read-only string.
            case '"':
            {
                uint32_t Value = readWord(Statement->Arithmetic + x + 1);
                if (Value >= WENDIGO_MAX_STRINGS || !_wendigoStringDefined[Value]) return 1;

                Tokens->Type[Tokens->TokenCount] = TOKEN_TYPE_STRING;
                Tokens->Tokens[Tokens->TokenCount++] = Value;
                x += 4;
                continue;
            }

            //'_' 's'|'u' signature: size in bytes of a struct or union, as a constant.
            case '_':
            {
                if (x + 5 >= Statement->ArithmeticLength) return 1;

                char Kind = Statement->Arithmetic[x + 1];
                uint32_t Value = readWord(Statement->Arithmetic + x + 2);
                if ((Kind != 's' && Kind != 'u') || Value >= MaxStructSlots || !Structs[Value].isDeclared) return 1;
                if ((Kind == 'u') != (Structs[Value].isUnion != 0)) return 1;

                Tokens->Type[Tokens->TokenCount] = TOKEN_TYPE_CONSTANT;
                Tokens->Tokens[Tokens->TokenCount++] = Structs[Value].ByteSize;
                x += 5;
                continue;
            }

            //Functions.
            case '@':
            {
                uint32_t Signature = readWord(Statement->Arithmetic + x + 1);
                if (Signature >= MaxFunctionSlots) return 1;

                Tokens->Type[Tokens->TokenCount] = TOKEN_TYPE_FUNCTION;
                Tokens->Tokens[Tokens->TokenCount] = Signature;

                //Getting Function Info.
                uint8_t ParamCount = (uint8_t)Statement->Arithmetic[x + 5];
                if (ParamCount > 32) return 1;
                Tokens->FunctionParamCounts[Tokens->TokenCount] = ParamCount;

                x += 6;
                Tokens->FunctionArguments[Tokens->TokenCount] = Statement->Arithmetic + x;

                //Check the argument list fits; it is tokenised when the call is emitted.
                for (uint8_t y = 0; y < ParamCount; y++)
                {
                    if (x >= Statement->ArithmeticLength) return 1;
                    uint8_t StringSize = (uint8_t)Statement->Arithmetic[x];
                    if (x + 1 + StringSize > Statement->ArithmeticLength) return 1;

                    x += 1 + StringSize;
                }

                Tokens->TokenCount++;
                x--;
                continue;
            }
        }

        if (isOperator(Prefix))
        {
            Tokens->Type[Tokens->TokenCount] = TOKEN_TYPE_OPERATOR;
            Tokens->Tokens[Tokens->TokenCount++] = (uint8_t)Prefix;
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
            uint8_t Offset = isOperator((int8_t)Tokens->Tokens[x]);
            if (Offset < OPERATOR_COUNT && Orders->OperatorCounts[Offset] < WENDIGO_MAX_TOKENS / 2)
                Orders->OperatorLocations[Offset][Orders->OperatorCounts[Offset]++] = x;
        }

    return;
}

//Binding strength of an operator for constant folding. 0 = binds more loosely than + - * /.
static uint8_t foldPrecedence(uint32_t Operator)
{
    switch ((char)Operator)
    {
        case '~':
        case '&': return 3;     //May be unary, binding to the operand after it.

        case '*':
        case '/':
        case '%': return 2;

        case '+':
        case '-': return 1;
    }

    //Shifts, bitwise and comparison operators.
    return 0;
}

//Folds "constant op constant" into one constant where that does not change the meaning
//of the expression, then repeats until nothing more folds. Only exact results are folded
//(no 32-bit wrap, no negative division operands), since operand width and signedness
//are not known here.
void optimiseArithmetic(TokenDescriptor* Tokens, PrecedenceDescriptor* Orders)
{
    uint8_t Folded = 1;

    while (Folded && Tokens->TokenCount >= 3)
    {
        Folded = 0;

        for (uint32_t Offset = 1; Offset + 1 < Tokens->TokenCount; Offset++)
        {
            if (Tokens->Type[Offset] != TOKEN_TYPE_OPERATOR) continue;
            if (Tokens->Type[Offset - 1] != TOKEN_TYPE_CONSTANT || Tokens->Type[Offset + 1] != TOKEN_TYPE_CONSTANT) continue;

            uint32_t Operator = Tokens->Tokens[Offset];
            uint8_t Precedence = foldPrecedence(Operator);
            if (Precedence != 1 && Precedence != 2) continue;

            //The constant on the left must not belong to a unary operator or a tighter one.
            if (Offset >= 2 && Tokens->Type[Offset - 2] == TOKEN_TYPE_OPERATOR)
            {
                uint32_t Left = Tokens->Tokens[Offset - 2];
                uint8_t LeftPrecedence = foldPrecedence(Left);

                //Unary operators sit at the start or after another operator.
                uint8_t isUnaryLeft = (Offset == 2) || Tokens->Type[Offset - 3] == TOKEN_TYPE_OPERATOR;
                if (isUnaryLeft) continue;

                uint8_t Safe = (LeftPrecedence < Precedence);
                if (Left == '+' && Precedence == 1) Safe = 1;
                if (Left == '*' && Operator == '*') Safe = 1;
                if (!Safe) continue;
            }

            //Right neighbour: "2 + 3 * a" must not become "5 * a".
            if (Offset + 2 < Tokens->TokenCount && Tokens->Type[Offset + 2] == TOKEN_TYPE_OPERATOR)
                if (foldPrecedence(Tokens->Tokens[Offset + 2]) > Precedence) continue;

            uint32_t First = Tokens->Tokens[Offset - 1];
            uint32_t Second = Tokens->Tokens[Offset + 1];
            uint64_t Exact = 0;

            switch ((char)Operator)
            {
                case '*': Exact = (uint64_t)First * Second; break;
                case '+': Exact = (uint64_t)First + Second; break;

                case '-':
                    if (First < Second) continue;
                    Exact = First - Second;
                    break;

                case '/':
                case '%':
                    //Leave division by zero and negative operands for run time.
                    if (!Second || First > 0x7FFFFFFF || Second > 0x7FFFFFFF) continue;
                    Exact = (Operator == '/') ? First / Second : First % Second;
                    break;

                default: continue;
            }

            if (Exact > WENDIGO_CONSTANT_MAX) continue;

            //Replace the three tokens with the result, shifting the rest down by two.
            Tokens->Tokens[Offset - 1] = (uint32_t)Exact;
            Tokens->TokenCount -= 2;

            for (uint32_t z = Offset; z < Tokens->TokenCount; z++)
            {
                Tokens->Tokens[z] = Tokens->Tokens[z + 2];
                Tokens->Type[z] = Tokens->Type[z + 2];
                Tokens->FunctionParamCounts[z] = Tokens->FunctionParamCounts[z + 2];
                Tokens->FunctionArguments[z] = Tokens->FunctionArguments[z + 2];
            }

            Folded = 1;
            break;
        }
    }

    //Operator locations have moved, so rebuild them.
    for (uint32_t x = 0; x < OPERATOR_COUNT; x++) Orders->OperatorCounts[x] = 0;
    getPrecedence(Orders, Tokens);
    return;
}

//Stack frames.
//Every variable gets its own slot at [sp + offset], aligned to its size. The function
//prologue reserves the whole frame once, so nothing inside the body moves the stack.
uint32_t allocateStackSlot(uint32_t Size)
{
    uint32_t Alignment = 1;
    while (Alignment < Size && Alignment < 8) Alignment <<= 1;

    uint32_t Offset = (_wendigoArithStackTop + Alignment - 1) & ~(Alignment - 1);
    _wendigoArithStackTop = Offset + Size;

    if (_wendigoArithStackTop > _wendigoArithGlobalHighestStackOffset)
        _wendigoArithGlobalHighestStackOffset = _wendigoArithStackTop;

    return Offset;
}

//Size of "sub sp, N" so that sp is aligned for calls once the frame is allocated.
uint32_t getFrameSize(void)
{
    uint32_t Alignment = assemblerABI.StackAlignment;
    uint32_t Entry = assemblerABI.EntryStackBytes;
    uint32_t Size = ((_wendigoArithGlobalHighestStackOffset + Entry + Alignment - 1) & ~(Alignment - 1)) - Entry;

    if (assemblerABI.RoundFrameSize) Size = assemblerABI.RoundFrameSize(Size);
    return Size;
}

uint32_t reserveHole(uint32_t Size)
{
    uint32_t Location = _wendigoAssemblerTextBufferLength;
    _wendigoAssemblerTextBufferLength += Size;
    return Location;
}

//Pads from the current position to End with no-ops. Fails if the code overran the hole.
static uint8_t padTo(uint32_t End)
{
    if (_wendigoAssemblerTextBufferLength > End) return 1;
    if (_wendigoAssemblerTextBufferLength == End) return 0;

    return assemblerNop(End - _wendigoAssemblerTextBufferLength);
}

//Writes "add/sub sp, Amount" into a hole made by reserveHole(StackHoleSize).
uint8_t patchStackAdjustment(uint32_t Location, uint8_t isAdd, uint32_t Amount)
{
    if (assemblerABI.MaximumFrameSize && Amount > assemblerABI.MaximumFrameSize) return 1;

    uint32_t Temp = _wendigoAssemblerTextBufferLength;
    _wendigoAssemblerTextBufferLength = Location;

    AssemblerDescriptor LHS = { 0 }, RHS = { 0 };
    LHS.Type = ASSEMBLER_TYPE_REGISTER;
    LHS.RegisterSize = 3;
    LHS.Union.Register = REGISTER_STACKPOINTER;

    RHS.Type = ASSEMBLER_TYPE_IMMEDIATE;
    RHS.RegisterSize = 3;
    RHS.Union.Value = Amount;

    uint8_t Result = 0;
    if (Amount) Result = isAdd ? assemblerAdd(&LHS, &RHS) : assemblerSub(&LHS, &RHS);
    if (!Result) Result = padTo(Location + assemblerABI.StackHoleSize);

    _wendigoAssemblerTextBufferLength = Temp;
    return Result;
}

static uint32_t branchSize(uint8_t Condition)
{
    return (Condition == CONDITION_ALWAYS) ? assemblerABI.JumpHoleSize : assemblerABI.BranchHoleSize;
}

uint8_t patchBranch(uint32_t Location, uint8_t Condition, uint32_t Target)
{
    uint32_t Temp = _wendigoAssemblerTextBufferLength;
    _wendigoAssemblerTextBufferLength = Location;

    uint8_t Result = assemblerBranch(Condition, Target);
    if (!Result) Result = padTo(Location + branchSize(Condition));

    _wendigoAssemblerTextBufferLength = Temp;
    return Result;
}

uint8_t emitBranch(uint8_t Condition, uint32_t Target)
{
    uint32_t Location = reserveHole(branchSize(Condition));
    return patchBranch(Location, Condition, Target);
}

//Blocks.
uint32_t newBlockIdentity(void)
{
    return ++_wendigoBlockIdentity;
}

BlockDescriptor* addBlock(uint8_t Type)
{
    if (BlockVariableListCount >= MaxBlockSlots) return 0;

    BlockDescriptor* Block = &BlockVariableList[BlockVariableListCount++];
    zeroMemory(Block, sizeof(BlockDescriptor));

    Block->Location = _wendigoAssemblerTextBufferLength;
    Block->StackTop = _wendigoArithStackTop;
    Block->Type = Type;
    Block->Identity = newBlockIdentity();

    //The function body's hole holds "sub sp, FrameSize".
    if (Type == BLOCK_FUNCTION_SPECIFIER) reserveHole(assemblerABI.StackHoleSize);
    return Block;
}

BlockDescriptor* currentBlock(void)
{
    if (!BlockVariableListCount) return 0;
    return &BlockVariableList[BlockVariableListCount - 1];
}

BlockDescriptor* blockAt(uint32_t Depth)
{
    if (Depth >= BlockVariableListCount) return 0;
    return &BlockVariableList[BlockVariableListCount - 1 - Depth];
}

uint32_t blockDepth(void)
{
    return BlockVariableListCount;
}

//Closes the innermost block's scope: slots of its variables become free again.
uint8_t popBlock(void)
{
    if (!BlockVariableListCount) return 1;

    BlockDescriptor* Block = &BlockVariableList[--BlockVariableListCount];
    if (Block->Type != BLOCK_FUNCTION_SPECIFIER) _wendigoArithStackTop = Block->StackTop;
    return 0;
}

//Returns the type of the innermost open block, or 0xFF if none is open.
uint8_t currentBlockType(void)
{
    if (!BlockVariableListCount) return 0xFF;
    return BlockVariableList[BlockVariableListCount - 1].Type;
}

uint8_t addPendingJump(uint32_t Location, uint8_t Condition, uint8_t Kind, uint32_t Owner)
{
    if (_wendigoPendingJumpCount >= WENDIGO_MAX_PENDING_JUMPS) return 1;

    PendingJump* Jump = &_wendigoPendingJumps[_wendigoPendingJumpCount++];
    Jump->Location = Location;
    Jump->Owner = Owner;
    Jump->Condition = Condition;
    Jump->Kind = Kind;
    Jump->isResolved = 0;
    return 0;
}

uint8_t resolvePendingJumps(uint32_t Owner, uint8_t Kind, uint32_t Target, uint8_t includeResolved)
{
    for (uint32_t x = 0; x < _wendigoPendingJumpCount; x++)
    {
        PendingJump* Jump = &_wendigoPendingJumps[x];
        if (Jump->Owner != Owner || Jump->Kind != Kind) continue;
        if (Jump->isResolved && !includeResolved) continue;

        if (patchBranch(Jump->Location, Jump->Condition, Target)) return 1;
        Jump->isResolved = 1;
    }

    return 0;
}

//Called when a function starts: pending jumps never cross functions.
void arithResetPendingJumps(void)
{
    _wendigoPendingJumpCount = 0;
}

uint8_t arithCreateBlock(StatementDescriptor* Statement)
{
    return addBlock(BLOCK_PLAIN) ? 0 : 1;
}

//Struct and union declarations. Members are laid out like C: each at the next offset
//aligned to its own alignment; the size is rounded up to the largest alignment.
static uint8_t declareAggregate(StatementDescriptor* Statement, uint8_t isUnion)
{
    uint32_t Signature = Statement->Signature;
    if (Signature >= MaxStructSlots || Structs[Signature].isDeclared) return 1;

    uint16_t Count = Statement->ArithmeticLength / 4;
    if (!Count || Count > 16 || Statement->ArithmeticLength % 4) return 1;

    StructDescriptor* Struct = &Structs[Signature];
    zeroMemory(Struct, sizeof(StructDescriptor));

    uint32_t Offset = 0, Size = 0;
    uint8_t Alignment = 1;

    for (uint16_t x = 0; x < Count; x++)
    {
        uint32_t Type = readWord(Statement->Arithmetic + x * 4);
        uint32_t MemberSize = getVariableSize(Type);
        uint8_t MemberAlignment = getTypeAlignment(Type);

        //Unknown/undeclared member type.
        if (!MemberSize) return 1;

        if (MemberAlignment > Alignment) Alignment = MemberAlignment;

        if (isUnion)
        {
            Struct->Offsets[x] = 0;
            if (MemberSize > Size) Size = MemberSize;
        }
        else
        {
            Offset = (Offset + MemberAlignment - 1) & ~(uint32_t)(MemberAlignment - 1);
            Struct->Offsets[x] = Offset;
            Offset += MemberSize;
            Size = Offset;
        }

        Struct->ParamTypes[x] = Type;
    }

    Struct->ParamCount = Count;
    Struct->Alignment = Alignment;
    Struct->ByteSize = (Size + Alignment - 1) & ~(uint32_t)(Alignment - 1);
    Struct->isUnion = isUnion;
    Struct->isDeclared = 1;
    return 0;
}

uint8_t arithDeclareStruct(StatementDescriptor* Statement)
{
    return declareAggregate(Statement, 0);
}

uint8_t arithDeclareUnion(StatementDescriptor* Statement)
{
    return declareAggregate(Statement, 1);
}

uint8_t initArith(WILDescriptor* WILDetails, AllocatorDescriptor* AllocationDetails)
{
    if (initAssembler(WILDetails)) return 1;

    Functions = (FunctionDescriptor*)AllocationDetails->FunctionBuffer;
    Variables = (VariableDescriptor*)AllocationDetails->VariableBuffer;
    Structs = (StructDescriptor*)AllocationDetails->StructBuffer;
    BlockVariableList = (BlockDescriptor*)AllocationDetails->BlockBuffer;

    MaxVariableSlots = AllocationDetails->VariableBufferSize / sizeof(VariableDescriptor);
    MaxFunctionSlots = AllocationDetails->FunctionBufferSize / sizeof(FunctionDescriptor);
    MaxStructSlots = AllocationDetails->StructBufferSize / sizeof(StructDescriptor);
    MaxBlockSlots = AllocationDetails->BlockBufferSize / sizeof(BlockDescriptor);

    //Every compilation starts from a clean slate.
    zeroMemory(Functions, MaxFunctionSlots * sizeof(FunctionDescriptor));
    zeroMemory(Variables, MaxVariableSlots * sizeof(VariableDescriptor));
    zeroMemory(Structs, MaxStructSlots * sizeof(StructDescriptor));

    zeroMemory(_wendigoStringOffsets, sizeof(_wendigoStringOffsets));
    zeroMemory(_wendigoStringDefined, sizeof(_wendigoStringDefined));
    zeroMemory(_wendigoGlobals, sizeof(_wendigoGlobals));

    BlockVariableListCount = 0;
    _wendigoFloatLiteralCount = 0;
    _wendigoBlockIdentity = 0;
    _wendigoPendingJumpCount = 0;

    _wendigoArithFunctionSignature = 0;
    _wendigoArithFunctionCount = 0;
    _wendigoArithStackTop = 0;
    _wendigoArithGlobalHighestStackOffset = 0;

    assemblerReset();
    return 0;
}

void endArith(WILDescriptor* WILDetails)
{
    *WILDetails->WILTEXTOutputBufferSize = _wendigoAssemblerTextBufferLength;
    *WILDetails->WILBSSOutputBufferSize = _wendigoAssemblerBSSBufferLength;
    *WILDetails->WILRODATAOutputBufferSize = _wendigoAssemblerRODATABufferLength;
    *WILDetails->WILDATAOutputBufferSize = _wendigoAssemblerDATABufferLength;
    return;
}
