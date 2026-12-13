#include "AOT.h"
#include "ELF.h"
//#include "COFF.h"

#define SYMBOL_TABLE_BUFFER_SIZE	(uint32_t)8192
#define STRING_TABLE_BUFFER_SIZE	(uint32_t)8192
#define AOT_SECTION_COUNT			9

//Section indices (array index + 1).
#define TEXT_SECTION_INDEX			(uint8_t)2
#define BSS_SECTION_INDEX			(uint8_t)3
#define RODATA_SECTION_INDEX		(uint8_t)4
#define DATA_SECTION_INDEX			(uint8_t)9

//ELF relocation types.
enum AOTRelocationTypes
{
	R_386_32				= 1,
	R_386_PLT32				= 4,

	R_X86_64_PC32			= 2,
	R_X86_64_PLT32			= 4,

	R_ARM_ABS32				= 2,
	R_ARM_THM_CALL			= 10,
	R_ARM_CALL				= 28,
	R_ARM_MOVW_ABS_NC		= 43,
	R_ARM_MOVT_ABS			= 44,
	R_ARM_THM_MOVW_ABS_NC	= 47,
	R_ARM_THM_MOVT_ABS		= 48,

	R_AARCH64_ADR_PREL_PG_HI21	= 275,
	R_AARCH64_ADD_ABS_LO12_NC	= 277,
	R_AARCH64_CALL26			= 283,
};

extern uint8_t _wendigoMainGlobalInputArch;
extern uint8_t _wendigoMainGlobalEndianFlag;

static ELFHeader64 _wendigoELFHeader = { 0 };
static ELFSectionHeader64 _wendigoELFSectionHeaders[32] = {0};

static int8_t _wendigoSymbolTableBuffer[SYMBOL_TABLE_BUFFER_SIZE] = { 0 };
static int8_t _wendigoStringTableBuffer[STRING_TABLE_BUFFER_SIZE] = { 0 };

//Section symbols data relocations are made against.
static uint32_t _wendigoRodataSymbolIndex = 0;
static uint32_t _wendigoDataSymbolIndex = 0;
static uint32_t _wendigoBSSSymbolIndex = 0;

//Undefined symbols for runtime helpers, created on first use.
static uint32_t _wendigoHelperSymbols[HELPER_COUNT] = { 0 };

static uint8_t isThumbTarget(void)
{
	return _wendigoMainGlobalInputArch == ARCH_THUMB2 || _wendigoMainGlobalInputArch == ARCH_THUMB;
}

