#include "Arith.h"
#include "Translate.h"
#include "AOT.h"

extern uint32_t _wendigoArithFunctionCount;
extern uint8_t _wendigoMainGlobalEndianFlag;
void arithResetPendingJumps(void);

static uint32_t _wendigoFunctionTEXTOffset = 0;
static uint8_t _wendigoIsInFunction = 0;

//Size code (0..3) for a byte count, or 0xFF.
static uint8_t sizeCode(uint32_t Bytes)
{
    switch (Bytes)
    {
        case 1: return 0;
        case 2: return 1;
        case 4: return 2;
        case 8: return 3;
    }

    return 0xFF;
}

static void setDescriptorRegisterSize(AssemblerDescriptor* Descriptor, uint32_t Type)
{
    Descriptor->RegisterSize = sizeCode(getVariableSize(Type));
}

//Loads sign-extend for signed scalar types.
static uint8_t isSignedType(uint32_t Type)
{
    return (Type & CALI_DATATYPE_SIGNED) && !(Type & CALI_DATATYPE_POINTER) && !isStructType(Type);
}

//C's usual arithmetic conversions, roughly: an operand that is a pointer or an unsigned
//type of at least 32 bits makes the whole expression unsigned. Narrower unsigned types
//promote to signed int.
static uint8_t makesUnsigned(uint32_t Type)
{
    if (Type & CALI_DATATYPE_POINTER) return 1;
    if (isStructType(Type)) return 0;
    return !(Type & CALI_DATATYPE_SIGNED) && getVariableSize(Type) >= 4;
}

static AssemblerDescriptor registerDescriptor(uint8_t Register, uint8_t Size)
{
    AssemblerDescriptor Descriptor = { 0 };
    Descriptor.Type = ASSEMBLER_TYPE_REGISTER;
    Descriptor.Union.Register = Register;
    Descriptor.RegisterSize = Size;
    return Descriptor;
}

static AssemblerDescriptor slotDescriptor(uint32_t Offset, uint8_t Size)
{
    AssemblerDescriptor Descriptor = { 0 };
    Descriptor.Type = ASSEMBLER_TYPE_VARIABLE;
    Descriptor.Union.Value = Offset;
    Descriptor.RegisterSize = Size;
    return Descriptor;
}

static AssemblerDescriptor immediateDescriptor(uint32_t Value, uint8_t Size, uint8_t isSigned)
{
    AssemblerDescriptor Descriptor = { 0 };
    Descriptor.Type = ASSEMBLER_TYPE_IMMEDIATE;
    Descriptor.Union.Value = Value;
    Descriptor.RegisterSize = Size;
    Descriptor.isSigned = isSigned;
    return Descriptor;
}

//Widest register size the target has.
static uint8_t clampWidth(uint8_t Width)
{
    return (Width > assemblerABI.MaximumRegisterSize) ? assemblerABI.MaximumRegisterSize : Width;
}

//Stack offset and type of a variable token. The low 16 bits are the variable's
//signature; for a struct variable the upper 16 bits select the member.
static uint8_t resolveVariable(uint32_t Token, uint32_t* Offset, uint32_t* Type)
{
    uint32_t Signature = CALI_GETSIGNATURE(Token);
    if (Signature >= MaxVariableSlots) return 1;

    *Offset = Variables[Signature].StackOffset;
    *Type = Variables[Signature].Type;

    if (isStructType(*Type))
    {
        uint16_t StructSignature = CALI_GETSTRUCTURE(*Type);
        uint16_t Member = CALI_GETSUBSIGNATURE(Token);
        if (StructSignature >= MaxStructSlots || Member >= Structs[StructSignature].ParamCount) return 1;

        *Offset += Structs[StructSignature].Offsets[Member];
        *Type = Structs[StructSignature].ParamTypes[Member];
    }

    return 0;
}

//Section, offset and type of a global token (member << 16 for struct globals).
static uint8_t resolveGlobal(uint32_t Token, uint8_t* Section, uint32_t* Offset, uint32_t* Type)
{
    uint32_t Signature = CALI_GETSIGNATURE(Token);
    if (Signature >= WENDIGO_MAX_GLOBALS || !_wendigoGlobals[Signature].isDefined) return 1;

    GlobalDescriptor* Global = &_wendigoGlobals[Signature];
    *Section = Global->Section;
    *Offset = Global->Offset;
    *Type = Global->Type;

    if (isStructType(*Type))
    {
        uint16_t StructSignature = CALI_GETSTRUCTURE(*Type);
        uint16_t Member = CALI_GETSUBSIGNATURE(Token);
        if (StructSignature >= MaxStructSlots || Member >= Structs[StructSignature].ParamCount) return 1;

        *Offset += Structs[StructSignature].Offsets[Member];
        *Type = Structs[StructSignature].ParamTypes[Member];
    }

    return 0;
}

//Length in bytes of the token starting at Arithmetic. (Same layout getTokens reads)
static uint16_t tokenLength(char* Arithmetic, uint16_t Remaining)
{
    switch (Arithmetic[0])
    {
        case '#':
        case '$':
        case '"':
        case '`':
        case ':':
            return 5;

        //Double literal.
        case '.':
            return 9;

        case '_':
            return 6;

        //Condition connectors "?&" and "?|".
        case '?':
            return 2;

        case '@':
        {
            if (Remaining < 6) return Remaining;

            uint16_t Length = 6;
            uint8_t ParamCount = (uint8_t)Arithmetic[5];

            for (uint8_t y = 0; y < ParamCount && Length < Remaining; y++)
                Length += 1 + (uint8_t)Arithmetic[Length];

            return Length;
        }
    }

    return 1;
}

//Length of the next comma-separated part of an expression list.
static uint16_t segmentLength(char* Arithmetic, uint16_t Remaining)
{
    uint16_t x = 0;
    while (x < Remaining && Arithmetic[x] != ',') x += tokenLength(Arithmetic + x, Remaining - x);

    return (x > Remaining) ? Remaining : x;
}

/*
    Expression code generation (precedence climbing).

    The result is always left in the primary register. A right-hand operand that is a
    constant, variable or global is applied directly (loaded into the secondary register).
    Anything larger (a sub-expression that binds tighter, a unary operator, a call) is
    evaluated after spilling the left-hand value to a temporary frame slot, so nothing
    held in a register can be overwritten and [sp + offset] addressing stays valid.

    Precedence follows C: unary ~ - & * > * / % > + - > << >> > & > ^ > |, left-associative.
    In the IL, << is '[' and >> is ']'. Comparisons are split off before an expression
    gets here.

    Width: 64-bit if anything involved is 64-bit (on 64-bit targets), else 32-bit.
    Signedness: see makesUnsigned(). It selects signed/unsigned division, remainder,
    right shift and the extension of 32-bit constants.
*/
typedef struct _ExpressionState
{
    TokenDescriptor* Tokens;
    uint32_t Position;

    uint8_t Width;
    uint8_t isSigned;

    //Type of the value last placed in the primary register. (For unary *)
    uint32_t LastType;
} ExpressionState;

#define EXPRESSION_TEMPORARY_SIZE 8

static uint8_t evaluateExpression(StatementDescriptor* Statement, TokenDescriptor* Tokens);
static uint8_t parseBinary(ExpressionState* State, uint8_t MinimumPrecedence);

static uint8_t binaryPrecedence(uint32_t Operator)
{
    switch ((char)Operator)
    {
        case '*':
        case '/':
        case '%': return 6;

        case '+':
        case '-': return 5;

        case '[':
        case ']': return 4;

        case '&': return 3;
        case '^': return 2;
        case '|': return 1;
    }

    return 0;
}

//Type of a token's value, for width and signedness. 0 if it has none (operators, constants).
static uint32_t tokenValueType(TokenDescriptor* Tokens, uint32_t Index)
{
    uint32_t Offset = 0, Type = 0;
    uint8_t Section = 0;

    switch (Tokens->Type[Index])
    {
        case TOKEN_TYPE_VARIABLE:
            if (resolveVariable(Tokens->Tokens[Index], &Offset, &Type)) return 0;
            return Type;

        case TOKEN_TYPE_GLOBAL:
            if (resolveGlobal(Tokens->Tokens[Index], &Section, &Offset, &Type)) return 0;
            return Type;

        case TOKEN_TYPE_STRING:
            return CALI_DATATYPE_POINTER | CALI_DATATYPE_SIZE8;

        case TOKEN_TYPE_FUNCTION:
            return Functions[Tokens->Tokens[Index]].Type;
    }

    return 0;
}

static void expressionProperties(TokenDescriptor* Tokens, uint8_t* Width, uint8_t* isSigned)
{
    uint8_t Size = 2, Signed = 1;

    //The destination's width counts (x : s8 = a_s4 + 1 is computed in 64 bits).
    if (Tokens->ReturnType && !isStructType(Tokens->ReturnType) && getVariableSize(Tokens->ReturnType) == 8) Size = 3;

    for (uint32_t x = 0; x < Tokens->TokenCount; x++)
    {
        //&x is pointer-sized.
        if (Tokens->Type[x] == TOKEN_TYPE_OPERATOR && (char)Tokens->Tokens[x] == '&' && assemblerABI.PointerSize == 8) Size = 3;

        uint32_t Type = tokenValueType(Tokens, x);
        if (!Type || isStructType(Type)) continue;

        if (getVariableSize(Type) == 8) Size = 3;
        if (makesUnsigned(Type)) Signed = 0;
    }

    *Width = clampWidth(Size);
    *isSigned = Signed;
}

//Loads a constant, variable or global token into Register at the expression's width.
static uint8_t loadOperand(ExpressionState* State, uint8_t Register, uint32_t Index)
{
    TokenDescriptor* Tokens = State->Tokens;
    AssemblerDescriptor Destination = registerDescriptor(Register, State->Width);

    if (Tokens->Type[Index] == TOKEN_TYPE_CONSTANT)
    {
        AssemblerDescriptor Source = immediateDescriptor(Tokens->Tokens[Index], State->Width, State->isSigned);
        State->LastType = 0;
        return assemblerMove(&Destination, &Source);
    }

    uint32_t Offset = 0, Type = 0;

    if (Tokens->Type[Index] == TOKEN_TYPE_VARIABLE)
    {
        if (resolveVariable(Tokens->Tokens[Index], &Offset, &Type)) return 1;
        if (isStructType(Type)) return 1;

        //Load at the variable's own size, extended to the expression's width.
        AssemblerDescriptor Source = slotDescriptor(Offset, 0);
        setDescriptorRegisterSize(&Source, Type);
        Source.isSigned = isSignedType(Type);

        State->LastType = Type;
        return assemblerMove(&Destination, &Source);
    }

    if (Tokens->Type[Index] == TOKEN_TYPE_GLOBAL)
    {
        uint8_t Section = 0;
        if (resolveGlobal(Tokens->Tokens[Index], &Section, &Offset, &Type)) return 1;
        if (isStructType(Type)) return 1;

        State->LastType = Type;
        if (assemblerLoadAddress(Register, Section, Offset)) return 1;
        return assemblerLoadIndirect(Register, Register, sizeCode(getVariableSize(Type)), isSignedType(Type), State->Width);
    }

    return 1;
}

/*
    Argument passing. Each argument is classified once, the same way for a call and for the
    callee reading its parameters:
        LOCATION_INTEGER    integer argument register Register
        LOCATION_FLOAT      float argument register Register (also integer register Register
                            for a variadic Win64 call)
        LOCATION_PAIR       a double in core registers Register, Register + 1 (soft-float /
                            ARM variadic)
        LOCATION_STACK      StackOffset bytes into the outgoing area
*/
enum ArgumentLocations
{
    LOCATION_INTEGER    = 0x01,
    LOCATION_FLOAT      = 0x02,
    LOCATION_PAIR       = 0x03,
    LOCATION_STACK      = 0x04,
};

typedef struct _ArgumentLocation
{
    uint8_t Kind;
    uint8_t Register;
    uint8_t Size;               //Bytes of the value.
    uint8_t isFloat;
    uint8_t DuplicateInteger;
    uint32_t StackOffset;
} ArgumentLocation;

static uint8_t isFloatType(uint32_t Type)
{
    return (Type & CALI_DATATYPE_FLOAT) && !(Type & CALI_DATATYPE_POINTER) && !isStructType(Type);
}

//Size code of a float type: 2 (float) or 3 (double).
static uint8_t floatSizeCode(uint32_t Type)
{
    return (getVariableSize(Type) == 8) ? 3 : 2;
}

