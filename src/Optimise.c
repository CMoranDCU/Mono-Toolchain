/*
	WIL optimiser (see Optimise.h): per function, an analysis of every statement, then a
	rewrite. The input is never modified; rounds ping-pong between the two halves of the
	output buffer when there is room for two.
*/
#include "Optimise.h"
#include "Translate.h"

#define MAX_LOCALS	4096
#define MAX_GLOBALS	4096

enum Actions
{
	ACTION_NONE,
	ACTION_CONSTANT,		//every read becomes Token
	ACTION_INLINE_TOKEN,	//its one read becomes Token (a variable, global or string)
	ACTION_INLINE_WHOLE,	//its one read is a whole statement payload: that becomes its expression
	ACTION_DEAD,			//never read: creation and writes go (calls stay)
};

typedef struct
{
	uint8_t Created;			//CREATEVARIABLEs seen (2 = more than one)
	uint8_t Parameter;
	uint8_t Escaped;			//&variable somewhere
	uint8_t ReadWhole;			//the last read was a whole statement payload
	uint32_t Type;
	uint32_t Create, CreateEnd;	//its CREATEVARIABLE statement
	uint32_t Payload;			//and that statement's payload
	uint16_t PayloadLength;
	uint16_t Reads, Writes, PointerUses;
	uint32_t ReadStatement;		//start of the statement with the last read
	uint8_t Action;
	uint8_t TokenKind;
	uint32_t TokenValue;
} Local;

typedef struct
{
	uint32_t Start, End;
	uint8_t Opcode;
	uint32_t Signature, Type;
	uint32_t Payload;
	uint16_t PayloadLength;
} Statement;

static Local Locals[MAX_LOCALS];
static uint32_t LocalCount;
static uint32_t GlobalTypes[MAX_GLOBALS];
static uint8_t GlobalKnown[MAX_GLOBALS];

static const uint8_t* In;
static uint32_t InSize;
static uint8_t* Out;
static uint32_t OutAt, OutCapacity;
static uint8_t Failed;
static OptimiseStatistics* Stats;

/* ---------------------------------------------------------------- Reading */

static uint32_t word(const uint8_t* Bytes)
{
	return (uint32_t)Bytes[0] | ((uint32_t)Bytes[1] << 8) | ((uint32_t)Bytes[2] << 16) | ((uint32_t)Bytes[3] << 24);
}

static uint8_t readStatement(uint32_t At, Statement* S)
{
	if (At >= InSize) return 1;

	S->Start = At;
	S->Opcode = In[At++];
	S->Signature = S->Type = 0;
	S->Payload = 0;
	S->PayloadLength = 0;

	uint8_t Fields = wilStatementFields(S->Opcode);
	if (Fields == FIELD_INVALID) return 1;

	if (Fields & FIELD_SIGNATURE) { if (At + 4 > InSize) return 1; S->Signature = word(In + At); At += 4; }
	if (Fields & FIELD_TYPE) { if (At + 4 > InSize) return 1; S->Type = word(In + At); At += 4; }
	if (Fields & FIELD_PAYLOAD)
	{
		if (At + 2 > InSize) return 1;
		S->PayloadLength = (uint16_t)(In[At] | (In[At + 1] << 8));
		At += 2;
		if (At + S->PayloadLength > InSize) return 1;
		S->Payload = At;
		At += S->PayloadLength;
	}

	S->End = At;
	return 0;
}

//Statements whose payload is an expression (or, for CREATEVARIABLE of a struct, several).
static uint8_t hasExpression(uint8_t Opcode)
{
	switch (Opcode)
	{
		case STATEMENT_CREATEVARIABLE: case STATEMENT_CHANGEVARIABLE: case STATEMENT_DEREFERENCEVAR:
		case STATEMENT_FUNCRETURN: case STATEMENT_FUNCCALL: case STATEMENT_CHANGEGLOBAL:
		case STATEMENT_CONDITIONALIF: case STATEMENT_CONDITIONALWHILE: case STATEMENT_CONDITIONALFOR:
			return 1;
	}
	return 0;
}

