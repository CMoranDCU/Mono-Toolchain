/*
	ELF Library written by Chloe Moran.
	All rights reserved.


*/

#include "ELF.h"
#include "Assembler.h"
#define ELF_SIGNATURE_VALUE (uint32_t) 0x7f454c46

//A relocation against .text, kept in host form until the file is written.
typedef struct _ELFRelocationEntry
{
	uint64_t Offset;
	uint32_t Symbol;
	uint32_t Type;
	int64_t Addend;
} ELFRelocationEntry;

#define ELF_MAX_RELOCATIONS 1024


enum ELFSectionNameOffsets
{
	ELF_SECTION_NAME_TEXT = 0x06,
	ELF_SECTION_NAME_RELTEXT = 0x0C,
	ELF_SECTION_NAME_BSS = 0x05,
	ELF_SECTION_NAME_RODATA = 0x08,

	ELF_SECTION_NAME_STRTAB = 0x08,
	ELF_SECTION_NAME_SYMTAB = 0x08,
	ELF_SECTION_NAME_COMMENT = 0x0A,
	ELF_SECTION_NAME_RELTEXT_NOADDEND = 0x0A,
	ELF_SECTION_NAME_NOTE_GNUSTACK = 0x10,
	ELF_SECTION_NAME_DATA = 0x06,
};

enum ELFSymbolInfo
{
	STB_LOCAL = 0,  // Local symbol, not visible outside obj file containing def
	STB_GLOBAL = 1, // Global symbol, visible to all object files being combined
	STB_WEAK = 2,   // Weak symbol, like global but lower-precedence
	STB_GNU_UNIQUE = 10,
	STB_LOOS = 10,   // Lowest operating system-specific binding type
	STB_HIOS = 12,   // Highest operating system-specific binding type
	STB_LOPROC = 13, // Lowest processor-specific binding type
	STB_HIPROC = 15,  // Highest processor-specific binding type

	STT_NOTYPE = 0,     // Symbol's type is not specified
	STT_OBJECT = 1,     // Symbol is a data object (variable, array, etc.)
	STT_FUNC = 2,       // Symbol is executable code (function, etc.)
	STT_SECTION = 3,    // Symbol refers to a section
	STT_FILE = 4,       // Local, absolute symbol that refers to a file
	STT_COMMON = 5,     // An uninitialized common block
	STT_TLS = 6,        // Thread local data object
	STT_GNU_IFUNC = 10, // GNU indirect function
	STT_LOOS = 10,      // Lowest operating system-specific symbol type
	STT_HIOS = 12,      // Highest operating system-specific symbol type
	STT_LOPROC = 13,    // Lowest processor-specific symbol type
	STT_HIPROC = 15,    // Highest processor-specific symbol type
};

enum ELFHeaderEnums
{
	//Signature at Start of ELF file.
	ELF_SIGNATURE = 0x464c457f,		//0x7f454c46

	ELF_SIZE_64BIT = 64,
	ELF_SIZE_32BIT = 52,

	//Determines if executable uses 64bit extension.
	ELF_ARCHSIZE_32BIT = 0x01,
	ELF_ARCHSIZE_64BIT = 0x02,

	//Little or Big Endian.
	ELF_LITTLE_ENDIAN = 0x01,
	ELF_BIG_ENDIAN = 0x02,

	//ELF Version (Always 1).
	ELF_VERSION = 0x01,

	//Operating Systems Compatible with ELF.
	ELF_OPERATINGSYS_SYSTEMV = 0x00,
	ELF_OPERATINGSYS_HPUX = 0x01,
	ELF_OPERATINGSYS_NETBSD = 0x02,
	ELF_OPERATINGSYS_LINUX = 0x03,
	ELF_OPERATINGSYS_GNUHURD = 0x04,
	ELF_OPERATINGSYS_SOLARIS = 0x06,
	ELF_OPERATINGSYS_AIX = 0x07,
	ELF_OPERATINGSYS_IRIX = 0x08,
	ELF_OPERATINGSYS_FREEBSD = 0x09,
	ELF_OPERATINGSYS_TRU64 = 0x0A,
	ELF_OPERATINGSYS_NOVELLM = 0x0B,
	ELF_OPERATINGSYS_OPENBSD = 0x0C,