#define TYPE_FLOAT32    (CALI_DATATYPE_FLOAT | CALI_DATATYPE_SIZE32)
#define TYPE_FLOAT64    (CALI_DATATYPE_FLOAT | CALI_DATATYPE_SIZE64)
#define TYPE_INTEGER32  (CALI_DATATYPE_SIGNED | CALI_DATATYPE_SIZE32)
#define TYPE_INTEGER64  (CALI_DATATYPE_SIGNED | CALI_DATATYPE_SIZE64)

static uint32_t floatTypeOfSize(uint8_t SizeCode)
{
    return (SizeCode == 3) ? TYPE_FLOAT64 : TYPE_FLOAT32;
}

//Returns the bytes of stack the arguments need (including Win64 shadow space).
static uint32_t classifyArguments(uint32_t* Types, uint8_t Count, uint8_t FixedCount, ArgumentLocation* Locations, uint8_t* FloatRegistersUsed)
{
    uint8_t IntegerUsed = 0, FloatUsed = 0, SharedUsed = 0, VFPExhausted = 0;
    uint32_t SinglesUsed = 0;
    uint32_t Stack = assemblerABI.ShadowSpace;

    for (uint8_t x = 0; x < Count; x++)
    {
        ArgumentLocation* Location = &Locations[x];
        uint32_t Type = Types[x];
        uint8_t isVariadic = (x >= FixedCount);

        Location->isFloat = isFloatType(Type);
        Location->Size = (uint8_t)getVariableSize(Type);
        Location->DuplicateInteger = 0;

        //64-bit integers are 32-bit on 32-bit targets.
        if (!Location->isFloat && Location->Size > assemblerABI.PointerSize) Location->Size = assemblerABI.PointerSize;

        uint8_t inCore = !Location->isFloat || assemblerABI.FloatsInCoreRegisters || (isVariadic && assemblerABI.VariadicFloatsInCore);

        if (!inCore)
        {
            if (assemblerABI.SharedArgumentSlots)
            {
                if (SharedUsed < assemblerABI.ArgumentRegisterCount)
                {
                    Location->Kind = LOCATION_FLOAT;
                    Location->Register = SharedUsed++;
                    Location->DuplicateInteger = isVariadic;
                    FloatUsed++;
                    continue;
                }
            }
            else if (assemblerABI.VFPBackFilling)
            {
                //Singles take the first free s register; doubles the first free aligned pair.
                uint8_t Width = (Location->Size == 8) ? 2 : 1;
                uint8_t Found = 0;

                for (uint8_t Register = 0; !VFPExhausted && Register + Width <= assemblerABI.FloatArgumentRegisterCount; Register += Width)
                {
                    uint32_t Mask = ((1u << Width) - 1) << Register;
                    if (SinglesUsed & Mask) continue;

                    SinglesUsed |= Mask;
                    Location->Kind = LOCATION_FLOAT;
                    Location->Register = Register;
                    Found = 1;
                    break;
                }

                if (Found) { FloatUsed++; continue; }

                //Once a float goes on the stack, no later float uses a register.
                VFPExhausted = 1;
            }
            else if (FloatUsed < assemblerABI.FloatArgumentRegisterCount)
            {
                Location->Kind = LOCATION_FLOAT;
                Location->Register = FloatUsed++;
                continue;
            }
        }
        else
        {
            uint8_t* Used = assemblerABI.SharedArgumentSlots ? &SharedUsed : &IntegerUsed;

            //A double in core registers takes a pair.
            if (Location->isFloat && Location->Size == 8 && assemblerABI.PointerSize == 4)
            {
                if (assemblerABI.DoublesInEvenPairs) *Used = (uint8_t)((*Used + 1) & ~1);

                if (*Used + 1 < assemblerABI.ArgumentRegisterCount)
                {
                    Location->Kind = LOCATION_PAIR;
                    Location->Register = *Used;
                    *Used += 2;
                    continue;
                }

                *Used = assemblerABI.ArgumentRegisterCount;
            }
            else if (*Used < assemblerABI.ArgumentRegisterCount)
            {
                Location->Kind = LOCATION_INTEGER;
                Location->Register = (*Used)++;
                continue;
            }
        }

        //On the stack, in slots of StackSlotSize; doubles may need more alignment.
        uint32_t Alignment = assemblerABI.StackSlotSize;
        if (Location->isFloat && Location->Size == 8 && assemblerABI.DoubleStackAlignment > Alignment) Alignment = assemblerABI.DoubleStackAlignment;

        Stack = (Stack + Alignment - 1) & ~(Alignment - 1);
        Location->Kind = LOCATION_STACK;
        Location->StackOffset = Stack;

        uint32_t Bytes = (Location->Size > assemblerABI.StackSlotSize) ? Location->Size : assemblerABI.StackSlotSize;
        Stack += (Bytes + assemblerABI.StackSlotSize - 1) & ~(uint32_t)(assemblerABI.StackSlotSize - 1);
    }

    if (FloatRegistersUsed) *FloatRegistersUsed = FloatUsed;
    return Stack;
}

static uint8_t evaluateTyped(StatementDescriptor* Statement, uint32_t TargetType, uint32_t* ResultType);

static AssemblerDescriptor floatRegisterDescriptor(uint8_t Register, uint8_t Size)
{
    AssemblerDescriptor Descriptor = registerDescriptor(Register, Size);
    return Descriptor;
}

//Evaluates each argument into a temporary slot, places them where the ABI wants them
//(registers, register pairs, the outgoing area at the bottom of the stack) and calls.
//The result is left in PRIMARY or FPU_PRIMARY; *ReturnType is its type.
static uint8_t emitCall(TokenDescriptor* Tokens, uint32_t Index, uint32_t* ReturnType)
{
    uint32_t Signature = Tokens->Tokens[Index];
    FunctionDescriptor* Function = &Functions[Signature];
    uint8_t ParamCount = Tokens->FunctionParamCounts[Index];

    //Arguments beyond an external function's parameters are variadic.
    uint8_t FixedCount = ParamCount;
    if (Function->doesExist && Function->ParamCount < ParamCount) FixedCount = (uint8_t)Function->ParamCount;

    uint32_t SavedTop = _wendigoArithStackTop;
    uint32_t Slots[32] = { 0 };
    uint32_t Types[32] = { 0 };
    char* Argument = Tokens->FunctionArguments[Index];

    for (uint8_t z = 0; z < ParamCount; z++)
    {
        //Each argument is its own expression, converted to the parameter it fills.
        StatementDescriptor ArgumentStatement = { 0 };
        ArgumentStatement.ArithmeticLength = (uint8_t)Argument[0];
        ArgumentStatement.Arithmetic = Argument + 1;
        Argument += 1 + ArgumentStatement.ArithmeticLength;

        uint32_t Target = (z < FixedCount && Function->doesExist) ? Function->ParamTypes[z] : 0;
        if (evaluateTyped(&ArgumentStatement, Target, &Types[z])) return 1;

        //C's default promotion for variadic arguments: float becomes double.
        if (z >= FixedCount && isFloatType(Types[z]) && floatSizeCode(Types[z]) == 2)
        {
            if (assemblerFloatConvert(FLOAT_TO_FLOAT, 2, 3, 0)) return 1;
            Types[z] = TYPE_FLOAT64;
        }

        Slots[z] = allocateStackSlot(EXPRESSION_TEMPORARY_SIZE);

        if (isFloatType(Types[z]))
        {
            AssemblerDescriptor Slot = slotDescriptor(Slots[z], floatSizeCode(Types[z]));
            AssemblerDescriptor Value = floatRegisterDescriptor(REGISTER_FPU_PRIMARY, floatSizeCode(Types[z]));
            if (assemblerFloatMove(&Slot, &Value)) return 1;
        }
        else
        {
            AssemblerDescriptor Slot = slotDescriptor(Slots[z], 3);
            AssemblerDescriptor Primary = registerDescriptor(REGISTER_GENERIC_PRIMARY, 3);
            if (assemblerMove(&Slot, &Primary)) return 1;
        }
    }

    ArgumentLocation Locations[32] = { 0 };
    uint8_t FloatRegistersUsed = 0;
    uint32_t StackBytes = classifyArguments(Types, ParamCount, FixedCount, Locations, &FloatRegistersUsed);

    //Outgoing area: shadow space (Win64) and stack arguments, keeping sp aligned.
    uint32_t Outgoing = 0;
    if (StackBytes)
    {
        uint32_t Alignment = assemblerABI.StackAlignment;
        Outgoing = (StackBytes + Alignment - 1) & ~(Alignment - 1);
    }

    AssemblerDescriptor StackPointer = registerDescriptor(REGISTER_STACKPOINTER, 3);
    AssemblerDescriptor OutgoingSize = immediateDescriptor(Outgoing, 3, 0);
    if (Outgoing && assemblerSub(&StackPointer, &OutgoingSize)) return 1;

    uint8_t SlotCode = (assemblerABI.StackSlotSize == 8) ? 3 : 2;

    //Stack arguments first: they go through PRIMARY / FPU_PRIMARY.
    for (uint8_t z = 0; z < ParamCount; z++)
    {
        ArgumentLocation* Location = &Locations[z];
        if (Location->Kind != LOCATION_STACK) continue;

        if (Location->isFloat)
        {
            uint8_t Size = (Location->Size == 8) ? 3 : 2;
            AssemblerDescriptor Value = floatRegisterDescriptor(REGISTER_FPU_PRIMARY, Size);
            AssemblerDescriptor Slot = slotDescriptor(Slots[z] + Outgoing, Size);
            AssemblerDescriptor Destination = slotDescriptor(Location->StackOffset, Size);

            if (assemblerFloatMove(&Value, &Slot)) return 1;
            if (assemblerFloatMove(&Destination, &Value)) return 1;
            continue;
        }

        AssemblerDescriptor Primary = registerDescriptor(REGISTER_GENERIC_PRIMARY, 3);
        AssemblerDescriptor Slot = slotDescriptor(Slots[z] + Outgoing, 3);
        AssemblerDescriptor Destination = slotDescriptor(Location->StackOffset, SlotCode);

        if (assemblerMove(&Primary, &Slot)) return 1;
        if (assemblerMove(&Destination, &Primary)) return 1;
    }

    for (uint8_t z = 0; z < ParamCount; z++)
    {
        ArgumentLocation* Location = &Locations[z];
        uint32_t Offset = Slots[z] + Outgoing;

        switch (Location->Kind)
        {
            case LOCATION_INTEGER:
            {
                AssemblerDescriptor Register = registerDescriptor(_wendigoArithGlobalCallingConvention[Location->Register], 3);
                AssemblerDescriptor Slot = slotDescriptor(Offset, 3);
                if (assemblerMove(&Register, &Slot)) return 1;
                break;
            }

            case LOCATION_FLOAT:
            {
                uint8_t Size = (Location->Size == 8) ? 3 : 2;
                AssemblerDescriptor Register = floatRegisterDescriptor(REGISTER_FARGUMENT_0 + Location->Register, Size);
                AssemblerDescriptor Slot = slotDescriptor(Offset, Size);
                if (assemblerFloatMove(&Register, &Slot)) return 1;

                //Win64 variadic: also in the matching integer register.
                if (Location->DuplicateInteger)
                {
                    AssemblerDescriptor Integer = registerDescriptor(_wendigoArithGlobalCallingConvention[Location->Register], 3);
                    AssemblerDescriptor Bits = slotDescriptor(Offset, 3);
                    if (assemblerMove(&Integer, &Bits)) return 1;
                }
                break;
            }

            //Double in two core registers, as if loaded with LDM: memory order on either endianness.
            case LOCATION_PAIR:
            {
                AssemblerDescriptor Low = registerDescriptor(_wendigoArithGlobalCallingConvention[Location->Register], 2);
                AssemblerDescriptor High = registerDescriptor(_wendigoArithGlobalCallingConvention[Location->Register + 1], 2);
                AssemblerDescriptor LowWord = slotDescriptor(Offset, 2);
                AssemblerDescriptor HighWord = slotDescriptor(Offset + 4, 2);

                if (assemblerMove(&Low, &LowWord)) return 1;
                if (assemblerMove(&High, &HighWord)) return 1;
                break;
            }
        }
    }

    //x64 System V: al tells a variadic callee how many vector registers hold arguments.
    if (assemblerABI.VectorCountInPrimary && (Function->isExternal || !Function->doesExist))
    {
        AssemblerDescriptor Primary = registerDescriptor(REGISTER_GENERIC_PRIMARY, 2);
        AssemblerDescriptor Count = immediateDescriptor(FloatRegistersUsed, 2, 0);
        if (assemblerMove(&Primary, &Count)) return 1;
    }

    if (assemblerCall(Signature)) return 1;
    if (Outgoing && assemblerAdd(&StackPointer, &OutgoingSize)) return 1;

    _wendigoArithStackTop = SavedTop;

    *ReturnType = Function->Type;
    if (!isFloatType(Function->Type)) return 0;

    //Hard-float AAPCS: a variadic function returns floats in core registers.
    if (assemblerABI.VariadicFloatsInCore && FixedCount < ParamCount) return assemblerFloatFromCore(floatSizeCode(Function->Type));
    return assemblerFloatCallResult(floatSizeCode(Function->Type));
}