static uint8_t opensBlock(uint8_t Opcode)
{
	return Opcode == STATEMENT_CONDITIONALIF || Opcode == STATEMENT_CONDITIONALWHILE || Opcode == STATEMENT_CONDITIONALFOR
		|| Opcode == STATEMENT_CONDITIONALELSE || Opcode == STATEMENT_CREATEFUNCTION;
}

//Bytes of the expression token at E[i] (a call's arguments are walked separately).
static uint32_t tokenSize(const uint8_t* E, uint32_t i, uint32_t n)
{
	switch (E[i])
	{
		case '#': case '$': case '`': case '"': case ':': return 5;
		case '.': return 9;
		case '_': return (i + 1 < n && (E[i + 1] == 's' || E[i + 1] == 'u')) ? 6 : 1;
		case '@': return 6;
	}
	return 1;
}

static uint8_t isScalar(uint32_t Type)
{
	return (Type & (CALI_DATATYPE_ALLSIZE | CALI_DATATYPE_POINTER)) != 0;
}

/* ---------------------------------------------------------------- Analysis */

//The variable's record, cleared the first time this function mentions it.
static Local* touch(uint32_t Variable)
{
	while (LocalCount <= Variable)
	{
		Local Empty = { 0 };
		Locals[LocalCount++] = Empty;
	}
	return &Locals[Variable];
}

static void analyseExpression(const uint8_t* E, uint32_t n, uint32_t StatementStart, uint8_t Whole)
{
	//"&v" takes v's address only when & is unary: at the start or after another operator
	//("a & v" is a bitwise and).
	uint8_t AfterAmpersand = 0;
	uint8_t AfterOperand = 0;

	for (uint32_t i = 0; i < n && !Failed;)
	{
		uint8_t c = E[i];
		uint32_t Size = tokenSize(E, i, n);
		if (i + Size > n) { Failed = 1; return; }

		if (c == '@')
		{
			uint8_t Count = E[i + 5];
			i += 6;
			for (uint8_t a = 0; a < Count && !Failed; a++)
			{
				if (i >= n || i + 1 + E[i] > n) { Failed = 1; return; }
				analyseExpression(E + i + 1, E[i], StatementStart, 0);
				i += 1 + E[i];
			}
			AfterAmpersand = 0;
			AfterOperand = 1;
			continue;
		}

		if (c == '$')
		{
			uint32_t Value = word(E + i + 1);
			uint32_t Variable = Value & 0xFFFF;
			if (Variable < MAX_LOCALS)
			{
				Local* L = touch(Variable);
				if (AfterAmpersand || (Value >> 16)) L->Escaped = 1;
				L->Reads++;
				L->ReadStatement = StatementStart;
				L->ReadWhole = Whole && n == 5 && i == 0;
			}
			else Failed = 1;
		}

		uint8_t isOperand = (Size > 1);
		AfterAmpersand = (c == '&') && !AfterOperand;
		AfterOperand = isOperand;
		i += Size;
	}
}

//A YIELD's payload: u8 count, then u8 length + expression per value.
static void analyseArguments(const uint8_t* P, uint32_t n, uint32_t StatementStart)
{
	if (!n) return;
	uint32_t i = 1;
	for (uint8_t a = 0; a < P[0] && !Failed; a++)
	{
		if (i >= n || i + 1 + P[i] > n) { Failed = 1; return; }
		analyseExpression(P + i + 1, P[i], StatementStart, 0);
		i += 1 + P[i];
	}
}