	//Determines the Purpose of ELF File.
	ELF_OBJECTFILE_TYPE_UNKNOWN = 0x00,
	ELF_OBJECTFILE_TYPE_RELOC = 0x01,
	ELF_OBJECTFILE_TYPE_EXEC = 0x02,
	ELF_OBJECTFILE_TYPE_DYNAM = 0x03,
	ELF_OBJECTFILE_TYPE_CORE = 0x04,

	//Architectures Supported by ELF
	ELF_ARCHITECTURE_NONE = 0x00,
	ELF_ARCHITECTURE_ATWE32100 = 0x01,
	ELF_ARCHITECTURE_SPARC = 0x02,
	ELF_ARCHITECTURE_X86 = 0x03,
	ELF_ARCHITECTURE_MOTOR68000 = 0x04,
	ELF_ARCHITECTURE_MOTOR88000 = 0x05,
	ELF_ARCHITECTURE_INTELMCU = 0x06,
	ELF_ARCHITECTURE_INTEL80860 = 0x07,
	ELF_ARCHITECTURE_MIPS = 0x08,
	ELF_ARCHITECTURE_IBMSYS370 = 0x09,
	ELF_ARCHITECTURE_MIPSRS3000 = 0x0A,
	ELF_ARCHITECTURE_HEWLETTPA = 0x0F,
	ELF_ARCHITECTURE_INTEL80960 = 0x13,
	ELF_ARCHITECTURE_POWERPC = 0x14,
	ELF_ARCHITECTURE_POWERPC64 = 0x15,
	ELF_ARCHITECTURE_S390 = 0x16,
	ELF_ARCHITECTURE_IBMSPU = 0x17,

	ELF_ARCHITECTURE_ARM32 = 0x28,
	ELF_ARCHITECTURE_ARM64 = 0xB7,

	ELF_ARCHITECTURE_AMD64 = 0x3E,

	//e_flags for ARM: EABI version 5.
	ELF_ARM_EABI_VERSION5 = 0x05000000,
	ELF_ARM_ABI_FLOAT_SOFT = 0x200,
	ELF_ARM_ABI_FLOAT_HARD = 0x400,
};

enum ELFSectionEnums
{
	SECTION_SIZE_64BIT = 0x40,
	SECTION_SIZE_32BIT = 0x28,

	SYMBOL_SIZE_64BIT = 0x18,
	SYMBOL_SIZE_32BIT = 0x10,

	SECTION_TYPE_TEXT = 0x01,
	SECTION_TYPE_BSS = 0x02,
	SECTION_TYPE_RODATA = 0x03,
	SECTION_TYPE_SHSTRTAB = 0x04,

	SECTION_PROPS_NULL = 0x00,
	SECTION_PROPS_PROGBITS = 0x01,
	SECTION_PROPS_SYMTAB = 0x02,
	SECTION_PROPS_STRTAB = 0x03,
	SECTION_PROPS_RELA = 0x04,
	SECTION_PROPS_HASH = 0x05,
	SECTION_PROPS_DYNAMIC = 0x06,
	SECTION_PROPS_NOTE = 0x07,
	SECTION_PROPS_NOBITS = 0x08,
	SECTION_PROPS_REL = 0x09,
	SECTION_PROPS_SHLIB = 0x0A,
	SECTION_PROPS_DYNAMICSYM = 0x0B,

	SECTION_PERMS_WRITE = 0x01,
	SECTION_PERMS_ALLOC = 0x02,
	SECTION_PERMS_EXEC = 0x04,
	SECTION_PERMS_MERGE = 0x10,


	SECTION_PERMS_STRINGS = 0x20,
	SECTION_PERMS_INFO = 0x40,
	SECTION_PERMS_LINKORDER = 0x80,
	SECTION_PERMS_OSSPECIFIC = 0x100,
};

//Used for when externals/globals are used within the object file.
static int8_t* _wendigoStringTableBuffer = 0;
static uint64_t _wendigoStringTableBufferSize = 0;
static uint32_t _wendigoStringTableOffset = 1;

static int8_t* _wendigoSymbolBuffer = 0;
static uint64_t _wendigoSymbolBufferSize = 0;
static uint64_t _wendigoSymbolOffset = sizeof(ELFSymbolTable64);
static uint64_t _wendigoSymbolCount = 0;
static uint64_t _wendigoLocalSymbolCount = 0;