//Integer-expression wrapper: extends narrow integer results to the expression's width.
static uint8_t emitFunctionCall(ExpressionState* State, uint32_t Index)
{
    uint32_t ReturnType = 0;
    if (emitCall(State->Tokens, Index, &ReturnType)) return 1;

    //A float result cannot appear in an integer expression.
    if (isFloatType(ReturnType)) return 1;

    uint32_t ReturnSize = getVariableSize(ReturnType);
    State->LastType = ReturnType;

    //Narrow return values: the callee only defines the low bits, so extend them.
    if (ReturnSize && ReturnSize < 8 && sizeCode(ReturnSize) < State->Width)
    {
        AssemblerDescriptor Primary = registerDescriptor(REGISTER_GENERIC_PRIMARY, State->Width);
        AssemblerDescriptor Narrow = registerDescriptor(REGISTER_GENERIC_PRIMARY, sizeCode(ReturnSize));
        Narrow.isSigned = isSignedType(ReturnType);
        return assemblerMove(&Primary, &Narrow);
    }

    return 0;
}

//A single operand, possibly with unary operators, into the primary register.
static uint8_t parsePrimary(ExpressionState* State)
{
    TokenDescriptor* Tokens = State->Tokens;
    if (State->Position >= Tokens->TokenCount) return 1;

    uint32_t Index = State->Position++;

    switch (Tokens->Type[Index])
    {
        case TOKEN_TYPE_CONSTANT:
        case TOKEN_TYPE_VARIABLE:
        case TOKEN_TYPE_GLOBAL:
            return loadOperand(State, REGISTER_GENERIC_PRIMARY, Index);

        case TOKEN_TYPE_FUNCTION:
            return emitFunctionCall(State, Index);

        //Address of a read-only string. (Relocated by the linker)
        case TOKEN_TYPE_STRING:
            State->LastType = CALI_DATATYPE_POINTER | CALI_DATATYPE_SIZE8;
            return assemblerLoadAddress(REGISTER_GENERIC_PRIMARY, SECTION_RODATA, _wendigoStringOffsets[Tokens->Tokens[Index]]);

        case TOKEN_TYPE_OPERATOR:
            break;

        default:
            return 1;
    }

    AssemblerDescriptor Primary = registerDescriptor(REGISTER_GENERIC_PRIMARY, State->Width);

    switch ((char)Tokens->Tokens[Index])
    {
        //~x
        case '~':
        {
            if (parsePrimary(State)) return 1;

            AssemblerDescriptor Operand = registerDescriptor(REGISTER_GENERIC_PRIMARY, State->Width);
            return assemblerNOT(&Primary, &Operand);
        }

        //-x = 0 - x
        case '-':
        {
            if (parsePrimary(State)) return 1;

            AssemblerDescriptor Secondary = registerDescriptor(REGISTER_GENERIC_SECONDARY, State->Width);
            AssemblerDescriptor Zero = immediateDescriptor(0, State->Width, 0);

            if (assemblerMove(&Secondary, &Primary)) return 1;
            if (assemblerMove(&Primary, &Zero)) return 1;
            return assemblerSub(&Primary, &Secondary);
        }

        //&variable / &global: its address.
        case '&':
        {
            if (State->Position >= Tokens->TokenCount) return 1;

            uint32_t Target = State->Position++;
            uint32_t Offset = 0, Type = 0;

            if (Tokens->Type[Target] == TOKEN_TYPE_VARIABLE)
            {
                if (resolveVariable(Tokens->Tokens[Target], &Offset, &Type)) return 1;

                AssemblerDescriptor Slot = slotDescriptor(Offset, 3);
                State->LastType = Type | CALI_DATATYPE_POINTER;
                return assemblerReference(REGISTER_GENERIC_PRIMARY, &Slot);
            }

            if (Tokens->Type[Target] == TOKEN_TYPE_GLOBAL)
            {
                uint8_t Section = 0;
                if (resolveGlobal(Tokens->Tokens[Target], &Section, &Offset, &Type)) return 1;

                State->LastType = Type | CALI_DATATYPE_POINTER;
                return assemblerLoadAddress(REGISTER_GENERIC_PRIMARY, Section, Offset);
            }

            return 1;
        }

        //*pointer: load the value it points to.
        case '*':
        {
            if (parsePrimary(State)) return 1;
            if (!(State->LastType & CALI_DATATYPE_POINTER)) return 1;

            uint32_t Pointee = State->LastType & ~(uint32_t)CALI_DATATYPE_POINTER;
            uint8_t Size = sizeCode(getVariableSize(Pointee));
            if (Size == 0xFF || isStructType(Pointee)) return 1;

            State->LastType = Pointee;
            return assemblerLoadIndirect(REGISTER_GENERIC_PRIMARY, REGISTER_GENERIC_PRIMARY, Size, isSignedType(Pointee), State->Width);
        }
    }

    return 1;
}

//Primary = Primary (op) RHS.
static uint8_t applyBinary(ExpressionState* State, uint32_t Operator, AssemblerDescriptor* RHS)
{
    AssemblerDescriptor Primary = registerDescriptor(REGISTER_GENERIC_PRIMARY, State->Width);
    Primary.isSigned = State->isSigned;

    //Division needs the divisor in a register on every backend.
    if ((Operator == '/' || Operator == '%') && RHS->Type == ASSEMBLER_TYPE_IMMEDIATE)
    {
        AssemblerDescriptor Secondary = registerDescriptor(REGISTER_GENERIC_SECONDARY, State->Width);
        if (assemblerMove(&Secondary, RHS)) return 1;
        *RHS = Secondary;
    }

    State->LastType = 0;

    switch ((char)Operator)
    {
        case '+': return assemblerAdd(&Primary, RHS);
        case '-': return assemblerSub(&Primary, RHS);
        case '*': return assemblerMul(&Primary, RHS);
        case '/': return assemblerDiv(&Primary, RHS);
        case '%': return assemblerMod(&Primary, RHS);
        case '&': return assemblerAND(&Primary, RHS);
        case '^': return assemblerXOR(&Primary, RHS);
        case '|': return assemblerOR(&Primary, RHS);
        case '[': return assemblerSHL(&Primary, RHS);
        case ']': return assemblerSHR(&Primary, RHS);
    }

    return 1;
}

static uint8_t parseBinary(ExpressionState* State, uint8_t MinimumPrecedence)
{
    TokenDescriptor* Tokens = State->Tokens;
    if (parsePrimary(State)) return 1;

    while (State->Position < Tokens->TokenCount)
    {
        uint32_t Index = State->Position;
        if (Tokens->Type[Index] != TOKEN_TYPE_OPERATOR) return 1;

        uint32_t Operator = Tokens->Tokens[Index];
        uint8_t Precedence = binaryPrecedence(Operator);

        if (!Precedence) return 1;
        if (Precedence < MinimumPrecedence) break;

        State->Position++;
        if (State->Position >= Tokens->TokenCount) return 1;

        uint32_t Next = State->Position;
        uint8_t NextType = Tokens->Type[Next];
        uint8_t isSimple = (NextType == TOKEN_TYPE_CONSTANT || NextType == TOKEN_TYPE_VARIABLE || NextType == TOKEN_TYPE_GLOBAL);

        //A tighter operator after the operand means the operand is a sub-expression.
        if (isSimple && Next + 1 < Tokens->TokenCount && Tokens->Type[Next + 1] == TOKEN_TYPE_OPERATOR)
            if (binaryPrecedence(Tokens->Tokens[Next + 1]) > Precedence) isSimple = 0;

        AssemblerDescriptor RHS = { 0 };

        if (isSimple && NextType == TOKEN_TYPE_CONSTANT)
        {
            RHS = immediateDescriptor(Tokens->Tokens[Next], State->Width, State->isSigned);
            State->Position++;
        }
        else if (isSimple)
        {
            uint32_t LastType = State->LastType;
            if (loadOperand(State, REGISTER_GENERIC_SECONDARY, Next)) return 1;
            State->LastType = LastType;

            RHS = registerDescriptor(REGISTER_GENERIC_SECONDARY, State->Width);
            State->Position++;
        }
        else
        {
            //Spill the left-hand value, evaluate the right-hand side, then bring both back.
            uint32_t SavedTop = _wendigoArithStackTop;
            uint32_t Slot = allocateStackSlot(EXPRESSION_TEMPORARY_SIZE);

            AssemblerDescriptor Temporary = slotDescriptor(Slot, 3);
            AssemblerDescriptor Primary = registerDescriptor(REGISTER_GENERIC_PRIMARY, 3);
            AssemblerDescriptor Secondary = registerDescriptor(REGISTER_GENERIC_SECONDARY, 3);

            if (assemblerMove(&Temporary, &Primary)) return 1;
            if (parseBinary(State, Precedence + 1)) return 1;
            if (assemblerMove(&Secondary, &Primary)) return 1;
            if (assemblerMove(&Primary, &Temporary)) return 1;

            _wendigoArithStackTop = SavedTop;
            RHS = registerDescriptor(REGISTER_GENERIC_SECONDARY, State->Width);
        }

        if (applyBinary(State, Operator, &RHS)) return 1;
    }

    return 0;
}

static uint8_t writeArithmetic(TokenDescriptor* Tokens, uint8_t* isSigned, uint8_t* Width)
{
    if (!Tokens->TokenCount) return 1;

    ExpressionState State = { 0 };
    State.Tokens = Tokens;
    expressionProperties(Tokens, &State.Width, &State.isSigned);

    if (isSigned) *isSigned = State.isSigned;
    if (Width) *Width = State.Width;

    if (parseBinary(&State, 1)) return 1;

    //Every token must have been used.
    return (State.Position == Tokens->TokenCount) ? 0 : 1;
}

//Tokenises, folds constants and emits code that leaves the result in the primary register.
static uint8_t evaluateExpressionProperties(StatementDescriptor* Statement, TokenDescriptor* Tokens, uint8_t* isSigned, uint8_t* Width)
{
    PrecedenceDescriptor Orders = { 0 };

    if (getTokens(Tokens, Statement)) return 1;
    getPrecedence(&Orders, Tokens);
    optimiseArithmetic(Tokens, &Orders);

    return writeArithmetic(Tokens, isSigned, Width);
}

static uint8_t evaluateExpression(StatementDescriptor* Statement, TokenDescriptor* Tokens)
{
    return evaluateExpressionProperties(Statement, Tokens, 0, 0);
}

/*
    Typed expressions (floating point).

    An expression is first parsed into a tree so every subexpression gets its C type: a
    float operand makes its operation float (double if either side is double); integer
    subexpressions stay integer and are converted where they meet a float. Integer
    subtrees are compiled by the integer evaluator above, on their own token range.
    Only + - * / and unary - and * apply to floats.
*/
enum ExpressionNodeKinds
{
    NODE_LEAF   = 0x01,
    NODE_UNARY  = 0x02,
    NODE_BINARY = 0x03,
};

typedef struct _ExpressionNode
{
    uint8_t Kind;
    uint8_t Operator;
    uint8_t Left;
    uint8_t Right;
    uint8_t Start;      //Token range [Start, End)
    uint8_t End;
    uint32_t Type;
} ExpressionNode;

typedef struct _ExpressionTree
{
    TokenDescriptor* Tokens;
    uint32_t Position;
    uint32_t NodeCount;
    ExpressionNode Nodes[WENDIGO_MAX_TOKENS];
} ExpressionTree;

static int16_t treeBinary(ExpressionTree* Tree, uint8_t MinimumPrecedence);