static uint8_t isConstantFor(uint32_t Type, const uint8_t* P, uint16_t Length, uint8_t* Kind, uint32_t* Value)
{
	if (Length != 5) return 0;

	//f4 = :bits
	if (Type == (CALI_DATATYPE_FLOAT | CALI_DATATYPE_SIZE32)) { if (P[0] != ':') return 0; *Kind = ':'; *Value = word(P + 1); return 1; }
	if (P[0] != '#') return 0;

	//Integers that load as a signed 32-bit int: the value, as the variable would hold it.
	//Only non-negative results: their sign- and zero-extensions agree in every context.
	uint32_t C = word(P + 1);
	int64_t Held = 0;
	switch (Type)
	{
		case CALI_DATATYPE_SIGNED | CALI_DATATYPE_SIZE8:	Held = (int8_t)C; break;
		case CALI_DATATYPE_SIZE8:							Held = (uint8_t)C; break;
		case CALI_DATATYPE_SIGNED | CALI_DATATYPE_SIZE16:	Held = (int16_t)C; break;
		case CALI_DATATYPE_SIZE16:							Held = (uint16_t)C; break;
		case CALI_DATATYPE_SIGNED | CALI_DATATYPE_SIZE32:	Held = (int32_t)C; break;
		default: return 0;
	}

	if (Held < 0) return 0;
	*Kind = '#';
	*Value = (uint32_t)Held;
	return 1;
}

static uint32_t localType(uint32_t Variable, uint8_t* Known)
{
	*Known = Variable < LocalCount && (Locals[Variable].Created == 1 || Locals[Variable].Parameter);
	return *Known ? Locals[Variable].Type : 0;
}

//The type a statement's payload is converted to, for a whole-payload substitution.
static uint8_t destinationType(const Statement* U, uint32_t ReturnType, uint32_t* Type)
{
	uint8_t Known = 0;
	switch (U->Opcode)
	{
		case STATEMENT_CREATEVARIABLE: *Type = U->Type; return 1;
		case STATEMENT_FUNCRETURN: *Type = ReturnType; return 1;

		case STATEMENT_CHANGEVARIABLE:
			if (U->Signature >> 16) return 0;
			*Type = localType(U->Signature, &Known);
			return Known;

		case STATEMENT_CHANGEGLOBAL:
			if ((U->Signature >> 16) || U->Signature >= MAX_GLOBALS || !GlobalKnown[U->Signature]) return 0;
			*Type = GlobalTypes[U->Signature];
			return 1;

		//*p = value stores the pointed-to type.
		case STATEMENT_DEREFERENCEVAR:
			*Type = localType(U->Signature, &Known);
			if (!Known || !(*Type & CALI_DATATYPE_POINTER)) return 0;
			*Type &= ~(uint32_t)CALI_DATATYPE_POINTER;
			return 1;
	}
	return 0;
}

//Declarations (strings, structs, names) do nothing when the program runs.
static uint8_t isDeclaration(uint8_t Opcode)
{
	return Opcode == STATEMENT_DECLARESTRING || Opcode == STATEMENT_DECLARESTRUCT || Opcode == STATEMENT_DECLAREUNION
		|| Opcode == STATEMENT_DECLAREFUNCTION || Opcode == STATEMENT_NAMEFUNCTION || Opcode == STATEMENT_CREATEGLOBAL;
}

//The next statement that runs after the one ending at At.
static uint32_t nextExecuted(uint32_t At, uint32_t End)
{
	Statement S;
	while (At < End && !readStatement(At, &S) && isDeclaration(S.Opcode)) At = S.End;
	return At;
}

