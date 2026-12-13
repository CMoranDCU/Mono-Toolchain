#include "Includes.h"
#define ELF_COMMENT_SIGNATURE	"Compiled using Wendigo [Windows v1.0.0]"

enum WendigoELFEnums
{
	WENDIGO_AOTTYPE_OBJECTFILE = 0x01,
	WENDIGO_AOTTYPE_EXECFILE = 0x02,

	WENDIGO_SECTIONTYPE_TEXT = 0x01,
	WENDIGO_SECTIONTYPE_RELTEXT = 0x02,
	WENDIGO_SECTIONTYPE_BSS = 0x03,
	WENDIGO_SECTIONTYPE_RODATA = 0x04,

	WENDIGO_SECTIONTYPE_STRTAB = 0x05,
	WENDIGO_SECTIONTYPE_SYMTAB = 0x06,

	WENDIGO_SECTIONTYPE_COMMENT = 0x07,

	//.rel.text: relocations whose addends live in the instructions (ARM).
	WENDIGO_SECTIONTYPE_RELTEXT_NOADDEND = 0x08,

	//Empty marker telling GNU linkers the code does not need an executable stack.
	WENDIGO_SECTIONTYPE_NOTE_GNUSTACK = 0x09,

	//Initialised writable data.
	WENDIGO_SECTIONTYPE_DATA = 0x0A,

	WENDIGO_SYMBOLTYPE_FILENAME = 0x01,
	WENDIGO_SYMBOLTYPE_EVAR = 0x02,

	WENDIGO_SYMBOLTYPE_FUNC = 0x03,
	WENDIGO_SYMBOLTYPE_SFUNC = 0x04,

	WENDIGO_SYMBOLTYPE_SECTION = 0x05,

	//ARM mapping symbol ($a / $t): marks code as ARM or Thumb for tools.
	WENDIGO_SYMBOLTYPE_MAPPING = 0x06,

	//Undefined global, resolved by the linker (e.g. a C library function).
	WENDIGO_SYMBOLTYPE_EXTERNAL = 0x07,

	WENDIGO_SYMBOLSECT_ABS = 0xFFF1,
};

typedef struct _ELFHeader32
{
	uint8_t ELFSignature[4];

	uint8_t ArchSize;
	uint8_t Endianness;

	uint8_t Version1;

	uint8_t TargetOperatingSystem;
	uint8_t ABIVersion;

	uint8_t Unused[7];

	uint16_t ObjectFileType;

	uint16_t Architecture;

	uint32_t Version2;

	uint32_t EntryPoint;
} ELFHeader32;

typedef struct _ELFHeader64
{
	int32_t ELFSignature;

	uint8_t ArchSize;
	uint8_t Endianness;

	uint8_t Version1;

	uint8_t TargetOperatingSystem;
	uint8_t ABIVersion;

	uint8_t Unused[7];

	uint16_t ObjectFileType;

	uint16_t Architecture;

	uint32_t Version2;

	uint64_t EntryPoint;

	uint64_t ProgramTableLocation;
	uint64_t SectionTableLocation;

	uint32_t Flags;

	uint16_t HeaderSize;

	uint16_t ProgramTableSize;
	uint16_t ProgramTableEntryCount;

	uint16_t SectionTableSize;
	uint16_t SectionTableEntryCount;

	uint16_t SectionIndex;
} ELFHeader64;

typedef struct _ELFSectionHeader64
{
	uint32_t SectionNameOffset;

	uint32_t SectionProperties;
	uint64_t SectionPermissions;

	uint64_t SectionBaseAddress;

	uint64_t SectionOffset;
	uint64_t SectionSize;

	uint32_t SectionIndex;
	int32_t SectionInfo;

	uint64_t SectionAlignment;
	uint64_t SectionEntrySize;

	//Not part of ELF Spec, Make sure not to include when writing!
	int8_t* DataBuffer;
	uint8_t SectionType;
} ELFSectionHeader64;

typedef struct _ELFSymbolTable64
{
	uint32_t Name;

	uint8_t Info;
	uint8_t Other;
	uint16_t SectionApperance;

	uint64_t Value;
	uint64_t Size;
} ELFSymbolTable64;

void _wendigoGenerateELFHeader(ELFHeader64* ELF, uint8_t Architecture, uint8_t Endianness, uint8_t FileType);
void _wendigoGenerateELFSectionHeader(ELFSectionHeader64* Section, uint8_t SectionType, int8_t* Buffer, uint64_t BufferSize);

//Called after Generating all Section Headers & ELF Header.
void _wendigoInitELFSections(ELFSectionHeader64* Sections, uint32_t SectionCount);

//Called when all Sections, Headers, and entries have been dealt with.
//Writes ELFCLASS32 or ELFCLASS64 in the target byte order. Returns the file size, or 0 if it does not fit.
uint64_t _wendigoCreateELF(int8_t* OutputBuffer, uint32_t OutputBufferSize, ELFHeader64* ELF, uint32_t SectionCount, ELFSectionHeader64* Sections);

//Adds a relocation against .text. Addend is ignored for .rel.text (it lives in the code).
uint8_t _wendigoAddRelocation(uint64_t Offset, uint32_t SymbolIndex, uint32_t Type, int64_t Addend);

//Prior to add Symbols to SymbolTable, initELF should be called.
void _wendigoInitSymbolTable(int8_t* SymbolBuffer, uint64_t SymbolBufferSize, int8_t* StringTableBuffer, uint64_t StringTableBufferSize);
//Forgets all symbols, strings and relocations. (Start of a compilation)
void _wendigoResetELF(void);

//Returns the symbol's index in the symbol table, or 0 if it did not fit.
uint32_t _wendigoAddSymbol(int8_t* Name, uint8_t Type, uint64_t Value, uint64_t Size, uint16_t SectionIndex);