static uint32_t leafType(TokenDescriptor* Tokens, uint32_t Index)
{
    switch (Tokens->Type[Index])
    {
        case TOKEN_TYPE_CONSTANT:   return TYPE_INTEGER32;
        case TOKEN_TYPE_FLOAT32:    return TYPE_FLOAT32;
        case TOKEN_TYPE_FLOAT64:    return TYPE_FLOAT64;
    }

    uint32_t Type = tokenValueType(Tokens, Index);
    return Type ? Type : TYPE_INTEGER32;
}

static int16_t treeNode(ExpressionTree* Tree)
{
    if (Tree->NodeCount >= WENDIGO_MAX_TOKENS) return -1;

    int16_t Index = (int16_t)Tree->NodeCount++;
    ExpressionNode* Node = &Tree->Nodes[Index];
    Node->Kind = 0;
    return Index;
}

static int16_t treePrimary(ExpressionTree* Tree)
{
    TokenDescriptor* Tokens = Tree->Tokens;
    if (Tree->Position >= Tokens->TokenCount) return -1;

    uint32_t Token = Tree->Position++;
    int16_t Index = treeNode(Tree);
    if (Index < 0) return -1;

    Tree->Nodes[Index].Start = (uint8_t)Token;

    if (Tokens->Type[Token] != TOKEN_TYPE_OPERATOR)
    {
        Tree->Nodes[Index].Kind = NODE_LEAF;
        Tree->Nodes[Index].End = (uint8_t)(Token + 1);
        Tree->Nodes[Index].Type = leafType(Tokens, Token);
        return Index;
    }

    char Operator = (char)Tokens->Tokens[Token];
    if (Operator != '~' && Operator != '-' && Operator != '&' && Operator != '*') return -1;

    int16_t Child = treePrimary(Tree);
    if (Child < 0) return -1;

    ExpressionNode* Node = &Tree->Nodes[Index];
    ExpressionNode* Operand = &Tree->Nodes[Child];

    Node->Kind = NODE_UNARY;
    Node->Operator = (uint8_t)Operator;
    Node->Left = (uint8_t)Child;
    Node->End = Operand->End;

    switch (Operator)
    {
        case '~':
            if (isFloatType(Operand->Type)) return -1;
            Node->Type = Operand->Type;
            break;

        case '-':
            Node->Type = Operand->Type;
            break;

        case '&':
            if (Operand->Kind != NODE_LEAF) return -1;
            Node->Type = Operand->Type | CALI_DATATYPE_POINTER;
            break;

        case '*':
            if (!(Operand->Type & CALI_DATATYPE_POINTER)) return -1;
            Node->Type = Operand->Type & ~(uint32_t)CALI_DATATYPE_POINTER;
            break;
    }

    return Index;
}

static int16_t treeBinary(ExpressionTree* Tree, uint8_t MinimumPrecedence)
{
    TokenDescriptor* Tokens = Tree->Tokens;
    int16_t Left = treePrimary(Tree);
    if (Left < 0) return -1;

    while (Tree->Position < Tokens->TokenCount)
    {
        uint32_t Token = Tree->Position;
        if (Tokens->Type[Token] != TOKEN_TYPE_OPERATOR) return -1;

        uint32_t Operator = Tokens->Tokens[Token];
        uint8_t Precedence = binaryPrecedence(Operator);
        if (!Precedence) return -1;
        if (Precedence < MinimumPrecedence) break;

        Tree->Position++;
        int16_t Right = treeBinary(Tree, (uint8_t)(Precedence + 1));
        if (Right < 0) return -1;

        int16_t Index = treeNode(Tree);
        if (Index < 0) return -1;

        ExpressionNode* Node = &Tree->Nodes[Index];
        ExpressionNode* LeftNode = &Tree->Nodes[Left];
        ExpressionNode* RightNode = &Tree->Nodes[Right];

        Node->Kind = NODE_BINARY;
        Node->Operator = (uint8_t)Operator;
        Node->Left = (uint8_t)Left;
        Node->Right = (uint8_t)Right;
        Node->Start = LeftNode->Start;
        Node->End = RightNode->End;

        if (isFloatType(LeftNode->Type) || isFloatType(RightNode->Type))
        {
            if (Operator != '+' && Operator != '-' && Operator != '*' && Operator != '/') return -1;

            uint8_t isDouble = (isFloatType(LeftNode->Type) && floatSizeCode(LeftNode->Type) == 3)
                || (isFloatType(RightNode->Type) && floatSizeCode(RightNode->Type) == 3);
            Node->Type = isDouble ? TYPE_FLOAT64 : TYPE_FLOAT32;
        }
        else if (RightNode->Type & CALI_DATATYPE_POINTER) Node->Type = RightNode->Type;
        else Node->Type = LeftNode->Type;

        Left = Index;
    }

    return Left;
}

//Integer subtree: compiled by the integer evaluator on its own token range.
static uint8_t emitIntegerRange(ExpressionTree* Tree, ExpressionNode* Node, uint8_t* Width, uint8_t* isSigned)
{
    TokenDescriptor Range = { 0 };
    TokenDescriptor* Tokens = Tree->Tokens;

    for (uint32_t x = Node->Start; x < Node->End; x++)
    {
        Range.Tokens[Range.TokenCount] = Tokens->Tokens[x];
        Range.Type[Range.TokenCount] = Tokens->Type[x];
        Range.FunctionArguments[Range.TokenCount] = Tokens->FunctionArguments[x];
        Range.FunctionParamCounts[Range.TokenCount] = Tokens->FunctionParamCounts[x];
        Range.TokenCount++;
    }

    return writeArithmetic(&Range, isSigned, Width);
}

//A float leaf that can be loaded straight into a register (no other code needed).
static uint8_t isDirectFloat(ExpressionTree* Tree, ExpressionNode* Node, uint8_t Size)
{
    if (Node->Kind != NODE_LEAF || !isFloatType(Node->Type) || floatSizeCode(Node->Type) != Size) return 0;

    uint8_t Type = Tree->Tokens->Type[Node->Start];
    return Type == TOKEN_TYPE_VARIABLE || Type == TOKEN_TYPE_FLOAT32 || Type == TOKEN_TYPE_FLOAT64;
}

//Loads a direct float leaf into Register.
static uint8_t loadDirectFloat(ExpressionTree* Tree, ExpressionNode* Node, uint8_t Register, uint8_t Size)
{
    TokenDescriptor* Tokens = Tree->Tokens;
    uint32_t Token = Node->Start;

    if (Tokens->Type[Token] == TOKEN_TYPE_VARIABLE)
    {
        uint32_t Offset = 0, Type = 0;
        if (resolveVariable(Tokens->Tokens[Token], &Offset, &Type)) return 1;

        AssemblerDescriptor Destination = floatRegisterDescriptor(Register, Size);
        AssemblerDescriptor Slot = slotDescriptor(Offset, Size);
        return assemblerFloatMove(&Destination, &Slot);
    }

    return assemblerFloatLoadConstant(Register, Tokens->Tokens[Token], Size);
}

//Emits Node as a float of TargetSize into FPU_PRIMARY.
static uint8_t emitFloatNode(ExpressionTree* Tree, uint8_t NodeIndex, uint8_t TargetSize)
{
    ExpressionNode* Node = &Tree->Nodes[NodeIndex];
    TokenDescriptor* Tokens = Tree->Tokens;

    //Integer value: computed as an integer, then converted.
    if (!isFloatType(Node->Type))
    {
        if (Node->Type & CALI_DATATYPE_POINTER) return 1;

        uint8_t Width = 2, isSigned = 1;
        if (emitIntegerRange(Tree, Node, &Width, &isSigned)) return 1;
        return assemblerFloatConvert(FLOAT_FROM_INTEGER, TargetSize, Width, isSigned);
    }

    uint8_t Size = floatSizeCode(Node->Type);
    AssemblerDescriptor Primary = floatRegisterDescriptor(REGISTER_FPU_PRIMARY, Size);

    switch (Node->Kind)
    {
        case NODE_LEAF:
        {
            uint32_t Token = Node->Start;

            if (isDirectFloat(Tree, Node, Size))
            {
                if (loadDirectFloat(Tree, Node, REGISTER_FPU_PRIMARY, Size)) return 1;
                break;
            }

            if (Tokens->Type[Token] == TOKEN_TYPE_GLOBAL)
            {
                uint8_t Section = 0;
                uint32_t Offset = 0, Type = 0;
                if (resolveGlobal(Tokens->Tokens[Token], &Section, &Offset, &Type)) return 1;
                if (assemblerLoadAddress(REGISTER_GENERIC_PRIMARY, Section, Offset)) return 1;
                if (assemblerFloatLoadIndirect(REGISTER_FPU_PRIMARY, REGISTER_GENERIC_PRIMARY, Size)) return 1;
                break;
            }

            if (Tokens->Type[Token] == TOKEN_TYPE_FUNCTION)
            {
                uint32_t ReturnType = 0;
                if (emitCall(Tokens, Token, &ReturnType)) return 1;
                break;
            }

            return 1;
        }

        case NODE_UNARY:
            if (Node->Operator == '-')
            {
                if (emitFloatNode(Tree, Node->Left, Size)) return 1;
                if (assemblerFloatArithmetic(FLOAT_NEGATE, Size)) return 1;
                break;
            }

            //*pointer: the address is an integer expression.
            if (Node->Operator == '*')
            {
                uint8_t Width = 2, isSigned = 1;
                if (emitIntegerRange(Tree, &Tree->Nodes[Node->Left], &Width, &isSigned)) return 1;
                if (assemblerFloatLoadIndirect(REGISTER_FPU_PRIMARY, REGISTER_GENERIC_PRIMARY, Size)) return 1;
                break;
            }

            return 1;

        case NODE_BINARY:
        {
            if (emitFloatNode(Tree, Node->Left, Size)) return 1;

            ExpressionNode* Right = &Tree->Nodes[Node->Right];
            AssemblerDescriptor Secondary = floatRegisterDescriptor(REGISTER_FPU_SECONDARY, Size);

            if (isDirectFloat(Tree, Right, Size))
            {
                if (loadDirectFloat(Tree, Right, REGISTER_FPU_SECONDARY, Size)) return 1;
            }
            else
            {
                //Spill the left-hand value while the right-hand side is computed.
                uint32_t SavedTop = _wendigoArithStackTop;
                AssemblerDescriptor Temporary = slotDescriptor(allocateStackSlot(EXPRESSION_TEMPORARY_SIZE), Size);

                if (assemblerFloatMove(&Temporary, &Primary)) return 1;
                if (emitFloatNode(Tree, Node->Right, Size)) return 1;
                if (assemblerFloatMove(&Secondary, &Primary)) return 1;
                if (assemblerFloatMove(&Primary, &Temporary)) return 1;

                _wendigoArithStackTop = SavedTop;
            }

            uint8_t Operation = 0;
            switch ((char)Node->Operator)
            {
                case '+': Operation = FLOAT_ADD; break;
                case '-': Operation = FLOAT_SUBTRACT; break;
                case '*': Operation = FLOAT_MULTIPLY; break;
                case '/': Operation = FLOAT_DIVIDE; break;
                default: return 1;
            }

            if (assemblerFloatArithmetic(Operation, Size)) return 1;
            break;
        }

        default:
            return 1;
    }

    if (Size != TargetSize) return assemblerFloatConvert(FLOAT_TO_FLOAT, Size, TargetSize, 0);
    return 0;
}

//Size code an integer of Type is computed at (at least 32-bit).
static uint8_t integerSizeCode(uint32_t Type)
{
    uint8_t Size = sizeCode(getVariableSize(Type));
    if (Size == 0xFF || Size < 2) Size = 2;
    return clampWidth(Size);
}