static void decide(uint32_t FunctionEnd, uint32_t ReturnType)
{
	for (uint32_t v = 0; v < LocalCount; v++)
	{
		Local* L = &Locals[v];
		L->Action = ACTION_NONE;
		if (L->Created != 1 || L->Parameter || L->Escaped || L->PointerUses || !isScalar(L->Type)) continue;

		const uint8_t* P = In + L->Payload;

		if (!L->Writes && isConstantFor(L->Type, P, L->PayloadLength, &L->TokenKind, &L->TokenValue)) { L->Action = ACTION_CONSTANT; continue; }
		if (!L->Reads) { L->Action = ACTION_DEAD; continue; }
		if (L->Writes || L->Reads != 1 || !L->PayloadLength || L->CreateEnd >= FunctionEnd) continue;
		if (L->ReadStatement != nextExecuted(L->CreateEnd, FunctionEnd)) continue;

		Statement U;
		if (readStatement(L->ReadStatement, &U)) continue;

		//Evaluated once, straight after the creation (not loop conditions).
		uint8_t Allowed = hasExpression(U.Opcode) || U.Opcode == STATEMENT_YIELD;
		if (!Allowed || U.Opcode == STATEMENT_CONDITIONALWHILE || U.Opcode == STATEMENT_CONDITIONALFOR) continue;

		//A single token of the same type: it simply replaces the read.
		if (L->PayloadLength == 5)
		{
			uint32_t Value = word(P + 1);
			uint8_t Known = 0;
			uint8_t Same = 0;

			if (P[0] == '$' && !(Value >> 16) && Value != v) Same = (localType(Value, &Known) == L->Type) && Known;
			else if (P[0] == '`' && !(Value >> 16) && Value < MAX_GLOBALS) Same = GlobalKnown[Value] && GlobalTypes[Value] == L->Type;
			else if (P[0] == '"') Same = (L->Type == (CALI_DATATYPE_POINTER | CALI_DATATYPE_SIZE8));

			if (Same) { L->Action = ACTION_INLINE_TOKEN; L->TokenKind = P[0]; L->TokenValue = Value; continue; }
		}

		//The use is the whole payload of a statement converting to the same type (or discarding it).
		if (L->ReadWhole && U.Opcode != STATEMENT_CONDITIONALIF)
		{
			uint32_t Destination = 0;
			if (U.Opcode == STATEMENT_FUNCCALL || (destinationType(&U, ReturnType, &Destination) && Destination == L->Type))
				L->Action = ACTION_INLINE_WHOLE;
		}
	}
}

/* ---------------------------------------------------------------- Rewriting */

/* ---------------------------------------------------------------- Constant folding */

/*
	"constant op constant" becomes one constant, wherever precedence allows: WIL has no
	parentheses, so "2 + 3 * a" must not become "5 * a" and the constant on the left must not
	belong to a unary or a tighter operator. Only + - * / % on 32-bit results; division by
	zero and negative operands are left for run time. Calls are opaque operands (their
	arguments are folded on their own); sizes of structs are not known here.
*/
#define FOLD_TOKENS 4096

typedef struct { uint8_t Kind; uint8_t Operator; uint32_t Value; uint32_t Start, Size; } FoldToken;
enum { FOLD_OPERAND, FOLD_CONSTANT, FOLD_OPERATOR };

static FoldToken FoldTokens[FOLD_TOKENS];
static uint8_t FoldScratch[0x10000 + 16];

static uint8_t foldPrecedence(uint8_t Operator)
{
	switch (Operator)
	{
		case '~':
		case '&': return 3;		//may be unary, binding to the operand after it
		case '*': case '/': case '%': return 2;
		case '+': case '-': return 1;
	}
	return 0;					//shifts, bitwise, comparisons, joins
}

