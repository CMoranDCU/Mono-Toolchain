#include "Arith.h"

enum ArithmeticDescriptorTypes
{
    DESCRIPTOR_TYPE_IMMEDIATE   = 1,
    DESCRIPTOR_TYPE_VARIABLE    = 2,
    DESCRIPTOR_TYPE_FUNCTION    = 3
};

extern uint32_t _wendigoArithGlobalBufferOffsetCount;
extern uint8_t _wendigoArithGlobalCallingConvention[12];

extern uint32_t _wendigoArithGlobalHighestStackOffset;
extern uint32_t _wendigoArithFunctionCount;

static uint8_t _wendigoArithneedsReturn = 1;
static uint8_t _wendigoIsInFunction = 0;

static void setDescriptorRegisterSize(AssemblerDescriptor* Descriptor, uint32_t Type)
{
    if (Type & CALI_DATATYPE_POINTER)
    {
        Descriptor->RegisterSize = 2;
        return;
    }

    switch (Type & CALI_DATATYPE_ALLSIZE)
    {
        case CALI_DATATYPE_SIZE64:
            Descriptor->RegisterSize = 3;
            break;

        case CALI_DATATYPE_SIZE32:
            Descriptor->RegisterSize = 2;
            break;

        case CALI_DATATYPE_SIZE16:
            Descriptor->RegisterSize = 1;
            break;

        case CALI_DATATYPE_SIZE8:
            Descriptor->RegisterSize = 0;
            break;

        default:
            Descriptor->RegisterSize = 0xFF;
            break;
    }
}

static uint8_t addFunctionParameters(StatementDescriptor* Statement)
{
    uint32_t OffsetLocation = Statement->Signature;
    uint32_t* Parameters = (uint32_t*)Statement->Arithmetic;

    for (uint16_t x = 0; x < (Statement->ArithmeticLength / 4); x++)
    {
        Variables[VariableCount].Type = Parameters[x];
        printf("%d\n", Parameters[x]);

        //Moving onto stack.
        AssemblerDescriptor LHS = { 0 }, RHS = { 0 };
        LHS.Type = ASSEMBLER_TYPE_VARIABLE;
        setDescriptorRegisterSize(&LHS, Statement->Arithmetic[x]);
        
        if (!VariableCount) LHS.Union.Value = getVariableSize(Variables[VariableCount].Type);
        else LHS.Union.Value = Variables[VariableCount - 1].StackOffset + getVariableSize(Variables[VariableCount].Type);

        RHS.Type = ASSEMBLER_TYPE_REGISTER;
        RHS.RegisterSize = LHS.RegisterSize;
        RHS.Union.Value = _wendigoArithGlobalCallingConvention[x];

        assemblerMove(&LHS, &RHS);

        Variables[VariableCount++].StackOffset = (uint32_t)LHS.Union.Value;
        Functions[OffsetLocation].ParamTypes[x] = Statement->Arithmetic[x];
    }

    return 0;
}