/*
    Evaluates an expression converted to TargetType (0: its own type). An integer result is
    left in PRIMARY, a float one in FPU_PRIMARY. *ResultType receives the result's type.
*/
static uint8_t evaluateTyped(StatementDescriptor* Statement, uint32_t TargetType, uint32_t* ResultType)
{
    TokenDescriptor Tokens = { 0 };
    PrecedenceDescriptor Orders = { 0 };

    StatementDescriptor Expression = *Statement;
    Expression.Type = isFloatType(TargetType) ? 0 : TargetType;

    if (getTokens(&Tokens, &Expression)) return 1;
    getPrecedence(&Orders, &Tokens);
    optimiseArithmetic(&Tokens, &Orders);

    ExpressionTree Tree;
    Tree.Tokens = &Tokens;
    Tree.Position = 0;
    Tree.NodeCount = 0;

    int16_t Root = treeBinary(&Tree, 1);
    if (Root < 0 || Tree.Position != Tokens.TokenCount) return 1;

    uint32_t NaturalType = Tree.Nodes[Root].Type;
    uint32_t Dummy = 0;
    if (!ResultType) ResultType = &Dummy;

    //Float target.
    if (isFloatType(TargetType))
    {
        *ResultType = TargetType;
        return emitFloatNode(&Tree, (uint8_t)Root, floatSizeCode(TargetType));
    }

    //Float value, integer (or no) target.
    if (isFloatType(NaturalType))
    {
        uint8_t Size = floatSizeCode(NaturalType);
        if (emitFloatNode(&Tree, (uint8_t)Root, Size)) return 1;

        if (!TargetType)
        {
            *ResultType = NaturalType;
            return 0;
        }

        if (isStructType(TargetType) || (TargetType & CALI_DATATYPE_POINTER)) return 1;

        *ResultType = TargetType;
        return assemblerFloatConvert(FLOAT_TO_INTEGER, Size, integerSizeCode(TargetType), isSignedType(TargetType));
    }

    //Integer all the way.
    uint8_t Width = 2, isSigned = 1;
    if (writeArithmetic(&Tokens, &isSigned, &Width)) return 1;

    if (TargetType) *ResultType = TargetType;
    else if (NaturalType & CALI_DATATYPE_POINTER) *ResultType = NaturalType;
    else *ResultType = (Width == 3) ? TYPE_INTEGER64 : TYPE_INTEGER32;
    return 0;
}

//Stores the value evaluateTyped left (PRIMARY or FPU_PRIMARY) into a stack slot.
static uint8_t storeValue(uint32_t Offset, uint32_t Type)
{
    if (isFloatType(Type))
    {
        uint8_t Size = floatSizeCode(Type);
        AssemblerDescriptor Slot = slotDescriptor(Offset, Size);
        AssemblerDescriptor Value = floatRegisterDescriptor(REGISTER_FPU_PRIMARY, Size);
        return assemblerFloatMove(&Slot, &Value);
    }

    AssemblerDescriptor Slot = slotDescriptor(Offset, sizeCode(getVariableSize(Type)));
    AssemblerDescriptor Value = registerDescriptor(REGISTER_GENERIC_PRIMARY, Slot.RegisterSize);
    return assemblerMove(&Slot, &Value);
}

//Float value in FPU_PRIMARY to the address the integer expression in ADDRESS computes:
//the value moves to FPU_SECONDARY first, so computing the address into PRIMARY cannot
//overwrite it (soft-float FP registers are core registers).
static uint8_t storeFloatIndirect(uint8_t Size)
{
    AssemblerDescriptor Primary = floatRegisterDescriptor(REGISTER_FPU_PRIMARY, Size);
    AssemblerDescriptor Secondary = floatRegisterDescriptor(REGISTER_FPU_SECONDARY, Size);
    return assemblerFloatMove(&Secondary, &Primary);
}

/*
    Conditions.

    condition := term { "?|" term }        (or)
    term      := factor { "?&" factor }    (and, binds tighter)
    factor    := expression [ cmp expression ]
    cmp       := '<' | '>' | "<=" | ">=" | '=' (equal) | '!' (not equal)

    A factor without a comparison is true when non-zero. Evaluation short-circuits like C.
    Every way out of the condition is a pending jump: JUMP_FALSE (owned by the block) when
    it is false, JUMP_TRUE into the block when an "or" term succeeds early.
*/
static uint8_t isConnector(char* Arithmetic, uint16_t Remaining, char Kind)
{
    return Remaining >= 2 && Arithmetic[0] == '?' && Arithmetic[1] == Kind;
}

//Finds the next top-level Kind connector. Returns its offset, or Length if there is none.
static uint16_t findConnector(char* Arithmetic, uint16_t Length, char Kind)
{
    uint16_t x = 0;
    while (x < Length)
    {
        if (isConnector(Arithmetic + x, Length - x, Kind)) return x;
        x += tokenLength(Arithmetic + x, Length - x);
    }

    return Length;
}

static uint8_t comparisonCondition(char Comparison, uint8_t isOrEqual, uint8_t isSigned)
{
    switch (Comparison)
    {
        case '=': return CONDITION_EQUAL;
        case '!': return CONDITION_NOTEQUAL;

        case '<':
            if (isOrEqual) return isSigned ? CONDITION_LESSEQ : CONDITION_LOWERSAME;
            return isSigned ? CONDITION_LESS : CONDITION_LOWER;

        case '>':
            if (isOrEqual) return isSigned ? CONDITION_GREATEREQ : CONDITION_HIGHERSAME;
            return isSigned ? CONDITION_GREATER : CONDITION_HIGHER;
    }

    return CONDITION_ALWAYS;
}

//Natural type of an expression, without emitting code.
static uint8_t expressionType(StatementDescriptor* Statement, uint32_t* Type)
{
    TokenDescriptor Tokens = { 0 };
    PrecedenceDescriptor Orders = { 0 };

    if (getTokens(&Tokens, Statement)) return 1;
    getPrecedence(&Orders, &Tokens);
    optimiseArithmetic(&Tokens, &Orders);

    ExpressionTree Tree;
    Tree.Tokens = &Tokens;
    Tree.Position = 0;
    Tree.NodeCount = 0;

    int16_t Root = treeBinary(&Tree, 1);
    if (Root < 0 || Tree.Position != Tokens.TokenCount) return 1;

    *Type = Tree.Nodes[Root].Type;
    return 0;
}

//Float comparison: both sides converted to the wider float, PRIMARY = 1 if it holds.
static uint8_t emitFloatComparison(StatementDescriptor* LHSStatement, StatementDescriptor* RHSStatement, uint8_t Condition, uint8_t Size)
{
    uint32_t Type = floatTypeOfSize(Size), Ignored = 0;
    AssemblerDescriptor Primary = floatRegisterDescriptor(REGISTER_FPU_PRIMARY, Size);
    AssemblerDescriptor Secondary = floatRegisterDescriptor(REGISTER_FPU_SECONDARY, Size);

    if (evaluateTyped(LHSStatement, Type, &Ignored)) return 1;

    uint32_t SavedTop = _wendigoArithStackTop;
    AssemblerDescriptor Temporary = slotDescriptor(allocateStackSlot(EXPRESSION_TEMPORARY_SIZE), Size);
    if (assemblerFloatMove(&Temporary, &Primary)) return 1;

    if (RHSStatement)
    {
        if (evaluateTyped(RHSStatement, Type, &Ignored)) return 1;
        if (assemblerFloatMove(&Secondary, &Primary)) return 1;
        if (assemblerFloatMove(&Primary, &Temporary)) return 1;
    }
    else
    {
        //Against 0.0.
        uint32_t Zero = 0;
        if (addFloatLiteral(0, (Size == 3) ? 8 : 4, &Zero)) return 1;
        if (assemblerFloatMove(&Primary, &Temporary)) return 1;
        if (assemblerFloatLoadConstant(REGISTER_FPU_SECONDARY, Zero, Size)) return 1;
    }

    _wendigoArithStackTop = SavedTop;

    if (assemblerFloatCompare(Condition, Size)) return 1;

    AssemblerDescriptor Result = registerDescriptor(REGISTER_GENERIC_PRIMARY, 2);
    AssemblerDescriptor Zero = immediateDescriptor(0, 2, 0);
    return assemblerCMP(&Result, &Zero);
}

//Emits a comparison, and returns the condition that holds when the factor is true.
static uint8_t emitComparison(StatementDescriptor* Factor, uint8_t* TrueCondition)
{
    uint16_t Location = Factor->ArithmeticLength, ComparisonLength = 0;
    char Comparison = 0;

    for (uint16_t x = 0; x < Factor->ArithmeticLength; x += tokenLength(Factor->Arithmetic + x, Factor->ArithmeticLength - x))
    {
        char Character = Factor->Arithmetic[x];
        if (Character != '<' && Character != '>' && Character != '=' && Character != '!') continue;

        //Only one comparison per factor.
        if (Comparison) return 1;

        Comparison = Character;
        Location = x;
        ComparisonLength = 1;

        if ((Character == '<' || Character == '>') && x + 1 < Factor->ArithmeticLength && Factor->Arithmetic[x + 1] == '=')
        {
            ComparisonLength = 2;
            x++;
        }
    }

    //No comparison: true when non-zero.
    if (!Comparison)
    {
        uint32_t Type = 0;
        if (expressionType(Factor, &Type)) return 1;

        *TrueCondition = CONDITION_NOTEQUAL;
        if (isFloatType(Type)) return emitFloatComparison(Factor, 0, CONDITION_NOTEQUAL, floatSizeCode(Type));

        TokenDescriptor Tokens = { 0 };
        uint8_t Width = 2;
        if (evaluateExpressionProperties(Factor, &Tokens, 0, &Width)) return 1;

        AssemblerDescriptor Primary = registerDescriptor(REGISTER_GENERIC_PRIMARY, Width);
        AssemblerDescriptor Zero = immediateDescriptor(0, Width, 0);
        return assemblerCMP(&Primary, &Zero);
    }

    StatementDescriptor LHSStatement = *Factor, RHSStatement = *Factor;
    LHSStatement.ArithmeticLength = Location;
    RHSStatement.Arithmetic = Factor->Arithmetic + Location + ComparisonLength;
    RHSStatement.ArithmeticLength = Factor->ArithmeticLength - Location - ComparisonLength;

    if (!LHSStatement.ArithmeticLength || !RHSStatement.ArithmeticLength) return 1;

    //Floats: compared by the FPU, which leaves 0/1 in PRIMARY.
    uint32_t LHSType = 0, RHSType = 0;
    if (expressionType(&LHSStatement, &LHSType) || expressionType(&RHSStatement, &RHSType)) return 1;

    if (isFloatType(LHSType) || isFloatType(RHSType))
    {
        uint8_t Size = 2;
        if ((isFloatType(LHSType) && floatSizeCode(LHSType) == 3) || (isFloatType(RHSType) && floatSizeCode(RHSType) == 3)) Size = 3;

        *TrueCondition = CONDITION_NOTEQUAL;
        return emitFloatComparison(&LHSStatement, &RHSStatement, comparisonCondition(Comparison, ComparisonLength == 2, 1), Size);
    }

    TokenDescriptor LHSTokens = { 0 }, RHSTokens = { 0 };
    uint8_t LHSSigned = 1, RHSSigned = 1, LHSWidth = 2, RHSWidth = 2;

    if (evaluateExpressionProperties(&LHSStatement, &LHSTokens, &LHSSigned, &LHSWidth)) return 1;

    //Keep the left-hand result in a frame slot while the right-hand side is evaluated,
    //since that may call functions that overwrite any register.
    uint32_t SavedTop = _wendigoArithStackTop;
    AssemblerDescriptor Temporary = slotDescriptor(allocateStackSlot(EXPRESSION_TEMPORARY_SIZE), 3);
    AssemblerDescriptor Conditional = registerDescriptor(REGISTER_CONDITIONAL, 3);
    AssemblerDescriptor Primary = registerDescriptor(REGISTER_GENERIC_PRIMARY, 3);

    if (assemblerMove(&Temporary, &Primary)) return 1;
    if (evaluateExpressionProperties(&RHSStatement, &RHSTokens, &RHSSigned, &RHSWidth)) return 1;
    if (assemblerMove(&Conditional, &Temporary)) return 1;

    _wendigoArithStackTop = SavedTop;

    //Compare at the wider width; unsigned if either side is.
    uint8_t Width = (LHSWidth > RHSWidth) ? LHSWidth : RHSWidth;
    Conditional.RegisterSize = Width;
    Primary.RegisterSize = Width;

    *TrueCondition = comparisonCondition(Comparison, ComparisonLength == 2, LHSSigned && RHSSigned);
    return assemblerCMP(&Conditional, &Primary);
}