//.text alignment for the target, set by _wendigoGenerateELFHeader.
static uint64_t _wendigoTextAlignment = 16;

//Relocations against .text. Written as .rela.text (with addends) or .rel.text (addends
//in the instructions), depending on the relocation section's type.
static ELFRelocationEntry _wendigoRelocations[ELF_MAX_RELOCATIONS] = { 0 };
static uint64_t _wendigoRelaCount = 0;

static uint32_t SHSTRTABOffsets[11] =
{
	0,
	ELF_SECTION_NAME_TEXT,
	ELF_SECTION_NAME_RELTEXT,

	ELF_SECTION_NAME_BSS,
	ELF_SECTION_NAME_RODATA,

	ELF_SECTION_NAME_STRTAB,
	ELF_SECTION_NAME_SYMTAB,
	ELF_SECTION_NAME_COMMENT,
	ELF_SECTION_NAME_RELTEXT_NOADDEND,
	ELF_SECTION_NAME_NOTE_GNUSTACK,
	ELF_SECTION_NAME_DATA,
};

static char* SHSTRTABNames[11] =
{
		0,
		".text\0",
		".rela.text\0",
		".bss\0",
		".rodata\0",

		".strtab\0",
		".symtab\0",
		".comment\0",
		".rel.text\0",
		".note.GNU-stack",
		".data",
};

static uint16_t getELFArchitecture(uint8_t WendigoArchitecture)
{
	switch (WendigoArchitecture)
	{
	case 0:
		return ELF_ARCHITECTURE_AMD64;
	case 1:
		return ELF_ARCHITECTURE_X86;
	case 2:
		return ELF_ARCHITECTURE_ARM64;
	case 3:
	case 4:
	case 5:
		return ELF_ARCHITECTURE_ARM32;
	}

	return 0;
}

static uint16_t getELFObjectType(uint8_t ObjectType)
{
	switch (ObjectType)
	{
	case WENDIGO_AOTTYPE_OBJECTFILE:
		return ELF_OBJECTFILE_TYPE_RELOC;

	case WENDIGO_AOTTYPE_EXECFILE:
		return ELF_OBJECTFILE_TYPE_EXEC;
	}

	return 0;
}

static uint32_t getELFSectionType(uint8_t SectionType)
{
	switch (SectionType)
	{
		case WENDIGO_SECTIONTYPE_TEXT:
			return SECTION_PROPS_PROGBITS;

		case WENDIGO_SECTIONTYPE_RELTEXT:
			return SECTION_PROPS_RELA;

		case WENDIGO_SECTIONTYPE_RELTEXT_NOADDEND:
			return SECTION_PROPS_REL;

		case WENDIGO_SECTIONTYPE_BSS:
			return SECTION_PROPS_NOBITS;

		case WENDIGO_SECTIONTYPE_RODATA:
		case WENDIGO_SECTIONTYPE_DATA:
			return SECTION_PROPS_PROGBITS;

		case WENDIGO_SECTIONTYPE_SYMTAB:
			return SECTION_PROPS_SYMTAB;

		case WENDIGO_SECTIONTYPE_STRTAB:
			return SECTION_PROPS_STRTAB;

		case WENDIGO_SECTIONTYPE_COMMENT:
		case WENDIGO_SECTIONTYPE_NOTE_GNUSTACK:
			return SECTION_PROPS_PROGBITS;
	}

	return 0;
}

static uint32_t getELFAlignment(uint8_t SectionType)
{
	switch (SectionType)
	{
		case WENDIGO_SECTIONTYPE_TEXT:
			return 16;

		case WENDIGO_SECTIONTYPE_RELTEXT:
		case WENDIGO_SECTIONTYPE_RELTEXT_NOADDEND:
			return 8;

		case WENDIGO_SECTIONTYPE_BSS:
			return 8;

		case WENDIGO_SECTIONTYPE_RODATA:
		case WENDIGO_SECTIONTYPE_DATA:
			return 8;

		case WENDIGO_SECTIONTYPE_SYMTAB:
			return 8;

		case WENDIGO_SECTIONTYPE_STRTAB:
			return 1;

		case WENDIGO_SECTIONTYPE_COMMENT:
			return 1;
	}

	return 0;
}