static uint8_t writeArithmetic(TokenDescriptor* Tokens, PrecedenceDescriptor* Orders)
{
    uint32_t CurrentStack = Variables[VariableCount - 1].StackOffset;
    uint8_t useConditionals = 0;

    AssemblerDescriptor LHSDescriptor = { 0 }, RHSDescriptor = { 0 };
    uint8_t LHSType = 0, RHSType = 0;

    if (Tokens->TokenCount == 1)
    {
        if (Tokens->Type[0] == TOKEN_TYPE_CONSTANT)
        {
            RHSDescriptor.Type = ASSEMBLER_TYPE_IMMEDIATE;
            RHSDescriptor.Union.Value = Tokens->Tokens[0];
            RHSDescriptor.RegisterSize = 3;

            LHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
            LHSDescriptor.Union.Register = REGISTER_GENERIC_PRIMARY;
            LHSDescriptor.RegisterSize = 3;

            CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
            assemblerMove(&LHSDescriptor, &RHSDescriptor);
            return 0;
        }
        else if (Tokens->Type[0] == TOKEN_TYPE_VARIABLE)
        {
            RHSDescriptor.Type = ASSEMBLER_TYPE_VARIABLE;
            RHSDescriptor.Union.Value = Variables[Tokens->Tokens[0] + 1].StackOffset;

            if(Variables[CALI_GETSIGNATURE(Tokens->Tokens[0])].Type & CALI_DATATYPE_STRUCTURE)
            {
                uint16_t Structure = CALI_GETSTRUCTURE(Variables[CALI_GETSIGNATURE(Tokens->Tokens[0])].Type);
                uint8_t Size = (uint8_t)Structs[Structure].ParamTypes[CALI_GETSUBSIGNATURE(Tokens->Tokens[0])];
                setDescriptorRegisterSize(&RHSDescriptor, Size);
            }
            else setDescriptorRegisterSize(&RHSDescriptor, Variables[CALI_GETSIGNATURE(Tokens->Tokens[0])].Type);

            LHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
            LHSDescriptor.Union.Register = REGISTER_GENERIC_PRIMARY;
            LHSDescriptor.RegisterSize = RHSDescriptor.RegisterSize;

            CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
            assemblerMove(&LHSDescriptor, &RHSDescriptor);
            return 0;
        }
        else if(Tokens->Type[0] == TOKEN_TYPE_STRUCT)
        {
            //uint16_t Signature = Tokens->Tokens[0] & 0xFF00;
            //uint16_t Offset = Tokens->Tokens[0] & 0xFF;

            return 0;
        }
        else if (Tokens->Type[0] == TOKEN_TYPE_FUNCTION)
        {
            uint8_t ParamCount = (uint8_t)*(Tokens->Tokens + 4);

            for(uint32_t z = 0; z < ParamCount; z++)
            {
                TokenDescriptor TempTokens = { 0 };
                PrecedenceDescriptor TempOrders = { 0 };

                getTokens(&TempTokens, &Tokens->Functions[0][z]);
                getPrecedence(&TempOrders, &TempTokens);

                writeArithmetic(&TempTokens, &TempOrders);

                LHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                LHSDescriptor.Union.Register = _wendigoArithGlobalCallingConvention[z];
                setDescriptorRegisterSize(&LHSDescriptor, (uint32_t)TempTokens.Type[z]);

                RHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                RHSDescriptor.Union.Register = REGISTER_GENERIC_PRIMARY;
                RHSDescriptor.RegisterSize = LHSDescriptor.RegisterSize;

                CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                assemblerMove(&LHSDescriptor, &RHSDescriptor);
            }

            //Calling Function. A function defined later in the file has no address yet,
            //so remember the call and patch it once everything is compiled.
            CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerCall);
            if (!Functions[Tokens->Tokens[0]].doesExist) addCallFixup(Tokens->Tokens[0]);
            assemblerCall(Tokens->Tokens[0]);
            return 0;
        }

        return 0;
    }

    int32_t LastOperator = 0;
    uint8_t hasLooped = 0;

    //Looping until Operator is used.
    for (uint32_t x = 0; x < OPERATOR_COUNT; x++)
        for (uint32_t y = 0; y < Orders->OperatorCounts[x]; y++)
        {
            uint32_t Offset = Orders->OperatorLocations[x][y];

            if (hasLooped)
            {
                //Legacy.
                /*
                if ((int32_t)(LastOperator - Offset) < 0) goto RHS;
                else
                {
                    char* String = "mov rdx, rax\n";
                    fwrite(String, 1, strlen(String), _wendigoMainGlobalOutputFile);
                }  
                */
            }

            //LHS
            //Checking if it's a pointer.
            if (x == ORDER_REFERENCE) 
            {
                uint32_t Difference = CurrentStack - Variables[Tokens->Tokens[Offset + 1]].StackOffset;

                //Is a pointer.
                if (!Offset)
                {
                    if(!(Tokens->ReturnType & ALI_TYPE_PTR))
                    {
                        printf("Return Variable is not a Pointer!\n");
                        return 1;
                    }

                    LHSDescriptor.Union.Value = Difference;
                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerReference);
                    assemblerReference(REGISTER_GENERIC_PRIMARY, &LHSDescriptor);

                    LastOperator = Offset;
                    hasLooped = 1;
                    continue;
                }
                else if (Tokens->Tokens[Offset - 1] == TOKEN_TYPE_OPERATOR)
                {
                    if (!(Tokens->ReturnType & ALI_TYPE_PTR))
                    {
                        printf("Return Variable is not a Pointer!\n");
                        return 1;
                    }

                    LHSDescriptor.Union.Value = Difference;
                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerReference);
                    assemblerReference(REGISTER_GENERIC_PRIMARY, &LHSDescriptor);

                    LastOperator = Offset;
                    hasLooped = 1;
                    continue;
                }

                //Ignore if not.
            }
            
            //Checking if it's a derefence.
            //FIX IT 
            if(x == ORDER_DEREFERENCE || x == ORDER_MULTIPLY)
            {
                if(!Offset)
                {
                    if (!(Variables[Tokens->Tokens[Offset + 1]].Type & ALI_TYPE_PTR))
                    {
                        printf("Deference is not coming from a pointer.\n");
                        return 1;
                    }

                    LastOperator = Offset;
                    hasLooped = 1;
                    continue;
                }
                else if(Tokens->Tokens[Offset - 1] == TOKEN_TYPE_OPERATOR)
                {
                    if (!(Variables[Tokens->Tokens[Offset + 1]].Type & ALI_TYPE_PTR))
                    {
                        printf("Deference is not coming from a pointer.\n");
                        return 1;
                    }

                    LastOperator = Offset;
                    continue;
                }

                //Ignore if not.
            }

            //Generic.
            if (Tokens->Type[Offset - 1] == TOKEN_TYPE_CONSTANT) LHSType = DESCRIPTOR_TYPE_IMMEDIATE;
            else if (Tokens->Type[Offset - 1] == TOKEN_TYPE_VARIABLE) LHSType = DESCRIPTOR_TYPE_VARIABLE;
            else if (Tokens->Type[Offset - 1] == TOKEN_TYPE_FUNCTION) LHSType = DESCRIPTOR_TYPE_FUNCTION;

            //RHS
            if (hasLooped)
                if ((int32_t)(LastOperator - Offset) > 0) goto Calculate;

            if (Tokens->Type[Offset + 1] == TOKEN_TYPE_CONSTANT) RHSType = DESCRIPTOR_TYPE_IMMEDIATE;
            else if (Tokens->Type[Offset + 1] == TOKEN_TYPE_VARIABLE) RHSType = DESCRIPTOR_TYPE_VARIABLE;
            else if (Tokens->Type[Offset + 1] == TOKEN_TYPE_FUNCTION) RHSType = DESCRIPTOR_TYPE_FUNCTION;

            char* String = 0;

            //Operation
            Calculate:
            switch (Tokens->Tokens[Offset])
            {
                //Arithmetic.
                case '+':
                {
                    //LHS IS ALWAYS A REGISTER.
                    AssemblerDescriptor LHSTemp = { 0 };

                    //Storing LHS Value into Primary Register.
                    LHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                    LHSDescriptor.Union.Register = REGISTER_GENERIC_PRIMARY;
                    LHSDescriptor.RegisterSize = 3;

                    if (LHSType == DESCRIPTOR_TYPE_VARIABLE)
                    {
                        setDescriptorRegisterSize(&LHSDescriptor, Variables[Tokens->Tokens[Offset - 1]].Type);

                        LHSTemp.RegisterSize = LHSDescriptor.RegisterSize;
                        LHSTemp.Union.Value = Variables[Tokens->Tokens[Offset - 1]].StackOffset;
                        LHSTemp.Type = ASSEMBLER_TYPE_VARIABLE;
                    }
                    else if (LHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        LHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        LHSTemp.RegisterSize = 3;
                        LHSTemp.Union.Value = Tokens->Tokens[Offset - 1];
                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                    assemblerMove(&LHSDescriptor, &LHSTemp);

                    AssemblerDescriptor RHSTemp = { 0 };
                    if (RHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        RHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        RHSTemp.RegisterSize = 3;
                        RHSTemp.Union.Value = Tokens->Tokens[Offset + 1];

                        CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerAdd);
                        assemblerAdd(&LHSDescriptor, &RHSTemp);
                        continue;
                    }
                    else if (RHSType == DESCRIPTOR_TYPE_VARIABLE)
                    {
                        RHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                        setDescriptorRegisterSize(&RHSDescriptor, Variables[Tokens->Tokens[Offset + 1]].Type);
                        RHSDescriptor.Union.Register = REGISTER_GENERIC_SECONDARY;

                        RHSTemp.Type = ASSEMBLER_TYPE_VARIABLE;
                        RHSTemp.RegisterSize = RHSDescriptor.RegisterSize;
                        RHSTemp.Union.Value = Variables[Tokens->Tokens[Offset + 1]].StackOffset;

                        CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                        assemblerMove(&RHSDescriptor, &RHSTemp);
                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerAdd);
                    assemblerAdd(&LHSDescriptor, &RHSDescriptor);
                    continue;
                }
                
                case '-':
                {
                    //LHS IS ALWAYS A REGISTER.
                    AssemblerDescriptor LHSTemp = { 0 };

                    //Storing LHS Value into Primary Register.
                    LHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                    LHSDescriptor.Union.Register = REGISTER_GENERIC_PRIMARY;

                    if (LHSType == DESCRIPTOR_TYPE_VARIABLE) setDescriptorRegisterSize(&LHSDescriptor, Variables[Tokens->Tokens[Offset - 1]].Type);
                    else LHSDescriptor.RegisterSize = 3;

                    if (LHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        LHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        LHSTemp.RegisterSize = 3;
                        LHSTemp.Union.Value = Tokens->Tokens[Offset - 1];
                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                    assemblerMove(&LHSDescriptor, &LHSTemp);

                    AssemblerDescriptor RHSTemp = { 0 };
                    if (RHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        RHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        RHSTemp.RegisterSize = 3;
                        RHSTemp.Union.Value = Tokens->Tokens[Offset + 1];

                        CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerSub);
                        assemblerSub(&LHSDescriptor, &RHSTemp);
                        continue;
                    }
                    else if (RHSType == DESCRIPTOR_TYPE_VARIABLE)
                    {
                        RHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                        setDescriptorRegisterSize(&RHSDescriptor, Variables[Tokens->Tokens[Offset + 1]].Type);
                        RHSDescriptor.Union.Register = REGISTER_GENERIC_SECONDARY;

                        RHSTemp.Type = ASSEMBLER_TYPE_VARIABLE;
                        RHSTemp.RegisterSize = RHSDescriptor.RegisterSize;
                        RHSTemp.Union.Value = Variables[Tokens->Tokens[Offset + 1]].StackOffset;

                        CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                        assemblerMove(&RHSDescriptor, &RHSTemp);
                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerSub);
                    assemblerSub(&LHSDescriptor, &RHSDescriptor);
                    continue;
                }
                
                case '/':
                {
                    //BOTH SIDES ARE REGISTERS.
                    AssemblerDescriptor LHSTemp = { 0 };

                    //Storing LHS Value into Primary Register.
                    LHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                    LHSDescriptor.Union.Register = REGISTER_GENERIC_PRIMARY;

                    if (LHSType == DESCRIPTOR_TYPE_VARIABLE) setDescriptorRegisterSize(&LHSDescriptor, Variables[Tokens->Tokens[Offset - 1]].Type);
                    else LHSDescriptor.RegisterSize = 3;

                    if (LHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        LHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        LHSTemp.RegisterSize = 3;
                        LHSTemp.Union.Value = Tokens->Tokens[Offset - 1];
                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                    assemblerMove(&LHSDescriptor, &LHSTemp);

                    AssemblerDescriptor RHSTemp = { 0 };

                    RHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                    setDescriptorRegisterSize(&RHSDescriptor, Variables[Tokens->Tokens[Offset + 1]].Type);
                    RHSDescriptor.Union.Register = REGISTER_GENERIC_SECONDARY;

                    if (RHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        RHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        RHSTemp.RegisterSize = 3;
                        RHSTemp.Union.Value = Tokens->Tokens[Offset + 1];
                    }
                    else if (RHSType == DESCRIPTOR_TYPE_VARIABLE)
                    {
                        RHSTemp.Type = ASSEMBLER_TYPE_VARIABLE;
                        RHSTemp.RegisterSize = RHSDescriptor.RegisterSize;
                        RHSTemp.Union.Value = Variables[Tokens->Tokens[Offset + 1]].StackOffset;

                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                    assemblerMove(&RHSDescriptor, &RHSTemp);

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerDiv);
                    assemblerDiv(&LHSDescriptor, &RHSDescriptor);
                    continue;
                }

                case '%':
                {
                    //BOTH SIDES ARE REGISTERS.
                    AssemblerDescriptor LHSTemp = { 0 };

                    //Storing LHS Value into Primary Register.
                    LHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                    LHSDescriptor.Union.Register = REGISTER_GENERIC_PRIMARY;

                    if (LHSType == DESCRIPTOR_TYPE_VARIABLE) setDescriptorRegisterSize(&LHSDescriptor, Variables[Tokens->Tokens[Offset - 1]].Type);
                    else LHSDescriptor.RegisterSize = 3;

                    if (LHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        LHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        LHSTemp.RegisterSize = 3;
                        LHSTemp.Union.Value = Tokens->Tokens[Offset - 1];
                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                    assemblerMove(&LHSDescriptor, &LHSTemp);

                    AssemblerDescriptor RHSTemp = { 0 };

                    RHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                    setDescriptorRegisterSize(&RHSDescriptor, Variables[Tokens->Tokens[Offset + 1]].Type);
                    RHSDescriptor.Union.Register = REGISTER_GENERIC_SECONDARY;

                    if (RHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        RHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        RHSTemp.RegisterSize = 3;
                        RHSTemp.Union.Value = Tokens->Tokens[Offset + 1];
                    }
                    else if (RHSType == DESCRIPTOR_TYPE_VARIABLE)
                    {
                        RHSTemp.Type = ASSEMBLER_TYPE_VARIABLE;
                        RHSTemp.RegisterSize = RHSDescriptor.RegisterSize;
                        RHSTemp.Union.Value = Variables[Tokens->Tokens[Offset + 1]].StackOffset;

                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                    assemblerMove(&RHSDescriptor, &RHSTemp);

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMod);
                    assemblerMod(&LHSDescriptor, &RHSDescriptor);
                    continue;
                }
                case '*':
                {
                    //BOTH SIDES ARE REGISTERS.
                    AssemblerDescriptor LHSTemp = { 0 };

                    //Storing LHS Value into Primary Register.
                    LHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                    LHSDescriptor.Union.Register = REGISTER_GENERIC_PRIMARY;

                    if (LHSType == DESCRIPTOR_TYPE_VARIABLE) setDescriptorRegisterSize(&LHSDescriptor, Variables[Tokens->Tokens[Offset - 1]].Type);
                    else LHSDescriptor.RegisterSize = 3;

                    if (LHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        LHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        LHSTemp.RegisterSize = 3;
                        LHSTemp.Union.Value = Tokens->Tokens[Offset - 1];
                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                    assemblerMove(&LHSDescriptor, &LHSTemp);

                    AssemblerDescriptor RHSTemp = { 0 };

                    RHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                    setDescriptorRegisterSize(&RHSDescriptor, Variables[Tokens->Tokens[Offset + 1]].Type);
                    RHSDescriptor.Union.Register = REGISTER_GENERIC_SECONDARY;

                    if (RHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        RHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        RHSTemp.RegisterSize = 3;
                        RHSTemp.Union.Value = Tokens->Tokens[Offset + 1];
                    }
                    else if (RHSType == DESCRIPTOR_TYPE_VARIABLE)
                    {
                        RHSTemp.Type = ASSEMBLER_TYPE_VARIABLE;
                        RHSTemp.RegisterSize = RHSDescriptor.RegisterSize;
                        RHSTemp.Union.Value = Variables[Tokens->Tokens[Offset + 1]].StackOffset;

                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                    assemblerMove(&RHSDescriptor, &RHSTemp);

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMul);
                    assemblerMul(&LHSDescriptor, &RHSDescriptor);
                    continue;
                }

                //Bitwise.
                case '&':
                {
                    //LHS IS ALWAYS A REGISTER.
                    AssemblerDescriptor LHSTemp = { 0 };

                    //Storing LHS Value into Primary Register.
                    LHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                    LHSDescriptor.Union.Register = REGISTER_GENERIC_PRIMARY;

                    if (LHSType == DESCRIPTOR_TYPE_VARIABLE)
                    {
                        setDescriptorRegisterSize(&LHSDescriptor, Variables[Tokens->Tokens[Offset - 1]].Type);

                        LHSTemp.Type = ASSEMBLER_TYPE_VARIABLE;;
                        LHSTemp.RegisterSize = LHSDescriptor.RegisterSize;
                        LHSTemp.Union.Value = Variables[Tokens->Tokens[Offset + 1]].StackOffset;
                    }
                    else if (LHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        LHSDescriptor.RegisterSize = 3;

                        LHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        LHSTemp.RegisterSize = LHSDescriptor.RegisterSize = 3;
                        LHSTemp.Union.Value = Tokens->Tokens[Offset - 1];
                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                    assemblerMove(&LHSDescriptor, &LHSTemp);

                    AssemblerDescriptor RHSTemp = { 0 };
                    if (RHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        RHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        RHSTemp.RegisterSize = 3;
                        RHSTemp.Union.Value = Tokens->Tokens[Offset + 1];

                        CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerAND);
                        assemblerAND(&LHSDescriptor, &RHSTemp);
                        continue;
                    }
                    else if (RHSType == DESCRIPTOR_TYPE_VARIABLE)
                    {
                        RHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                        setDescriptorRegisterSize(&RHSDescriptor, Variables[Tokens->Tokens[Offset + 1]].Type);
                        RHSDescriptor.Union.Register = REGISTER_GENERIC_SECONDARY;

                        RHSTemp.Type = ASSEMBLER_TYPE_VARIABLE;
                        RHSTemp.RegisterSize = RHSDescriptor.RegisterSize;
                        RHSTemp.Union.Value = Variables[Tokens->Tokens[Offset + 1]].StackOffset;

                        CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                        assemblerMove(&RHSDescriptor, &RHSTemp);
                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerAND);
                    assemblerAND(&LHSDescriptor, &RHSDescriptor);
                    continue;
                }

                case '|':
                {
                    //LHS IS ALWAYS A REGISTER.
                    AssemblerDescriptor LHSTemp = { 0 };

                    //Storing LHS Value into Primary Register.
                    LHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                    LHSDescriptor.Union.Register = REGISTER_GENERIC_PRIMARY;

                    if (LHSType == DESCRIPTOR_TYPE_VARIABLE) setDescriptorRegisterSize(&LHSDescriptor, Variables[Tokens->Tokens[Offset - 1]].Type);
                    else LHSDescriptor.RegisterSize = 3;

                    if (LHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        LHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        LHSTemp.RegisterSize = 3;
                        LHSTemp.Union.Value = Tokens->Tokens[Offset - 1];
                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                    assemblerMove(&LHSDescriptor, &LHSTemp);

                    AssemblerDescriptor RHSTemp = { 0 };
                    if (RHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        RHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        RHSTemp.RegisterSize = 3;
                        RHSTemp.Union.Value = Tokens->Tokens[Offset + 1];

                        CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerOR);
                        assemblerOR(&LHSDescriptor, &RHSTemp);
                        continue;
                    }
                    else if (RHSType == DESCRIPTOR_TYPE_VARIABLE)
                    {
                        RHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                        setDescriptorRegisterSize(&RHSDescriptor, Variables[Tokens->Tokens[Offset + 1]].Type);
                        RHSDescriptor.Union.Register = REGISTER_GENERIC_SECONDARY;

                        RHSTemp.Type = ASSEMBLER_TYPE_VARIABLE;
                        RHSTemp.RegisterSize = RHSDescriptor.RegisterSize;
                        RHSTemp.Union.Value = Variables[Tokens->Tokens[Offset + 1]].StackOffset;

                        CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                        assemblerMove(&RHSDescriptor, &RHSTemp);
                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerOR);
                    assemblerOR(&LHSDescriptor, &RHSDescriptor);
                    continue;
                }

                case '^':
                {
                    //LHS IS ALWAYS A REGISTER.
                    AssemblerDescriptor LHSTemp = { 0 };

                    //Storing LHS Value into Primary Register.
                    LHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                    LHSDescriptor.Union.Register = REGISTER_GENERIC_PRIMARY;

                    if (LHSType == DESCRIPTOR_TYPE_VARIABLE) setDescriptorRegisterSize(&LHSDescriptor, Variables[Tokens->Tokens[Offset - 1]].Type);
                    else LHSDescriptor.RegisterSize = 3;

                    if (LHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        LHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        LHSTemp.RegisterSize = 3;
                        LHSTemp.Union.Value = Tokens->Tokens[Offset - 1];
                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                    assemblerMove(&LHSDescriptor, &LHSTemp);

                    AssemblerDescriptor RHSTemp = { 0 };
                    if (RHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        RHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        RHSTemp.RegisterSize = 3;
                        RHSTemp.Union.Value = Tokens->Tokens[Offset + 1];

                        CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerXOR);
                        assemblerXOR(&LHSDescriptor, &RHSTemp);
                        continue;
                    }
                    else if (RHSType == DESCRIPTOR_TYPE_VARIABLE)
                    {
                        RHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                        setDescriptorRegisterSize(&RHSDescriptor, Variables[Tokens->Tokens[Offset + 1]].Type);
                        RHSDescriptor.Union.Register = REGISTER_GENERIC_SECONDARY;

                        RHSTemp.Type = ASSEMBLER_TYPE_VARIABLE;
                        RHSTemp.RegisterSize = RHSDescriptor.RegisterSize;
                        RHSTemp.Union.Value = Variables[Tokens->Tokens[Offset + 1]].StackOffset;

                        CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                        assemblerMove(&RHSDescriptor, &RHSTemp);
                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerXOR);
                    assemblerXOR(&LHSDescriptor, &RHSDescriptor);
                    continue;
                }

                case '~':
                {
                    //BOTH SIDES ARE REGISTERS.
                    AssemblerDescriptor LHSTemp = { 0 };

                    //Storing LHS Value into Primary Register.
                    LHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                    LHSDescriptor.Union.Register = REGISTER_GENERIC_PRIMARY;

                    if (LHSType == DESCRIPTOR_TYPE_VARIABLE) setDescriptorRegisterSize(&LHSDescriptor, Variables[Tokens->Tokens[Offset - 1]].Type);
                    else LHSDescriptor.RegisterSize = 3;

                    if (LHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        LHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        LHSTemp.RegisterSize = 3;
                        LHSTemp.Union.Value = Tokens->Tokens[Offset - 1];
                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                    assemblerMove(&LHSDescriptor, &LHSTemp);

                    AssemblerDescriptor RHSTemp = { 0 };

                    RHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                    setDescriptorRegisterSize(&RHSDescriptor, Variables[Tokens->Tokens[Offset + 1]].Type);
                    RHSDescriptor.Union.Register = REGISTER_GENERIC_SECONDARY;

                    if (RHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        RHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        RHSTemp.RegisterSize = 3;
                        RHSTemp.Union.Value = Tokens->Tokens[Offset + 1];
                    }
                    else if (RHSType == DESCRIPTOR_TYPE_VARIABLE)
                    {
                        RHSTemp.Type = ASSEMBLER_TYPE_VARIABLE;
                        RHSTemp.RegisterSize = RHSDescriptor.RegisterSize;
                        RHSTemp.Union.Value = Variables[Tokens->Tokens[Offset + 1]].StackOffset;

                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                    assemblerMove(&RHSDescriptor, &RHSTemp);
                    
                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerNOT);
                    assemblerNOT(&LHSDescriptor, &RHSDescriptor);
                    continue;
                }

                //Conditionals.
                case '<':
                {
                    //BOTH SIDES ARE REGISTERS.
                    AssemblerDescriptor LHSTemp = { 0 };

                    //Storing LHS Value into Primary Register.
                    LHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                    LHSDescriptor.Union.Register = REGISTER_GENERIC_PRIMARY;

                    if (LHSType == DESCRIPTOR_TYPE_VARIABLE) setDescriptorRegisterSize(&LHSDescriptor, Variables[Tokens->Tokens[Offset - 1]].Type);
                    else LHSDescriptor.RegisterSize = 3;

                    if (LHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        LHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        LHSTemp.RegisterSize = 3;
                        LHSTemp.Union.Value = Tokens->Tokens[Offset - 1];
                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                    assemblerMove(&LHSDescriptor, &LHSTemp);

                    AssemblerDescriptor RHSTemp = { 0 };

                    RHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                    setDescriptorRegisterSize(&RHSDescriptor, Variables[Tokens->Tokens[Offset + 1]].Type);
                    RHSDescriptor.Union.Register = REGISTER_GENERIC_SECONDARY;

                    if (RHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        RHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        RHSTemp.RegisterSize = 3;
                        RHSTemp.Union.Value = Tokens->Tokens[Offset + 1];
                    }
                    else if (RHSType == DESCRIPTOR_TYPE_VARIABLE)
                    {
                        RHSTemp.Type = ASSEMBLER_TYPE_VARIABLE;
                        RHSTemp.RegisterSize = RHSDescriptor.RegisterSize;
                        RHSTemp.Union.Value = Variables[Tokens->Tokens[Offset + 1]].StackOffset;

                    }

                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerMove);
                    assemblerMove(&RHSDescriptor, &RHSTemp);

                    //Comparison, used to update flags.
                    CHECK_ASSEMBLER_FUNCTION_FOUND(assemblerCMP);
                    assemblerCMP(&LHSDescriptor, &RHSDescriptor);

                    //Conditional Execution.
                    continue;
                }

                case '>':
                {

                    useConditionals++;
                    LastOperator = Offset;
                    hasLooped = 1;
                    continue;
                }

                case '=':
                {
                    //BOTH SIDES ARE REGISTERS.
                    AssemblerDescriptor LHSTemp = { 0 };

                    //Storing LHS Value into Primary Register.
                    LHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                    LHSDescriptor.Union.Register = REGISTER_GENERIC_PRIMARY;

                    if (LHSType == DESCRIPTOR_TYPE_VARIABLE) setDescriptorRegisterSize(&LHSDescriptor, Variables[Tokens->Tokens[Offset - 1]].Type);
                    else LHSDescriptor.RegisterSize = 3;

                    if (LHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        LHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        LHSTemp.RegisterSize = 3;
                        LHSTemp.Union.Value = Tokens->Tokens[Offset - 1];
                    }

                    assemblerMove(&LHSDescriptor, &LHSTemp);

                    AssemblerDescriptor RHSTemp = { 0 };

                    RHSDescriptor.Type = ASSEMBLER_TYPE_REGISTER;
                    setDescriptorRegisterSize(&RHSDescriptor, Variables[Tokens->Tokens[Offset + 1]].Type);
                    RHSDescriptor.Union.Register = REGISTER_GENERIC_SECONDARY;

                    if (RHSType == DESCRIPTOR_TYPE_IMMEDIATE)
                    {
                        RHSTemp.Type = ASSEMBLER_TYPE_IMMEDIATE;
                        RHSTemp.RegisterSize = 3;
                        RHSTemp.Union.Value = Tokens->Tokens[Offset + 1];
                    }
                    else if (RHSType == DESCRIPTOR_TYPE_VARIABLE)
                    {
                        RHSTemp.Type = ASSEMBLER_TYPE_VARIABLE;
                        RHSTemp.RegisterSize = RHSDescriptor.RegisterSize;
                        RHSTemp.Union.Value = Variables[Tokens->Tokens[Offset + 1]].StackOffset;
                    }
                    assemblerMove(&RHSDescriptor, &RHSTemp);

                    //Comparison, used to update flags.
                    assemblerCMP(&LHSDescriptor, &RHSDescriptor);

                    //Conditional Execution.

                    continue;
                }

                default: return 1;
            }

            _wendigoArithGlobalBufferOffsetCount += (uint32_t)strlen(String);

            fwrite(String, 1, strlen(String), _wendigoMainGlobalOutputFile);
            LastOperator = Offset;
            hasLooped = 1;
            continue;
        }

    if (useConditionals) ++ConditionalCount;
    return 0;
}

static uint8_t evaluateArithmetic(StatementDescriptor* Statement)
{
    uint8_t ConditionalCount = 0;
    uint16_t ConditionalCountLocation[32] = { 0 };
    uint8_t ConditionalCountType[32] = { 0 };

    if(!Statement->Arithmetic || !Statement->ArithmeticLength)
    {
        //Have proper error code in future x
        return 1;
    }

    //Getting the Conditional Operators.
    for (uint8_t x = 0; x < Statement->ArithmeticLength; x++) 
    {
        switch(Statement->Arithmetic[x])
        {
            case '!':
                ConditionalCountLocation[ConditionalCount] = x;
                ConditionalCountType[ConditionalCount++] = Statement->Arithmetic[x];
                continue;
            
            case '=':
                ConditionalCountLocation[ConditionalCount] = x;
                ConditionalCountType[ConditionalCount++] = Statement->Arithmetic[x];
                continue;
            
            case '<':
                ConditionalCountLocation[ConditionalCount] = x;
                ConditionalCountType[ConditionalCount++] = Statement->Arithmetic[x];
                continue;
            
            case '>':
                ConditionalCountLocation[ConditionalCount] = x;
                ConditionalCountType[ConditionalCount++] = Statement->Arithmetic[x];
                continue;

            default: continue;
        }
    }

    TokenDescriptor Tokens = { 0 };
    PrecedenceDescriptor Orders = { 0 };
    AssemblerDescriptor LHS = { 0 }, RHS = { 0 };

    //Does Arithmetic have any Conditionals?
    if(ConditionalCount)
    {
        StatementDescriptor tempLHSDescriptor = *Statement, tempRHSDescriptor = *Statement;

        if (ConditionalCount == 1)
        {
            tempLHSDescriptor.ArithmeticLength = ConditionalCountLocation[0] - 1;

            getTokens(&Tokens, &tempLHSDescriptor);
            getPrecedence(&Orders, &Tokens);
            writeArithmetic(&Tokens, &Orders);

            //Store in Temporary Register.
            LHS.Type = ASSEMBLER_TYPE_REGISTER;
            LHS.RegisterSize = 3;
            LHS.Union.Register = REGISTER_CONDITIONAL;

            RHS.Type = ASSEMBLER_TYPE_REGISTER;
            RHS.RegisterSize = 3;
            RHS.Union.Register = REGISTER_GENERIC_PRIMARY;

            assemblerMove(&LHS, &RHS);

            tempRHSDescriptor.ArithmeticLength = Statement->ArithmeticLength - ConditionalCountLocation[0] - 2;
            tempRHSDescriptor.Arithmetic = Statement->Arithmetic + ConditionalCountLocation[0] + 1;

            Tokens.TokenCount = 0;

            getTokens(&Tokens, &tempRHSDescriptor);
            getPrecedence(&Orders, &Tokens);
            writeArithmetic(&Tokens, &Orders);

            assemblerCMP(&LHS, &RHS);
            addBlock(ConditionalCountType[0]);
            return 0;
        }

        return 1;
    }

    getTokens(&Tokens, Statement);
    getPrecedence(&Orders, &Tokens);
    writeArithmetic(&Tokens, &Orders);
    return 0;
}

//Functions.
uint8_t arithCreateFunction(StatementDescriptor* Statement)
{
    //Initial Setup.
    if(_wendigoArithFunctionSignature)
    {
        WENDIGO_CREATEFUNCTION_UNENDED;
    }

    //Setup.
	_wendigoArithFunctionSignature = Statement->Signature;
    _wendigoArithFunctionCount++;
    _wendigoIsInFunction = 1;

    ConditionalCount = 0;

	uint32_t OffsetLocation = Statement->Signature;

	Functions[OffsetLocation].doesExist = 1;
	Functions[OffsetLocation].Type = Statement->Type;
	Functions[OffsetLocation].ParamCount = Statement->ArithmeticLength;

    //Calls branch here: the first byte of the function.
    Functions[OffsetLocation].Location = _wendigoAssemblerTextBufferLength;

    //Save the caller's frame first, so the epilogue (add sp, then Return) unwinds in reverse order.
    assemblerPush(REGISTER_STACKPOINTER, 3);

    //Leave space for the sub instruction, filled in by arithEndFunction once the frame size is known.
    addBlock(BLOCK_FUNCTION_SPECIFIER);

    //Setting up Stack.
    MaxVariableCount = 128;
    VariableCount = 0;

    Variables = malloc(sizeof(VariableDescriptor) * MaxVariableCount);
    if (!Variables) return 1;

    //Set up Params.
    if (Statement->ArithmeticLength) addFunctionParameters(Statement);

    //Add Function to Stack.
    if (VariableCount) Variables[VariableCount++].StackOffset = Variables[VariableCount - 1].StackOffset + getVariableSize(CALI_DATATYPE_MAXSIZE);
    else Variables[VariableCount++].StackOffset = getVariableSize(CALI_DATATYPE_MAXSIZE);
    Variables[VariableCount - 1].Type = ALI_TYPE_FNC;

    _wendigoArithGlobalHighestStackOffset = Variables[VariableCount - 1].StackOffset;
	return 0;
}

uint8_t arithEndFunction(StatementDescriptor* Statement)
{
    if (Statement->Signature != _wendigoArithFunctionSignature)
    {
        WENDIGO_ENDFUNCTION_SIGERROR;
    }

    uint32_t ActualStackSize = 8;
    while (ActualStackSize <= _wendigoArithGlobalHighestStackOffset) ActualStackSize <<= 1;

    AssemblerDescriptor LHS = { 0 }, RHS = { 0 };
    LHS.Type = ASSEMBLER_TYPE_REGISTER;
    LHS.RegisterSize = 3;
    LHS.Union.Register = REGISTER_STACKPOINTER;

    RHS.Type = ASSEMBLER_TYPE_IMMEDIATE;
    RHS.Union.Value = ActualStackSize;
    RHS.RegisterSize = 3;

    removeBlock(ActualStackSize);

    if(_wendigoArithneedsReturn)
    {
        assemblerAdd(&LHS, &RHS);
    }

    free(Variables);
    VariableCount = 0;
    MaxVariableCount = 0;

    _wendigoArithFunctionSignature = 0;
    _wendigoIsInFunction = 0;
    return 0;
}

uint8_t arithReturnFunction(StatementDescriptor* Statement)
{
    if (_wendigoArithPrecedenceCount == 1) _wendigoArithneedsReturn = 0;

    //Has Arithmetic that must be done.
    if(Statement->ArithmeticLength)
    {
        TokenDescriptor Tokens = { 0 };
        PrecedenceDescriptor Orders = { 0 };
        
        getTokens(&Tokens, Statement);
        getPrecedence(&Orders, &Tokens);

        //optimiseArithmetic(&Tokens, &Orders);
        writeArithmetic(&Tokens, &Orders);
    }

    //Remove all stack elements.
    uint32_t ActualStackSize = 8;
    while (ActualStackSize <= _wendigoArithGlobalHighestStackOffset) ActualStackSize <<= 1;

    AssemblerDescriptor LHS = { 0 }, RHS = { 0 };
    LHS.Type = ASSEMBLER_TYPE_REGISTER;
    LHS.RegisterSize = 3;
    LHS.Union.Register = REGISTER_STACKPOINTER;

    RHS.Type = ASSEMBLER_TYPE_IMMEDIATE;
    RHS.Union.Value = ActualStackSize;
    RHS.RegisterSize = 3;

    assemblerAdd(&LHS, &RHS);
    assemblerReturn();
    return 0;
}

//Variables.
uint8_t arithCreateVariable(StatementDescriptor* Statement)
{
    uint8_t OffsetSize = 0;

    //Calculate Arithmetic
    if (Statement->ArithmeticLength)
    {
        if(Statement->Type & CALI_DATATYPE_ALLSIZE)
        {
            TokenDescriptor Tokens = { 0 };
            PrecedenceDescriptor Orders = { 0 };

            getTokens(&Tokens, Statement);
            getPrecedence(&Orders, &Tokens);

            //optimiseArithmetic(&Tokens, &Orders);
            if (writeArithmetic(&Tokens, &Orders)) return 1;
            goto _ArithmeticEnd;
        }
        else 
        {
            uint16_t DataStructureSignature = CALI_GETSUBSIGNATURE(Statement->Type);
            uint16_t DataStructureParamCount = Structs[DataStructureSignature].ParamCount;
            uint16_t CurrentStructStackOffset = 0;
       
            //Carry out Both Arithmetic and Writing.
            for (uint16_t x = 0; x < DataStructureParamCount; x++)
            {
                TokenDescriptor Tokens = { 0 };
                PrecedenceDescriptor Orders = { 0 };

                getTokens(&Tokens, Statement);
                getPrecedence(&Orders, &Tokens);

                //optimiseArithmetic(&Tokens, &Orders);
                if (writeArithmetic(&Tokens, &Orders)) return 1;

                while (Statement->Arithmetic[x] != ',' && Statement->Arithmetic[x] != ';' && Statement->Arithmetic[x]) Statement->Arithmetic++;
                if (Statement->Arithmetic[x]) Statement->Arithmetic++;

                AssemblerDescriptor LHS = { 0 }, RHS = { 0 };

                LHS.Type = ASSEMBLER_TYPE_VARIABLE;
                setDescriptorRegisterSize(&LHS, Structs[DataStructureSignature].ParamTypes[x]);

                CurrentStructStackOffset += Structs[DataStructureSignature].ParamTypes[x] & CALI_DATATYPE_ALLSIZE;
                LHS.Union.Value = Variables[VariableCount - 1].StackOffset + CurrentStructStackOffset;

                RHS.Type = ASSEMBLER_TYPE_REGISTER;
                RHS.Union.Register = REGISTER_GENERIC_PRIMARY;
                RHS.RegisterSize = LHS.RegisterSize;
                assemblerMove(&LHS, &RHS);
            }

            //Checking if it's a high-level datastructure.
            Structs[DataStructureSignature].ByteSize = CurrentStructStackOffset;

            uint32_t OffsetSize = 0;
            if (!(Statement->Type & CALI_DATATYPE_ALLSIZE)) OffsetSize = Structs[DataStructureSignature].ByteSize;
            else if (Statement->Type & CALI_DATATYPE_POINTER) OffsetSize = 8;
            else OffsetSize = Statement->Type & CALI_DATATYPE_ALLSIZE;

            Variables[VariableCount].StackOffset = Variables[VariableCount - 1].StackOffset + OffsetSize;

            //Getting Highest Stack Achieved.
            if (Variables[VariableCount].StackOffset > _wendigoArithGlobalHighestStackOffset) _wendigoArithGlobalHighestStackOffset = Variables[VariableCount].StackOffset;
            Variables[VariableCount].Type = Statement->Type;

            //Increment VariableCount: 
            VariableCount++;
            return 0;
        }

    }   

    _ArithmeticEnd:
    OffsetSize = getVariableSize(Statement->Type);

    Variables[VariableCount].StackOffset = Variables[VariableCount - 1].StackOffset + OffsetSize;

    //Getting Highest Stack Achieved.
    if (Variables[VariableCount].StackOffset > _wendigoArithGlobalHighestStackOffset) _wendigoArithGlobalHighestStackOffset = Variables[VariableCount].StackOffset;
    Variables[VariableCount].Type = Statement->Type;

    if (Statement->ArithmeticLength)
    {
        AssemblerDescriptor LHS = { 0 }, RHS = { 0 };
        
        LHS.Type = ASSEMBLER_TYPE_VARIABLE;
        LHS.Union.Value = Variables[VariableCount].StackOffset;
        setDescriptorRegisterSize(&LHS, Statement->Type);

        RHS.Type = ASSEMBLER_TYPE_REGISTER;
        RHS.Union.Register = REGISTER_GENERIC_PRIMARY;
        setDescriptorRegisterSize(&RHS, Statement->Type);
        
        LHS.RegisterSize = 3;
        RHS.RegisterSize = 3;

        assemblerMove(&LHS, &RHS);
    }
    
    //Increment VariableCount: 
    VariableCount++;
    return 0;
}

uint8_t arithChangeVariable(StatementDescriptor* Statement)
{
    if(!Statement->ArithmeticLength)
    {
        printf("Can't change value of Variable without Arithmetic!\n");
        return 1;
    }

    TokenDescriptor Tokens = { 0 };
    PrecedenceDescriptor Orders = { 0 };

    getTokens(&Tokens, Statement);
    getPrecedence(&Orders, &Tokens);

    //optimiseArithmetic(&Tokens, &Orders);
    if (writeArithmetic(&Tokens, &Orders)) return 1;

    AssemblerDescriptor RHS = { 0 }, LHS = { 0 };
    LHS.Type = ASSEMBLER_TYPE_VARIABLE;

    RHS.Type = ASSEMBLER_TYPE_REGISTER;
    RHS.Union.Register = REGISTER_GENERIC_PRIMARY;

    //uint32_t CurrentOffset = Variables[VariableCount - 1].StackOffset;
    
    if(Variables[Statement->Signature].Type & CALI_DATATYPE_STRUCTURE << 8)
    {
        //Fix this garbage thanks x
        uint16_t StructSignature = CALI_GETSTRUCTURE(Variables[Statement->Signature].Type);
        uint16_t SubSignature = CALI_GETSUBSIGNATURE(Statement->Signature);

        uint32_t StackOffset = 0;
        
        for (uint16_t x = Structs[StructSignature].ParamCount - 1; x > SubSignature; x--)
            StackOffset += Structs[StructSignature].ParamTypes[x];

        setDescriptorRegisterSize(&LHS, Structs[StructSignature].ParamTypes[SubSignature]);
        LHS.Union.Value = Variables[CALI_GETSIGNATURE(Statement->Signature)].StackOffset - StackOffset;
    }
    else
    {
        LHS.Union.Value = Variables[Statement->Signature & 0xFF].StackOffset;
        LHS.RegisterSize = Statement->Type & CALI_DATATYPE_ALLSIZE;
    }

    RHS.RegisterSize = LHS.RegisterSize;
    
    assemblerMove(&LHS, &RHS);
    return 0;
}

uint8_t arithDereferenceVariable(StatementDescriptor* Statement)
{
    if (!Statement->ArithmeticLength)
    {
        printf("Can't change value of Variable without Arithmetic!\n");
        return 1;
    }

    TokenDescriptor Tokens = { 0 };
    PrecedenceDescriptor Orders = { 0 };

    getTokens(&Tokens, Statement);
    getPrecedence(&Orders, &Tokens);

    //optimiseArithmetic(&Tokens, &Orders);
    if (writeArithmetic(&Tokens, &Orders)) return 1;

    AssemblerDescriptor Descriptor = { 0 };
    uint32_t CurrentOffset = Variables[VariableCount - 1].StackOffset;

    if (Variables[Statement->Signature].Type & CALI_DATATYPE_STRUCTURE << 8)
    {
        //Fix this garbage thanks x
        uint16_t StructSignature = CALI_GETSTRUCTURE(Variables[Statement->Signature].Type);
        uint16_t SubSignature = CALI_GETSUBSIGNATURE(Statement->Signature);

        uint32_t StackOffset = 0;

        for (uint16_t x = Structs[StructSignature].ParamCount - 1; x > SubSignature; x--)
            StackOffset += Structs[StructSignature].ParamTypes[x];

        setDescriptorRegisterSize(&Descriptor, Structs[StructSignature].ParamTypes[SubSignature]);
        Descriptor.Union.Value = Variables[CALI_GETSIGNATURE(Statement->Signature)].StackOffset - StackOffset;
    }
    else
    {
        Descriptor.Union.Value = CurrentOffset - Variables[Statement->Signature & 0xFF].StackOffset;
        Descriptor.RegisterSize = Statement->Type & CALI_DATATYPE_ALLSIZE;
    }

    assemblerDereference(REGISTER_GENERIC_PRIMARY, &Descriptor);
    return 0;
}

//Conditionals.
uint8_t arithConditionalIF(StatementDescriptor* Statement)
{
    if(!Statement->ArithmeticLength)
    {
        printf("Conditionals need Arithmetic.\n");
        return 1;
    }

    //Evaluate the Arithmetic. (Includes creation of block)
    evaluateArithmetic(Statement);
    return 0;
}

uint8_t arithConditionalWHILE(StatementDescriptor* Statement)
{
    if (!Statement->ArithmeticLength)
    {
        printf("Conditionals need Arithmetic.\n");
        return 1;
    }

    return 0;
}

uint8_t arithConditionalFOR(StatementDescriptor* Statement)
{
    if (!Statement->ArithmeticLength)
    {
        printf("Conditionals need Arithmetic.\n");
        return 1;
    }

    return 0;
}