static uint8_t emitCondition(StatementDescriptor* Statement, uint32_t Owner)
{
    char* Cursor = Statement->Arithmetic;
    uint16_t Remaining = Statement->ArithmeticLength;

    while (Remaining)
    {
        uint16_t TermLength = findConnector(Cursor, Remaining, '|');
        uint8_t isLastTerm = (TermLength >= Remaining);
        uint32_t NextTerm = newBlockIdentity();

        char* Factor = Cursor;
        uint16_t TermRemaining = TermLength;

        while (TermRemaining)
        {
            uint16_t FactorLength = findConnector(Factor, TermRemaining, '&');

            StatementDescriptor FactorStatement = *Statement;
            FactorStatement.Arithmetic = Factor;
            FactorStatement.ArithmeticLength = FactorLength;
            FactorStatement.Type = 0;

            uint8_t TrueCondition = 0;
            if (emitComparison(&FactorStatement, &TrueCondition)) return 1;

            //Factor false: the whole term is false.
            uint32_t Hole = reserveHole(assemblerABI.BranchHoleSize);
            uint8_t FalseCondition = assemblerInvertCondition(TrueCondition);

            if (isLastTerm) { if (addPendingJump(Hole, FalseCondition, JUMP_FALSE, Owner)) return 1; }
            else if (addPendingJump(Hole, FalseCondition, JUMP_NEXTTERM, NextTerm)) return 1;

            if (FactorLength >= TermRemaining) break;
            Factor += FactorLength + 2;
            TermRemaining -= FactorLength + 2;

            //"a ?&" with nothing after it.
            if (!TermRemaining) return 1;
        }

        if (isLastTerm) break;

        //Term true: straight into the block.
        if (addPendingJump(reserveHole(assemblerABI.JumpHoleSize), CONDITION_ALWAYS, JUMP_TRUE, Owner)) return 1;
        if (resolvePendingJumps(NextTerm, JUMP_NEXTTERM, _wendigoAssemblerTextBufferLength, 0)) return 1;

        Cursor += TermLength + 2;
        Remaining -= TermLength + 2;
        if (!Remaining) return 1;
    }

    return resolvePendingJumps(Owner, JUMP_TRUE, _wendigoAssemblerTextBufferLength, 0);
}

//Control flow.
//The last IF closed, for a following ELSE.
static struct
{
    uint8_t isValid;
    uint32_t Identity;
    uint32_t End;
    uint32_t Depth;
} _wendigoLastIf = { 0 };

void arithBeginStatement(uint8_t Opcode)
{
    if (Opcode != STATEMENT_CONDITIONALELSE) _wendigoLastIf.isValid = 0;
}

uint8_t arithConditionalIF(StatementDescriptor* Statement)
{
    if (!_wendigoIsInFunction || !Statement->ArithmeticLength) return 1;

    BlockDescriptor* Block = addBlock(BLOCK_IF);
    if (!Block) return 1;

    return emitCondition(Statement, Block->Identity);
}

//ELSE: the if's body jumps over the else body, and the if's "false" exits now land here.
uint8_t arithConditionalELSE(StatementDescriptor* Statement)
{
    if (!_wendigoLastIf.isValid || _wendigoLastIf.End != _wendigoAssemblerTextBufferLength || _wendigoLastIf.Depth != blockDepth()) return 1;
    _wendigoLastIf.isValid = 0;

    uint32_t Exit = reserveHole(assemblerABI.JumpHoleSize);

    BlockDescriptor* Block = addBlock(BLOCK_ELSE);
    if (!Block) return 1;

    if (addPendingJump(Exit, CONDITION_ALWAYS, JUMP_ELSEEXIT, Block->Identity)) return 1;
    return resolvePendingJumps(_wendigoLastIf.Identity, JUMP_FALSE, _wendigoAssemblerTextBufferLength, 1);
}

static uint8_t openLoop(StatementDescriptor* Statement, uint8_t Type)
{
    if (!_wendigoIsInFunction) return 1;

    BlockDescriptor* Block = addBlock(Type);
    if (!Block) return 1;

    Block->LoopStart = _wendigoAssemblerTextBufferLength;

    //No condition: loop until break/return.
    if (!Statement->ArithmeticLength) return 0;
    return emitCondition(Statement, Block->Identity);
}

uint8_t arithConditionalWHILE(StatementDescriptor* Statement)
{
    return openLoop(Statement, BLOCK_WHILE);
}

uint8_t arithConditionalFOR(StatementDescriptor* Statement)
{
    return openLoop(Statement, BLOCK_FOR);
}

//FORSTEP: the statements after it (up to the end of the for body) are the step.
uint8_t arithForStep(StatementDescriptor* Statement)
{
    BlockDescriptor* Block = currentBlock();
    if (!Block || Block->Type != BLOCK_FOR || Block->hasStep) return 1;

    Block->hasStep = 1;
    Block->StepStart = _wendigoAssemblerTextBufferLength;
    return resolvePendingJumps(Block->Identity, JUMP_CONTINUE, Block->StepStart, 0);
}

//Innermost loop around the current position, or 0.
static BlockDescriptor* innermostLoop(void)
{
    for (uint32_t Depth = 0; ; Depth++)
    {
        BlockDescriptor* Block = blockAt(Depth);
        if (!Block || Block->Type == BLOCK_FUNCTION_SPECIFIER) return 0;
        if (Block->Type == BLOCK_WHILE || Block->Type == BLOCK_FOR) return Block;
    }
}

uint8_t arithBreak(StatementDescriptor* Statement)
{
    BlockDescriptor* Loop = innermostLoop();
    if (!Loop) return 1;

    return addPendingJump(reserveHole(assemblerABI.JumpHoleSize), CONDITION_ALWAYS, JUMP_BREAK, Loop->Identity);
}

uint8_t arithContinue(StatementDescriptor* Statement)
{
    BlockDescriptor* Loop = innermostLoop();
    if (!Loop) return 1;

    if (Loop->Type == BLOCK_WHILE) return emitBranch(CONDITION_ALWAYS, Loop->LoopStart);
    if (Loop->hasStep) return emitBranch(CONDITION_ALWAYS, Loop->StepStart);

    //For without its step yet: patched at FORSTEP, or at the end of the body.
    return addPendingJump(reserveHole(assemblerABI.JumpHoleSize), CONDITION_ALWAYS, JUMP_CONTINUE, Loop->Identity);
}

uint8_t arithEndBlock(StatementDescriptor* Statement)
{
    BlockDescriptor* Block = currentBlock();
    if (!Block) return 1;

    uint32_t Here = _wendigoAssemblerTextBufferLength;

    switch (Block->Type)
    {
        //Closing the function body ends the function.
        case BLOCK_FUNCTION_SPECIFIER:
            return arithFinishFunction();

        case BLOCK_PLAIN:
            return popBlock();

        case BLOCK_IF:
        {
            if (resolvePendingJumps(Block->Identity, JUMP_FALSE, Here, 0)) return 1;

            uint32_t Identity = Block->Identity;
            if (popBlock()) return 1;

            _wendigoLastIf.isValid = 1;
            _wendigoLastIf.Identity = Identity;
            _wendigoLastIf.End = Here;
            _wendigoLastIf.Depth = blockDepth();
            return 0;
        }

        case BLOCK_ELSE:
            if (resolvePendingJumps(Block->Identity, JUMP_ELSEEXIT, Here, 0)) return 1;
            return popBlock();

        case BLOCK_WHILE:
        case BLOCK_FOR:
        {
            //A for without FORSTEP: continue goes to the back-jump.
            if (Block->Type == BLOCK_FOR && !Block->hasStep)
                if (resolvePendingJumps(Block->Identity, JUMP_CONTINUE, Here, 0)) return 1;

            if (emitBranch(CONDITION_ALWAYS, Block->LoopStart)) return 1;

            uint32_t End = _wendigoAssemblerTextBufferLength;
            if (resolvePendingJumps(Block->Identity, JUMP_FALSE, End, 0)) return 1;
            if (resolvePendingJumps(Block->Identity, JUMP_BREAK, End, 0)) return 1;
            return popBlock();
        }
    }

    return 1;
}

//Functions.
#define WENDIGO_MAX_RETURNS 256

static uint32_t _wendigoReturnHoles[WENDIGO_MAX_RETURNS] = { 0 };
static uint32_t _wendigoReturnHoleCount = 0;
static uint8_t _wendigoReturnedAtTopLevel = 0;
static uint32_t _wendigoLastFinishedFunction = 0xFFFFFFFF;
static uint32_t _wendigoFrameHole = 0;

static uint32_t readWord(char* Bytes)
{
    uint8_t* Data = (uint8_t*)Bytes;
    return (uint32_t)Data[0] | ((uint32_t)Data[1] << 8) | ((uint32_t)Data[2] << 16) | ((uint32_t)Data[3] << 24);
}


//Copies each argument into its parameter's slot. Parameters are variables 0..n-1, placed
//by the same classification a caller uses: registers, register pairs or the stack.
static uint8_t addFunctionParameters(StatementDescriptor* Statement)
{
    uint32_t Function = Statement->Signature;
    uint16_t Count = Statement->ArithmeticLength / 4;

    if (Count > 32 || Count > MaxVariableSlots) return 1;

    uint32_t Types[32] = { 0 };
    for (uint16_t x = 0; x < Count; x++)
    {
        Types[x] = readWord(Statement->Arithmetic + x * 4);
        if (sizeCode(getVariableSize(Types[x])) == 0xFF) return 1;

        Variables[x].Type = Types[x];
        Variables[x].StackOffset = allocateStackSlot(getVariableSize(Types[x]));
        Functions[Function].ParamTypes[x] = Types[x];
    }

    ArgumentLocation Locations[32] = { 0 };
    classifyArguments(Types, (uint8_t)Count, (uint8_t)Count, Locations, 0);

    for (uint16_t x = 0; x < Count; x++)
    {
        ArgumentLocation* Location = &Locations[x];
        uint32_t Offset = Variables[x].StackOffset;
        uint8_t Size = sizeCode(getVariableSize(Types[x]));

        switch (Location->Kind)
        {
            case LOCATION_INTEGER:
            {
                AssemblerDescriptor Slot = slotDescriptor(Offset, Size);
                AssemblerDescriptor Argument = registerDescriptor(_wendigoArithGlobalCallingConvention[Location->Register], Size);
                if (assemblerMove(&Slot, &Argument)) return 1;
                break;
            }

            case LOCATION_FLOAT:
            {
                AssemblerDescriptor Slot = slotDescriptor(Offset, Size);
                AssemblerDescriptor Argument = floatRegisterDescriptor(REGISTER_FARGUMENT_0 + Location->Register, Size);
                if (assemblerFloatMove(&Slot, &Argument)) return 1;
                break;
            }

            case LOCATION_PAIR:
            {
                //Memory order (LDM/STM layout) on either endianness.
                AssemblerDescriptor LowWord = slotDescriptor(Offset, 2);
                AssemblerDescriptor HighWord = slotDescriptor(Offset + 4, 2);
                AssemblerDescriptor Low = registerDescriptor(_wendigoArithGlobalCallingConvention[Location->Register], 2);
                AssemblerDescriptor High = registerDescriptor(_wendigoArithGlobalCallingConvention[Location->Register + 1], 2);

                if (assemblerMove(&LowWord, &Low)) return 1;
                if (assemblerMove(&HighWord, &High)) return 1;
                break;
            }

            //Stack-passed: [frame pointer + IncomingArgumentOffset + offset in the area].
            case LOCATION_STACK:
            {
                AssemblerDescriptor Incoming = { 0 };
                Incoming.Type = ASSEMBLER_TYPE_ARGUMENT;
                Incoming.Union.Value = assemblerABI.IncomingArgumentOffset + Location->StackOffset - assemblerABI.ShadowSpace;
                Incoming.RegisterSize = Size;

                AssemblerDescriptor Slot = slotDescriptor(Offset, Size);

                if (Location->isFloat)
                {
                    AssemblerDescriptor Primary = floatRegisterDescriptor(REGISTER_FPU_PRIMARY, Size);
                    if (assemblerFloatMove(&Primary, &Incoming)) return 1;
                    if (assemblerFloatMove(&Slot, &Primary)) return 1;
                    break;
                }

                AssemblerDescriptor Primary = registerDescriptor(REGISTER_GENERIC_PRIMARY, Size);
                if (assemblerMove(&Primary, &Incoming)) return 1;
                if (assemblerMove(&Slot, &Primary)) return 1;
                break;
            }

            default:
                return 1;
        }
    }

    return 0;
}