//Folds the expression in Out[Start, OutAt), in place. Returns the number of folds.
static uint32_t foldRegion(uint32_t Start)
{
	const uint8_t* E = Out + Start;
	uint32_t n = OutAt - Start, Count = 0;
	if (n > 0x10000) return 0;

	for (uint32_t i = 0; i < n;)
	{
		if (Count == FOLD_TOKENS) return 0;
		FoldToken* T = &FoldTokens[Count++];
		uint8_t c = E[i];
		T->Start = i;
		T->Operator = c;
		T->Value = 0;

		if (c == '@')
		{
			uint32_t Size = 6;
			if (i + 6 > n) return 0;
			for (uint8_t a = 0; a < E[i + 5]; a++) { if (i + Size >= n) return 0; Size += 1 + E[i + Size]; }
			T->Kind = FOLD_OPERAND;
			T->Size = Size;
		}
		else if (c == '#') { T->Kind = FOLD_CONSTANT; T->Value = word(E + i + 1); T->Size = 5; }
		else if (c == '$' || c == '`' || c == '"' || c == ':' || c == '.' || (c == '_' && tokenSize(E, i, n) == 6))
		{
			T->Kind = FOLD_OPERAND;
			T->Size = tokenSize(E, i, n);
		}
		else
		{
			//Two-character operators are one: <= >= ?& ?|
			T->Kind = FOLD_OPERATOR;
			T->Size = 1;
			if (i + 1 < n && (((c == '<' || c == '>') && E[i + 1] == '=') || (c == '?' && (E[i + 1] == '&' || E[i + 1] == '|')))) { T->Size = 2; T->Operator = 0; }
		}

		if (i + T->Size > n) return 0;
		i += T->Size;
	}

	uint32_t Folds = 0;
	uint8_t Folded = 1;

	while (Folded && Count >= 3)
	{
		Folded = 0;

		for (uint32_t Offset = 1; Offset + 1 < Count; Offset++)
		{
			FoldToken* T = FoldTokens;
			if (T[Offset].Kind != FOLD_OPERATOR || T[Offset - 1].Kind != FOLD_CONSTANT || T[Offset + 1].Kind != FOLD_CONSTANT) continue;

			uint8_t Operator = T[Offset].Operator;
			uint8_t Precedence = foldPrecedence(Operator);
			if (Precedence != 1 && Precedence != 2) continue;

			//The constant on the left must not belong to a unary operator or a tighter one.
			if (Offset >= 2 && T[Offset - 2].Kind == FOLD_OPERATOR)
			{
				uint8_t Left = T[Offset - 2].Operator;
				uint8_t isUnaryLeft = (Offset == 2) || T[Offset - 3].Kind == FOLD_OPERATOR;
				if (isUnaryLeft) continue;

				uint8_t Safe = (foldPrecedence(Left) < Precedence);
				if (Left == '+' && Precedence == 1) Safe = 1;
				if (Left == '*' && Operator == '*') Safe = 1;
				if (!Safe) continue;
			}

			//Right neighbour: "2 + 3 * a" must not become "5 * a".
			if (Offset + 2 < Count && T[Offset + 2].Kind == FOLD_OPERATOR && foldPrecedence(T[Offset + 2].Operator) > Precedence) continue;

			uint32_t First = T[Offset - 1].Value, Second = T[Offset + 1].Value;
			uint64_t Exact = 0;

			switch (Operator)
			{
				case '*': Exact = (uint64_t)First * Second; break;
				case '+': Exact = (uint64_t)First + Second; break;
				case '-': if (First < Second) continue; Exact = First - Second; break;
				case '/':
				case '%':
					if (!Second || First > 0x7FFFFFFF || Second > 0x7FFFFFFF) continue;
					Exact = (Operator == '/') ? First / Second : First % Second;
					break;
				default: continue;
			}

			if (Exact > 0xFFFFFFFFull) continue;

			//The three tokens become one constant.
			T[Offset - 1].Value = (uint32_t)Exact;
			T[Offset - 1].Size = 5;
			T[Offset - 1].Start = 0xFFFFFFFF;		//not in the original bytes any more
			for (uint32_t z = Offset; z + 2 < Count; z++) T[z] = T[z + 2];
			Count -= 2;

			Folds++;
			Folded = 1;
			break;
		}
	}

	if (!Folds) return 0;

	//Write the tokens back.
	uint32_t Length = 0;
	for (uint32_t x = 0; x < Count; x++)
	{
		FoldToken* T = &FoldTokens[x];
		if (T->Kind == FOLD_CONSTANT)
		{
			FoldScratch[Length++] = '#';
			for (uint8_t b = 0; b < 4; b++) FoldScratch[Length++] = (uint8_t)(T->Value >> (8 * b));
		}
		else for (uint32_t b = 0; b < T->Size; b++) FoldScratch[Length++] = E[T->Start + b];
	}

	for (uint32_t x = 0; x < Length; x++) Out[Start + x] = FoldScratch[x];
	OutAt = Start + Length;
	return Folds;
}

static void put(uint8_t Byte)
{
	if (OutAt >= OutCapacity) { Failed = 1; return; }
	Out[OutAt++] = Byte;
}

static void putWord(uint32_t Value)
{
	for (uint8_t x = 0; x < 4; x++) put((uint8_t)(Value >> (8 * x)));
}