/*
	Section order (index = array index + 1):
		1 .comment  2 .text  3 .bss  4 .rodata  5 .symtab  6 .strtab  7 .rela.text/.rel.text
		8 .note.GNU-stack  9 .data
	x64 and AArch64 use RELA (explicit addends); x86 and ARM use REL (addends in the code).
	.text/.bss/.rodata/.data sizes are only known after code generation, so they start
	at 0 and _wendigoProduceAOTEnvironment fills them in.
*/
uint8_t _wendigoInitAOTEnvironment(WILDescriptor* WilDetails)
{
	for (uint32_t x = 0; x < sizeof(_wendigoELFSectionHeaders); x++) ((uint8_t*)_wendigoELFSectionHeaders)[x] = 0;
	for (uint32_t x = 0; x < sizeof(_wendigoELFHeader); x++) ((uint8_t*)&_wendigoELFHeader)[x] = 0;
	for (uint32_t x = 0; x < HELPER_COUNT; x++) _wendigoHelperSymbols[x] = 0;
	_wendigoResetELF();

	_wendigoGenerateELFHeader(&_wendigoELFHeader, _wendigoMainGlobalInputArch, _wendigoMainGlobalEndianFlag, WENDIGO_AOTTYPE_OBJECTFILE);

	_wendigoGenerateELFSectionHeader(&_wendigoELFSectionHeaders[0], WENDIGO_SECTIONTYPE_COMMENT, WilDetails->WILCOMMENTOutputBuffer, *WilDetails->WILCOMMENTOutputBufferSize);
	_wendigoGenerateELFSectionHeader(&_wendigoELFSectionHeaders[1], WENDIGO_SECTIONTYPE_TEXT, WilDetails->WILTEXTOutputBuffer, 0);
	_wendigoGenerateELFSectionHeader(&_wendigoELFSectionHeaders[2], WENDIGO_SECTIONTYPE_BSS, WilDetails->WILBSSOutputBuffer, 0);
	_wendigoGenerateELFSectionHeader(&_wendigoELFSectionHeaders[3], WENDIGO_SECTIONTYPE_RODATA, WilDetails->WILRODATAOutputBuffer, 0);

	//Making Sections Independent of our Initial Buffers (Temporary).
	_wendigoGenerateELFSectionHeader(&_wendigoELFSectionHeaders[4], WENDIGO_SECTIONTYPE_SYMTAB, _wendigoSymbolTableBuffer, SYMBOL_TABLE_BUFFER_SIZE);
	_wendigoGenerateELFSectionHeader(&_wendigoELFSectionHeaders[5], WENDIGO_SECTIONTYPE_STRTAB, _wendigoStringTableBuffer, STRING_TABLE_BUFFER_SIZE);

	uint8_t hasAddends = (_wendigoMainGlobalInputArch == ARCH_X64 || _wendigoMainGlobalInputArch == ARCH_AARCH64);
	_wendigoGenerateELFSectionHeader(&_wendigoELFSectionHeaders[6], hasAddends ? WENDIGO_SECTIONTYPE_RELTEXT : WENDIGO_SECTIONTYPE_RELTEXT_NOADDEND, 0, 0);
	_wendigoGenerateELFSectionHeader(&_wendigoELFSectionHeaders[7], WENDIGO_SECTIONTYPE_NOTE_GNUSTACK, 0, 0);
	_wendigoGenerateELFSectionHeader(&_wendigoELFSectionHeaders[8], WENDIGO_SECTIONTYPE_DATA, WilDetails->WILDATAOutputBuffer, 0);

	//Initialise to set up String Table (Which is used for Symbol definitions).
	_wendigoInitELFSections(_wendigoELFSectionHeaders, AOT_SECTION_COUNT);
	_wendigoInitSymbolTable(_wendigoSymbolTableBuffer, SYMBOL_TABLE_BUFFER_SIZE, _wendigoStringTableBuffer, STRING_TABLE_BUFFER_SIZE);

	//Local symbols first (ELF requires locals before globals).
	_wendigoAddSymbol(WilDetails->WILAOTFileOutputBuffer, WENDIGO_SYMBOLTYPE_FILENAME, 0, 0, TEXT_SECTION_INDEX);
	_wendigoAddSymbol((int8_t*)".text", WENDIGO_SYMBOLTYPE_SECTION, 0, 0, TEXT_SECTION_INDEX);

	//Data addresses are relocated against these.
	_wendigoRodataSymbolIndex = _wendigoAddSymbol((int8_t*)".rodata", WENDIGO_SYMBOLTYPE_SECTION, 0, 0, RODATA_SECTION_INDEX);
	_wendigoDataSymbolIndex = _wendigoAddSymbol((int8_t*)".data", WENDIGO_SYMBOLTYPE_SECTION, 0, 0, DATA_SECTION_INDEX);
	_wendigoBSSSymbolIndex = _wendigoAddSymbol((int8_t*)".bss", WENDIGO_SYMBOLTYPE_SECTION, 0, 0, BSS_SECTION_INDEX);

	//ARM mapping symbol, so tools decode .text as ARM or Thumb.
	if (_wendigoMainGlobalInputArch == ARCH_AARCH32) _wendigoAddSymbol((int8_t*)"$a", WENDIGO_SYMBOLTYPE_MAPPING, 0, 0, TEXT_SECTION_INDEX);
	else if (isThumbTarget()) _wendigoAddSymbol((int8_t*)"$t", WENDIGO_SYMBOLTYPE_MAPPING, 0, 0, TEXT_SECTION_INDEX);
	else if (_wendigoMainGlobalInputArch == ARCH_AARCH64) _wendigoAddSymbol((int8_t*)"$x", WENDIGO_SYMBOLTYPE_MAPPING, 0, 0, TEXT_SECTION_INDEX);

	return 0;
}

uint8_t _wendigoAddAOTSymbol(AOTSymbolDescriptor* Symbol)
{
	//Ensure Symbol pointer is non-zero.
	if (!Symbol) return 1;

	//Size of Name has to be greater than 0.
	if (!Symbol->NameSize) return 2;

	//Thumb function addresses have bit 0 set, so calls through them stay in Thumb state.
	uint64_t Value = Symbol->Value;
	if (isThumbTarget() && Symbol->SymbolType == WENDIGO_SYMBOLTYPE_FUNC) Value |= 1;

	_wendigoAddSymbol(Symbol->Name, Symbol->SymbolType, Value, (uint64_t)Symbol->SymbolSize, TEXT_SECTION_INDEX);
	return 0;
}

//Symbol for an external function, created on first use. (Undefined, global)
static uint32_t externalSymbol(uint32_t Signature)
{
	FunctionDescriptor* Function = &Functions[Signature];
	if (Function->SymbolIndex) return Function->SymbolIndex;

	//The linker needs a name to find it by.
	if (!Function->Name || !Function->NameLength) return 0;

	int8_t Name[256] = { 0 };
	for (uint16_t x = 0; x < Function->NameLength && x < 255; x++) Name[x] = Function->Name[x];

	Function->SymbolIndex = _wendigoAddSymbol(Name, WENDIGO_SYMBOLTYPE_EXTERNAL, 0, 0, 0);
	return Function->SymbolIndex;
}

static uint32_t helperSymbol(uint32_t Helper)
{
	if (Helper >= HELPER_COUNT) return 0;
	if (!_wendigoHelperSymbols[Helper]) _wendigoHelperSymbols[Helper] = _wendigoAddSymbol((int8_t*)assemblerHelperName(Helper), WENDIGO_SYMBOLTYPE_EXTERNAL, 0, 0, 0);

	return _wendigoHelperSymbols[Helper];
}