/*
    Frame layout (stack grows down):
        [caller's frame, stack arguments]
        return address / saved frame pointer (and lr)     <- assemblerPrologue
        frame of getFrameSize() bytes                     <- "sub sp, N" hole
            variable slots at [sp + StackOffset]
    The frame size is only known at the end of the function, so the "sub sp, N" in the
    prologue and the "add sp, N" before every return are written into holes then.
*/
uint8_t arithCreateFunction(StatementDescriptor* Statement)
{
    if (_wendigoIsInFunction || Statement->Signature >= MaxFunctionSlots) return 1;

    //Already defined, or declared external.
    if (Functions[Statement->Signature].doesExist) return 1;

    _wendigoArithFunctionSignature = Statement->Signature;
    _wendigoArithFunctionCount++;

    _wendigoFunctionTEXTOffset = _wendigoAssemblerTextBufferLength;
    _wendigoIsInFunction = 1;

    _wendigoReturnHoleCount = 0;
    _wendigoReturnedAtTopLevel = 0;

    _wendigoArithStackTop = 0;
    _wendigoArithGlobalHighestStackOffset = 0;
    arithResetPendingJumps();

	uint32_t OffsetLocation = Statement->Signature;

	Functions[OffsetLocation].doesExist = 1;
	Functions[OffsetLocation].Type = Statement->Type;
	Functions[OffsetLocation].ParamCount = Statement->ArithmeticLength / 4;

    //Entry point of the function. Backends compute call displacements from this.
    Functions[OffsetLocation].Location = _wendigoAssemblerTextBufferLength;

    if (assemblerPrologue()) return 1;

    //Hole for "sub sp, FrameSize". Also opens the function body block.
    BlockDescriptor* Body = addBlock(BLOCK_FUNCTION_SPECIFIER);
    if (!Body) return 1;
    _wendigoFrameHole = Body->Location;

    //Parameters go into their slots once the frame exists.
    if (Statement->ArithmeticLength) return addFunctionParameters(Statement);
	return 0;
}

static void writeFunctionName(int8_t* Buffer, uint32_t Signature)
{
    int8_t Digits[10] = { 0 };
    uint8_t Count = 0;

    do
    {
        Digits[Count++] = (int8_t)('0' + Signature % 10);
        Signature /= 10;
    } while (Signature);

    Buffer[0] = 'F';
    for (uint8_t x = 0; x < Count; x++) Buffer[x + 1] = Digits[Count - 1 - x];
    Buffer[Count + 1] = 0;
}

//Closes the function body: allocates the frame, fills in every return's stack
//release, and adds a return if the body can fall off its end.
uint8_t arithFinishFunction(void)
{
    if (!_wendigoIsInFunction || currentBlockType() != BLOCK_FUNCTION_SPECIFIER) return 1;

    uint32_t FrameSize = getFrameSize();
    if (patchStackAdjustment(_wendigoFrameHole, 0, FrameSize)) return 1;

    for (uint32_t x = 0; x < _wendigoReturnHoleCount; x++)
        if (patchStackAdjustment(_wendigoReturnHoles[x], 1, FrameSize)) return 1;

    //No return at the top level of the body, so control can reach the end.
    if (!_wendigoReturnedAtTopLevel)
    {
        if (patchStackAdjustment(reserveHole(assemblerABI.StackHoleSize), 1, FrameSize)) return 1;
        if (assemblerReturn()) return 1;
    }

    if (popBlock()) return 1;

    //Adding Symbol to Object File: its NAMEFUNCTION name, or F<signature>.
    int8_t FunctionName[256] = { 0 };
    FunctionDescriptor* Function = &Functions[_wendigoArithFunctionSignature];

    if (Function->Name && Function->NameLength)
        for (uint16_t x = 0; x < Function->NameLength; x++) FunctionName[x] = Function->Name[x];
    else writeFunctionName(FunctionName, _wendigoArithFunctionSignature);

    AOTSymbolDescriptor Symbol = { 0 };
    Symbol.Name = FunctionName;
    Symbol.NameSize = sizeof(FunctionName);

    Symbol.SymbolSize = _wendigoAssemblerTextBufferLength - _wendigoFunctionTEXTOffset;
    Symbol.SymbolType = 0x03;
    Symbol.Value = _wendigoFunctionTEXTOffset;
    if(!_wendigoMainGlobalJITFlag) _wendigoAddAOTSymbol(&Symbol);

    _wendigoLastFinishedFunction = _wendigoArithFunctionSignature;
    _wendigoArithFunctionSignature = 0;
    _wendigoIsInFunction = 0;
    return 0;
}

uint8_t arithEndFunction(StatementDescriptor* Statement)
{
    //Already closed by the DELETEBLOCK that ended its body.
    if (!_wendigoIsInFunction) return (Statement->Signature == _wendigoLastFinishedFunction) ? 0 : 1;

    if (Statement->Signature != _wendigoArithFunctionSignature) return 1;
    return arithFinishFunction();
}

uint8_t arithReturnFunction(StatementDescriptor* Statement)
{
    if (!_wendigoIsInFunction) return 1;

    //Return value goes in the primary register (or the ABI's float return place).
    if(Statement->ArithmeticLength)
    {
        uint32_t ReturnType = Functions[_wendigoArithFunctionSignature].Type, Ignored = 0;
        if (evaluateTyped(Statement, ReturnType, &Ignored)) return 1;

        if (isFloatType(ReturnType) && assemblerFloatReturnValue(floatSizeCode(ReturnType))) return 1;
    }

    //"add sp, FrameSize" is written here once the frame size is known.
    if (_wendigoReturnHoleCount >= WENDIGO_MAX_RETURNS) return 1;
    _wendigoReturnHoles[_wendigoReturnHoleCount++] = reserveHole(assemblerABI.StackHoleSize);

    if (assemblerReturn()) return 1;

    //Anything after a top-level return is unreachable, so no implicit return is needed.
    if (currentBlockType() == BLOCK_FUNCTION_SPECIFIER) _wendigoReturnedAtTopLevel = 1;
    return 0;
}

//Variables.
//Each variable gets its own slot, indexed by its signature.
uint8_t arithCreateVariable(StatementDescriptor* Statement)
{
    uint32_t Signature = CALI_GETSIGNATURE(Statement->Signature);
    if (!_wendigoIsInFunction || Signature >= MaxVariableSlots) return 1;

    uint32_t Type = Statement->Type;
    uint32_t Size = getVariableSize(Type);
    if (!Size) return 1;

    Variables[Signature].Type = Type;
    Variables[Signature].StackOffset = allocateStackSlot(Size);

    if (!Statement->ArithmeticLength) return 0;

    if (!isStructType(Type))
    {
        uint32_t Ignored = 0;
        if (evaluateTyped(Statement, Type, &Ignored)) return 1;
        return storeValue(Variables[Signature].StackOffset, Type);
    }

    //Struct/union: one comma-separated initialiser per member.
    uint16_t StructSignature = CALI_GETSTRUCTURE(Type);
    StructDescriptor* Struct = &Structs[StructSignature];

    char* Cursor = Statement->Arithmetic;
    uint16_t Remaining = Statement->ArithmeticLength;

    for (uint16_t x = 0; x < Struct->ParamCount && Remaining; x++)
    {
        StatementDescriptor Member = *Statement;
        Member.Arithmetic = Cursor;
        Member.ArithmeticLength = segmentLength(Cursor, Remaining);
        Member.Type = Struct->ParamTypes[x];

        if (isStructType(Member.Type)) return 1;

        uint32_t Ignored = 0;
        if (evaluateTyped(&Member, Member.Type, &Ignored)) return 1;
        if (storeValue(Variables[Signature].StackOffset + Struct->Offsets[x], Struct->ParamTypes[x])) return 1;

        //Step past the initialiser and its comma.
        uint16_t Consumed = Member.ArithmeticLength + 1;
        if (Consumed >= Remaining) break;

        Cursor += Consumed;
        Remaining -= Consumed;
    }

    return 0;
}

uint8_t arithChangeVariable(StatementDescriptor* Statement)
{
    if(!_wendigoIsInFunction || !Statement->ArithmeticLength) return 1;

    uint32_t Offset = 0, Type = 0;
    if (resolveVariable(Statement->Signature, &Offset, &Type)) return 1;
    if (isStructType(Type)) return 1;

    //CHANGEVARIABLE carries no type, so use the variable's declared one.
    uint32_t Ignored = 0;
    if (evaluateTyped(Statement, Type, &Ignored)) return 1;

    return storeValue(Offset, Type);
}

//*Variable = expression, where Variable holds a pointer.
uint8_t arithDereferenceVariable(StatementDescriptor* Statement)
{
    if (!_wendigoIsInFunction || !Statement->ArithmeticLength) return 1;

    uint32_t Offset = 0, Type = 0;
    if (resolveVariable(Statement->Signature, &Offset, &Type)) return 1;
    if (!(Type & CALI_DATATYPE_POINTER)) return 1;

    uint32_t Pointee = Type & ~(uint32_t)CALI_DATATYPE_POINTER;
    uint8_t Size = sizeCode(getVariableSize(Pointee));
    if (Size == 0xFF || isStructType(Pointee)) return 1;

    uint32_t Ignored = 0;
    if (evaluateTyped(Statement, Pointee, &Ignored)) return 1;

    //Floats: value to FPU_SECONDARY, pointer to PRIMARY, store.
    if (isFloatType(Pointee))
    {
        AssemblerDescriptor Pointer = registerDescriptor(REGISTER_GENERIC_PRIMARY, sizeCode(assemblerABI.PointerSize));
        AssemblerDescriptor PointerSlot = slotDescriptor(Offset, sizeCode(assemblerABI.PointerSize));

        if (storeFloatIndirect(Size)) return 1;
        if (assemblerMove(&Pointer, &PointerSlot)) return 1;
        return assemblerFloatStoreIndirect(REGISTER_FPU_SECONDARY, REGISTER_GENERIC_PRIMARY, Size);
    }

    //Pointer into the secondary register, then store through it.
    AssemblerDescriptor Secondary = registerDescriptor(REGISTER_GENERIC_SECONDARY, sizeCode(assemblerABI.PointerSize));
    AssemblerDescriptor Slot = slotDescriptor(Offset, sizeCode(assemblerABI.PointerSize));

    if (assemblerMove(&Secondary, &Slot)) return 1;
    return assemblerStoreIndirect(REGISTER_GENERIC_PRIMARY, REGISTER_GENERIC_SECONDARY, Size);
}

//Globals.
//Writes Value's low Bytes (at most 4) bytes in the target's byte order.
static void writeData(uint32_t Offset, uint32_t Value, uint32_t Bytes)
{
    for (uint32_t x = 0; x < Bytes; x++)
    {
        uint32_t Shift = (_wendigoMainGlobalEndianFlag == FLAG_BIG_ENDIAN) ? 8 * (Bytes - 1 - x) : 8 * x;
        _wendigoAssemblerDATABuffer[Offset + x] = (int8_t)(Value >> Shift);
    }
}