static void memcpyELF(int8_t* Destination, int8_t* Source, uint64_t Size)
{
	for (uint32_t x = 0; x < Size; x++)
		Destination[x] = Source[x];

	return;
}

static uint64_t strlenELF(int8_t* String)
{
	uint64_t Value = 0;
	for (; String[Value]; Value++);

	return Value;
}

static void makeELFSectionStringTable(uint32_t SectionCount, ELFSectionHeader64* Sections)
{
	int8_t* Buffer = 0;
	uint64_t BufferSize = 0;

	for (uint32_t x = 0; x < SectionCount; x++)
		if (Sections[x].SectionType == WENDIGO_SECTIONTYPE_STRTAB)
		{
			Buffer = Sections[x].DataBuffer;
			BufferSize = Sections[x].SectionSize;
		}

	if (!Buffer) return;

	//Section names come first, at offset 1, in section order. _wendigoCreateELF relies on this.
	for (uint32_t x = 0; x < SectionCount; x++)
	{
		int8_t* SectionName = (int8_t*)SHSTRTABNames[Sections[x].SectionType];
		uint32_t SectionNameLength = SHSTRTABOffsets[Sections[x].SectionType];

		if (_wendigoStringTableOffset + SectionNameLength > BufferSize) return;
		memcpyELF(Buffer + _wendigoStringTableOffset, SectionName, SectionNameLength);
		_wendigoStringTableOffset += SectionNameLength;
	}

	return;
}

void _wendigoResetELF(void)
{
	_wendigoStringTableOffset = 1;
	_wendigoSymbolOffset = sizeof(ELFSymbolTable64);
	_wendigoSymbolCount = 0;
	_wendigoLocalSymbolCount = 0;
	_wendigoRelaCount = 0;
}

void _wendigoInitELFSections(ELFSectionHeader64* Sections, uint32_t SectionCount)
{
	makeELFSectionStringTable(SectionCount, Sections);
	return;
}

uint8_t _wendigoAddRelocation(uint64_t Offset, uint32_t SymbolIndex, uint32_t Type, int64_t Addend)
{
	if (_wendigoRelaCount >= ELF_MAX_RELOCATIONS || !SymbolIndex) return 1;

	ELFRelocationEntry* Entry = &_wendigoRelocations[_wendigoRelaCount++];
	Entry->Offset = Offset;
	Entry->Symbol = SymbolIndex;
	Entry->Type = Type;
	Entry->Addend = Addend;
	return 0;
}

void _wendigoInitSymbolTable(int8_t* SymbolBuffer, uint64_t SymbolBufferSize, int8_t* StringTableBuffer, uint64_t StringTableBufferSize)
{
	_wendigoSymbolBuffer = SymbolBuffer;
	_wendigoSymbolBufferSize = SymbolBufferSize;

	_wendigoStringTableBuffer = StringTableBuffer;
	_wendigoStringTableBufferSize = StringTableBufferSize;
	return;
}