static uint32_t relocationSymbol(RelocationDescriptor* Relocation)
{
	switch (Relocation->Target)
	{
		case RELOCATION_TARGET_RODATA:		return _wendigoRodataSymbolIndex;
		case RELOCATION_TARGET_DATA:		return _wendigoDataSymbolIndex;
		case RELOCATION_TARGET_BSS:			return _wendigoBSSSymbolIndex;
		case RELOCATION_TARGET_FUNCTION:	return externalSymbol(Relocation->Value);
		case RELOCATION_TARGET_HELPER:		return helperSymbol(Relocation->Value);
	}

	return 0;
}

//Data targets carry their offset as the addend; calls do not.
static int64_t relocationOffset(RelocationDescriptor* Relocation)
{
	if (Relocation->Target == RELOCATION_TARGET_FUNCTION || Relocation->Target == RELOCATION_TARGET_HELPER) return 0;
	return (int64_t)Relocation->Value;
}

//Turns the backends' unresolved relocations into ELF relocations.
static uint8_t emitRelocations(void)
{
	uint32_t Count = 0;
	RelocationDescriptor* Relocations = assemblerGetRelocations(&Count);
	uint8_t isThumb = isThumbTarget();

	for (uint32_t x = 0; x < Count; x++)
	{
		RelocationDescriptor* Relocation = &Relocations[x];
		if (Relocation->isResolved) continue;

		uint32_t Symbol = relocationSymbol(Relocation);
		if (!Symbol) return 1;

		uint32_t Type = 0;
		int64_t Addend = 0;

		switch (_wendigoMainGlobalInputArch)
		{
			//RELA: S + A - P, where P is the field. The CPU adds the next instruction's
			//address, which is 4 bytes past the field.
			case ARCH_X64:
				if (Relocation->Kind == RELOCATION_CALL) { Type = R_X86_64_PLT32; Addend = -4; }
				else if (Relocation->Kind == RELOCATION_ADDRESS_PCREL32) { Type = R_X86_64_PC32; Addend = relocationOffset(Relocation) - 4; }
				break;

			//RELA, page-based addressing.
			case ARCH_AARCH64:
				if (Relocation->Kind == RELOCATION_CALL) Type = R_AARCH64_CALL26;
				else if (Relocation->Kind == RELOCATION_ADDRESS_PAGE21) { Type = R_AARCH64_ADR_PREL_PG_HI21; Addend = relocationOffset(Relocation); }
				else if (Relocation->Kind == RELOCATION_ADDRESS_LO12) { Type = R_AARCH64_ADD_ABS_LO12_NC; Addend = relocationOffset(Relocation); }
				break;

			//REL: addends are already in the instructions.
			case ARCH_X86:
				if (Relocation->Kind == RELOCATION_CALL) Type = R_386_PLT32;
				else if (Relocation->Kind == RELOCATION_ADDRESS_ABS32) Type = R_386_32;
				break;

			case ARCH_AARCH32:
			case ARCH_THUMB2:
			case ARCH_THUMB:
				if (Relocation->Kind == RELOCATION_CALL) Type = isThumb ? R_ARM_THM_CALL : R_ARM_CALL;
				else if (Relocation->Kind == RELOCATION_ADDRESS_LOW16) Type = isThumb ? R_ARM_THM_MOVW_ABS_NC : R_ARM_MOVW_ABS_NC;
				else if (Relocation->Kind == RELOCATION_ADDRESS_HIGH16) Type = isThumb ? R_ARM_THM_MOVT_ABS : R_ARM_MOVT_ABS;
				else if (Relocation->Kind == RELOCATION_ADDRESS_ABS32) Type = R_ARM_ABS32;
				break;
		}

		if (!Type) return 1;
		if (_wendigoAddRelocation(Relocation->Location + Relocation->Field, Symbol, Type, Addend)) return 1;
	}

	return 0;
}

uint8_t _wendigoProduceAOTEnvironment(WILDescriptor* WILDetails)
{
	if (emitRelocations()) return 1;

	//Actual sizes, now that code generation is done.
	_wendigoELFSectionHeaders[1].SectionSize = *WILDetails->WILTEXTOutputBufferSize;
	_wendigoELFSectionHeaders[2].SectionSize = *WILDetails->WILBSSOutputBufferSize;
	_wendigoELFSectionHeaders[3].SectionSize = *WILDetails->WILRODATAOutputBufferSize;
	_wendigoELFSectionHeaders[8].SectionSize = *WILDetails->WILDATAOutputBufferSize;

	uint64_t Size = _wendigoCreateELF(WILDetails->WILAOTOutputBuffer, *WILDetails->WILAOTOutputBufferSize, &_wendigoELFHeader, AOT_SECTION_COUNT, _wendigoELFSectionHeaders);
	if (!Size) return 1;

	*WILDetails->WILAOTOutputBufferSize = (uint32_t)Size;
	return 0;
}