//Where a read of Variable ends up, following substitutions of substitutions.
static uint8_t resolve(uint32_t Variable, uint8_t* Kind, uint32_t* Value)
{
	for (uint32_t Guard = 0; Guard < 64; Guard++)
	{
		if (Variable >= LocalCount) return 0;
		Local* L = &Locals[Variable];
		if (L->Action != ACTION_CONSTANT && L->Action != ACTION_INLINE_TOKEN) return Guard != 0;

		*Kind = L->TokenKind;
		*Value = L->TokenValue;
		if (*Kind != '$') return 1;
		Variable = *Value;
	}
	return 1;
}

static void rewriteExpression(const uint8_t* E, uint32_t n, uint8_t Top);

static void rewriteWhole(uint32_t Variable)
{
	Local* L = &Locals[Variable];
	rewriteExpression(In + L->Payload, L->PayloadLength, 1);
}

static void rewriteExpression(const uint8_t* E, uint32_t n, uint8_t Top)
{
	//The whole expression is one variable whose expression moves here.
	if (Top && n == 5 && E[0] == '$')
	{
		uint32_t Value = word(E + 1);
		if (!(Value >> 16) && Value < LocalCount && Locals[Value].Action == ACTION_INLINE_WHOLE) { rewriteWhole(Value); return; }
	}

	for (uint32_t i = 0; i < n && !Failed;)
	{
		uint8_t c = E[i];
		uint32_t Size = tokenSize(E, i, n);

		if (c == '@')
		{
			for (uint32_t x = 0; x < 6; x++) put(E[i + x]);
			uint8_t Count = E[i + 5];
			i += 6;
			for (uint8_t a = 0; a < Count; a++)
			{
				//Each argument is its own expression: rewritten, folded, its length updated.
				uint32_t LengthAt = OutAt;
				put(0);
				uint32_t Argument = OutAt;
				rewriteExpression(E + i + 1, E[i], 0);
				Stats->Folded += foldRegion(Argument);
				if (OutAt - Argument > 0xFF) { Failed = 1; return; }
				if (LengthAt < OutCapacity) Out[LengthAt] = (uint8_t)(OutAt - Argument);
				i += 1 + E[i];
			}
			continue;
		}

		if (c == '$')
		{
			uint32_t Value = word(E + i + 1);
			uint8_t Kind = 0;
			uint32_t Replacement = 0;
			if (!(Value >> 16) && resolve(Value, &Kind, &Replacement)) { put(Kind); putWord(Replacement); i += 5; continue; }
		}

		for (uint32_t x = 0; x < Size; x++) put(E[i + x]);
		i += Size;
	}
}

static uint8_t containsCall(const uint8_t* E, uint32_t n)
{
	for (uint32_t i = 0; i < n;)
	{
		if (E[i] == '@') return 1;
		i += tokenSize(E, i, n);
	}
	return 0;
}

//Header + rewritten payload. Returns the payload's start in the output.
static uint32_t emitStatement(const Statement* S, uint8_t Opcode)
{
	uint8_t Fields = wilStatementFields(Opcode);
	put(Opcode);
	if (Fields & FIELD_SIGNATURE) putWord(S->Signature);
	if (Fields & FIELD_TYPE) putWord(S->Type);
	if (!(Fields & FIELD_PAYLOAD)) return OutAt;

	uint32_t LengthAt = OutAt;
	put(0); put(0);
	uint32_t Start = OutAt;
	const uint8_t* P = In + S->Payload;

	if (S->Opcode == STATEMENT_YIELD && S->PayloadLength)
	{
		put(P[0]);
		uint32_t i = 1;
		for (uint8_t a = 0; a < P[0]; a++)
		{
			uint32_t ArgumentLength = OutAt;
			put(0);
			uint32_t Argument = OutAt;
			rewriteExpression(P + i + 1, P[i], 0);
			Stats->Folded += foldRegion(Argument);
			if (ArgumentLength < OutCapacity) Out[ArgumentLength] = (uint8_t)(OutAt - Argument);
			i += 1 + P[i];
		}
	}
	else if (hasExpression(S->Opcode))
	{
		rewriteExpression(P, S->PayloadLength, 1);
		Stats->Folded += foldRegion(Start);
	}
	else for (uint32_t x = 0; x < S->PayloadLength; x++) put(P[x]);

	uint32_t Length = OutAt - Start;
	if (Length > 0xFFFF) { Failed = 1; return Start; }
	if (LengthAt + 1 < OutCapacity) { Out[LengthAt] = (uint8_t)Length; Out[LengthAt + 1] = (uint8_t)(Length >> 8); }
	return Start;
}