//Symbols are kept as host-order ELFSymbolTable64 entries and converted to the target's
//class and byte order by _wendigoCreateELF. Local symbols must be added before global ones
//(ELF requires locals first; the symbol table's sh_info is the first global's index).
uint32_t _wendigoAddSymbol(int8_t* Name, uint8_t Type, uint64_t Value, uint64_t Size, uint16_t SectionIndex)
{
	if (_wendigoSymbolOffset + sizeof(ELFSymbolTable64) > _wendigoSymbolBufferSize) return 0;

	ELFSymbolTable64 Symbol = { 0 };
	Symbol.Value = Value;
	Symbol.Size = Size;
	Symbol.SectionApperance = SectionIndex;

	//Section symbols are named by their section, so they carry no name of their own.
	if (Type != WENDIGO_SYMBOLTYPE_SECTION)
	{
		uint64_t Length = strlenELF(Name) + 1;
		if (_wendigoStringTableOffset + Length > _wendigoStringTableBufferSize) return 0;

		memcpyELF(_wendigoStringTableBuffer + _wendigoStringTableOffset, Name, Length);
		Symbol.Name = _wendigoStringTableOffset;
		_wendigoStringTableOffset += (uint32_t)Length;
	}

	switch (Type)
	{
		case WENDIGO_SYMBOLTYPE_FUNC:
			Symbol.Info = (STB_GLOBAL << 4) | STT_FUNC;
			break;

		case WENDIGO_SYMBOLTYPE_SFUNC:
			Symbol.Info = (STB_LOCAL << 4) | STT_FUNC;
			break;

		case WENDIGO_SYMBOLTYPE_FILENAME:
			Symbol.Info = (STB_LOCAL << 4) | STT_FILE;
			Symbol.SectionApperance = WENDIGO_SYMBOLSECT_ABS;
			break;

		case WENDIGO_SYMBOLTYPE_SECTION:
			Symbol.Info = (STB_LOCAL << 4) | STT_SECTION;
			Symbol.Size = 0;
			break;

		case WENDIGO_SYMBOLTYPE_MAPPING:
			Symbol.Info = (STB_LOCAL << 4) | STT_NOTYPE;
			break;

		//Defined elsewhere (e.g. the C library): undefined section.
		case WENDIGO_SYMBOLTYPE_EXTERNAL:
			Symbol.Info = (STB_GLOBAL << 4) | STT_NOTYPE;
			Symbol.SectionApperance = 0;
			Symbol.Value = 0;
			Symbol.Size = 0;
			break;

		default:
			Symbol.Info = (STB_GLOBAL << 4) | STT_NOTYPE;
			break;
	}

	if ((Symbol.Info >> 4) == STB_LOCAL) _wendigoLocalSymbolCount++;

	memcpyELF(_wendigoSymbolBuffer + _wendigoSymbolOffset, (int8_t*)&Symbol, sizeof(Symbol));
	_wendigoSymbolOffset += sizeof(Symbol);

	//Index in the written table (entry 0 is the null symbol).
	return (uint32_t)++_wendigoSymbolCount;
}

void _wendigoGenerateELFHeader(ELFHeader64* ELF, uint8_t Architecture, uint8_t Endianness, uint8_t FileType)
{
	ELF->ELFSignature = ELF_SIGNATURE;
	ELF->Architecture = getELFArchitecture(Architecture);

	//x64 and AArch64 are ELFCLASS64; x86 and the ARM/Thumb targets are ELFCLASS32.
	if (Architecture == 0 || Architecture == 2) ELF->ArchSize = ELF_ARCHSIZE_64BIT;
	else ELF->ArchSize = ELF_ARCHSIZE_32BIT;

	ELF->HeaderSize = (ELF->ArchSize == ELF_ARCHSIZE_64BIT) ? ELF_SIZE_64BIT : ELF_SIZE_32BIT;

	if (Endianness) ELF->Endianness = ELF_BIG_ENDIAN;
	else ELF->Endianness = ELF_LITTLE_ENDIAN;

	ELF->Version1 = ELF_VERSION;
	ELF->Version2 = ELF_VERSION;

	//For now, presume System V (Linux).
	ELF->TargetOperatingSystem = ELF_OPERATINGSYS_SYSTEMV;
	ELF->ABIVersion = 0;

	//ARM objects must say which EABI they follow.
	if (ELF->Architecture == ELF_ARCHITECTURE_ARM32)
	{
		//VFP targets pass floats in s/d registers; Thumb-1 passes them in core registers.
		ELF->Flags = ELF_ARM_EABI_VERSION5 | (assemblerABI.FloatsInCoreRegisters ? ELF_ARM_ABI_FLOAT_SOFT : ELF_ARM_ABI_FLOAT_HARD);
	}

	//Instruction alignment for .text.
	switch (Architecture)
	{
		case 0:
		case 1:	_wendigoTextAlignment = 16; break;
		case 4:	_wendigoTextAlignment = 2; break;

		//Thumb-1 keeps literal words in the code, which must stay 4-byte aligned.
		case 5:	_wendigoTextAlignment = 4; break;
		default: _wendigoTextAlignment = 4; break;
	}

	//Rest of ELF Header is Defined when making Sections and Buffers.
	ELF->ObjectFileType = getELFObjectType(FileType);
	return;
}