//CREATEGLOBAL: no initialiser goes in .bss; '#' constants (one per member for structs,
//comma-separated) go in .data.
uint8_t arithCreateGlobal(StatementDescriptor* Statement)
{
    uint32_t Signature = Statement->Signature;
    if (Signature >= WENDIGO_MAX_GLOBALS || _wendigoGlobals[Signature].isDefined) return 1;

    uint32_t Type = Statement->Type;
    uint32_t Size = getVariableSize(Type);
    uint32_t Alignment = getTypeAlignment(Type);
    if (!Size) return 1;

    GlobalDescriptor* Global = &_wendigoGlobals[Signature];
    Global->Type = Type;

    if (!Statement->ArithmeticLength)
    {
        Global->Section = SECTION_BSS;
        Global->Offset = (_wendigoAssemblerBSSBufferLength + Alignment - 1) & ~(Alignment - 1);
        _wendigoAssemblerBSSBufferLength = Global->Offset + Size;
        Global->isDefined = 1;
        return 0;
    }

    uint32_t Offset = (_wendigoAssemblerDATABufferLength + Alignment - 1) & ~(Alignment - 1);
    if (Offset + Size > _wendigoAssemblerDATABufferMaxLength) return 1;

    //Padding and members without an initialiser are zero.
    for (uint32_t x = _wendigoAssemblerDATABufferLength; x < Offset + Size; x++) _wendigoAssemblerDATABuffer[x] = 0;

    uint16_t MemberCount = 1;
    if (isStructType(Type)) MemberCount = Structs[CALI_GETSTRUCTURE(Type)].ParamCount;

    char* Cursor = Statement->Arithmetic;
    uint16_t Remaining = Statement->ArithmeticLength;

    for (uint16_t x = 0; x < MemberCount && Remaining; x++)
    {
        //Constants only: there is no code to run them. Floats take a literal of their own
        //size (':' float, '.' double) or #0.
        uint8_t TokenSize = (Cursor[0] == '.') ? 9 : 5;
        if (Remaining < TokenSize || (Cursor[0] != '#' && Cursor[0] != ':' && Cursor[0] != '.')) return 1;

        uint32_t MemberType = Type, MemberOffset = 0;
        if (isStructType(Type))
        {
            MemberType = Structs[CALI_GETSTRUCTURE(Type)].ParamTypes[x];
            MemberOffset = Structs[CALI_GETSTRUCTURE(Type)].Offsets[x];
        }

        uint32_t MemberSize = getVariableSize(MemberType);
        if (isStructType(MemberType) || MemberSize > 8) return 1;

        uint32_t Value = readWord(Cursor + 1);

        if (isFloatType(MemberType))
        {
            uint8_t isBig = (_wendigoMainGlobalEndianFlag == FLAG_BIG_ENDIAN);
            uint32_t High = (Cursor[0] == '.') ? readWord(Cursor + 5) : 0;

            if (Cursor[0] == '#' && Value) return 1;
            if ((Cursor[0] == ':' && MemberSize != 4) || (Cursor[0] == '.' && MemberSize != 8)) return 1;

            if (MemberSize == 8)
            {
                writeData(Offset + MemberOffset + (isBig ? 4 : 0), Value, 4);
                writeData(Offset + MemberOffset + (isBig ? 0 : 4), High, 4);
            }
            else writeData(Offset + MemberOffset, Value, 4);
        }
        else if (Cursor[0] != '#') return 1;

        //64-bit members: the constant, extended like a signed/unsigned 32-bit value.
        else if (MemberSize == 8)
        {
            uint32_t High = (isSignedType(MemberType) && (Value & 0x80000000u)) ? 0xFFFFFFFFu : 0;
            uint8_t isBig = (_wendigoMainGlobalEndianFlag == FLAG_BIG_ENDIAN);
            writeData(Offset + MemberOffset + (isBig ? 4 : 0), Value, 4);
            writeData(Offset + MemberOffset + (isBig ? 0 : 4), High, 4);
        }
        else writeData(Offset + MemberOffset, Value, MemberSize);

        if (Remaining == TokenSize) break;
        if (Cursor[TokenSize] != ',') return 1;
        Cursor += TokenSize + 1;
        Remaining -= TokenSize + 1;
    }

    _wendigoAssemblerDATABufferLength = Offset + Size;

    Global->Section = SECTION_DATA;
    Global->Offset = Offset;
    Global->isDefined = 1;
    return 0;
}

uint8_t arithChangeGlobal(StatementDescriptor* Statement)
{
    if (!_wendigoIsInFunction || !Statement->ArithmeticLength) return 1;

    uint8_t Section = 0;
    uint32_t Offset = 0, Type = 0;
    if (resolveGlobal(Statement->Signature, &Section, &Offset, &Type)) return 1;
    if (isStructType(Type)) return 1;

    uint32_t Ignored = 0;
    if (evaluateTyped(Statement, Type, &Ignored)) return 1;

    if (isFloatType(Type))
    {
        uint8_t Size = floatSizeCode(Type);
        if (storeFloatIndirect(Size)) return 1;
        if (assemblerLoadAddress(REGISTER_GENERIC_PRIMARY, Section, Offset)) return 1;
        return assemblerFloatStoreIndirect(REGISTER_FPU_SECONDARY, REGISTER_GENERIC_PRIMARY, Size);
    }

    if (assemblerLoadAddress(REGISTER_GENERIC_SECONDARY, Section, Offset)) return 1;
    return assemblerStoreIndirect(REGISTER_GENERIC_PRIMARY, REGISTER_GENERIC_SECONDARY, sizeCode(getVariableSize(Type)));
}

//External functions and symbol names.
//DECLAREFUNCTION: same layout as CREATEFUNCTION, but the body lives elsewhere (e.g. libc).
uint8_t arithDeclareFunction(StatementDescriptor* Statement)
{
    if (Statement->Signature >= MaxFunctionSlots) return 1;

    FunctionDescriptor* Function = &Functions[Statement->Signature];
    if (Function->doesExist && !Function->isExternal) return 1;

    uint16_t Count = Statement->ArithmeticLength / 4;
    if (Count > 32) return 1;

    for (uint16_t x = 0; x < Count; x++)
        Function->ParamTypes[x] = readWord(Statement->Arithmetic + x * 4);

    Function->doesExist = 1;
    Function->isExternal = 1;
    Function->Type = Statement->Type;
    Function->ParamCount = Count;
    return 0;
}

//NAMEFUNCTION: the symbol name used for a defined or external function.
uint8_t arithNameFunction(StatementDescriptor* Statement)
{
    if (Statement->Signature >= MaxFunctionSlots) return 1;
    if (!Statement->ArithmeticLength || Statement->ArithmeticLength > 255) return 1;

    Functions[Statement->Signature].Name = (int8_t*)Statement->Arithmetic;
    Functions[Statement->Signature].NameLength = Statement->ArithmeticLength;
    return 0;
}

//DECLARESTRING: bytes copied into .rodata as given (the front end adds the terminator).
uint8_t arithDeclareString(StatementDescriptor* Statement)
{
    uint32_t Signature = Statement->Signature;
    if (Signature >= WENDIGO_MAX_STRINGS || _wendigoStringDefined[Signature]) return 1;
    if (_wendigoAssemblerRODATABufferLength + Statement->ArithmeticLength > _wendigoAssemblerRODATABufferMaxLength) return 1;

    _wendigoStringOffsets[Signature] = _wendigoAssemblerRODATABufferLength;
    _wendigoStringDefined[Signature] = 1;

    for (uint16_t x = 0; x < Statement->ArithmeticLength; x++)
        _wendigoAssemblerRODATABuffer[_wendigoAssemblerRODATABufferLength++] = Statement->Arithmetic[x];

    return 0;
}

//FUNCCALL: evaluate an expression (normally a call) and discard the result.
uint8_t arithCallFunction(StatementDescriptor* Statement)
{
    if (!_wendigoIsInFunction || !Statement->ArithmeticLength) return 1;

    TokenDescriptor Tokens = { 0 };
    return evaluateExpression(Statement, &Tokens);
}

/*
    YIELD: pauses the program and hands the host a call to make.

    Statement: signature = the host function's number, payload = u8 count, then per value a
    u8 length and an expression (like a call's arguments; integers or pointers). The program
    builds, on its own stack, a block of pointer-sized words

        { function, count, value 0, value 1, ... }

    and calls the switch routine Wendigo generated (arithYieldRuntime) with the block's
    address in PRIMARY. That routine saves the program's state and returns to the host from
    its resume call; resuming continues after the YIELD. The block stays valid until then,
    and the host may write back through pointer values (e.g. &result). Nothing is live in
    registers between statements, so only the stack and callee-saved registers are kept.
*/
uint32_t _wendigoYieldResume = 0xFFFFFFFF;

uint8_t arithYieldRuntime(void)
{
    if (!assemblerYieldRuntime || !assemblerYieldCall) return 1;

    //The running context: one pointer in .bss.
    uint32_t Word = assemblerABI.PointerSize;
    uint32_t Slot = (_wendigoAssemblerBSSBufferLength + Word - 1) & ~(Word - 1);
    _wendigoAssemblerBSSBufferLength = Slot + Word;

    uint32_t Start = _wendigoAssemblerTextBufferLength;
    if (assemblerYieldRuntime(Slot, &_wendigoYieldResume)) return 1;

    //Objects export the resume routine.
    if (!_wendigoMainGlobalJITFlag)
    {
        static int8_t Name[] = "wendigoResume";
        AOTSymbolDescriptor Symbol = { 0 };
        Symbol.Name = Name;
        Symbol.NameSize = sizeof Name;
        Symbol.SymbolType = 0x03;
        Symbol.Value = _wendigoYieldResume;
        Symbol.SymbolSize = _wendigoAssemblerTextBufferLength - Start;
        if (_wendigoAddAOTSymbol(&Symbol)) return 1;
    }

    return 0;
}

uint8_t arithYield(StatementDescriptor* Statement)
{
    if (!_wendigoIsInFunction || _wendigoYieldResume == 0xFFFFFFFF) return 1;

    uint8_t Count = Statement->ArithmeticLength ? (uint8_t)Statement->Arithmetic[0] : 0;
    uint32_t Word = assemblerABI.PointerSize;
    uint8_t WordCode = (Word == 8) ? 3 : 2;
    uint32_t PointerType = (Word == 8) ? 0x08 : 0x04;

    uint32_t SavedTop = _wendigoArithStackTop;
    uint32_t Block = allocateStackSlot((Count + 2) * Word);

    char* Argument = Statement->Arithmetic + 1;
    uint16_t Remaining = Statement->ArithmeticLength ? (uint16_t)(Statement->ArithmeticLength - 1) : 0;

    for (uint8_t x = 0; x < Count; x++)
    {
        if (!Remaining) return 1;

        StatementDescriptor Value = { 0 };
        Value.ArithmeticLength = (uint8_t)Argument[0];
        Value.Arithmetic = Argument + 1;
        if (1u + Value.ArithmeticLength > Remaining || !Value.ArithmeticLength) return 1;

        Argument += 1 + Value.ArithmeticLength;
        Remaining -= (uint16_t)(1 + Value.ArithmeticLength);

        uint32_t Type = 0;
        if (evaluateTyped(&Value, PointerType, &Type)) return 1;
        if (isFloatType(Type)) return 1;

        AssemblerDescriptor Slot = slotDescriptor(Block + (x + 2) * Word, WordCode);
        AssemblerDescriptor Primary = registerDescriptor(REGISTER_GENERIC_PRIMARY, WordCode);
        if (assemblerMove(&Slot, &Primary)) return 1;
    }

    if (Remaining) return 1;

    //Block[0] = function, Block[1] = count; PRIMARY = &Block
    AssemblerDescriptor Primary = registerDescriptor(REGISTER_GENERIC_PRIMARY, WordCode);
    AssemblerDescriptor Function = immediateDescriptor(Statement->Signature, WordCode, 0);
    AssemblerDescriptor Number = immediateDescriptor(Count, WordCode, 0);
    AssemblerDescriptor Header0 = slotDescriptor(Block, WordCode);
    AssemblerDescriptor Header1 = slotDescriptor(Block + Word, WordCode);
    if (assemblerMove(&Primary, &Function) || assemblerMove(&Header0, &Primary)) return 1;
    if (assemblerMove(&Primary, &Number) || assemblerMove(&Header1, &Primary)) return 1;

    AssemblerDescriptor Start = slotDescriptor(Block, 3);
    if (assemblerReference(REGISTER_GENERIC_PRIMARY, &Start)) return 1;

    uint8_t Result = assemblerYieldCall();
    _wendigoArithStackTop = SavedTop;
    return Result;
}

uint8_t arithIsInFunction(void)
{
    return _wendigoIsInFunction;
}

//Calls emitted before their target existed: re-emit them in place (same size) now that
//the target's location is known. External targets and helpers are left for the linker.
uint8_t arithResolveCalls(void)
{
    uint32_t Count = 0;
    RelocationDescriptor* Relocations = assemblerGetRelocations(&Count);

    for (uint32_t x = 0; x < Count; x++)
    {
        RelocationDescriptor* Relocation = &Relocations[x];
        if (Relocation->isResolved || Relocation->Kind != RELOCATION_CALL || Relocation->Target != RELOCATION_TARGET_FUNCTION) continue;

        FunctionDescriptor* Function = &Functions[Relocation->Value];
        if (Function->isExternal) continue;

        //Called, but never defined or declared external.
        if (!Function->doesExist) return 1;

        uint32_t Temp = _wendigoAssemblerTextBufferLength;
        _wendigoAssemblerTextBufferLength = Relocation->Location;

        uint8_t Result = assemblerCall(Relocation->Value);
        _wendigoAssemblerTextBufferLength = Temp;

        if (Result) return 1;
        Relocation->isResolved = 1;
    }

    return 0;
}

void arithReset(void)
{
    _wendigoYieldResume = 0xFFFFFFFF;
    _wendigoIsInFunction = 0;
    _wendigoLastIf.isValid = 0;
    _wendigoLastFinishedFunction = 0xFFFFFFFF;
}