/* ---------------------------------------------------------------- Functions */

//The statement after the function's last (the DELETEBLOCK closing its body, or ENDFUNCTION).
static uint32_t functionEnd(uint32_t Start)
{
	Statement S;
	uint32_t At = Start;
	int32_t Depth = 0;
	uint8_t Previous = 0;

	while (!readStatement(At, &S))
	{
		At = S.End;

		if (opensBlock(S.Opcode)) Depth++;
		else if (S.Opcode == STATEMENT_CREATEBLOCK && !opensBlock(Previous)) Depth++;
		else if (S.Opcode == STATEMENT_DELETEBLOCK) { if (--Depth <= 0) return At; }
		else if (S.Opcode == STATEMENT_ENDFUNCTION) return At;

		Previous = S.Opcode;
	}

	return InSize;
}

static uint8_t optimiseFunction(uint32_t Start, uint32_t End, uint8_t* Changed)
{
	Statement S;
	uint32_t ReturnType = 0;

	//Which variables there are (too many to track: leave the function as it is).
	LocalCount = 0;
	uint32_t Highest = 0;
	for (uint32_t At = Start; At < End && !readStatement(At, &S); At = S.End)
		if ((S.Opcode == STATEMENT_CREATEVARIABLE || S.Opcode == STATEMENT_CHANGEVARIABLE || S.Opcode == STATEMENT_DEREFERENCEVAR) && (S.Signature & 0xFFFF) >= Highest)
			Highest = (S.Signature & 0xFFFF) + 1;

	if (readStatement(Start, &S)) return 1;
	uint32_t Parameters = S.PayloadLength / 4;
	if (Parameters > Highest) Highest = Parameters;

	//Too many to track: leave the function as it is.
	if (Highest > MAX_LOCALS)
	{
		for (uint32_t x = Start; x < End; x++) put(In[x]);
		return Failed;
	}

	ReturnType = S.Type;
	for (uint32_t p = 0; p < Parameters; p++) { Local* L = touch(p); L->Parameter = 1; L->Type = word(In + S.Payload + p * 4); }

	//Every statement: creations, writes, reads.
	for (uint32_t At = Start; At < End && !Failed; At = S.End)
	{
		if (readStatement(At, &S)) return 1;
		const uint8_t* P = In + S.Payload;

		switch (S.Opcode)
		{
			case STATEMENT_CREATEVARIABLE:
				if (S.Signature < MAX_LOCALS)
				{
					Local* L = touch(S.Signature);
					if (L->Created < 2) L->Created++;
					L->Type = S.Type;
					L->Create = S.Start;
					L->CreateEnd = S.End;
					L->Payload = S.Payload;
					L->PayloadLength = S.PayloadLength;
				}
				break;

			case STATEMENT_CHANGEVARIABLE:
				if ((S.Signature & 0xFFFF) < MAX_LOCALS) touch(S.Signature & 0xFFFF)->Writes++;
				break;

			case STATEMENT_DEREFERENCEVAR:
				if (S.Signature < MAX_LOCALS) touch(S.Signature)->PointerUses++;
				break;
		}

		if (S.Opcode == STATEMENT_YIELD) analyseArguments(P, S.PayloadLength, S.Start);
		else if (hasExpression(S.Opcode)) analyseExpression(P, S.PayloadLength, S.Start, 1);
	}

	if (Failed) return 1;
	decide(End, ReturnType);

	//The rewrite.
	for (uint32_t At = Start; At < End && !Failed; At = S.End)
	{
		readStatement(At, &S);

		if (S.Opcode == STATEMENT_CREATEVARIABLE || S.Opcode == STATEMENT_CHANGEVARIABLE)
		{
			uint32_t Variable = S.Signature & 0xFFFF;
			uint8_t Action = Variable < LocalCount ? Locals[Variable].Action : ACTION_NONE;

			if (S.Opcode == STATEMENT_CREATEVARIABLE && (Action == ACTION_CONSTANT || Action == ACTION_INLINE_TOKEN || Action == ACTION_INLINE_WHOLE))
			{
				if (Action == ACTION_CONSTANT) Stats->Constants++;
				else Stats->Inlined++;
				*Changed = 1;
				continue;
			}

			//Never read: keep only its calls, as a call statement.
			if (Action == ACTION_DEAD)
			{
				uint32_t Mark = OutAt;
				uint32_t Payload = emitStatement(&S, STATEMENT_FUNCCALL);
				if (!containsCall(Out + Payload, OutAt - Payload)) OutAt = Mark;
				if (S.Opcode == STATEMENT_CREATEVARIABLE) Stats->Dead++;
				*Changed = 1;
				continue;
			}
		}

		emitStatement(&S, S.Opcode);
	}

	return Failed;
}