void _wendigoGenerateELFSectionHeader(ELFSectionHeader64* Section, uint8_t SectionType, int8_t* Buffer, uint64_t BufferSize)
{
	if (!SectionType) return;

	Section->SectionType = SectionType;
	Section->SectionProperties = getELFSectionType(SectionType);

	if (SectionType == WENDIGO_SECTIONTYPE_TEXT) Section->SectionPermissions = SECTION_PERMS_EXEC | SECTION_PERMS_ALLOC;
	else if (SectionType == WENDIGO_SECTIONTYPE_BSS || SectionType == WENDIGO_SECTIONTYPE_DATA) Section->SectionPermissions = SECTION_PERMS_WRITE | SECTION_PERMS_ALLOC;
	else if(SectionType == WENDIGO_SECTIONTYPE_RODATA) Section->SectionPermissions = SECTION_PERMS_ALLOC;
	else if (SectionType == WENDIGO_SECTIONTYPE_RELTEXT || SectionType == WENDIGO_SECTIONTYPE_RELTEXT_NOADDEND) Section->SectionPermissions = SECTION_PERMS_INFO;
	else if (SectionType == WENDIGO_SECTIONTYPE_COMMENT)
	{
		Section->SectionPermissions = SECTION_PERMS_STRINGS | SECTION_PERMS_MERGE;
		Section->SectionEntrySize = 0x01;
	}

	Section->DataBuffer = Buffer;
	Section->SectionSize = BufferSize;

	Section->SectionAlignment = getELFAlignment(SectionType);
	return;
}

//Target-order writer. Every field goes through here so 32/64-bit and either byte order
//come out right, independent of the host.
static uint8_t _wendigoWriteBigEndian = 0;

static void writeELF(int8_t* Buffer, uint64_t* Offset, uint64_t Value, uint8_t Size)
{
	for (uint8_t x = 0; x < Size; x++)
	{
		uint8_t Shift = _wendigoWriteBigEndian ? (uint8_t)(8 * (Size - 1 - x)) : (uint8_t)(8 * x);
		Buffer[*Offset + x] = (int8_t)(Value >> Shift);
	}

	*Offset += Size;
}

static uint64_t relocationEntrySize(uint8_t is64, uint8_t hasAddend)
{
	if (is64) return hasAddend ? 24 : 16;
	return hasAddend ? 12 : 8;
}

static uint64_t alignELF(uint64_t Value, uint64_t Alignment)
{
	if (Alignment <= 1) return Value;
	return (Value + Alignment - 1) & ~(Alignment - 1);
}