static uint8_t optimiseRound(uint8_t* Changed)
{
	Statement S;
	OutAt = 0;
	uint32_t FoldedBefore = Stats->Folded;

	//Global types, for substitutions that store into or read globals.
	for (uint32_t g = 0; g < MAX_GLOBALS; g++) GlobalKnown[g] = 0;
	for (uint32_t At = 3; At < InSize; At = S.End)
	{
		if (readStatement(At, &S)) return 1;
		if (S.Opcode == STATEMENT_CREATEGLOBAL && S.Signature < MAX_GLOBALS) { GlobalTypes[S.Signature] = S.Type; GlobalKnown[S.Signature] = 1; }
	}

	put(In[0]); put(In[1]); put(In[2]);

	for (uint32_t At = 3; At < InSize && !Failed;)
	{
		if (readStatement(At, &S)) return 1;

		if (S.Opcode == STATEMENT_CREATEFUNCTION)
		{
			uint32_t End = functionEnd(At);
			if (optimiseFunction(At, End, Changed)) return 1;
			At = End;
			continue;
		}

		for (uint32_t x = S.Start; x < S.End; x++) put(In[x]);
		At = S.End;
	}

	if (Stats->Folded != FoldedBefore) *Changed = 1;
	return Failed;
}

uint8_t wendigoOptimise(const uint8_t* Input, uint32_t InputSize, uint8_t* Output, uint32_t OutputCapacity, uint32_t* OutputSize, OptimiseStatistics* Statistics)
{
	OptimiseStatistics Local = { 0 };
	Stats = Statistics ? Statistics : &Local;
	OptimiseStatistics Empty = { 0 };
	*Stats = Empty;
	Stats->InputSize = InputSize;

	if (InputSize < 3 || OutputCapacity < InputSize) return 1;

	//Two halves: rounds alternate between them. One: a single round.
	uint8_t Halves = OutputCapacity >= 2 * InputSize;
	uint8_t* Buffers[2] = { Output, Output + (Halves ? InputSize : 0) };

	In = Input;
	InSize = InputSize;
	uint8_t Current = 0;

	for (uint32_t Round = 0; Round < OPTIMISE_ROUNDS; Round++)
	{
		uint8_t Changed = 0;
		Failed = 0;
		Out = Buffers[Current];
		OutCapacity = InputSize;

		if (optimiseRound(&Changed))
		{
			if (!Round) return 1;
			break;		//keep the previous round's result
		}

		Stats->Rounds++;
		In = Out;
		InSize = OutAt;
		if (!Changed || !Halves) break;
		Current ^= 1;
	}

	//The result is wherever the last round wrote; make it start at Output.
	if (In != Output) for (uint32_t x = 0; x < InSize; x++) Output[x] = In[x];

	*OutputSize = InSize;
	Stats->OutputSize = InSize;
	return 0;
}