//Lays out: ELF header, section contents (each aligned), then the section header table.
//Returns the file size, or 0 if OutputBufferSize is too small.
uint64_t _wendigoCreateELF(int8_t* OutputBuffer, uint32_t OutputBufferSize, ELFHeader64* ELF, uint32_t SectionCount, ELFSectionHeader64* Sections)
{
	uint8_t is64 = (ELF->ArchSize == ELF_ARCHSIZE_64BIT);
	_wendigoWriteBigEndian = (ELF->Endianness == ELF_BIG_ENDIAN);

	uint64_t HeaderSize = is64 ? ELF_SIZE_64BIT : ELF_SIZE_32BIT;
	uint64_t SectionHeaderSize = is64 ? SECTION_SIZE_64BIT : SECTION_SIZE_32BIT;
	uint64_t SymbolSize = is64 ? SYMBOL_SIZE_64BIT : SYMBOL_SIZE_32BIT;
	uint64_t AddressSize = is64 ? 8 : 4;

	uint32_t StrTabLocation = 0, SymTabLocation = 0, TextLocation = 0;

	//Final sizes, indices and links. Section index = array index + 1 (0 is the null section).
	for (uint32_t Index = 0; Index < SectionCount; Index++)
	{
		ELFSectionHeader64* Section = &Sections[Index];

		if (Section->SectionType == WENDIGO_SECTIONTYPE_STRTAB) StrTabLocation = Index + 1;
		else if (Section->SectionType == WENDIGO_SECTIONTYPE_SYMTAB) SymTabLocation = Index + 1;
		else if (Section->SectionType == WENDIGO_SECTIONTYPE_TEXT)
		{
			TextLocation = Index + 1;
			Section->SectionAlignment = _wendigoTextAlignment;
		}
	}

	for (uint32_t Index = 0; Index < SectionCount; Index++)
	{
		ELFSectionHeader64* Section = &Sections[Index];

		switch (Section->SectionType)
		{
			//Only the bytes actually used. (Section names + symbol names)
			case WENDIGO_SECTIONTYPE_STRTAB:
				Section->SectionSize = _wendigoStringTableOffset;
				break;

			case WENDIGO_SECTIONTYPE_SYMTAB:
				Section->SectionIndex = StrTabLocation;
				Section->SectionInfo = (int32_t)(_wendigoLocalSymbolCount + 1);
				Section->SectionEntrySize = SymbolSize;
				Section->SectionAlignment = AddressSize;
				Section->SectionSize = (_wendigoSymbolCount + 1) * SymbolSize;
				break;

			case WENDIGO_SECTIONTYPE_RELTEXT:
			case WENDIGO_SECTIONTYPE_RELTEXT_NOADDEND:
				Section->SectionIndex = SymTabLocation;
				Section->SectionInfo = (int32_t)TextLocation;
				Section->SectionAlignment = AddressSize;
				Section->SectionEntrySize = relocationEntrySize(is64, Section->SectionType == WENDIGO_SECTIONTYPE_RELTEXT);
				Section->SectionSize = _wendigoRelaCount * Section->SectionEntrySize;
				break;
		}
	}

	//Layout.
	uint64_t Offset = HeaderSize;
	for (uint32_t Index = 0; Index < SectionCount; Index++)
	{
		ELFSectionHeader64* Section = &Sections[Index];

		Offset = alignELF(Offset, Section->SectionAlignment);
		Section->SectionOffset = Offset;

		//NOBITS (.bss) occupies no space in the file.
		if (Section->SectionProperties != SECTION_PROPS_NOBITS) Offset += Section->SectionSize;
	}

	uint64_t SectionTableLocation = alignELF(Offset, AddressSize);
	uint64_t FileSize = SectionTableLocation + (SectionCount + 1) * SectionHeaderSize;
	if (FileSize > OutputBufferSize) return 0;

	for (uint64_t x = 0; x < FileSize; x++) OutputBuffer[x] = 0;

	//Section contents.
	for (uint32_t Index = 0; Index < SectionCount; Index++)
	{
		ELFSectionHeader64* Section = &Sections[Index];
		if (Section->SectionProperties == SECTION_PROPS_NOBITS) continue;

		//Relocations: r_offset, r_info (symbol, type), and r_addend for RELA.
		if (Section->SectionType == WENDIGO_SECTIONTYPE_RELTEXT || Section->SectionType == WENDIGO_SECTIONTYPE_RELTEXT_NOADDEND)
		{
			uint8_t hasAddend = (Section->SectionType == WENDIGO_SECTIONTYPE_RELTEXT);
			uint64_t Write = Section->SectionOffset;

			for (uint64_t r = 0; r < _wendigoRelaCount; r++)
			{
				ELFRelocationEntry* Entry = &_wendigoRelocations[r];

				writeELF(OutputBuffer, &Write, Entry->Offset, (uint8_t)AddressSize);

				if (is64) writeELF(OutputBuffer, &Write, ((uint64_t)Entry->Symbol << 32) | Entry->Type, 8);
				else writeELF(OutputBuffer, &Write, ((uint64_t)Entry->Symbol << 8) | (Entry->Type & 0xFF), 4);

				if (hasAddend) writeELF(OutputBuffer, &Write, (uint64_t)Entry->Addend, (uint8_t)AddressSize);
			}

			continue;
		}

		if (Section->SectionType != WENDIGO_SECTIONTYPE_SYMTAB)
		{
			memcpyELF(OutputBuffer + Section->SectionOffset, Section->DataBuffer, Section->SectionSize);
			continue;
		}

		//Symbol table: entry 0 is the null symbol, then each stored symbol in target format.
		uint64_t Write = Section->SectionOffset + SymbolSize;
		for (uint64_t Symbol = 1; Symbol <= _wendigoSymbolCount; Symbol++)
		{
			ELFSymbolTable64* Entry = (ELFSymbolTable64*)(_wendigoSymbolBuffer + Symbol * sizeof(ELFSymbolTable64));

			writeELF(OutputBuffer, &Write, Entry->Name, 4);

			if (is64)
			{
				writeELF(OutputBuffer, &Write, Entry->Info, 1);
				writeELF(OutputBuffer, &Write, Entry->Other, 1);
				writeELF(OutputBuffer, &Write, Entry->SectionApperance, 2);
				writeELF(OutputBuffer, &Write, Entry->Value, 8);
				writeELF(OutputBuffer, &Write, Entry->Size, 8);
			}
			else
			{
				writeELF(OutputBuffer, &Write, Entry->Value, 4);
				writeELF(OutputBuffer, &Write, Entry->Size, 4);
				writeELF(OutputBuffer, &Write, Entry->Info, 1);
				writeELF(OutputBuffer, &Write, Entry->Other, 1);
				writeELF(OutputBuffer, &Write, Entry->SectionApperance, 2);
			}
		}
	}

	//Section header table: the null section, then one header per section.
	uint64_t Write = SectionTableLocation + SectionHeaderSize;
	uint32_t SHSTRTABNameOffset = 1;
	uint16_t NameTableIndex = 0;

	for (uint32_t Index = 0; Index < SectionCount; Index++)
	{
		ELFSectionHeader64* Section = &Sections[Index];

		//Section names are stored in .strtab in section order, starting at offset 1.
		Section->SectionNameOffset = SHSTRTABNameOffset;
		SHSTRTABNameOffset += SHSTRTABOffsets[Section->SectionType];
		if (Section->SectionType == WENDIGO_SECTIONTYPE_STRTAB) NameTableIndex = (uint16_t)(Index + 1);

		writeELF(OutputBuffer, &Write, Section->SectionNameOffset, 4);
		writeELF(OutputBuffer, &Write, Section->SectionProperties, 4);
		writeELF(OutputBuffer, &Write, Section->SectionPermissions, (uint8_t)AddressSize);
		writeELF(OutputBuffer, &Write, Section->SectionBaseAddress, (uint8_t)AddressSize);
		writeELF(OutputBuffer, &Write, Section->SectionOffset, (uint8_t)AddressSize);
		writeELF(OutputBuffer, &Write, Section->SectionSize, (uint8_t)AddressSize);
		writeELF(OutputBuffer, &Write, Section->SectionIndex, 4);
		writeELF(OutputBuffer, &Write, (uint32_t)Section->SectionInfo, 4);
		writeELF(OutputBuffer, &Write, Section->SectionAlignment, (uint8_t)AddressSize);
		writeELF(OutputBuffer, &Write, Section->SectionEntrySize, (uint8_t)AddressSize);
	}

	//ELF header.
	ELF->SectionTableLocation = SectionTableLocation;
	ELF->SectionTableEntryCount = (uint16_t)(SectionCount + 1);
	ELF->SectionTableSize = (uint16_t)SectionHeaderSize;
	ELF->SectionIndex = NameTableIndex;

	uint64_t Header = 0;
	OutputBuffer[Header++] = 0x7F;
	OutputBuffer[Header++] = 'E';
	OutputBuffer[Header++] = 'L';
	OutputBuffer[Header++] = 'F';
	OutputBuffer[Header++] = (int8_t)ELF->ArchSize;
	OutputBuffer[Header++] = (int8_t)ELF->Endianness;
	OutputBuffer[Header++] = (int8_t)ELF->Version1;
	OutputBuffer[Header++] = (int8_t)ELF->TargetOperatingSystem;
	OutputBuffer[Header++] = (int8_t)ELF->ABIVersion;
	Header = 16;

	writeELF(OutputBuffer, &Header, ELF->ObjectFileType, 2);
	writeELF(OutputBuffer, &Header, ELF->Architecture, 2);
	writeELF(OutputBuffer, &Header, ELF->Version2, 4);
	writeELF(OutputBuffer, &Header, ELF->EntryPoint, (uint8_t)AddressSize);
	writeELF(OutputBuffer, &Header, ELF->ProgramTableLocation, (uint8_t)AddressSize);
	writeELF(OutputBuffer, &Header, ELF->SectionTableLocation, (uint8_t)AddressSize);
	writeELF(OutputBuffer, &Header, ELF->Flags, 4);
	writeELF(OutputBuffer, &Header, HeaderSize, 2);
	writeELF(OutputBuffer, &Header, ELF->ProgramTableSize, 2);
	writeELF(OutputBuffer, &Header, ELF->ProgramTableEntryCount, 2);
	writeELF(OutputBuffer, &Header, ELF->SectionTableSize, 2);
	writeELF(OutputBuffer, &Header, ELF->SectionTableEntryCount, 2);
	writeELF(OutputBuffer, &Header, ELF->SectionIndex, 2);

	return FileSize;
}
